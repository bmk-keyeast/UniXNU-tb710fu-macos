// SPDX-License-Identifier: BSD-2-Clause-Patent
// Event-driven focus tracking, with a desktop secure-input fallback for
// password sheets that suppress event monitors. Never request AX access here.

import AppKit
@preconcurrency import ApplicationServices
import Carbon
import Foundation
import QuartzCore

@available(macOS 26.0, *)
struct OPDFocusPerfContext {
    let trigger: String
    let pid: pid_t
    let role: String
    let tTapDown: CFTimeInterval
    let tEventStart: CFTimeInterval
    let tAxFetchMs: Double
    let tEditableMs: Double
    var focusedFrameInScreen: NSRect = .zero
    var inputContextKind: OPDInputContextKind = .normal
}

/// Pure off-main-thread AX inspection result (Sendable across axQueue -> MainActor).
private struct OPDAXInspectionResult: @unchecked Sendable {
    let editable: Bool
    let role: String
    let pid: pid_t
    let elemHash: UInt
    let tAxMs: Double
    let tEditMs: Double
    let focusedFrameTopLeft: CGRect
    let inputContextKind: OPDInputContextKind
    let element: AXUIElement?
}

// A confirmed lock has no desktop transition to observe. An unlock delivered
// before this session owns the console still needs the existing retry.
@MainActor
final class OPDSecureInputWatch {
    private(set) var timer: Timer?

    func reconcile(started: Bool, locked: Bool, deferredUnlock: Bool,
                   check: @escaping @MainActor () -> Void) {
        guard started, !locked || deferredUnlock else {
            timer?.invalidate()
            timer = nil
            return
        }
        guard timer == nil else { return }
        let next = Timer(timeInterval: 0.5, repeats: true) { [weak self] source in
            // Installed on the main run loop only. Don't leave a queued task
            // that could evaluate an old session after a lock/unlock pair.
            MainActor.assumeIsolated {
                guard let self, self.timer === source else { source.invalidate(); return }
                check()
            }
        }
        next.tolerance = 0.25
        timer = next
        RunLoop.main.add(next, forMode: .common)
    }
}

@available(macOS 26.0, *)
@MainActor
final class OPDFocusMonitor {
    private weak var keyboard: OPDKeyboardController?
    private weak var bridge: OPDTouchBridge?

    private var activePID: pid_t = 0
    private var observer: AXObserver?
    private var observedApp: AXUIElement?
    // AXObserver registration can wait for another process. Keep registration
    // ordered without parking the UI or the queue that answers tap probes.
    private let observerQueue = DispatchQueue(label: "org.unixnu.opdtouch.axobserver", qos: .userInitiated)
    private var observerInstall: DispatchWorkItem?
    private var observerRevision: UInt64 = 0
    // Stage 1 (P0): Dedicated high-priority serial background queue for all AXUIElement Mach IPC
    // so slow foreground apps (Electron/Safari/etc.) NEVER stall @MainActor / 120 Hz UI rendering!
    private let axQueue = DispatchQueue(label: "org.unixnu.opdtouch.axfocus", qos: .userInteractive)
    private var evalGeneration: UInt64 = 0
    private var lastFocusedElement: AXUIElement?
    private var lastFocusedPID: pid_t = 0
    private var lastTapScreenLoc: NSPoint?
    private(set) var lastFocusedFrameInScreen: NSRect = .zero
    private(set) var lastInputContextKind: OPDInputContextKind = .normal
    var onFocusedElementChanged: ((OPDInputContextKind) -> Void)?
    var onScreenLockedDetected: (() -> Void)?
    private var wasScreenLocked: Bool = false
    private var notifiedScreenLocked = false
    private var unlockWhileInactive = false
    private var awaitingNewClickSequence = false
    private var lastSessionChange: CFTimeInterval = -1

    private var hideWork: DispatchWorkItem?
    private var mouseDownCheckWork: DispatchWorkItem?
    private var tapFollowupWork: DispatchWorkItem?
    private var doubleTapUpWork: DispatchWorkItem?
    private var doubleTapBurstWorks: [DispatchWorkItem] = []
    private var secureCheckWorks: [DispatchWorkItem] = []
    private let secureWatch = OPDSecureInputWatch()
    private var workspaceObservers: [NSObjectProtocol] = []
    private var mouseDownMonitor: Any?
    private var mouseUpMonitor: Any?
    private var localMouseDownMonitor: Any?
    private var directTouchMonitor: Any?
    private var lastTouchOrMouseDownTime: CFTimeInterval = -1.0
    private var lastHidTouchDownTime: CFTimeInterval = -1.0
    private var manualAxEnabledPIDs: Set<pid_t> = []
    var debugLogging: Bool = false
    private var doubleTapDetector = OPDDoubleTapDetector()
    private var pendingDoubleTapUpCheck: Bool = false
    private var pendingDoubleTapIsLocal: Bool = false
    private var doubleTapGeneration: UInt64 = 0

    // Tracks manual dismissal on the current focused element so keyboard doesn't
    // fight the user until focus changes or user explicitly taps back in the field.
    private var currentFocusedHash: UInt = 0
    private var suppressedElementHash: UInt = 0
    private var isStarted: Bool = false

    // Zero-TCC Secure Event Input rising-edge detector (catches SecurityAgent password
    // sheets & NSSecureTextField dialogs automatically even without Accessibility!).
    private var wasSecureInputActive: Bool = false
    private var openedBySecureInput: Bool = false

    // Latency measurement & deduplication timestamps (CACurrentMediaTime seconds)
    private var lastTapDownTime: CFTimeInterval = 0
    private var lastAutoShowTime: CFTimeInterval = 0

    nonisolated private static let editableRoles: Set<String> = [
        "AXTextField",
        "AXSecureTextField",
        "AXTextArea",
        "AXSearchField",
        "AXComboBox",
        "AXTextView",
    ]

    nonisolated private static let nonEditableControlRoles: Set<String> = [
        "AXApplication",
        "AXWindow",
        "AXSheet",
        "AXDrawer",
        "AXButton",
        "AXCheckBox",
        "AXRadioButton",
        "AXPopUpButton",
        "AXMenuButton",
        "AXMenuItem",
        "AXMenuBarItem",
        "AXSlider",
        "AXImage",
        "AXToolbar",
        "AXTabGroup",
        "AXProgressIndicator",
        "AXSplitter",
        "AXGrowArea",
        "AXColorWell",
    ]

    nonisolated private static let textContainerRoles: Set<String> = [
        "AXWebArea",
        "AXGroup",
        "AXGenericElement",
        "AXStaticText",
        "AXUnknown",
        "AXScrollArea",
        "AXDocument",
        "AXParagraph",
        "AXHeading",
        "AXCell",
        "AXLayoutArea",
        "",
    ]

    private static let batchAttributes: CFArray = [
        kAXEnabledAttribute as CFString,
        kAXRoleAttribute as CFString,
        "AXEditable" as CFString,
        kAXSubroleAttribute as CFString,
    ] as CFArray

    init(keyboard: OPDKeyboardController, bridge: OPDTouchBridge) {
        self.keyboard = keyboard
        self.bridge = bridge
    }

    /// Asynchronously reads up to 64 characters before the text caret from the currently focused AX element
    /// (used by Stage 2 QuickType prediction bar without ever blocking @MainActor).
    func readTextBeforeCursorAsync(completion: @escaping @MainActor (String) -> Void) {
        guard AXIsProcessTrusted(), let elem = lastFocusedElement else {
            completion("")
            return
        }
        axQueue.async {
            guard Self.externalOwner(elem) != nil else {
                Task { @MainActor in completion("") }
                return
            }
            AXUIElementSetMessagingTimeout(elem, 0.025)
            var valRef: CFTypeRef?
            guard AXUIElementCopyAttributeValue(elem, kAXValueAttribute as CFString, &valRef) == .success,
                  let fullStr = valRef as? String, !fullStr.isEmpty else {
                Task { @MainActor in completion("") }
                return
            }
            var caretEnd = fullStr.utf16.count
            var rangeRef: CFTypeRef?
            if AXUIElementCopyAttributeValue(elem, kAXSelectedTextRangeAttribute as CFString, &rangeRef) == .success,
               let rv = rangeRef, CFGetTypeID(rv) == AXValueGetTypeID() {
                var cfRange = CFRange(location: 0, length: 0)
                if AXValueGetValue(rv as! AXValue, .cfRange, &cfRange), cfRange.location >= 0 {
                    caretEnd = min(fullStr.utf16.count, cfRange.location)
                }
            }
            let startIdx = max(0, caretEnd - 64)
            let ns = fullStr as NSString
            let slice = ns.substring(with: NSRange(location: startIdx, length: max(0, caretEnd - startIdx)))
            Task { @MainActor in completion(slice) }
        }
    }

    var isTrusted: Bool {
        AXIsProcessTrusted()
    }

