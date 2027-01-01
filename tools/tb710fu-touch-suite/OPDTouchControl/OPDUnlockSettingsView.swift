// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPDUnlockSettingsView — Integrated "触控解锁" Liquid Glass settings module inside OPDTouchControl.app.
// Talks directly to root LaunchDaemon opd-unlockd over /var/run/org.unixnu.opdunlock.sock
// (zero sudo popups, zero plaintext storage, zero extra menu bar icons, 100% native SF Symbols).

import AppKit
import Combine
import Darwin
import Foundation
import SwiftUI

private let kUnlockBlue = Color(red: 0.04, green: 0.52, blue: 1.0)

// MARK: - Unix Domain Socket Client to opd-unlockd + Path 2B Lock Trigger

// Read the same native policy as Lock Screen settings. A missing framework,
// malformed value, delayed requirement or Never is not an immediate request.
enum OPDNativeSleepPolicy {
    private typealias GetGrace = @convention(c) (CFDictionary?) -> Unmanaged<CFDictionary>?
    private static let getGrace: GetGrace? = {
        guard let framework = dlopen("/System/Library/PrivateFrameworks/MobileKeyBag.framework/MobileKeyBag",
                                     RTLD_LAZY | RTLD_LOCAL),
              let symbol = dlsym(framework, "MKBDeviceGetGracePeriod") else { return nil }
        return unsafeBitCast(symbol, to: GetGrace.self)
    }()

    static func immediate() -> Bool? {
        guard let data = getGrace?(nil)?.takeRetainedValue(),
              CFGetTypeID(data) == CFDictionaryGetTypeID(),
              let values = data as? [String: Any] else { return nil }
        return OPDSleepLockCycle.immediate(values["GracePeriod"])
    }

    static func personalConsole() -> Bool {
        guard let session = CGSessionCopyCurrentDictionary() as? [String: Any],
              let uid = session[kCGSessionUserIDKey as String] as? NSNumber else { return false }
        return session[kCGSessionOnConsoleKey as String] as? Bool == true &&
               session[kCGSessionLoginDoneKey as String] as? Bool == true &&
               geteuid() != 0 && uid.uint32Value == geteuid()
    }

    static func panelLit() -> Bool? {
        var bytes = [CChar](repeating: 0, count: 512)
        var length = bytes.count
        let rc = bytes.withUnsafeMutableBufferPointer { ptr in
            sysctlbyname("kern.tb710fu_standby_status", ptr.baseAddress, &length, nil, 0)
        }
        guard rc == 0 else { return errno == ENOENT ? nil : false }
        guard length > 0, length <= bytes.count, bytes[length - 1] == 0 else { return false }
        return bytes.withUnsafeBufferPointer { String(cString: $0.baseAddress!).hasPrefix("v=1 off=0 ") }
    }

    static func locked() -> Bool {
        let session = CGSessionCopyCurrentDictionary() as? [String: Any]
        return session?["CGSSessionScreenIsLocked"] as? Bool == true
    }
}

final class OPDUnlockDaemonClient {
    static let sockPath = "/var/run/org.unixnu.opdunlock.sock"

