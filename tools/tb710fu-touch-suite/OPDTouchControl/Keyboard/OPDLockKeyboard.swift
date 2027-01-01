// SPDX-License-Identifier: BSD-2-Clause-Patent
import AppKit
import CoreGraphics
import Darwin

// macOS owns the keyboard window and its input. The private API has no success
// result. Only a confirmed off -> on transition belongs to this process.
// ABI reference: yzddmr6/onepluspad-2pro-macos, userland/osk/erhai-osk.m
// (UAVirtualKeyboardSetFn, loadUaBackend and uaChangedCallback).
private struct SystemKeyboard {
    private typealias Get = @convention(c) () -> UInt8
    private typealias Set = @convention(c) (UInt8, UInt8, UInt8, UInt8) -> Void
    private let getEnabled: Get
    private let getSwitchControl: Get
    private let setEnabled: Set

    init?() {
        // Keep the framework loaded for the lifetime of these function pointers.
        let path = "/System/Library/PrivateFrameworks/UniversalAccess.framework/Frameworks/UniversalAccessCore.framework/UniversalAccessCore"
        guard let handle = dlopen(path, RTLD_LAZY | RTLD_LOCAL) else { return nil }
        guard let get = dlsym(handle, "UAVirtualKeyboardIsEnabled"),
              let control = dlsym(handle, "UASwitchControlIsEnabled"),
              let set = dlsym(handle, "UAVirtualKeyboardSetEnabled") else {
            dlclose(handle)
            return nil
        }
        getEnabled = unsafeBitCast(get, to: Get.self)
        getSwitchControl = unsafeBitCast(control, to: Get.self)
        setEnabled = unsafeBitCast(set, to: Set.self)
    }

    var enabled: Bool { getEnabled() != 0 }
    var switchControl: Bool { getSwitchControl() != 0 }

    func request(_ enable: Bool) {
        // Keyboard, dwell, start/stop Assistive Control, start/stop dwell.
        setEnabled(enable ? 1 : 0, 0, 1, 0)
    }
}

@MainActor
final class OPDLockKeyboard: NSObject {
    private let bridge: OPDTouchBridge
    private let allowed: () -> Bool
    private lazy var keyboard = SystemKeyboard()
    private var running = false
    private var sleeping = false
    private var screensAsleep = false
    private var inactive = false
    private var offered = false
    private enum Activation {
        case idle, requested, acknowledged, owned
    }
    private var activation: Activation = .idle
    private var terminating = false

    init(bridge: OPDTouchBridge, allowed: @escaping () -> Bool) {
        self.bridge = bridge
        self.allowed = allowed
    }

    func start() {
        guard !running, geteuid() >= 500 else { return }
        running = true
        let workspace = NSWorkspace.shared.notificationCenter
        for name in [NSWorkspace.willSleepNotification, NSWorkspace.didWakeNotification,
                     NSWorkspace.screensDidSleepNotification, NSWorkspace.screensDidWakeNotification,
                     NSWorkspace.sessionDidResignActiveNotification, NSWorkspace.sessionDidBecomeActiveNotification] {
            workspace.addObserver(self, selector: #selector(workspaceChanged(_:)), name: name, object: nil)
        }
        DistributedNotificationCenter.default().addObserver(
            self, selector: #selector(settingsChanged(_:)),
            name: Notification.Name("UniversalAccessDomainAssistiveControlSettingsDidChangeNotification"),
            object: nil, suspensionBehavior: .deliverImmediately)
        // Both the HID manager and the bridge's existing timer use the main run loop.
        bridge.onLockKeyboardCheck = { [weak self] in self?.reconcile() }
        reconcile()
    }

    func prepareToQuit() -> NSApplication.TerminateReply {
        guard !terminating else { return .terminateLater }
        guard activation == .requested || activation == .acknowledged else { return .terminateNow }
        terminating = true
        // AppKit switches to the modal-panel run loop for terminateLater. Keep
        // receiving UA notifications without waiting indefinitely for a reply.
        let timer = Timer(timeInterval: 0.1, target: self, selector: #selector(finishQuit(_:)),
                          userInfo: nil, repeats: false)
        RunLoop.main.add(timer, forMode: .modalPanel)
        return .terminateLater
    }

    @objc private func finishQuit(_ timer: Timer) {
        NSApp.reply(toApplicationShouldTerminate: true)
    }

    func stop() {
        terminating = true
        bridge.onLockKeyboardCheck = nil
        restore()
        running = false
        NSWorkspace.shared.notificationCenter.removeObserver(self)
        DistributedNotificationCenter.default().removeObserver(self)
    }

    @objc private func workspaceChanged(_ note: Notification) {
        switch note.name {
        case NSWorkspace.willSleepNotification: sleeping = true
        case NSWorkspace.didWakeNotification: sleeping = false
        case NSWorkspace.screensDidSleepNotification: screensAsleep = true
        case NSWorkspace.screensDidWakeNotification: screensAsleep = false
        case NSWorkspace.sessionDidResignActiveNotification: inactive = true
        case NSWorkspace.sessionDidBecomeActiveNotification: inactive = false
        default: return
        }
        reconcile()
    }

    @objc private func settingsChanged(_ note: Notification) {
        guard running, activation != .idle, let keyboard else { return }
        // This domain-wide notification identifies a poster, not a specific
        // key or transition. An external close and reopen can read back as on.
        guard (note.userInfo?["pid"] as? NSNumber)?.int32Value == getpid(),
              !keyboard.switchControl else {
            activation = .idle
            return
        }
        if keyboard.enabled {
            activation = .owned
        } else {
            activation = activation == .owned ? .idle : .acknowledged
        }
        if !offered && !terminating { restore() }
    }

    func reconcile() {
        guard !terminating else { return }
        guard running, !sleeping, !screensAsleep, !inactive,
              allowed(),
              let session = CGSessionCopyCurrentDictionary() as? [String: Any],
              session[kCGSessionOnConsoleKey as String] as? Bool == true,
              session[kCGSessionLoginDoneKey as String] as? Bool == true,
              (session[kCGSessionUserIDKey as String] as? NSNumber)?.uint32Value == geteuid(),
              session["CGSSessionScreenIsLocked"] as? Bool == true,
              CGDisplayIsAsleep(CGMainDisplayID()) == 0,
              !bridge.hasLockScreenTypingKeyboard else {
            restore()
            return
        }
        guard !offered else { return }
        offered = true
        guard let keyboard, !keyboard.switchControl, !keyboard.enabled else { return }
        activation = .requested
        keyboard.request(true)
        if activation != .idle && keyboard.enabled && !keyboard.switchControl {
            activation = .owned
        }
    }

    private func restore() {
        offered = false
        // An unacknowledged request alone never proves who enabled the setting.
        guard activation == .owned || activation == .acknowledged else { return }
        guard let keyboard, !keyboard.switchControl else {
            activation = .idle
            return
        }
        guard keyboard.enabled else {
            if activation == .owned { activation = .idle }
            return
        }
        activation = .idle
        keyboard.request(false)
    }
}