    func start() {
        guard !isStarted else { return }
        isStarted = true

        let wsnc = NSWorkspace.shared.notificationCenter
        workspaceObservers.append(wsnc.addObserver(
            forName: NSWorkspace.didActivateApplicationNotification,
            object: nil,
            queue: .main
        ) { [weak self] note in
            let app = note.userInfo?[NSWorkspace.applicationUserInfoKey] as? NSRunningApplication
            let pid = app?.processIdentifier ?? 0
            let received = CACurrentMediaTime()
            Task { @MainActor [weak self] in
                guard let self, received > self.lastSessionChange else { return }
                self.checkSecureInputTransition(trigger: "activate_secure")
                guard !self.isSessionScreenLocked() else { return }
                self.scheduleSecureInputBurst(trigger: "activate_secure")
                self.handleFrontAppChanged(pid: pid)
            }
        })
        // SecurityAgent password prompts deactivate the foreground app without activating
        // a normal NSRunningApplication; checking Secure Event Input here catches them with 0 polling!
        workspaceObservers.append(wsnc.addObserver(
            forName: NSWorkspace.didDeactivateApplicationNotification,
            object: nil,
            queue: .main
        ) { [weak self] _ in
            let received = CACurrentMediaTime()
            Task { @MainActor [weak self] in
                guard let self, received > self.lastSessionChange, !self.isSessionScreenLocked() else { return }
                self.scheduleSecureInputBurst(trigger: "deactivate_secure")
                // Non-activating overlays (Spotlight, XPC sheets) deactivate the front app
                // without firing didActivateApplicationNotification; probe system-wide focus!
                let sessionChange = self.lastSessionChange
                for delay in [0.08, 0.25, 0.50] {
                    DispatchQueue.main.asyncAfter(deadline: .now() + delay) { [weak self] in
                        guard let self, self.lastSessionChange == sessionChange, !self.isSessionScreenLocked(),
                              let kbd = self.keyboard, kbd.autoPopupEnabled, !kbd.isVisible, AXIsProcessTrusted() else { return }
                        self.evaluateSystemFocusedElementAsync(trigger: "deactivate_focus", allowHide: false)
                    }
                }
            }
        })

        // Event-driven click monitors (ZERO polling):
        // 1) leftMouseDown clears manual-dismiss suppression immediately, detects double-tap on
        //    focused inputs (even when autoPopupEnabled == false), and fires an early probe so
        //    clicks into Spotlight, sheets, or already-focused fields pop BEFORE finger lift.
        mouseDownMonitor = NSEvent.addGlobalMonitorForEvents(matching: [.leftMouseDown]) { [weak self] ev in
            let loc = NSEvent.mouseLocation
            let tDown = ev.timestamp
            let clicks = ev.clickCount
            Task { @MainActor [weak self] in
                self?.handleMouseDown(at: loc, timestamp: tDown, clickCount: clicks, isLocal: false)
            }
        }
        localMouseDownMonitor = NSEvent.addLocalMonitorForEvents(matching: [.leftMouseDown]) { [weak self] ev in
            let loc = NSEvent.mouseLocation
            let tDown = ev.timestamp
            let clicks = ev.clickCount
            Task { @MainActor [weak self] in
                self?.handleMouseDown(at: loc, timestamp: tDown, clickCount: clicks, isLocal: true)
            }
            return ev
        }

        // 1b) Direct MultiTouch global monitor: in kModeTouch (native macOS 27 direct touch),
        //     some apps/sheets (TextEdit Save sheet, Safari, Electron/WebKit) consume direct
        //     touch without synthesizing a global .leftMouseDown event. Listen to .directTouch
        //     began/ended (deduplicated against .leftMouseDown within 40 ms) so double-tap works!
        directTouchMonitor = NSEvent.addGlobalMonitorForEvents(matching: [.directTouch]) { [weak self] ev in
            let began = ev.touches(matching: .began, in: nil)
            let ended = ev.touches(matching: .ended, in: nil)
            let loc = NSEvent.mouseLocation
            let tNow = ev.timestamp
            if !ev.touches(matching: .cancelled, in: nil).isEmpty ||
               (!began.isEmpty && ev.touches(matching: .touching, in: nil).count > 1) {
                Task { @MainActor [weak self] in self?.cancelTouchTap() }
            } else if !began.isEmpty && ev.touches(matching: .touching, in: nil).count == 1 {
                Task { @MainActor [weak self] in
                    guard let self else { return }
                    if self.debugLogging {
                        opdKbdPerfLog(String(format: "[kbd-focus] directTouch began loc=(%.0f,%.0f) dt=%.3f", loc.x, loc.y, tNow - self.lastTouchOrMouseDownTime))
                    }
                    // Deduplicate if .leftMouseDown already fired for this exact tap
                    if (tNow - self.lastTouchOrMouseDownTime) < 0.04 { return }
                    self.handleMouseDown(at: loc, timestamp: tNow, clickCount: 1, isLocal: false, fromHidTouch: true)
                }
            } else if !ended.isEmpty && ev.touches(matching: .touching, in: nil).isEmpty {
                Task { @MainActor [weak self] in
                    guard let self, tNow > self.lastSessionChange, !self.isSessionScreenLocked(),
                          let kbd = self.keyboard else { return }
                    if self.pendingDoubleTapUpCheck && kbd.doubleTapToShowEnabled && !kbd.isVisible {
                        let isLocal = self.pendingDoubleTapIsLocal
                        self.pendingDoubleTapUpCheck = false
                        self.scheduleDoubleTapUpFollowup(at: loc, allowSelfPid: isLocal)
                    }
                }
            }
        }

        // 1c) Kernel touchscreen HID edge observer (0x17ef:0x0001): in macOS 27
        //     kModeTouch, global NSEvent monitors do NOT receive direct-touch events consumed
        //     by other apps/sheets. Observing 0->1 / 1->0 transitions straight from our driver
        //     guarantees reliable double-tap summoning across ALL apps (0 CPU while dragging).
        bridge?.onTouchScreenCancel = { [weak self] in
            Task { @MainActor [weak self] in self?.cancelTouchTap() }
        }
        bridge?.onTouchScreenEdge = { [weak self] isDown, normX, normY in
            let tNow = CACurrentMediaTime()
            Task { @MainActor [weak self] in
                guard let self, tNow > self.lastSessionChange, !self.isSessionScreenLocked(),
                      let scr = opdBuiltinNSScreen()?.frame else { return }
                let loc = opdTouchPosition(x: normX, y: normY, screen: scr)
                if isDown {
                    if self.debugLogging {
                        opdKbdPerfLog(String(format: "[kbd-focus] hidTouch down loc=(%.0f,%.0f) dt=%.3f", loc.x, loc.y, tNow - self.lastTouchOrMouseDownTime))
                    }
                    self.handleMouseDown(at: loc, timestamp: tNow, clickCount: 1, isLocal: false, fromHidTouch: true)
                } else if let kbd = self.keyboard, self.pendingDoubleTapUpCheck, kbd.doubleTapToShowEnabled, !kbd.isVisible {
                    let isLocal = self.pendingDoubleTapIsLocal
                    self.pendingDoubleTapUpCheck = false
                    self.scheduleDoubleTapUpFollowup(at: loc, allowSelfPid: isLocal)
                }
            }
        }

        // 2) leftMouseUp catches focus changes finalized on release (e.g., web inputs or
        //    controls that focus on mouseUp), SecurityAgent password sheets, double-tap
        //    follow-up when focus settled on release, and auto-hide.
        mouseUpMonitor = NSEvent.addGlobalMonitorForEvents(matching: [.leftMouseUp]) { [weak self] ev in
            let mouseLoc = NSEvent.mouseLocation
            let tUp = ev.timestamp
            Task { @MainActor [weak self] in
                guard let self, tUp > self.lastSessionChange, !self.isSessionScreenLocked(), let kbd = self.keyboard else { return }
                // In macOS 27 kModeTouch, NSEvent.mouseLocation can lag behind the actual finger
                // coordinate from hidTouch; prefer lastTapScreenLoc when recorded < 0.8s ago.
                let loc: NSPoint = {
                    if let tloc = self.lastTapScreenLoc, (CACurrentMediaTime() - self.lastTapDownTime) < 0.8 {
                        return tloc
                    }
                    return mouseLoc
                }()
                guard !kbd.containsScreenPoint(loc) else {
                    self.pendingDoubleTapUpCheck = false
                    return
                }
                if self.pendingDoubleTapUpCheck {
                    let isLocal = self.pendingDoubleTapIsLocal
                    self.pendingDoubleTapUpCheck = false
                    if kbd.doubleTapToShowEnabled && !kbd.isVisible {
                        self.scheduleDoubleTapUpFollowup(at: loc, allowSelfPid: isLocal)
                    }
                }
                guard kbd.autoPopupEnabled else { return }
                self.mouseDownCheckWork?.cancel()
                self.mouseDownCheckWork = nil
                self.scheduleSecureInputBurst(trigger: "tap_secure")
                // Avoid duplicate AX IPC if mouseDown/AXObserver already showed keyboard for this tap
                if kbd.isVisible && (CACurrentMediaTime() - self.lastAutoShowTime) < 0.14 {
                    return
                }
                self.reevaluateAfterExternalTap(at: loc)
            }
        }

        wasSecureInputActive = IsSecureEventInputEnabled()
        reconcileSecureInputWatcher()
        if let front = NSWorkspace.shared.frontmostApplication {
            handleFrontAppChanged(pid: front.processIdentifier)
        }
        opdKbdPerfLog("[kbd-focus] started trusted=\(isTrusted ? 1 : 0) activePID=\(activePID) secure=\(wasSecureInputActive ? 1 : 0)")
    }