    static func send(_ payload: [String: Any]) -> [String: Any]? {
        // A slow status reply must not undo a newer settings change.
        cacheLock.lock()
        let revision = cacheRevision
        cacheLock.unlock()
        guard let jsonData = try? JSONSerialization.data(withJSONObject: payload),
              var jsonStr = String(data: jsonData, encoding: .utf8) else {
            return nil
        }
        jsonStr.append("\n")

        let fd = Darwin.socket(AF_UNIX, SOCK_STREAM, 0)
        if fd < 0 { return nil }
        defer { Darwin.close(fd) }

        var one: Int32 = 1
        Darwin.setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, socklen_t(MemoryLayout<Int32>.size))
        var tv = timeval(tv_sec: 4, tv_usec: 0)
        Darwin.setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, socklen_t(MemoryLayout<timeval>.size))
        Darwin.setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, socklen_t(MemoryLayout<timeval>.size))

        var addr = sockaddr_un()
        addr.sun_family = sa_family_t(AF_UNIX)
        let pathBytes = sockPath.utf8CString
        let maxLen = MemoryLayout.size(ofValue: addr.sun_path)
        if pathBytes.count > maxLen { return nil }
        withUnsafeMutablePointer(to: &addr.sun_path) { ptr in
            ptr.withMemoryRebound(to: CChar.self, capacity: maxLen) { dst in
                for i in 0..<pathBytes.count { dst[i] = pathBytes[i] }
            }
        }

        let connectRc = withUnsafePointer(to: &addr) { ptr in
            ptr.withMemoryRebound(to: sockaddr.self, capacity: 1) { sa in
                Darwin.connect(fd, sa, socklen_t(MemoryLayout<sockaddr_un>.size))
            }
        }
        if connectRc != 0 { return nil }

        let sendBytes = Array(jsonStr.utf8)
        var off = 0
        while off < sendBytes.count {
            let w = sendBytes.withUnsafeBytes { raw in
                Darwin.write(fd, raw.baseAddress!.advanced(by: off), sendBytes.count - off)
            }
            if w <= 0 { return nil }
            off += w
        }

        var respData = Data()
        var buf = [UInt8](repeating: 0, count: 4096)
        while true {
            let n = Darwin.read(fd, &buf, buf.count)
            if n <= 0 { break }
            respData.append(buf, count: n)
            if buf[0..<n].contains(UInt8(ascii: "\n")) || respData.count > 16384 { break }
        }
        guard !respData.isEmpty,
              let obj = try? JSONSerialization.jsonObject(with: respData) as? [String: Any] else {
            return nil
        }
        if (obj["ok"] as? Bool) == true, let enabled = obj["authdbEnabled"] as? Bool {
            let command = payload["cmd"] as? String
            let changedAuth = command == "enable_authdb" || command == "disable_authdb"
            cacheLock.lock()
            if changedAuth || cacheRevision == revision {
                if changedAuth { cacheRevision &+= 1 }
                cachedAuthDBEnabled = enabled
            }
            cacheLock.unlock()
        }
        return obj
    }

    private static let cacheLock = NSLock()
    private static var cachedAuthDBEnabled: Bool?
    private static var cacheRevision: UInt64 = 0
    private static var statusQuery = OPDLockStatusQuery()
    /// Latched `true` once per lock cycle so `SACSwitchToLoginWindow()` can NEVER be
    /// re-entered while a prior 3–5 s Fast User Switching transition is still in flight.
    /// Cleared only on `com.apple.screenIsUnlocked` or `sessionDidBecomeActiveNotification`.
    private static var switchedForCurrentLock: Bool = false
    /// Tracks whether the display is currently asleep (`NSWorkspace.screensDidSleepNotification`).
    /// Calling `SACSwitchToLoginWindow()` while Display Sleep is active (or while WindowServer's
    /// layer=2147483646 full-screen sleep curtain window is onscreen) switches this user session
    /// off-console BEFORE WindowServer's Display Wake can order-out the curtain window, permanently
    /// stranding an opaque black layer=2147483646 overlay over the desktop after unlock!
    private static var displayIsAsleep: Bool = false
    private static var sleepCycle = OPDSleepLockCycle()
    private static var pendingSwitchOnDisplayWake: Bool = false
    private static var pendingSwitchSource: String = "display_wake"
    private static var wakeRetryGeneration: UInt64 = 0

    typealias SACVoidFn = @convention(c) () -> Void
    private static let loginFrameworkHandle: UnsafeMutableRawPointer? =
        dlopen("/System/Library/PrivateFrameworks/login.framework/Versions/A/login", RTLD_LAZY)
    private static let sacSwitchToLoginWindowFn: SACVoidFn? = {
        guard let h = loginFrameworkHandle, let ptr = dlsym(h, "SACSwitchToLoginWindow") else { return nil }
        return unsafeBitCast(ptr, to: SACVoidFn.self)
    }()
    private static let sacLockScreenImmediateFn: SACVoidFn? = {
        guard let h = loginFrameworkHandle, let ptr = dlsym(h, "SACLockScreenImmediate") else { return nil }
        return unsafeBitCast(ptr, to: SACVoidFn.self)
    }()

    static func getCachedAuthDBEnabled() -> Bool? {
        cacheLock.lock()
        let v = cachedAuthDBEnabled
        cacheLock.unlock()
        return v
    }

    /// Detects WindowServer's full-screen Display Sleep curtain window (`layer == Int32.max - 1`,
    /// `owner == "Window Server"`, onscreen, alpha > 0) so we never switch sessions while it is live.
    private static func hasActiveSleepCurtainWindow() -> Bool {
        guard let list = CGWindowListCopyWindowInfo([.optionOnScreenOnly], kCGNullWindowID) as? [[String: Any]] else {
            // Treat a temporarily unavailable window list like the curtain.
            // The bounded wake check can retry without switching underneath it.
            return true
        }
        for info in list {
            guard let layer = info[kCGWindowLayer as String] as? Int, layer == 2147483646 else { continue }
            guard let owner = info[kCGWindowOwnerName as String] as? String, owner == "Window Server" else { continue }
            let alpha = (info[kCGWindowAlpha as String] as? Double) ?? 0.0
            let onscreen = (info[kCGWindowIsOnscreen as String] as? Bool) ?? false
            if onscreen && alpha > 0.01 {
                return true
            }
        }
        return false
    }

    private static func tabletDisplayIsAsleep() -> Bool {
        let panel = OPDPanelDisplayID()
        return CGDisplayIsAsleep(panel == kCGNullDirectDisplay ? CGMainDisplayID() : panel) != 0
    }

    private static func displayIsObscured() -> Bool {
        cacheLock.lock()
        let flag = displayIsAsleep || sleepCycle.holdsSwitch(now: ProcessInfo.processInfo.systemUptime)
        cacheLock.unlock()
        return flag || tabletDisplayIsAsleep() || OPDNativeSleepPolicy.panelLit() == false ||
            hasActiveSleepCurtainWindow()
    }

    // During descent only remember eligibility. Even an explicit native lock
    // can cause user activity while the display and keyboard are powering down.
    static func noteSystemWillSleep() {
        let eligible = OPDNativeSleepPolicy.personalConsole() && !OPDNativeSleepPolicy.locked() &&
                       OPDNativeSleepPolicy.immediate() == true
        cacheLock.lock()
        guard sleepCycle.announce(now: ProcessInfo.processInfo.systemUptime, eligible: eligible) else {
            cacheLock.unlock()
            return
        }
        wakeRetryGeneration &+= 1
        cacheLock.unlock()
        NSLog("OPD sleep hold armed=%d", eligible ? 1 : 0)
    }

    static func noteSystemDidWake() {
        cacheLock.lock()
        let ticket = sleepCycle.systemWake(now: ProcessInfo.processInfo.systemUptime)
        cacheLock.unlock()
        if let ticket { reconcileSystemWake(ticket, attempt: 0) }
    }

    private static func reconcileSystemWake(_ ticket: UInt64, attempt: Int) {
        cacheLock.lock()
        let active = ticket == sleepCycle.generation && sleepCycle.resumed
        cacheLock.unlock()
        guard active else { return }
        let lit = OPDNativeSleepPolicy.panelLit()
        // Start the native lock before waiting for the WindowServer curtain
        // or enumerating windows. The OPD handoff stays behind both gates.
        if lit != false {
            let ownSession = OPDNativeSleepPolicy.personalConsole()
            let alreadyLocked = ownSession && OPDNativeSleepPolicy.locked()
            let zeroGrace = ownSession && !alreadyLocked ? OPDNativeSleepPolicy.immediate() : nil
            cacheLock.lock()
            let start = sleepCycle.takeNativeRequest(ticket, now: ProcessInfo.processInfo.systemUptime,
                panelLit: lit, owner: ownSession, locked: alreadyLocked, immediate: zeroGrace,
                switching: switchedForCurrentLock)
            cacheLock.unlock()
            if start {
                NSLog("OPD sleep resume native lock")
                requestNativeLock()
            }
        }
        let visible = lit != false && !tabletDisplayIsAsleep() && !hasActiveSleepCurtainWindow()
        let owner = visible && OPDNativeSleepPolicy.personalConsole()
        let locked = owner && OPDNativeSleepPolicy.locked()
        let immediate = owner && !locked ? OPDNativeSleepPolicy.immediate() : nil
        cacheLock.lock()
        let result = sleepCycle.decide(ticket, now: ProcessInfo.processInfo.systemUptime,
            panelLit: lit, visible: visible, owner: owner, locked: locked, immediate: immediate,
            switching: switchedForCurrentLock, settled: attempt >= 2)
        if result != .ignore && result != .wait {
            displayIsAsleep = false
            pendingSwitchOnDisplayWake = false
            wakeRetryGeneration &+= 1
        }
        cacheLock.unlock()
        switch result {
        case .ignore, .finish: break
        case .wait:
            // Do not poll throughout dark wake. A subsequent screensDidWake
            // can restart this bounded check, in either notification order.
            if attempt < 15 {
                let pause = [0.016, 0.032, 0.064, 0.096]
                DispatchQueue.main.asyncAfter(deadline: .now() + (attempt < pause.count ? pause[attempt] : 0.15)) {
                    reconcileSystemWake(ticket, attempt: attempt + 1)
                }
            }
        case .lock:
            NSLog("OPD sleep resume native lock")
            requestNativeLock()
        case .locked:
            NSLog("OPD sleep resume confirmed lock")
            switchToLoginWindowIfAuthDBEnabled(source: "system_wake")
        }
    }

    static func noteSessionResigned() {
        cacheLock.lock()
        sleepCycle.end()
        pendingSwitchOnDisplayWake = false
        wakeRetryGeneration &+= 1
        cacheRevision &+= 1
        statusQuery.cancel()
        cacheLock.unlock()
    }

    static func noteDisplayDidSleep() {
        cacheLock.lock()
        displayIsAsleep = true
        sleepCycle.displayChanged(lit: false)
        wakeRetryGeneration &+= 1
        cacheLock.unlock()
    }

    static func noteDisplayDidWake() {
        cacheLock.lock()
        displayIsAsleep = false
        sleepCycle.displayChanged(lit: true)
        if sleepCycle.holdsSwitch(now: ProcessInfo.processInfo.systemUptime) {
            let ticket = sleepCycle.resumed ? sleepCycle.generation : nil
            cacheLock.unlock()
            if let ticket { reconcileSystemWake(ticket, attempt: 0) }
            return
        }
        // Sleep can interrupt both the distributed notification and secure
        // input polling. Check the real console lock at wake, without waiting
        // for the next 0.5 s watcher tick. An unlocked wake never redirects.
        if !pendingSwitchOnDisplayWake && !switchedForCurrentLock && cachedAuthDBEnabled == true {
            pendingSwitchOnDisplayWake = true
            pendingSwitchSource = "display_wake"
        }
        let needsStatus = !switchedForCurrentLock && cachedAuthDBEnabled == nil
        let shouldSwitch = pendingSwitchOnDisplayWake
        let src = pendingSwitchSource
        wakeRetryGeneration &+= 1
        let gen = wakeRetryGeneration
        cacheLock.unlock()
        if needsStatus {
            // A wake immediately after login can race the first status reply.
            // Join its generation; an intervening unlock invalidates the ticket.
            refreshStatusAsync(redirectFrom: "display_wake")
            return
        }
        guard shouldSwitch else { return }
        schedulePendingSwitchAfterWake(generation: gen, source: src, attempt: 0)
    }

    private static func schedulePendingSwitchAfterWake(generation: UInt64, source: String, attempt: Int,
                                                       delay: TimeInterval = 0) {
        DispatchQueue.main.asyncAfter(deadline: .now() + delay) {
            cacheLock.lock()
            let valid = wakeRetryGeneration == generation && pendingSwitchOnDisplayWake && !displayIsAsleep
            cacheLock.unlock()
            guard valid else { return }

            let dict = CGSessionCopyCurrentDictionary() as? [String: Any]
            let onConsole = dict?[kCGSessionOnConsoleKey as String] as? Bool
            let locked = (dict?["CGSSessionScreenIsLocked"] as? Bool) == true
            let obscured = onConsole == true && locked && displayIsObscured()
            let action = OPDLockWakeAction.decide(attempt: attempt, onConsole: onConsole,
                                                  locked: locked, obscured: obscured)
            if case .retry(let interval) = action {
                schedulePendingSwitchAfterWake(generation: generation, source: source,
                                               attempt: attempt + 1, delay: interval)
                return
            }

            cacheLock.lock()
            let current = wakeRetryGeneration == generation && pendingSwitchOnDisplayWake && !displayIsAsleep
            if current { pendingSwitchOnDisplayWake = false }
            cacheLock.unlock()
            guard current, action == .redirect, getCachedAuthDBEnabled() == true else { return }
            performLoginWindowSwitch(source: "wake_from_\(source)")
        }
    }

    static func resetLockSwitchLatch(source: String = "unlock") {
        cacheLock.lock()
        switchedForCurrentLock = false
        pendingSwitchOnDisplayWake = false
        wakeRetryGeneration &+= 1
        cacheRevision &+= 1
        statusQuery.cancel()
        cacheLock.unlock()
        primeCacheAsync()
    }

    private static func tryAcquireLockSwitchLatch() -> Bool {
        cacheLock.lock()
        defer { cacheLock.unlock() }
        if switchedForCurrentLock || displayIsAsleep ||
            sleepCycle.holdsSwitch(now: ProcessInfo.processInfo.systemUptime) { return false }
        switchedForCurrentLock = true
        pendingSwitchOnDisplayWake = false
        return true
    }

    /// Keep the daemon's socket timeout and the first framework load off the event loop.
    static func primeCacheAsync() {
        refreshStatusAsync(redirectFrom: nil)
    }

    private static func refreshStatusAsync(redirectFrom source: String?) {
        cacheLock.lock()
        let token = statusQuery.request(redirectFrom: source)
        cacheLock.unlock()
        guard let token else { return }
        DispatchQueue.global(qos: .userInitiated).async {
            _ = sacSwitchToLoginWindowFn
            _ = sacLockScreenImmediateFn
            _ = send(["cmd": "status"])
            DispatchQueue.main.async {
                cacheLock.lock()
                let source = statusQuery.finish(token)
                let enabled = cachedAuthDBEnabled == true && !switchedForCurrentLock
                cacheLock.unlock()
                guard let source, enabled else { return }
                switchToLoginWindowIfAuthDBEnabled(source: source)
            }
        }
    }

    // Preserve the original keyboard shortcut if either lock entry is
    // unavailable or the desktop cannot confirm the current configuration.
    static var canRequestDirectLock: Bool {
        getCachedAuthDBEnabled() == true && sacSwitchToLoginWindowFn != nil && sacLockScreenImmediateFn != nil
    }

    // Give a running key click a short head start on the native transition.
    // Its wait counts against the same budget as a subsequent redirect.
    private static func requestNativeLock() {
        guard let lock = sacLockScreenImmediateFn else { return }
        OPDKeySoundAudioCore.suspendAllSync(timeout: 0.025)
        lock()
    }

    // A direct request must lock now, even if the daemon has not answered yet.
    // Native lock notifications can then redirect this same, still-locked session.
    static func triggerLockScreen() {
        let dict = CGSessionCopyCurrentDictionary() as? [String: Any]
        let console = dict?[kCGSessionOnConsoleKey as String] as? Bool
        if console == false { return }
        let enabled = getCachedAuthDBEnabled()
        guard console == true, enabled == true, sacSwitchToLoginWindowFn != nil else {
            requestNativeLock()
            if enabled == nil || console == nil { refreshStatusAsync(redirectFrom: "trigger_lock") }
            return
        }
        if deferSwitchWhileObscured(source: "trigger_lock") {
            requestNativeLock()
            return
        }
        performLoginWindowSwitch(source: "trigger_lock", direct: true)
    }

    // A pending switch must survive display sleep, but not a later unlock or
    // session change. A transient curtain may clear without a wake notification.
    private static func deferSwitchWhileObscured(source: String, awaitingLock: Bool = false) -> Bool {
        guard awaitingLock || displayIsObscured() else { return false }
        cacheLock.lock()
        let startRetry = !pendingSwitchOnDisplayWake && !displayIsAsleep &&
            !sleepCycle.holdsSwitch(now: ProcessInfo.processInfo.systemUptime)
        let generation = wakeRetryGeneration
        pendingSwitchOnDisplayWake = true
        pendingSwitchSource = source
        cacheLock.unlock()
        if startRetry {
            schedulePendingSwitchAfterWake(generation: generation, source: source, attempt: 0)
        }
        return true
    }

    static func switchToLoginWindowIfAuthDBEnabled(source: String = "unknown") {
        let dict = CGSessionCopyCurrentDictionary() as? [String: Any]
        let onConsole = dict?[kCGSessionOnConsoleKey as String] as? Bool
        guard onConsole != false else { return }
        guard let enabled = getCachedAuthDBEnabled() else {
            refreshStatusAsync(redirectFrom: source)
            return
        }
        // The distributed notification may precede the actual lock flag.
        // The focus watcher has already latched the edge and will not resend
        // it. Use the same bounded confirmation as wake, never the notification
        // alone. Explicit desktop requests have their own immediate lock path.
        let locked = dict?["CGSSessionScreenIsLocked"] as? Bool == true
        guard enabled, !deferSwitchWhileObscured(source: source,
                                                 awaitingLock: onConsole != true || !locked) else { return }
        performLoginWindowSwitch(source: source)
    }

    private static func performLoginWindowSwitch(source: String, direct: Bool = false) {
        guard let switchToLogin = sacSwitchToLoginWindowFn, tryAcquireLockSwitchLatch() else { return }
        OPDKeySoundAudioCore.suspendAllSync(timeout: 0.1)
        // A queued unlock or a new curtain can arrive during audio drain.
        guard OPDNativeSleepPolicy.personalConsole(), !displayIsObscured(),
              direct || OPDNativeSleepPolicy.locked() else {
            cacheLock.lock()
            switchedForCurrentLock = false
            cacheLock.unlock()
            if direct && OPDNativeSleepPolicy.personalConsole() { requestNativeLock() }
            return
        }
        switchToLogin()
    }
}

// MARK: - Observable Store for Unlock Settings

@MainActor
final class OPDUnlockSettingsStore: ObservableObject {
    @Published var daemonReachable: Bool = false
    @Published var authdbEnabled: Bool = false
    @Published var loginStatus = OPDLoginStatus()
    @Published var username: String = NSUserName()
    @Published var pinEnabled: Bool = false
    @Published var pinLength: Int = 4
    @Published var patternEnabled: Bool = false
    @Published var defaultMode: String = "pin"     // "pin" | "pattern"
    @Published var handedness: String = "center"   // "left" | "center" | "right"
    @Published var hidePattern: Bool = false
    @Published var failCount: Int = 0
    @Published var cooldownRemaining: Int = 0
    @Published var forceNativePassword: Bool = false
    @Published var feedbackText: String = ""
    @Published var feedbackIsError: Bool = false
    @Published var busy: Bool = false {
        didSet { if busy { revision &+= 1 } }
    }

    // Showing the window, selecting Power and inserting the card can all
    // request status in one run-loop turn. Keep one read in flight, order
    // preference writes, and discard replies predating a user edit.
    private let settingsIO = DispatchQueue(label: "org.unixnu.opdtouch.settings", qos: .userInitiated)
    private var refreshing = false
    private var revision: UInt64 = 0