    func stop() {
        guard isStarted else { return }
        isStarted = false
        evalGeneration &+= 1
        doubleTapGeneration &+= 1
        reconcileSecureInputWatcher()
        cancelPendingDebounces()
        detachObserver()
        let wsnc = NSWorkspace.shared.notificationCenter
        for o in workspaceObservers { wsnc.removeObserver(o) }
        workspaceObservers.removeAll()
        if let m = mouseDownMonitor {
            NSEvent.removeMonitor(m)
            mouseDownMonitor = nil
        }
        if let m = localMouseDownMonitor {
            NSEvent.removeMonitor(m)
            localMouseDownMonitor = nil
        }
        if let m = mouseUpMonitor {
            NSEvent.removeMonitor(m)
            mouseUpMonitor = nil
        }
        if let m = directTouchMonitor {
            NSEvent.removeMonitor(m)
            directTouchMonitor = nil
        }
        bridge?.onTouchScreenEdge = nil
        bridge?.onTouchScreenCancel = nil
        doubleTapDetector.reset()
        pendingDoubleTapUpCheck = false
    }

    func noteManualDismiss() {
        suppressedElementHash = currentFocusedHash
        openedBySecureInput = false
        cancelPendingDebounces()
    }

    /// Event-driven burst (+120ms / +350ms / +750ms) for instant response after user tap or app switch.
    private func scheduleSecureInputBurst(trigger: String) {
        cancelSecureChecks()
        for delay in [0.12, 0.35, 0.75] {
            let work = DispatchWorkItem { [weak self] in
                self?.checkSecureInputTransition(trigger: trigger)
            }
            secureCheckWorks.append(work)
            DispatchQueue.main.asyncAfter(deadline: .now() + delay, execute: work)
        }
    }

    private func cancelSecureChecks() {
        for w in secureCheckWorks { w.cancel() }
        secureCheckWorks.removeAll()
    }

    private func reconcileSecureInputWatcher() {
        secureWatch.reconcile(started: isStarted, locked: notifiedScreenLocked,
                              deferredUnlock: unlockWhileInactive) { [weak self] in
            self?.checkSecureInputTransition(trigger: "secure_watch")
        }
    }

    // A lock-screen tap must never become a desktop show request after unlock.
    private func invalidateSessionRequests() {
        lastSessionChange = CACurrentMediaTime()
        cancelPendingDebounces()
        evalGeneration &+= 1
        doubleTapGeneration &+= 1
        doubleTapDetector.reset()
        awaitingNewClickSequence = true
        pendingDoubleTapIsLocal = false
        lastTapScreenLoc = nil
        lastFocusedElement = nil
        lastFocusedPID = 0
        currentFocusedHash = 0
        lastFocusedFrameInScreen = .zero
        lastInputContextKind = .normal
        lastTapDownTime = 0
        lastTouchOrMouseDownTime = -1
        lastHidTouchDownTime = -1
        openedBySecureInput = false
    }

    func screenLockChanged(_ locked: Bool) {
        guard geteuid() >= 500 else { return }
        unlockWhileInactive = false
        notifiedScreenLocked = locked
        wasScreenLocked = locked
        wasSecureInputActive = IsSecureEventInputEnabled()
        invalidateSessionRequests()
        reconcileSecureInputWatcher()
        // Includes an early unlock subsequently confirmed on this console.
        if !locked { keyboard?.desktopAudioRestored() }
    }

    func deferKeyboardUnlock() {
        // Direct fast user switching may not send screenIsLocked at all.
        unlockWhileInactive = notifiedScreenLocked
        reconcileSecureInputWatcher()
    }

    func desktopSessionResigned() {
        // Reject pending focus results even when FUS preceded the lock notification.
        invalidateSessionRequests()
    }

    func desktopSessionBecameActive() {
        invalidateSessionRequests()
        wasSecureInputActive = IsSecureEventInputEnabled()
        reconcileConsoleUnlock()
    }

    private func reconcileConsoleUnlock() {
        // A user switch can deliver screenIsUnlocked before this Aqua
        // session owns the console. Never clear a lock just on activation.
        guard notifiedScreenLocked else { unlockWhileInactive = false; return }
        guard let session = CGSessionCopyCurrentDictionary() as? [String: Any],
              session[kCGSessionOnConsoleKey as String] as? Bool == true else { return }
        let key = "CGSSessionScreenIsLocked"
        if let locked = session[key] as? Bool {
            if !locked { screenLockChanged(false) }
        } else if unlockWhileInactive && session[key] == nil {
            screenLockChanged(false)
        }
    }

    func isSessionScreenLocked() -> Bool {
        guard geteuid() >= 500 else { return false }
        if notifiedScreenLocked { return true }
        guard let dict = CGSessionCopyCurrentDictionary() as? [String: Any] else {
            return true
        }
        // Fast user switching can take this session off console without
        // ever setting the normal lock flag. Do not activate a desktop panel.
        guard dict[kCGSessionOnConsoleKey as String] as? Bool == true else { return true }
        return (dict["CGSSessionScreenIsLocked"] as? Bool) == true
            || (dict["CGSSessionScreenIsLocked"] as? Int) == 1
    }

    /// Zero-TCC detection of macOS password dialogs (SecurityAgent / NSSecureTextField):
    /// pops keyboard on Secure Event Input rising edge (false -> true) and auto-hides when
    /// the password prompt closes (true -> false).
    private func checkSecureInputTransition(trigger: String) {
        guard isStarted else { return }
        if unlockWhileInactive { reconcileConsoleUnlock() }
        guard !notifiedScreenLocked else { return }
        let nowSecure = IsSecureEventInputEnabled()
        // An unreadable or switched-out session blocks desktop UI. It is
        // never a positive signal to initiate another user switch.
        var locked = false
        if nowSecure, geteuid() >= 500 {
            guard let session = CGSessionCopyCurrentDictionary() as? [String: Any],
                  session[kCGSessionOnConsoleKey as String] as? Bool == true else { return }
            locked = (session["CGSSessionScreenIsLocked"] as? Bool) == true
                || (session["CGSSessionScreenIsLocked"] as? Int) == 1
        }
        let prevLocked = wasScreenLocked
        wasScreenLocked = locked
        // If native LockScreen (e.g. Ctrl+Cmd+Q) is active, notify on rising edge ONLY
        // (fallback in case distnoted delayed com.apple.screenIsLocked) and skip showing
        // the hidden Aqua keyboard.
        if locked {
            wasSecureInputActive = nowSecure
            if !prevLocked {
                invalidateSessionRequests()
                onScreenLockedDetected?()
            }
            return
        }
        let prev = wasSecureInputActive
        wasSecureInputActive = nowSecure

        if !prev && nowSecure {
            // Even if the keyboard is already visible (or autoPopup is off), immediately enforce
            // password context so candidates/predictions are hidden and Shift one-shot is cleared.
            onFocusedElementChanged?(.password)
            guard let kbd = keyboard, kbd.autoPopupEnabled else { return }
            cancelSecureChecks()
            if kbd.silenceOnExternalKeyboard && (bridge?.hasExternalHardwareKeyboard ?? false) { return }
            guard !kbd.isVisible else { return }
            openedBySecureInput = true
            let now = CACurrentMediaTime()
            let ctx = OPDFocusPerfContext(
                trigger: trigger,
                pid: 0,
                role: "SecureEventInput",
                tTapDown: lastTapDownTime,
                tEventStart: now,
                tAxFetchMs: 0.0,
                tEditableMs: 0.0,
                inputContextKind: .password
            )
            lastAutoShowTime = now
            kbd.show(animated: true, perfContext: ctx)
        } else if prev && !nowSecure && openedBySecureInput {
            openedBySecureInput = false
            if let kbd = keyboard, kbd.isVisible && currentFocusedHash == 0 {
                scheduleAutoHide()
            }
        }
    }

    func refreshSettingAndTrust() {
        guard isStarted else { return }
        if !(keyboard?.autoPopupEnabled ?? false) {
            cancelPendingDebounces()
            detachObserver()
            return
        }
        if let front = NSWorkspace.shared.frontmostApplication {
            handleFrontAppChanged(pid: front.processIdentifier)
        }
    }

    private var isUnlockedDesktop: Bool {
        geteuid() >= 500 && !isSessionScreenLocked()
    }

    private func handleFrontAppChanged(pid: pid_t) {
        guard isStarted else { return }
        let myPID = ProcessInfo.processInfo.processIdentifier
        if pid == 0 || pid == myPID {
            evalGeneration &+= 1
            detachObserver()
            lastFocusedPID = 0
            lastFocusedElement = nil
            lastFocusedFrameInScreen = .zero
            return
        }

        guard let kbd = keyboard, kbd.autoPopupEnabled else {
            detachObserver()
            return
        }
        guard AXIsProcessTrusted() else {
            detachObserver()
            return
        }

        let switched = (pid != activePID)
        if switched {
            suppressedElementHash = 0
        }

        evaluateFocusedElementAsync(for: pid, trigger: "activate", allowHide: true)

        // activePID also identifies the fallback AX target when attachment fails.
        // Retry missing desktop subscriptions here, never on each tap or drag.
        if switched || (observer == nil && observerInstall == nil && isUnlockedDesktop) {
            attachObserver(to: pid)
        }
    }