    func refresh() {
        guard !refreshing, !busy else { return }
        refreshing = true
        let ticket = revision
        settingsIO.async {
            let resp = OPDUnlockDaemonClient.send(["cmd": "status"])
            DispatchQueue.main.async {
                self.refreshing = false
                guard ticket == self.revision else { return }
                self.apply(resp)
            }
        }
    }

    private func setIfChanged<Value: Equatable>(
        _ field: ReferenceWritableKeyPath<OPDUnlockSettingsStore, Value>, _ value: Value
    ) {
        if self[keyPath: field] != value { self[keyPath: field] = value }
    }

    private func apply(_ resp: [String: Any]?) {
        guard let resp, (resp["ok"] as? Bool) == true else {
            setIfChanged(\.daemonReachable, false)
            return
        }
        setIfChanged(\.daemonReachable, true)
        setIfChanged(\.authdbEnabled, (resp["authdbEnabled"] as? Bool) ?? false)
        setIfChanged(\.loginStatus, OPDLoginStatus(system: resp["autoLoginEnabled"] as? Bool,
                                                 boot: resp["devAutoLoginBootArg"] as? Bool,
                                                 used: resp["bootAutoLoginDone"] as? Bool))
        let vaultPresent = (resp["vaultPresent"] as? Bool) ?? false
        if vaultPresent, let u = resp["username"] as? String, !u.isEmpty { setIfChanged(\.username, u) }
        else if username.isEmpty { username = NSUserName() }
        setIfChanged(\.pinEnabled, (resp["pinEnabled"] as? Bool) ?? false)
        setIfChanged(\.pinLength, (resp["pinLength"] as? Int) ?? 4)
        setIfChanged(\.patternEnabled, (resp["patternEnabled"] as? Bool) ?? false)
        setIfChanged(\.defaultMode, (resp["defaultMode"] as? String) ?? "pin")
        setIfChanged(\.handedness, (resp["handedness"] as? String) ?? "center")
        setIfChanged(\.hidePattern, (resp["hidePattern"] as? Bool) ?? false)
        setIfChanged(\.failCount, (resp["failCount"] as? Int) ?? 0)
        setIfChanged(\.cooldownRemaining, (resp["cooldownRemaining"] as? Int) ?? 0)
        setIfChanged(\.forceNativePassword, (resp["forceNativePassword"] as? Bool) ?? false)
    }

    func updatePrefs(defaultMode: String? = nil, handedness: String? = nil, hidePattern: Bool? = nil) {
        var req: [String: Any] = ["cmd": "set_prefs"]
        if let dm = defaultMode { req["defaultMode"] = dm; self.defaultMode = dm }
        if let h = handedness { req["handedness"] = h; self.handedness = h }
        if let hp = hidePattern { req["hidePattern"] = hp; self.hidePattern = hp }
        revision &+= 1
        let ticket = revision
        settingsIO.async { [req] in
            let resp = OPDUnlockDaemonClient.send(req)
            DispatchQueue.main.async {
                guard ticket == self.revision else { return }
                self.apply(resp)
            }
        }
    }

    func disableUnlock(reenableAutoLogin: Bool = false) {
        busy = true
        Task.detached(priority: .userInitiated) {
            let resp = OPDUnlockDaemonClient.send([
                "cmd": "disable_authdb",
                "reenableAutoLogin": reenableAutoLogin,
            ])
            await MainActor.run {
                self.busy = false
                if (resp?["ok"] as? Bool) == true {
                    self.apply(resp)
                    self.feedbackIsError = false
                    self.feedbackText = "已安全还原原生登录界面"
                } else {
                    let detail = (resp?["detail"] as? String) ?? (resp?["error"] as? String) ?? "服务未响应"
                    self.feedbackIsError = true
                    self.feedbackText = "停用失败：\(detail)"
                }
            }
        }
    }

    func enableUnlock(password: String, completion: @escaping (Bool, String) -> Void) {
        let user = username
        busy = true
        Task.detached(priority: .userInitiated) {
            let resp = OPDUnlockDaemonClient.send([
                "cmd": "enable_authdb",
                "username": user,
                "password": password,
            ])
            await MainActor.run {
                self.busy = false
                if (resp?["ok"] as? Bool) == true {
                    self.apply(resp)
                    self.feedbackIsError = false
                    self.feedbackText = "已启用触控 PIN / 手势锁屏"
                    completion(true, self.feedbackText)
                } else {
                    let err = (resp?["error"] as? String) ?? "daemon_unreachable"
                    let detail = (resp?["detail"] as? String) ?? err
                    let msg = (err == "invalid_macos_password") ? "系统登录密码不正确" : "启用失败：\(detail)"
                    self.feedbackIsError = true
                    self.feedbackText = msg
                    completion(false, msg)
                }
            }
        }
    }

    func savePin(pin: String, password: String, autoEnable: Bool, completion: @escaping (Bool, String) -> Void) {
        let user = username
        busy = true
        Task.detached(priority: .userInitiated) {
            let resp = OPDUnlockDaemonClient.send([
                "cmd": "setup_pin",
                "username": user,
                "password": password,
                "secret": pin,
            ])
            if (resp?["ok"] as? Bool) == true && autoEnable {
                let enResp = OPDUnlockDaemonClient.send([
                    "cmd": "enable_authdb",
                    "username": user,
                    "password": password,
                ])
                await MainActor.run {
                    self.busy = false
                    if (enResp?["ok"] as? Bool) == true {
                        self.apply(enResp)
                        self.feedbackIsError = false
                        self.feedbackText = "已保存 \(pin.count) 位 PIN 并启用触控解锁"
                        completion(true, self.feedbackText)
                    } else {
                        self.apply(resp)
                        let detail = (enResp?["detail"] as? String) ?? (enResp?["error"] as? String) ?? "daemon_unreachable"
                        let msg = "PIN 已保存，但启用锁屏失败：\(detail)"
                        self.feedbackIsError = true
                        self.feedbackText = msg
                        completion(false, msg)
                    }
                }
                return
            }
            await MainActor.run {
                self.busy = false
                if (resp?["ok"] as? Bool) == true {
                    self.apply(resp)
                    self.feedbackIsError = false
                    self.feedbackText = "已更新 \(pin.count) 位 PIN 密码"
                    completion(true, self.feedbackText)
                } else {
                    let err = (resp?["error"] as? String) ?? "daemon_unreachable"
                    let msg = (err == "invalid_macos_password") ? "系统登录密码错误" : "保存失败：\(err)"
                    self.feedbackIsError = true
                    self.feedbackText = msg
                    completion(false, msg)
                }
            }
        }
    }

    func savePattern(nodes: [Int], password: String, autoEnable: Bool, completion: @escaping (Bool, String) -> Void) {
        let user = username
        let patStr = nodes.map(String.init).joined(separator: "-")
        busy = true
        Task.detached(priority: .userInitiated) {
            let resp = OPDUnlockDaemonClient.send([
                "cmd": "setup_pattern",
                "username": user,
                "password": password,
                "secret": patStr,
            ])
            if (resp?["ok"] as? Bool) == true && autoEnable {
                let enResp = OPDUnlockDaemonClient.send([
                    "cmd": "enable_authdb",
                    "username": user,
                    "password": password,
                ])
                await MainActor.run {
                    self.busy = false
                    if (enResp?["ok"] as? Bool) == true {
                        self.apply(enResp)
                        self.feedbackIsError = false
                        self.feedbackText = "已保存手势并启用触控解锁"
                        completion(true, self.feedbackText)
                    } else {
                        self.apply(resp)
                        let detail = (enResp?["detail"] as? String) ?? (enResp?["error"] as? String) ?? "daemon_unreachable"
                        let msg = "手势已保存，但启用锁屏失败：\(detail)"
                        self.feedbackIsError = true
                        self.feedbackText = msg
                        completion(false, msg)
                    }
                }
                return
            }
            await MainActor.run {
                self.busy = false
                if (resp?["ok"] as? Bool) == true {
                    self.apply(resp)
                    self.feedbackIsError = false
                    self.feedbackText = "已更新 3×3 九宫格手势"
                    completion(true, self.feedbackText)
                } else {
                    let err = (resp?["error"] as? String) ?? "daemon_unreachable"
                    let msg = (err == "invalid_macos_password") ? "系统登录密码错误" : "保存失败：\(err)"
                    self.feedbackIsError = true
                    self.feedbackText = msg
                    completion(false, msg)
                }
            }
        }
    }

    func resetLockout(password: String, completion: @escaping (Bool, String) -> Void) {
        let user = username
        busy = true
        Task.detached(priority: .userInitiated) {
            let resp = OPDUnlockDaemonClient.send([
                "cmd": "reset_lockout",
                "username": user,
                "password": password,
            ])
            await MainActor.run {
                self.busy = false
                if (resp?["ok"] as? Bool) == true {
                    self.apply(resp)
                    self.feedbackIsError = false
                    self.feedbackText = "已重置错误计数"
                    completion(true, self.feedbackText)
                } else {
                    let err = (resp?["error"] as? String) ?? "failed"
                    self.feedbackIsError = true
                    self.feedbackText = (err == "invalid_macos_password") ? "系统登录密码错误" : "重置失败"
                    completion(false, self.feedbackText)
                }
            }
        }
    }
}

// MARK: - Interactive 3x3 Pattern Recorder (for OPDTouchControl Settings)

@available(macOS 26.0, *)
struct OPDMiniPatternRecorder: View {
    @Binding var recordedNodes: [Int]
    @Environment(\.isEnabled) private var isEnabled
    @GestureState private var touching = false
    @State private var stroke = OPDPatternStroke()

    private let geometry = OPDPatternGeometry(size: 192, radius: 24)
    private var visibleNodes: [Int] { stroke.location == nil ? recordedNodes : stroke.nodes }