    private func attachObserver(to pid: pid_t) {
        detachObserver()
        guard pid > 0, pid != getpid() else { return }
        activePID = pid
        let revision = observerRevision
        let queue = observerQueue
        let install = DispatchWorkItem { @Sendable [weak self] in
            guard let self else { return }
            var created: AXObserver?
            let err = AXObserverCreate(pid, { observer, element, notif, refcon in
                guard let refcon else { return }
                // Only installed sources are scheduled, and only on the main run loop.
                let monitor = Unmanaged<OPDFocusMonitor>.fromOpaque(refcon).takeUnretainedValue()
                MainActor.assumeIsolated {
                    guard monitor.observer === observer else { return }
                    monitor.handleAXNotification(name: notif as String, element: element)
                }
            }, &created)
            guard err == .success, let obs = created else {
                DispatchQueue.main.async {
                    guard self.observerRevision == revision else { return }
                    self.observerInstall = nil
                }
                return
            }
            let app = AXUIElementCreateApplication(pid)
            AXUIElementSetMessagingTimeout(app, 0.08)
            let refcon = Unmanaged.passUnretained(self).toOpaque()
            let focusStatus = AXObserverAddNotification(obs, app, kAXFocusedUIElementChangedNotification as CFString, refcon)
            let windowStatus = AXObserverAddNotification(obs, app, kAXFocusedWindowChangedNotification as CFString, refcon)
            DispatchQueue.main.async {
                guard self.observerRevision == revision, self.isStarted else {
                    queue.async { Self.unregister(obs, from: app) }
                    return
                }
                self.observerInstall = nil
                // Keep the PID for the tap fallback. A failed registration can
                // be retried at the next activation, never on every touch.
                if focusStatus != .success && windowStatus != .success { return }
                self.observer = obs
                self.observedApp = app
                CFRunLoopAddSource(CFRunLoopGetMain(), AXObserverGetRunLoopSource(obs), .commonModes)
            }
        }
        observerInstall = install
        queue.async(execute: install)
    }

    private nonisolated static func unregister(_ observer: AXObserver, from app: AXUIElement) {
        AXObserverRemoveNotification(observer, app, kAXFocusedUIElementChangedNotification as CFString)
        AXObserverRemoveNotification(observer, app, kAXFocusedWindowChangedNotification as CFString)
    }

    private func detachObserver() {
        observerRevision &+= 1
        observerInstall?.cancel()
        observerInstall = nil
        if let obs = observer {
            CFRunLoopRemoveSource(CFRunLoopGetMain(), AXObserverGetRunLoopSource(obs), .commonModes)
            observer = nil
            if let app = observedApp {
                observerQueue.async { Self.unregister(obs, from: app) }
            }
        }
        observedApp = nil
        activePID = 0
    }

    private func handleAXNotification(name: String, element: AXUIElement) {
        guard !isSessionScreenLocked(), let kbd = keyboard, kbd.autoPopupEnabled, AXIsProcessTrusted() else { return }
        let t0 = CACurrentMediaTime()
        if name == (kAXFocusedUIElementChangedNotification as String) {
            // If a non-activating overlay (e.g. Spotlight) currently owns keyboard focus,
            // don't let the underlying frontmost app's stale AX notification hide the keyboard.
            let allowHide = (lastFocusedPID == 0 || lastFocusedPID == activePID)
            evaluateElementAsync(element, pid: activePID, trigger: "ax_focus", tStart: t0, allowHide: allowHide)
        } else {
            evaluateFocusedElementAsync(for: activePID, trigger: "ax_win", allowHide: true)
        }
    }

    private func handleMouseDown(at loc: NSPoint, timestamp: CFTimeInterval, clickCount: Int, isLocal: Bool, fromHidTouch: Bool = false) {
        guard timestamp > lastSessionChange, !isSessionScreenLocked() else { return }
        if debugLogging {
            opdKbdPerfLog(String(format: "[kbd-focus] mouseDown loc=(%.0f,%.0f) cc=%d local=%d hid=%d vis=%d dt=%.3f", loc.x, loc.y, clickCount, isLocal ? 1 : 0, fromHidTouch ? 1 : 0, (keyboard?.isVisible ?? false) ? 1 : 0, timestamp - lastTouchOrMouseDownTime))
        }
        // When GT9966 direct-touch HID just fired, suppress macOS's delayed/synthesized
        // leftMouseDown / directTouch (including clickCount==2) so stale NSEvent.mouseLocation
        // cannot poison doubleTapDetector or cancel the in-flight AX double-tap query.
        if !fromHidTouch && !isLocal && (timestamp - lastHidTouchDownTime) < 0.14 {
            return
        }
        if (timestamp - lastTouchOrMouseDownTime) < 0.035 && clickCount == 1 {
            return
        }
        lastTouchOrMouseDownTime = timestamp
        if fromHidTouch {
            lastHidTouchDownTime = timestamp
        }
        guard let kbd = keyboard else { return }
        if kbd.containsScreenPoint(loc) {
            doubleTapDetector.reset()
            cancelDoubleTapBurst()
            pendingDoubleTapUpCheck = false
            return
        }
        // AppKit's click count can include a click from the lock screen.
        if clickCount == 1 { awaitingNewClickSequence = false }
        lastTapDownTime = timestamp
        lastTapScreenLoc = loc
        if suppressedElementHash != 0 {
            suppressedElementHash = 0
        }

        let maxInterval = min(max(NSEvent.doubleClickInterval, 0.25), 0.60)
        let isDoubleTap = kbd.doubleTapToShowEnabled && doubleTapDetector.recordMouseDown(
            timestamp: timestamp,
            location: loc,
            clickCount: awaitingNewClickSequence ? 1 : clickCount,
            maxInterval: maxInterval,
            maxDistance: 52.0
        )
        if isDoubleTap && !kbd.isVisible {
            hideWork?.cancel()
            hideWork = nil
            mouseDownCheckWork?.cancel()
            mouseDownCheckWork = nil
            tapFollowupWork?.cancel()
            tapFollowupWork = nil
            cancelDoubleTapBurst()
            let allowSelf = isLocal || fromHidTouch
            pendingDoubleTapUpCheck = !isLocal
            pendingDoubleTapIsLocal = allowSelf
            evaluateDoubleTapShowAsync(at: loc, allowSelfPid: allowSelf, isFollowup: false)
            // Safety-net staggered burst: catches cross-app / WebKit / Electron / SwiftUI focus
            // shifts (and lazy AXManualAccessibility activation) that finalize after mouseDown.
            scheduleDoubleTapBurst(at: loc, allowSelfPid: allowSelf, delays: [0.055, 0.16, 0.32, 0.52])
            return
        }

        // If the user taps outside the keyboard while composing (e.g. blank area inside TextEdit
        // where the focused AXTextArea hash does not change), immediately clear active composition.
        if !isLocal && kbd.isVisible && kbd.isComposing {
            kbd.clearCompositionOnExternalTap()
        }

        guard !isLocal, kbd.autoPopupEnabled, !kbd.isVisible else { return }
        scheduleEarlyMouseDownCheck(at: loc)
    }

    private func cancelTouchTap() {
        doubleTapDetector.reset()
        pendingDoubleTapUpCheck = false
        lastTapScreenLoc = nil
        doubleTapGeneration &+= 1
        cancelDoubleTapBurst()
        mouseDownCheckWork?.cancel()
        mouseDownCheckWork = nil
        tapFollowupWork?.cancel()
        tapFollowupWork = nil
    }

    private func cancelDoubleTapBurst() {
        doubleTapUpWork?.cancel()
        doubleTapUpWork = nil
        for w in doubleTapBurstWorks { w.cancel() }
        doubleTapBurstWorks.removeAll()
    }

    private func scheduleDoubleTapBurst(at loc: NSPoint, allowSelfPid: Bool, delays: [TimeInterval]) {
        for delay in delays {
            let work = DispatchWorkItem { [weak self] in
                guard let self, let kbd = self.keyboard, kbd.doubleTapToShowEnabled, !kbd.isVisible else { return }
                self.evaluateDoubleTapShowAsync(at: loc, allowSelfPid: allowSelfPid, isFollowup: true)
            }
            doubleTapBurstWorks.append(work)
            DispatchQueue.main.asyncAfter(deadline: .now() + delay, execute: work)
        }
    }

    private func scheduleDoubleTapUpFollowup(at loc: NSPoint, allowSelfPid: Bool) {
        doubleTapUpWork?.cancel()
        let work = DispatchWorkItem { [weak self] in
            guard let self, let kbd = self.keyboard, kbd.doubleTapToShowEnabled, !kbd.isVisible else { return }
            self.evaluateDoubleTapShowAsync(at: loc, allowSelfPid: allowSelfPid, isFollowup: true)
        }
        doubleTapUpWork = work
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.035, execute: work)
    }

    // A system-wide AX query can synchronously enter our own SwiftUI hierarchy
    // before returning a PID. Route by window number first, then use app-scoped
    // AX only. Never retain window metadata or read an OPD editor's contents.
    private nonisolated static func externalOwner(_ element: AXUIElement) -> pid_t? {
        var pid: pid_t = 0
        guard AXUIElementGetPid(element, &pid) == .success, pid > 0, pid != getpid() else { return nil }
        return pid
    }

    private nonisolated static func externalTarget(windowNumber: Int, fallback: pid_t) -> pid_t? {
        var pid = fallback
        if windowNumber > 0, let number = CGWindowID(exactly: windowNumber),
           let info = CGWindowListCopyWindowInfo(.optionIncludingWindow, number) as? [[String: Any]],
           let owner = info.first?[kCGWindowOwnerPID as String] as? NSNumber {
            pid = owner.int32Value
        }
        return pid > 0 && pid != getpid() ? pid : nil
    }

    private nonisolated static func externalFocus(_ app: AXUIElement) -> AXUIElement? {
        var value: CFTypeRef?
        guard AXUIElementCopyAttributeValue(app, kAXFocusedUIElementAttribute as CFString, &value) == .success,
              let value, CFGetTypeID(value) == AXUIElementGetTypeID() else { return nil }
        let element = value as! AXUIElement
        return externalOwner(element) != nil ? element : nil
    }

    private func showForLocalEditor(in window: NSWindow, at point: NSPoint, keyboard: OPDKeyboardController) {
        guard let editor = window.firstResponder as? NSTextView, editor.isEditable,
              editor.window === window, !editor.isHiddenOrHasHiddenAncestor else { return }
        let frame = window.convertToScreen(editor.convert(editor.visibleRect, to: nil))
        guard !frame.isEmpty, frame.insetBy(dx: -8, dy: -8).contains(point) else { return }
        cancelDoubleTapBurst()
        pendingDoubleTapUpCheck = false
        hideWork?.cancel()
        hideWork = nil
        lastFocusedElement = nil
        lastFocusedPID = getpid()
        lastFocusedFrameInScreen = frame
        currentFocusedHash = 0
        suppressedElementHash = 0
        lastInputContextKind = .normal
        lastAutoShowTime = CACurrentMediaTime()
        let ctx = OPDFocusPerfContext(trigger: "doubleTap_local", pid: getpid(), role: "NSTextView",
                                      tTapDown: lastTapDownTime, tEventStart: lastAutoShowTime,
                                      tAxFetchMs: 0, tEditableMs: 0, focusedFrameInScreen: frame)
        keyboard.show(animated: true, perfContext: ctx)
    }

    private func evaluateDoubleTapShowAsync(at clickLoc: NSPoint, allowSelfPid: Bool, isFollowup: Bool) {
        guard !isSessionScreenLocked(), let kbd = keyboard, kbd.doubleTapToShowEnabled, !kbd.isVisible else {
            pendingDoubleTapUpCheck = false
            return
        }
        if kbd.silenceOnExternalKeyboard && (bridge?.hasExternalHardwareKeyboard ?? false) {
            pendingDoubleTapUpCheck = false
            opdKbdPerfLog("[kbd-focus] dbltap skip: external keyboard")
            return
        }
        if IsSecureEventInputEnabled() {
            pendingDoubleTapUpCheck = false
            openedBySecureInput = false
            let now = CACurrentMediaTime()
            let ctx = OPDFocusPerfContext(
                trigger: isFollowup ? "doubleTap_secure_up" : "doubleTap_secure",
                pid: 0,
                role: "SecureEventInput",
                tTapDown: lastTapDownTime,
                tEventStart: now,
                tAxFetchMs: 0.0,
                tEditableMs: 0.0
            )
            lastAutoShowTime = now
            kbd.show(animated: true, perfContext: ctx)
            return
        }
        guard AXIsProcessTrusted() else {
            pendingDoubleTapUpCheck = false
            opdKbdPerfLog("[kbd-focus] dbltap skip: not trusted")
            return
        }

        doubleTapGeneration &+= 1
        let gen = doubleTapGeneration
        let t0 = CACurrentMediaTime()
        let number = NSWindow.windowNumber(at: clickLoc, belowWindowWithWindowNumber: 0)
        if number > 0, let local = NSApp.window(withWindowNumber: number) {
            evalGeneration &+= 1
            if allowSelfPid { showForLocalEditor(in: local, at: clickLoc, keyboard: kbd) }
            return
        }
        let fallback = NSWorkspace.shared.frontmostApplication?.processIdentifier ?? activePID
        let primaryMaxY = (NSScreen.screens.first ?? NSScreen.main)?.frame.maxY ?? 0
        let enabledPIDs = manualAxEnabledPIDs
        axQueue.async { [weak self] in
            guard let fallbackPid = Self.externalTarget(windowNumber: number, fallback: fallback) else { return }
            let shouldTryManualAx = !isFollowup && fallbackPid == fallback && !enabledPIDs.contains(fallbackPid)
            let tAx0 = CACurrentMediaTime()
            let axTimeout: Float = 0.12
            let app = AXUIElementCreateApplication(fallbackPid)
            AXUIElementSetMessagingTimeout(app, axTimeout)
            let targetElem = Self.externalFocus(app)
            let tAxMs = (CACurrentMediaTime() - tAx0) * 1000.0
            let elemPid = targetElem.flatMap { Self.externalOwner($0) } ?? fallbackPid

            // Walk up to 8 ancestors on the focused element too: WebKit/Electron/Notes/SwiftUI
            // frequently report a leaf AXStaticText or inline wrapper as AXFocusedUIElement.
            var res = Self.inspectElementWithAncestorsOffMain(targetElem, pid: elemPid, tAxMs: tAxMs, timeout: axTimeout, maxDepth: 8)
            var matchedByHitTest = false
            var hitRoleForLog = ""
            let focusedMatchesPoint: Bool = {
                guard res.editable else { return false }
                let focusedAppKit: NSRect = (!res.focusedFrameTopLeft.isEmpty && primaryMaxY > 0)
                    ? opdQuartzToAppKitRect(res.focusedFrameTopLeft, primaryScreenMaxY: primaryMaxY)
                    : .zero
                return opdPointMatchesFocusedInput(clickPoint: clickLoc, focusedFrame: focusedAppKit, tolerance: 40.0)
            }()

            // Fallback: when switching focus between fields or apps (e.g. WebKit/Electron/Notes/
            // System Settings), kAXFocusedUIElementAttribute can lag behind or still report the
            // PREVIOUS field. Hit-test the exact element under the user's finger (walking up to
            // 10 parent elements to step out of deeply nested DOM/SwiftUI leaves).
            if (!res.editable || !focusedMatchesPoint) && primaryMaxY > 0 {
                let qx = Float(clickLoc.x)
                let qy = Float(primaryMaxY - clickLoc.y)
                var hitRef: AXUIElement?
                if AXUIElementCopyElementAtPosition(app, qx, qy, &hitRef) == .success, let hitEl = hitRef {
                    var cur: AXUIElement? = hitEl
                    for depth in 0..<10 {
                        guard let el = cur, let hPid = Self.externalOwner(el) else { break }
                        let hRes = Self.inspectElementOffMain(el, pid: hPid, tAxMs: tAxMs, timeout: axTimeout)
                        if depth == 0 { hitRoleForLog = hRes.role }
                        if hRes.editable {
                            res = hRes
                            matchedByHitTest = true
                            break
                        }
                        if hRes.role == "AXWindow" || hRes.role == "AXApplication" {
                            break
                        }
                        var pRef: CFTypeRef?
                        if AXUIElementCopyAttributeValue(el, kAXParentAttribute as CFString, &pRef) == .success,
                           let pRef, CFGetTypeID(pRef) == AXUIElementGetTypeID() {
                            cur = (pRef as! AXUIElement)
                        } else {
                            break
                        }
                    }
                }
            }

            // Lazily activate Chromium/Electron accessibility trees once per PID on initial miss
            // so the staggered follow-up burst (+55/+160/+320/+520 ms) can see editable DOM nodes.
            var didEnableManualAx = false
            if !res.editable && shouldTryManualAx {
                let appElem = AXUIElementCreateApplication(fallbackPid)
                AXUIElementSetMessagingTimeout(appElem, 0.05)
                let setRC = AXUIElementSetAttributeValue(appElem, "AXManualAccessibility" as CFString, kCFBooleanTrue)
                if setRC == .success || setRC == .attributeUnsupported || setRC == .cannotComplete {
                    didEnableManualAx = true
                }
            }

            Task { @MainActor [weak self] in
                guard let self else { return }
                if didEnableManualAx {
                    self.manualAxEnabledPIDs.insert(fallbackPid)
                }
                guard self.doubleTapGeneration == gen, !self.isSessionScreenLocked() else { return }
                guard let kbd = self.keyboard, kbd.doubleTapToShowEnabled, !kbd.isVisible else {
                    self.pendingDoubleTapUpCheck = false
                    self.cancelDoubleTapBurst()
                    return
                }
                guard res.editable else {
                    if isFollowup || self.debugLogging {
                        opdKbdPerfLog(String(
                            format: "[kbd-focus] dbltap miss editable=0 pid=%d role=%@ hit=%@ pt=(%.0f,%.0f)",
                            res.pid, res.role.isEmpty ? "none" : res.role,
                            hitRoleForLog.isEmpty ? "none" : hitRoleForLog,
                            clickLoc.x, clickLoc.y
                        ))
                    }
                    return
                }
                let focusedAppKit: NSRect = (!res.focusedFrameTopLeft.isEmpty && primaryMaxY > 0)
                    ? opdQuartzToAppKitRect(res.focusedFrameTopLeft, primaryScreenMaxY: primaryMaxY)
                    : .zero
                let inRect = matchedByHitTest || opdPointMatchesFocusedInput(clickPoint: clickLoc, focusedFrame: focusedAppKit, tolerance: 40.0)
                guard inRect else {
                    // Do NOT clear pendingDoubleTapUpCheck on the initial mouseDown probe:
                    // AXFocusedUIElement may still point to the previous field until mouseUp!
                    if isFollowup {
                        opdKbdPerfLog(String(
                            format: "[kbd-focus] dbltap miss outside role=%@ pt=(%.0f,%.0f) rect=(%.0f,%.0f,%.0f,%.0f)",
                            res.role, clickLoc.x, clickLoc.y,
                            focusedAppKit.minX, focusedAppKit.minY, focusedAppKit.width, focusedAppKit.height
                        ))
                    }
                    return
                }

                self.pendingDoubleTapUpCheck = false
                self.cancelDoubleTapBurst()
                self.hideWork?.cancel()
                self.hideWork = nil
                self.suppressedElementHash = 0
                self.currentFocusedHash = res.elemHash
                self.lastFocusedElement = res.element
                self.lastFocusedPID = res.pid
                self.lastFocusedFrameInScreen = focusedAppKit
                self.lastInputContextKind = res.inputContextKind

                let ctx = OPDFocusPerfContext(
                    trigger: isFollowup ? "doubleTap_up" : "doubleTap",
                    pid: res.pid,
                    role: res.role,
                    tTapDown: self.lastTapDownTime,
                    tEventStart: t0,
                    tAxFetchMs: res.tAxMs,
                    tEditableMs: res.tEditMs,
                    focusedFrameInScreen: focusedAppKit,
                    inputContextKind: res.inputContextKind
                )
                self.lastAutoShowTime = CACurrentMediaTime()
                kbd.show(animated: true, perfContext: ctx)
            }
        }
    }

    private func scheduleEarlyMouseDownCheck(at loc: NSPoint? = nil) {
        mouseDownCheckWork?.cancel()
        let work = DispatchWorkItem { [weak self] in
            guard let self, let kbd = self.keyboard, kbd.autoPopupEnabled, !kbd.isVisible else { return }
            guard AXIsProcessTrusted() else { return }
            self.evaluateSystemFocusedElementAsync(trigger: "mouseDown", allowHide: false, clickLoc: loc)
        }
        mouseDownCheckWork = work
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.006, execute: work)
    }

    private func reevaluateAfterExternalTap(at loc: NSPoint? = nil) {
        guard let kbd = keyboard, kbd.autoPopupEnabled, AXIsProcessTrusted() else { return }
        evaluateSystemFocusedElementAsync(trigger: "mouseUp", allowHide: true, scheduleFollowupIfMiss: true, clickLoc: loc)
        if let front = NSWorkspace.shared.frontmostApplication {
            let pid = front.processIdentifier
            if pid != 0 && pid != ProcessInfo.processInfo.processIdentifier && pid != activePID {
                attachObserver(to: pid)
            }
        }
    }

    private func scheduleShortFollowupCheck() {
        tapFollowupWork?.cancel()
        let work = DispatchWorkItem { [weak self] in
            guard let self, let kbd = self.keyboard, kbd.autoPopupEnabled, !kbd.isVisible else { return }
            guard AXIsProcessTrusted() else { return }
            self.evaluateSystemFocusedElementAsync(trigger: "followup", allowHide: false)
        }
        tapFollowupWork = work
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.022, execute: work)
    }

    private func evaluateSystemFocusedElementAsync(trigger: String, allowHide: Bool, scheduleFollowupIfMiss: Bool = false, clickLoc: NSPoint? = nil) {
        evalGeneration &+= 1
        let gen = evalGeneration
        let t0 = CACurrentMediaTime()
        let number = clickLoc.map { NSWindow.windowNumber(at: $0, belowWindowWithWindowNumber: 0) } ?? 0
        if number > 0, NSApp.window(withWindowNumber: number) != nil { return }
        let fallback = NSWorkspace.shared.frontmostApplication?.processIdentifier ?? activePID
        let primaryMaxY = (NSScreen.screens.first ?? NSScreen.main)?.frame.maxY ?? 0
        axQueue.async { [weak self] in
            guard let pid = Self.externalTarget(windowNumber: number, fallback: fallback) else { return }
            let tAx0 = CACurrentMediaTime()
            let axTimeout: Float = 0.08
            let app = AXUIElementCreateApplication(pid)
            AXUIElementSetMessagingTimeout(app, axTimeout)
            let targetElem = Self.externalFocus(app)
            let tAxMs = (CACurrentMediaTime() - tAx0) * 1000.0
            let elemPid = targetElem.flatMap { Self.externalOwner($0) } ?? pid
            var res = Self.inspectElementOffMain(targetElem, pid: elemPid, tAxMs: tAxMs, timeout: axTimeout)
            // Fallback hit-test under clickLoc for non-activating overlays (e.g. Spotlight, XPC sheets)
            // whose focused element is not exposed via the previous app's activePID.
            if !res.editable, let pt = clickLoc, primaryMaxY > 0 {
                let qx = Float(pt.x)
                let qy = Float(primaryMaxY - pt.y)
                var hitRef: AXUIElement?
                if AXUIElementCopyElementAtPosition(app, qx, qy, &hitRef) == .success, let hitEl = hitRef {
                    var cur: AXUIElement? = hitEl
                    for _ in 0..<5 {
                        guard let el = cur, let hPid = Self.externalOwner(el) else { break }
                        let hRes = Self.inspectElementOffMain(el, pid: hPid, tAxMs: tAxMs, timeout: axTimeout)
                        if hRes.editable {
                            res = hRes
                            break
                        }
                        var pRef: CFTypeRef?
                        if AXUIElementCopyAttributeValue(el, kAXParentAttribute as CFString, &pRef) == .success,
                           let pRef, CFGetTypeID(pRef) == AXUIElementGetTypeID() {
                            cur = (pRef as! AXUIElement)
                        } else {
                            break
                        }
                    }
                }
            }
            Task { @MainActor [weak self] in
                guard let self, self.evalGeneration == gen else { return }
                let found = self.applyInspectionResult(res, trigger: trigger, tStart: t0, allowHide: allowHide)
                if scheduleFollowupIfMiss && !found && self.keyboard?.isVisible == false {
                    self.scheduleShortFollowupCheck()
                }
            }
        }
    }

    private func evaluateFocusedElementAsync(for pid: pid_t, trigger: String, allowHide: Bool) {
        evalGeneration &+= 1
        let gen = evalGeneration
        let t0 = CACurrentMediaTime()
        let selfPid = ProcessInfo.processInfo.processIdentifier
        guard pid > 0 && pid != selfPid else { return }
        axQueue.async { [weak self] in
            let tAx0 = CACurrentMediaTime()
            let appElem = AXUIElementCreateApplication(pid)
            AXUIElementSetMessagingTimeout(appElem, 0.025)
            var focusedRef: CFTypeRef?
            let rc = AXUIElementCopyAttributeValue(appElem, kAXFocusedUIElementAttribute as CFString, &focusedRef)
            let tAxMs = (CACurrentMediaTime() - tAx0) * 1000.0
            var targetElem: AXUIElement?
            if rc == .success, let focusedRef, CFGetTypeID(focusedRef) == AXUIElementGetTypeID() {
                targetElem = (focusedRef as! AXUIElement)
            }
            let res = Self.inspectElementOffMain(targetElem, pid: pid, tAxMs: tAxMs)
            Task { @MainActor [weak self] in
                guard let self, self.evalGeneration == gen else { return }
                let found = self.applyInspectionResult(res, trigger: trigger, tStart: t0, allowHide: allowHide)
                if !found, trigger == "activate", self.keyboard?.isVisible == false {
                    self.scheduleShortFollowupCheck()
                }
            }
        }
    }

    private func evaluateElementAsync(_ element: AXUIElement, pid: pid_t, trigger: String, tStart: CFTimeInterval, allowHide: Bool) {
        evalGeneration &+= 1
        let gen = evalGeneration
        axQueue.async { [weak self] in
            let res = Self.inspectElementOffMain(element, pid: pid, tAxMs: 0.0)
            Task { @MainActor [weak self] in
                guard let self, self.evalGeneration == gen else { return }
                _ = self.applyInspectionResult(res, trigger: trigger, tStart: tStart, allowHide: allowHide)
            }
        }
    }

    @discardableResult
    private func applyInspectionResult(
        _ res: OPDAXInspectionResult,
        trigger: String,
        tStart: CFTimeInterval,
        allowHide: Bool
    ) -> Bool {
        guard let kbd = keyboard, kbd.autoPopupEnabled else { return false }
        if kbd.silenceOnExternalKeyboard && (bridge?.hasExternalHardwareKeyboard ?? false) {
            cancelPendingDebounces()
            return false
        }

        if res.editable {
            // Never pop the Aqua-session virtual keyboard over macOS's native LockScreen
            // (e.g. spurious AXTextField focus on loginwindow while switching to OPDUnlock).
            guard !isSessionScreenLocked() else { return false }
            lastFocusedElement = res.element
            lastFocusedPID = res.pid
            lastInputContextKind = res.inputContextKind
            if !res.focusedFrameTopLeft.isEmpty, let scr = NSScreen.screens.first ?? NSScreen.main {
                // Convert Quartz top-left AX coordinates -> AppKit bottom-left screen coordinates
                lastFocusedFrameInScreen = opdQuartzToAppKitRect(res.focusedFrameTopLeft, primaryScreenMaxY: scr.frame.maxY)
            } else {
                lastFocusedFrameInScreen = .zero
            }

            if res.elemHash != currentFocusedHash {
                if res.elemHash != suppressedElementHash {
                    suppressedElementHash = 0
                }
                currentFocusedHash = res.elemHash
                onFocusedElementChanged?(res.inputContextKind)
            }
            if suppressedElementHash == res.elemHash {
                return true
            }
            let ctx = OPDFocusPerfContext(
                trigger: trigger,
                pid: res.pid,
                role: res.role,
                tTapDown: lastTapDownTime,
                tEventStart: tStart,
                tAxFetchMs: res.tAxMs,
                tEditableMs: res.tEditMs,
                focusedFrameInScreen: lastFocusedFrameInScreen,
                inputContextKind: res.inputContextKind
            )
            triggerImmediateAutoShow(perfContext: ctx)
            return true
        } else {
            lastFocusedElement = nil
            lastFocusedPID = 0
            lastFocusedFrameInScreen = .zero
            lastInputContextKind = .normal
            if allowHide {
                // Never auto-hide while Secure Event Input is active (Safari/WebKit password
                // fields transiently fail AX editable checks while typing) or right after a
                // keystroke on the virtual keyboard!
                if IsSecureEventInputEnabled() || kbd.isTypingRecently {
                    return false
                }
                currentFocusedHash = 0
                suppressedElementHash = 0
                onFocusedElementChanged?(.normal)
                scheduleAutoHide()
            }
            return false
        }
    }

    private nonisolated static func inspectElementWithAncestorsOffMain(
        _ element: AXUIElement?,
        pid: pid_t,
        tAxMs: Double,
        timeout: Float,
        maxDepth: Int
    ) -> OPDAXInspectionResult {
        let first = inspectElementOffMain(element, pid: pid, tAxMs: tAxMs, timeout: timeout)
        if first.editable || element == nil || first.role == "AXWindow" || first.role == "AXApplication" {
            return first
        }
        var cur = element
        for _ in 1..<maxDepth {
            guard let el = cur, externalOwner(el) != nil else { break }
            var pRef: CFTypeRef?
            guard AXUIElementCopyAttributeValue(el, kAXParentAttribute as CFString, &pRef) == .success,
                  let pRef, CFGetTypeID(pRef) == AXUIElementGetTypeID() else {
                break
            }
            let parent = pRef as! AXUIElement
            guard let pPid = externalOwner(parent) else { break }
            let pRes = inspectElementOffMain(parent, pid: pPid, tAxMs: tAxMs, timeout: timeout)
            if pRes.editable {
                return pRes
            }
            if pRes.role == "AXWindow" || pRes.role == "AXApplication" {
                break
            }
            cur = parent
        }
        return first
    }

    /// Ultra-fast off-main-thread AX inspection: checks kAXRoleAttribute FIRST (1 single ~0.4ms IPC
    /// for standard AXTextField/AXTextArea instead of 4-6 fallback calls that caused 277ms stalls!).
    private nonisolated static func inspectElementOffMain(_ element: AXUIElement?, pid: pid_t, tAxMs: Double, timeout: Float = 0.025) -> OPDAXInspectionResult {
        guard let element, externalOwner(element) == pid else {
            return OPDAXInspectionResult(editable: false, role: "", pid: pid, elemHash: 0, tAxMs: tAxMs, tEditMs: 0, focusedFrameTopLeft: .zero, inputContextKind: .normal, element: nil)
        }
        let tEditStart = CACurrentMediaTime()
        AXUIElementSetMessagingTimeout(element, timeout)
        let elemHash = (CFHash(element) &* 31) ^ UInt(bitPattern: Int(pid))

        let role = copyStringAttrStatic(element, attr: kAXRoleAttribute) ?? ""
        let subrole = copyStringAttrStatic(element, attr: kAXSubroleAttribute) ?? ""
        var isEditable = false

        if editableRoles.contains(role) || subrole == "AXSearchField" || subrole == "AXSecureTextField" {
            // Fast path: verify not explicitly disabled (1 quick check)
            if let en = copyBoolAttrStatic(element, attr: kAXEnabledAttribute), !en {
                isEditable = false
            } else {
                isEditable = true
            }
        } else if !nonEditableControlRoles.contains(role) {
            if let en = copyBoolAttrStatic(element, attr: kAXEnabledAttribute), !en {
                isEditable = false
            } else if copyBoolAttrStatic(element, attr: "AXEditable") == true {
                isEditable = true
            } else if textContainerRoles.contains(role) {
                var settable = DarwinBoolean(false)
                if AXUIElementIsAttributeSettable(element, kAXSelectedTextRangeAttribute as CFString, &settable) == .success,
                   settable.boolValue {
                    var valSettable = DarwinBoolean(false)
                    if AXUIElementIsAttributeSettable(element, kAXValueAttribute as CFString, &valSettable) == .success,
                       valSettable.boolValue {
                        isEditable = true
                    }
                }
            }
        }

        var frameTopLeft = CGRect.zero
        var kind: OPDInputContextKind = .normal
        if isEditable {
            let bundleID = NSRunningApplication(processIdentifier: pid)?.bundleIdentifier?.lowercased() ?? ""
            let terminalBundles: Set<String> = [
                "com.apple.terminal", "com.googlecode.iterm2", "com.mitchellh.ghostty",
                "org.alacritty", "net.kovidgoyal.kitty", "com.github.wez.wezterm",
                "dev.warp.warp-stable", "com.microsoft.vscode", "com.todesktop.230313mzl4w4u92",
                "com.apple.dt.xcode", "dev.zed.zed", "com.sublimetext.4",
            ]
            let messagingBundles: Set<String> = [
                "com.apple.mobilesms", "com.tencent.xinwechat", "com.tinyspeck.slackmacgap",
                "com.hnc.discord", "ru.keepcoder.telegram", "com.apple.mail",
            ]
            if role == "AXSecureTextField" || subrole == "AXSecureTextField" {
                kind = .password
            } else if role == "AXSearchField" || subrole == "AXSearchField" {
                kind = .search
            } else {
                let desc = ((copyStringAttrStatic(element, attr: kAXDescriptionAttribute) ?? "") + " " +
                            (copyStringAttrStatic(element, attr: kAXPlaceholderValueAttribute) ?? "") + " " +
                            (copyStringAttrStatic(element, attr: kAXTitleAttribute) ?? "")).lowercased()
                if desc.contains("url") || desc.contains("address") || desc.contains("地址") || desc.contains("网址") || desc.contains("http") || desc.contains("website") {
                    kind = .url
                } else if desc.contains("email") || desc.contains("e-mail") || desc.contains("邮箱") {
                    kind = .email
                } else if desc.contains("search") || desc.contains("搜索") || desc.contains("查找") {
                    kind = .search
                } else if terminalBundles.contains(bundleID) || role == "AXTextArea" && (desc.contains("terminal") || desc.contains("shell") || desc.contains("editor")) {
                    kind = .terminal
                } else if messagingBundles.contains(bundleID) || desc.contains("message") || desc.contains("发送") || desc.contains("回复") {
                    kind = .messaging
                }
            }
            // Read element position & size for Stage 3 Viewport Avoidance
            var posRef: CFTypeRef?
            var sizeRef: CFTypeRef?
            if AXUIElementCopyAttributeValue(element, kAXPositionAttribute as CFString, &posRef) == .success,
               AXUIElementCopyAttributeValue(element, kAXSizeAttribute as CFString, &sizeRef) == .success,
               let pr = posRef, let sr = sizeRef,
               CFGetTypeID(pr) == AXValueGetTypeID(), CFGetTypeID(sr) == AXValueGetTypeID() {
                var pt = CGPoint.zero
                var sz = CGSize.zero
                if AXValueGetValue(pr as! AXValue, .cgPoint, &pt),
                   AXValueGetValue(sr as! AXValue, .cgSize, &sz) {
                    frameTopLeft = CGRect(origin: pt, size: sz)
                }
            }
        }

        let tEditMs = (CACurrentMediaTime() - tEditStart) * 1000.0
        return OPDAXInspectionResult(
            editable: isEditable,
            role: role.isEmpty ? subrole : role,
            pid: pid,
            elemHash: elemHash,
            tAxMs: tAxMs,
            tEditMs: tEditMs,
            focusedFrameTopLeft: frameTopLeft,
            inputContextKind: kind,
            element: isEditable ? element : nil
        )
    }

    private nonisolated static func copyStringAttrStatic(_ el: AXUIElement, attr: String) -> String? {
        var ref: CFTypeRef?
        guard AXUIElementCopyAttributeValue(el, attr as CFString, &ref) == .success else { return nil }
        return ref as? String
    }

    private nonisolated static func copyBoolAttrStatic(_ el: AXUIElement, attr: String) -> Bool? {
        var ref: CFTypeRef?
        guard AXUIElementCopyAttributeValue(el, attr as CFString, &ref) == .success else { return nil }
        if let n = ref as? NSNumber { return n.boolValue }
        return nil
    }

    /// Zero-delay show once an editable text input is confirmed.
    private func triggerImmediateAutoShow(perfContext: OPDFocusPerfContext) {
        hideWork?.cancel()
        hideWork = nil
        mouseDownCheckWork?.cancel()
        mouseDownCheckWork = nil
        tapFollowupWork?.cancel()
        tapFollowupWork = nil
        guard let kbd = keyboard, kbd.autoPopupEnabled else { return }
        if kbd.silenceOnExternalKeyboard && (bridge?.hasExternalHardwareKeyboard ?? false) { return }
        if kbd.isVisible { return }
        lastAutoShowTime = CACurrentMediaTime()
        kbd.show(animated: true, perfContext: perfContext)
    }

    private func scheduleAutoHide() {
        mouseDownCheckWork?.cancel()
        mouseDownCheckWork = nil
        tapFollowupWork?.cancel()
        tapFollowupWork = nil
        if keyboard?.isVisible == false { return }
        if IsSecureEventInputEnabled() { return }
        hideWork?.cancel()
        let work = DispatchWorkItem { [weak self] in
            guard let self, let kbd = self.keyboard, kbd.autoPopupEnabled else { return }
            if IsSecureEventInputEnabled() || kbd.isTypingRecently { return }
            opdKbdPerfLog("[kbd-focus] autoHide firing activePID=\(self.activePID) lastFocusedPID=\(self.lastFocusedPID)")
            kbd.hide(animated: true, manual: false)
        }
        hideWork = work
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.16, execute: work) // 160 ms anti-flicker debounce
    }

    // MARK: - Tier 1 Window Avoidance AX Helpers (Non-Activating, Off-Main-Thread)

    struct AvoidedWindowRecord: @unchecked Sendable {
        let windowElement: AXUIElement
        let pid: pid_t
        let originalFrameAppKit: CGRect
        let appliedFrameAppKit: CGRect
    }

    private var avoidedWindow: AvoidedWindowRecord?

    /// Attempts to gently lift/shrink the currently focused window via Accessibility so
    /// `focusedFrame.minY >= keyboardFrame.maxY + 16pt` without stealing focus.
    func applyDockedWindowAvoidance(keyboardFrameAppKit: CGRect, focusedFrameAppKit: CGRect) {
        guard AXIsProcessTrusted(), let elem = lastFocusedElement,
              let scr = opdBuiltinNSScreen(),
              scr.frame.intersects(focusedFrameAppKit) else { return }
        let primaryMaxY = NSScreen.screens.first?.frame.maxY ?? scr.frame.maxY
        let visibleAppKit = scr.visibleFrame
        // A local double-tap may target OPD while an old external activation
        // is still recorded. Never resize OPD during grouped Form expansion.
        let pid = lastFocusedPID
        guard opdCanAdjustFocusedWindow(active: activePID, focused: pid,
                                        own: ProcessInfo.processInfo.processIdentifier) else { return }
        axQueue.async { [weak self] in
            var owner: pid_t = 0
            guard AXUIElementGetPid(elem, &owner) == .success, owner == pid else { return }
            var winRef: CFTypeRef?
            guard AXUIElementCopyAttributeValue(elem, kAXWindowAttribute as CFString, &winRef) == .success,
                  let wf = winRef, CFGetTypeID(wf) == AXUIElementGetTypeID() else { return }
            let winEl = wf as! AXUIElement
            guard AXUIElementGetPid(winEl, &owner) == .success, owner == pid else { return }
            AXUIElementSetMessagingTimeout(winEl, 0.04)

            let role = Self.copyStringAttrStatic(winEl, attr: kAXRoleAttribute) ?? ""
            let subrole = Self.copyStringAttrStatic(winEl, attr: kAXSubroleAttribute) ?? ""
            let isMin = Self.copyBoolAttrStatic(winEl, attr: kAXMinimizedAttribute) ?? false
            let isFS = Self.copyBoolAttrStatic(winEl, attr: "AXFullScreen") ?? false
            guard !isMin, !isFS, (role.isEmpty || role == "AXWindow"),
                  (subrole.isEmpty || subrole == "AXStandardWindow") else { return }

            var posSettable = DarwinBoolean(false)
            guard AXUIElementIsAttributeSettable(winEl, kAXPositionAttribute as CFString, &posSettable) == .success,
                  posSettable.boolValue else { return }

            guard let curQuartz = Self.copyRectAttrStatic(winEl) else { return }
            let curAppKit = opdQuartzToAppKitRect(curQuartz, primaryScreenMaxY: primaryMaxY)

            guard opdShouldAdaptWindowOnBuiltinRotation(
                windowFrameAppKit: curAppKit, builtinScreenFrame: visibleAppKit
            ) else { return }
            guard let plan = OPDViewportAvoidancePlanner.planDockedAvoidance(
                windowFrame: curAppKit,
                focusedFrame: focusedFrameAppKit,
                keyboardFrame: keyboardFrameAppKit,
                visibleScreenFrame: visibleAppKit,
                clearance: 16.0
            ) else { return }

            let targetQuartz = opdAppKitToQuartzRect(plan.newWindowFrame, primaryScreenMaxY: primaryMaxY)
            Self.setRectAttrStatic(winEl, quartzRect: targetQuartz, updateSize: plan.didShrink)
            // Read back the actual WindowServer-clamped frame (e.g. menu bar / min-size clamp)
            // so restoreDockedWindowAvoidance() never mistakes OS clamping for a manual user drag.
            let actualQuartz = Self.copyRectAttrStatic(winEl) ?? targetQuartz
            let actualAppKit = opdQuartzToAppKitRect(actualQuartz, primaryScreenMaxY: primaryMaxY)

            let rec = AvoidedWindowRecord(
                windowElement: winEl,
                pid: pid,
                originalFrameAppKit: curAppKit,
                appliedFrameAppKit: actualAppKit
            )
            Task { @MainActor [weak self] in
                if self?.avoidedWindow == nil {
                    self?.avoidedWindow = rec
                }
            }
        }
    }

    /// Restores the shifted window to its original frame on keyboard hide, UNLESS the user
    /// manually dragged/resized the window in the meantime.
    func restoreDockedWindowAvoidance() {
        guard let rec = avoidedWindow else { return }
        avoidedWindow = nil
        guard let scr = NSScreen.screens.first ?? NSScreen.main else { return }
        let primaryMaxY = scr.frame.maxY
        axQueue.async {
            guard Self.externalOwner(rec.windowElement) == rec.pid else { return }
            AXUIElementSetMessagingTimeout(rec.windowElement, 0.04)
            guard let curQuartz = Self.copyRectAttrStatic(rec.windowElement) else { return }
            let curAppKit = opdQuartzToAppKitRect(curQuartz, primaryScreenMaxY: primaryMaxY)
            guard let restoreAppKit = OPDViewportAvoidancePlanner.planDockedRestore(
                originalFrame: rec.originalFrameAppKit,
                appliedFrame: rec.appliedFrameAppKit,
                currentFrame: curAppKit,
                tolerance: 6.0
            ) else { return }
            let restoreQuartz = opdAppKitToQuartzRect(restoreAppKit, primaryScreenMaxY: primaryMaxY)
            let sizeChanged = abs(restoreAppKit.width - curAppKit.width) > 1.0 ||
                              abs(restoreAppKit.height - curAppKit.height) > 1.0
            Self.setRectAttrStatic(rec.windowElement, quartzRect: restoreQuartz, updateSize: sizeChanged)
        }
    }

    private nonisolated static func copyRectAttrStatic(_ el: AXUIElement) -> CGRect? {
        var posRef: CFTypeRef?
        var sizeRef: CFTypeRef?
        guard AXUIElementCopyAttributeValue(el, kAXPositionAttribute as CFString, &posRef) == .success,
              AXUIElementCopyAttributeValue(el, kAXSizeAttribute as CFString, &sizeRef) == .success,
              let pr = posRef, let sr = sizeRef,
              CFGetTypeID(pr) == AXValueGetTypeID(), CFGetTypeID(sr) == AXValueGetTypeID() else {
            return nil
        }
        var pt = CGPoint.zero
        var sz = CGSize.zero
        guard AXValueGetValue(pr as! AXValue, .cgPoint, &pt),
              AXValueGetValue(sr as! AXValue, .cgSize, &sz) else { return nil }
        return CGRect(origin: pt, size: sz)
    }

    private nonisolated static func setRectAttrStatic(_ el: AXUIElement, quartzRect: CGRect, updateSize: Bool) {
        var pt = quartzRect.origin
        if let pv = AXValueCreate(.cgPoint, &pt) {
            _ = AXUIElementSetAttributeValue(el, kAXPositionAttribute as CFString, pv)
        }
        if updateSize {
            var sz = quartzRect.size
            if let sv = AXValueCreate(.cgSize, &sz) {
                _ = AXUIElementSetAttributeValue(el, kAXSizeAttribute as CFString, sv)
            }
        }
    }

    private func cancelPendingDebounces() {
        hideWork?.cancel()
        hideWork = nil
        mouseDownCheckWork?.cancel()
        mouseDownCheckWork = nil
        tapFollowupWork?.cancel()
        tapFollowupWork = nil
        cancelDoubleTapBurst()
        pendingDoubleTapUpCheck = false
        cancelSecureChecks()
    }
}