    var body: some View {
        ZStack {
            Canvas { ctx, _ in
                guard !visibleNodes.isEmpty else { return }
                var p = Path()
                p.move(to: geometry.center(for: visibleNodes[0]))
                for n in visibleNodes.dropFirst() { p.addLine(to: geometry.center(for: n)) }
                if let cp = stroke.location { p.addLine(to: cp) }
                ctx.stroke(p, with: .color(kUnlockBlue.opacity(0.9)),
                           style: StrokeStyle(lineWidth: 3.5, lineCap: .round, lineJoin: .round))
            }
            ForEach(0..<9, id: \.self) { i in
                let on = visibleNodes.contains(i)
                Circle()
                    .fill(on ? Color.white : Color.white.opacity(0.18))
                    .frame(width: 34, height: 34)
                    .overlay(
                        Circle()
                            .fill(on ? kUnlockBlue : Color.white.opacity(0.75))
                            .frame(width: on ? 12 : 8, height: on ? 12 : 8)
                    )
                    .position(geometry.center(for: i))
            }
        }
        .frame(width: geometry.size, height: geometry.size)
        .background(Color.white.opacity(0.06), in: RoundedRectangle(cornerRadius: 18, style: .continuous))
        .contentShape(Rectangle())
        .gesture(
            DragGesture(minimumDistance: 0, coordinateSpace: .local)
                .updating($touching) { _, active, _ in active = true }
                .onChanged { value in
                    guard isEnabled else { stroke.ignoreUntilLift(); return }
                    stroke.move(from: value.startLocation, to: value.location, in: geometry)
                }
                .onEnded { value in
                    guard isEnabled else { stroke.reset(); return }
                    let completed = stroke.finish(at: value.location, in: geometry)
                    if !completed.isEmpty { recordedNodes = completed }
                }
        )
        .onChange(of: touching) { _, active in
            // SwiftUI resets GestureState even if a cancelled drag has no onEnded.
            if !active { stroke.reset() }
        }
        .onChange(of: isEnabled) { _, allowed in
            if !allowed { stroke.interrupt() }
        }
        .onReceive(NotificationCenter.default.publisher(for: NSApplication.didChangeScreenParametersNotification)) { _ in
            stroke.interrupt()
        }
        .onDisappear { stroke.reset() }
    }
}

// MARK: - Inline Liquid Glass "触控解锁" Card inside OPDControlCenterPanelView

enum OPDUnlockEditorMode {
    case none
    case pin
    case pattern
    case enableAuth
    case syncPassword
}

// MARK: - Native AppKit Secure Input Field (avoids macOS 27.3 grouped-Form SecureField quirks)

private struct OPDSecureInputField: NSViewRepresentable {
    let placeholder: String
    @Binding var text: String
    var focusToken: Int
    var onSubmit: () -> Void

    final class Coordinator: NSObject, NSTextFieldDelegate {
        var parent: OPDSecureInputField
        var lastFocusToken: Int = 0

        init(_ parent: OPDSecureInputField) {
            self.parent = parent
        }

        func controlTextDidChange(_ obj: Notification) {
            guard let tf = obj.object as? NSTextField else { return }
            let val = tf.stringValue
            if parent.text != val {
                parent.text = val
            }
        }

        func control(_ control: NSControl, textView: NSTextView, doCommandBy commandSelector: Selector) -> Bool {
            if commandSelector == #selector(NSResponder.insertNewline(_:)) {
                parent.onSubmit()
                return true
            }
            return false
        }
    }

    func makeCoordinator() -> Coordinator { Coordinator(self) }

    func makeNSView(context: Context) -> NSSecureTextField {
        let tf = NSSecureTextField()
        tf.placeholderString = placeholder
        tf.bezelStyle = .roundedBezel
        tf.font = NSFont.systemFont(ofSize: 13)
        tf.usesSingleLineMode = true
        tf.lineBreakMode = .byTruncatingTail
        tf.isEditable = true
        tf.isSelectable = true
        tf.focusRingType = .default
        tf.appearance = NSAppearance(named: .darkAqua)
        tf.delegate = context.coordinator
        tf.stringValue = text
        return tf
    }

    func updateNSView(_ nsView: NSSecureTextField, context: Context) {
        context.coordinator.parent = self
        if nsView.placeholderString != placeholder {
            nsView.placeholderString = placeholder
        }
        if nsView.stringValue != text {
            nsView.stringValue = text
            if let editor = nsView.currentEditor() {
                let len = (text as NSString).length
                editor.selectedRange = NSRange(location: len, length: 0)
            }
        }
        if focusToken != context.coordinator.lastFocusToken {
            context.coordinator.lastFocusToken = focusToken
            if focusToken > 0 {
                DispatchQueue.main.async {
                    nsView.window?.makeFirstResponder(nsView)
                }
            }
        }
    }
}

@available(macOS 26.0, *)
struct OPDUnlockControlCard: View {
    @ObservedObject var unlockStore: OPDUnlockSettingsStore
    @Binding var expanded: Bool
    let requestLock: () -> Void

    @State private var editor: OPDUnlockEditorMode = .none
    @State private var macosPassword: String = ""
    @State private var newPin: String = ""
    @State private var recordedPattern: [Int] = []
    @State private var localMsg: String = ""
    @State private var localErr: Bool = false
    @State private var passwordFocusToken: Int = 0
    @State private var pinFocusToken: Int = 0

    private func openEditor(_ next: OPDUnlockEditorMode) {
        editor = next
        macosPassword = ""
        newPin = ""
        recordedPattern = []
        localMsg = ""
        localErr = false
        if next != .none {
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.08) {
                passwordFocusToken &+= 1
                OPDTouchBridge.postRemoteCommand("org.unixnu.opdkbd.Command", object: "show")
            }
        } else {
            NSApp?.keyWindow?.makeFirstResponder(nil)
        }
    }

    private var subtitleText: String {
        if !unlockStore.daemonReachable { return "后台服务未连接" }
        if !unlockStore.authdbEnabled {
            if unlockStore.pinEnabled || unlockStore.patternEnabled { return "已配置 · 未启用" }
            return "未配置 · 请先设 PIN 或录手势"
        }
        let modeName = unlockStore.defaultMode == "pattern" ? "九宫格手势" : "\(unlockStore.pinLength) 位 PIN"
        return "已启用 · \(modeName)"
    }

    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 8) {
                Button {
                    withAnimation(.snappy(duration: 0.22)) {
                        expanded.toggle()
                        if expanded { unlockStore.refresh() }
                    }
                } label: {
                    HStack(spacing: 10) {
                        ZStack {
                            Circle()
                                .fill(unlockStore.authdbEnabled ? Color.white : Color.white.opacity(0.18))
                                .frame(width: 32, height: 32)
                            Image(systemName: unlockStore.authdbEnabled ? "lock.shield.fill" : "lock.fill")
                                .font(.system(size: 14.5, weight: .semibold))
                                .foregroundStyle(unlockStore.authdbEnabled ? kUnlockBlue : Color.white.opacity(0.92))
                        }
                        VStack(alignment: .leading, spacing: 1) {
                            Text("触控解锁")
                                .font(.system(size: 12.5, weight: .semibold))
                                .foregroundStyle(.white)
                                .shadow(color: .black.opacity(0.28), radius: 2, y: 0.5)
                            Text(subtitleText)
                                .font(.system(size: 10.5, weight: .medium))
                                .foregroundStyle(.white.opacity(unlockStore.authdbEnabled ? 0.92 : 0.72))
                                .lineLimit(1)
                        }
                        Spacer(minLength: 0)
                    }
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)

                // Quick Lock Screen button
                Button {
                    DispatchQueue.main.async { requestLock() }
                } label: {
                    Image(systemName: "lock.fill")
                        .font(.system(size: 12, weight: .semibold))
                        .foregroundStyle(.white.opacity(0.92))
                        .frame(width: 28, height: 28)
                        .background(Color.white.opacity(0.16), in: Circle())
                }
                .buttonStyle(.plain)
                .help("立即锁屏")

                Button {
                    withAnimation(.snappy(duration: 0.22)) {
                        expanded.toggle()
                        if expanded { unlockStore.refresh() }
                    }
                } label: {
                    Image(systemName: "chevron.right")
                        .font(.system(size: 10.5, weight: .semibold))
                        .foregroundStyle(.white.opacity(0.82))
                        .rotationEffect(.degrees(expanded ? 90 : 0))
                        .frame(width: 24, height: 28)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
            }
            .padding(.horizontal, 12)
            .padding(.vertical, 9)

            if expanded {
                Rectangle()
                    .fill(Color.white.opacity(0.18))
                    .frame(height: 0.75)
                    .padding(.horizontal, 12)

                VStack(alignment: .leading, spacing: 9) {
                    // Master Enable / Disable switch
                    HStack {
                        Text("启用大按钮 PIN / 手势锁屏")
                            .font(.system(size: 11.5, weight: .medium))
                            .foregroundStyle(.white.opacity(0.95))
                        Spacer()
                        Toggle("", isOn: Binding(
                            get: { unlockStore.authdbEnabled },
                            set: { wantOn in
                                if !wantOn {
                                    unlockStore.disableUnlock(reenableAutoLogin: false)
                                } else if unlockStore.pinEnabled || unlockStore.patternEnabled {
                                    openEditor(.enableAuth)
                                } else {
                                    openEditor(.pin)
                                }
                            }
                        ))
                        .labelsHidden()
                        .toggleStyle(.switch)
                        .controlSize(.mini)
                    }

                    // Default Unlock Method picker
                    HStack {
                        Text("默认方式")
                            .font(.system(size: 11.5, weight: .medium))
                            .foregroundStyle(.white.opacity(0.92))
                        Spacer()
                        HStack(spacing: 4) {
                            modeChoiceChip("PIN 密码", icon: "circle.grid.3x3.fill",
                                           active: unlockStore.defaultMode == "pin",
                                           enabled: unlockStore.pinEnabled) {
                                unlockStore.updatePrefs(defaultMode: "pin")
                            }
                            modeChoiceChip("九宫格手势", icon: "point.3.connected.trianglepath.dotted",
                                           active: unlockStore.defaultMode == "pattern",
                                           enabled: unlockStore.patternEnabled) {
                                unlockStore.updatePrefs(defaultMode: "pattern")
                            }
                        }
                    }

                    // One-handed bias picker
                    HStack {
                        Text("单手偏置")
                            .font(.system(size: 11.5, weight: .medium))
                            .foregroundStyle(.white.opacity(0.92))
                        Spacer()
                        HStack(spacing: 4) {
                            handChoiceChip("偏左", icon: "arrow.left.to.line", key: "left")
                            handChoiceChip("居中", icon: "align.horizontal.center.fill", key: "center")
                            handChoiceChip("偏右", icon: "arrow.right.to.line", key: "right")
                        }
                    }

                    // Hide pattern trail toggle
                    HStack {
                        Text("手势隐私模式（隐藏连线）")
                            .font(.system(size: 11.5, weight: .medium))
                            .foregroundStyle(.white.opacity(0.92))
                        Spacer()
                        Toggle("", isOn: Binding(
                            get: { unlockStore.hidePattern },
                            set: { unlockStore.updatePrefs(hidePattern: $0) }
                        ))
                        .labelsHidden()
                        .toggleStyle(.switch)
                        .controlSize(.mini)
                    }

                    // Lockout status indicator if non-zero
                    if unlockStore.failCount > 0 || unlockStore.forceNativePassword {
                        HStack(spacing: 6) {
                            Image(systemName: "exclamationmark.triangle.fill")
                                .font(.system(size: 11))
                                .foregroundStyle(.orange)
                            Text(unlockStore.forceNativePassword
                                 ? "已锁定：需使用系统密码解锁"
                                 : "累计错误 \(unlockStore.failCount) 次")
                                .font(.system(size: 10.5, weight: .medium))
                                .foregroundStyle(.white.opacity(0.88))
                            Spacer()
                        }
                    }

                    // Action buttons: Set PIN / Record Pattern / Sync Password
                    HStack(spacing: 6) {
                        actionPill(icon: "circle.grid.3x3.fill",
                                   label: unlockStore.pinEnabled ? "改 PIN" : "设 PIN") {
                            openEditor(editor == .pin ? .none : .pin)
                        }
                        actionPill(icon: "point.3.connected.trianglepath.dotted",
                                   label: unlockStore.patternEnabled ? "改手势" : "录手势") {
                            openEditor(editor == .pattern ? .none : .pattern)
                        }
                        actionPill(icon: "arrow.triangle.2.circlepath", label: "同步密码") {
                            openEditor(editor == .syncPassword ? .none : .syncPassword)
                        }
                    }

                    // Inline editor drawer
                    if editor != .none {
                        editorDrawer
                    }

                    if !unlockStore.feedbackText.isEmpty && editor == .none {
                        HStack(spacing: 5) {
                            Image(systemName: unlockStore.feedbackIsError ? "xmark.circle.fill" : "checkmark.circle.fill")
                                .font(.system(size: 11))
                                .foregroundStyle(unlockStore.feedbackIsError ? .red : .green)
                            Text(unlockStore.feedbackText)
                                .font(.system(size: 10.5, weight: .medium))
                                .foregroundStyle(.white.opacity(0.88))
                        }
                    }
                }
                .padding(.horizontal, 12)
                .padding(.vertical, 10)
            }
        }
        .background(Color.white.opacity(0.06), in: RoundedRectangle(cornerRadius: 22, style: .continuous))
        .overlay(RoundedRectangle(cornerRadius: 22, style: .continuous).strokeBorder(Color.white.opacity(0.16), lineWidth: 0.75))
    }

    @ViewBuilder
    private var editorDrawer: some View {
        VStack(alignment: .leading, spacing: 8) {
            Text(editorTitle)
                .font(.system(size: 11, weight: .semibold))
                .foregroundStyle(.white.opacity(0.9))

            OPDSecureInputField(
                placeholder: "输入当前 macOS 登录密码校验",
                text: $macosPassword,
                focusToken: passwordFocusToken
            ) {
                if editor == .pin || editor == .syncPassword {
                    pinFocusToken &+= 1
                } else {
                    commitEditor()
                }
            }
            .frame(height: 26)
            .overlay(alignment: .trailing) {
                Button {
                    macosPassword = ""
                    passwordFocusToken &+= 1
                } label: {
                    Image(systemName: "xmark.circle.fill")
                        .font(.system(size: 13))
                        .foregroundStyle(.white.opacity(0.68))
                        .padding(.trailing, 6)
                }
                .buttonStyle(.plain)
                .help("清空")
                .opacity(macosPassword.isEmpty ? 0 : 1)
                .allowsHitTesting(!macosPassword.isEmpty)
            }

            if editor == .pin || editor == .syncPassword {
                OPDSecureInputField(
                    placeholder: "输入 4–8 位数字 PIN",
                    text: $newPin,
                    focusToken: pinFocusToken
                ) {
                    commitEditor()
                }
                .frame(height: 26)
                .overlay(alignment: .trailing) {
                    Button {
                        newPin = ""
                        pinFocusToken &+= 1
                    } label: {
                        Image(systemName: "xmark.circle.fill")
                            .font(.system(size: 13))
                            .foregroundStyle(.white.opacity(0.68))
                            .padding(.trailing, 6)
                    }
                    .buttonStyle(.plain)
                    .help("清空")
                    .opacity(newPin.isEmpty ? 0 : 1)
                    .allowsHitTesting(!newPin.isEmpty)
                }
            }

            if editor == .pattern {
                HStack {
                    Spacer()
                    OPDMiniPatternRecorder(recordedNodes: $recordedPattern)
                    Spacer()
                }
                Text(recordedPattern.count >= 4 ? "已录制 \(recordedPattern.count) 个节点" : "请至少连接 4 个节点")
                    .font(.system(size: 10.5))
                    .foregroundStyle(.white.opacity(0.75))
            }

            if !localMsg.isEmpty {
                Text(localMsg)
                    .font(.system(size: 10.5, weight: .medium))
                    .foregroundStyle(localErr ? Color.red.opacity(0.95) : Color.green)
            }

            HStack(spacing: 8) {
                Button("取消") {
                    openEditor(.none)
                }
                .buttonStyle(.plain)
                .font(.system(size: 11, weight: .medium))
                .foregroundStyle(.white.opacity(0.82))
                .padding(.horizontal, 10)
                .padding(.vertical, 5)
                .background(Color.white.opacity(0.14), in: Capsule())

                Spacer()

                Button(unlockStore.busy ? "校验中..." : "确认保存") {
                    commitEditor()
                }
                .buttonStyle(.plain)
                .disabled(unlockStore.busy)
                .font(.system(size: 11, weight: .semibold))
                .foregroundStyle(kUnlockBlue)
                .padding(.horizontal, 12)
                .padding(.vertical, 5)
                .background(Color.white, in: Capsule())
            }
        }
        .padding(10)
        .background(Color.black.opacity(0.24), in: RoundedRectangle(cornerRadius: 14, style: .continuous))
    }

    private var editorTitle: String {
        switch editor {
        case .pin:          return "设置 / 修改数字 PIN（4–8 位）"
        case .pattern:      return "录制 3×3 九宫格解锁手势"
        case .enableAuth:   return "校验系统密码以启用触控锁屏"
        case .syncPassword: return "系统改密后重新加密同步 Vault"
        case .none:         return ""
        }
    }

    private func commitEditor() {
        localMsg = ""
        localErr = false
        guard !macosPassword.isEmpty else {
            localErr = true; localMsg = "请先输入当前 macOS 登录密码"; return
        }
        let pw = macosPassword
        switch editor {
        case .pin, .syncPassword:
            let digits = newPin.filter(\.isNumber)
            guard digits.count >= 4 && digits.count <= 8 && digits == newPin else {
                localErr = true; localMsg = "PIN 需为 4–8 位纯数字"; return
            }
            unlockStore.savePin(pin: digits, password: pw, autoEnable: !unlockStore.authdbEnabled) { ok, msg in
                if ok { editor = .none; macosPassword = ""; newPin = "" }
                else { localErr = true; localMsg = msg }
            }
        case .pattern:
            guard recordedPattern.count >= 4 else {
                localErr = true; localMsg = "手势至少需连接 4 个节点"; return
            }
            unlockStore.savePattern(nodes: recordedPattern, password: pw, autoEnable: !unlockStore.authdbEnabled) { ok, msg in
                if ok { editor = .none; macosPassword = ""; recordedPattern = [] }
                else { localErr = true; localMsg = msg }
            }
        case .enableAuth:
            unlockStore.enableUnlock(password: pw) { ok, msg in
                if ok { editor = .none; macosPassword = "" }
                else { localErr = true; localMsg = msg }
            }
        case .none:
            break
        }
    }

    @ViewBuilder
    private func modeChoiceChip(_ title: String, icon: String, active: Bool, enabled: Bool, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HStack(spacing: 3) {
                Image(systemName: icon).font(.system(size: 9.5, weight: .semibold))
                Text(title).font(.system(size: 10.5, weight: .semibold))
            }
            .foregroundStyle(active ? kUnlockBlue : .white.opacity(enabled ? 0.90 : 0.40))
            .padding(.horizontal, 7)
            .padding(.vertical, 3)
            .background(active ? Color.white : Color.white.opacity(0.16), in: Capsule())
        }
        .buttonStyle(.plain)
        .disabled(!enabled)
    }

    @ViewBuilder
    private func handChoiceChip(_ title: String, icon: String, key: String) -> some View {
        let on = (unlockStore.handedness == key)
        Button {
            unlockStore.updatePrefs(handedness: key)
        } label: {
            HStack(spacing: 3) {
                Image(systemName: icon).font(.system(size: 9, weight: .semibold))
                Text(title).font(.system(size: 10, weight: .semibold))
            }
            .foregroundStyle(on ? kUnlockBlue : .white.opacity(0.88))
            .padding(.horizontal, 7)
            .padding(.vertical, 3)
            .background(on ? Color.white : Color.white.opacity(0.16), in: Capsule())
        }
        .buttonStyle(.plain)
    }

    @ViewBuilder
    private func actionPill(icon: String, label: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HStack(spacing: 4) {
                Image(systemName: icon).font(.system(size: 10, weight: .semibold))
                Text(label).font(.system(size: 10.5, weight: .semibold))
            }
            .foregroundStyle(.white)
            .padding(.horizontal, 8)
            .padding(.vertical, 5)
            .frame(maxWidth: .infinity)
            .background(Color.white.opacity(0.16), in: Capsule())
        }
        .buttonStyle(.plain)
    }
}
