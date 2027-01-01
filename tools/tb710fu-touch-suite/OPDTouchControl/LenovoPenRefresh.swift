// SPDX-License-Identifier: BSD-2-Clause-Patent
import AppKit
import CoreGraphics
import Darwin

/// A dock removal can arrive even when the 144 Hz panel sends no pen frames.
/// Proximity is an independent trigger on boards without a confirmed dock.
@MainActor
final class LenovoPenRefresh: NSObject {
    private struct Activity {
        let value: UInt32
        var sequence: UInt32 { value >> 2 }
        var removed: Bool { (value & 3) == 1 }
        // Both 2 and 3 confirm storage. The identity flag is for Bluetooth only.
        var docked: Bool { (value & 2) != 0 }
    }

    private var previous: Activity?
    var onDockChange: (() -> Void)?
    private var loweredDisplay: CGDirectDisplayID?
    private var userOverride = false
    private var timer: Timer?
    private var sleeping = false
    private var screensAsleep = false
    private var inactive = false
    private var locked = false

    func start() {
        let workspace = NSWorkspace.shared.notificationCenter
        for name in [NSWorkspace.willSleepNotification, NSWorkspace.didWakeNotification,
                     NSWorkspace.screensDidSleepNotification, NSWorkspace.screensDidWakeNotification,
                     NSWorkspace.sessionDidResignActiveNotification, NSWorkspace.sessionDidBecomeActiveNotification] {
            workspace.addObserver(self, selector: #selector(workspaceChanged(_:)), name: name, object: nil)
        }
        NotificationCenter.default.addObserver(self, selector: #selector(displayChanged(_:)),
                                               name: NSApplication.didChangeScreenParametersNotification, object: nil)
        locked = !desktopActive
        reconcilePolling()
    }

    func stop() {
        NSWorkspace.shared.notificationCenter.removeObserver(self)
        NotificationCenter.default.removeObserver(self)
        pause()
    }

    func setLocked(_ value: Bool) {
        locked = value
        reconcilePolling()
    }

    @objc private func workspaceChanged(_ note: Notification) {
        switch note.name {
        case NSWorkspace.willSleepNotification: sleeping = true
        case NSWorkspace.didWakeNotification: sleeping = false
        case NSWorkspace.screensDidSleepNotification: screensAsleep = true
        case NSWorkspace.screensDidWakeNotification: screensAsleep = false
        case NSWorkspace.sessionDidResignActiveNotification: inactive = true
        case NSWorkspace.sessionDidBecomeActiveNotification:
            inactive = false
            locked = !desktopActive
        default: return
        }
        reconcilePolling()
    }

    private var desktopActive: Bool {
        guard let session = CGSessionCopyCurrentDictionary() as? [String: Any] else { return false }
        return session[kCGSessionOnConsoleKey as String] as? Bool == true &&
            session["CGSSessionScreenIsLocked"] as? Bool != true
    }

    private func pause() {
        guard let timer else { return }
        timer.invalidate()
        self.timer = nil
        previous = nil
    }

    private func reconcilePolling() {
        guard !sleeping, !screensAsleep, !inactive, !locked else { pause(); return }
        guard timer == nil else { return }
        // The telemetry timer can be off and the rotation timer depends on auto-rotate.
        let poller = Timer(timeInterval: 0.2, target: self, selector: #selector(poll(_:)), userInfo: nil, repeats: true)
        poller.tolerance = 0.04
        timer = poller
        RunLoop.main.add(poller, forMode: .common)
        checkOwnership()
        poll(poller)
    }

    @objc private func poll(_ poller: Timer) {
        guard timer === poller else { return }
        var value: UInt32 = 0
        var size = MemoryLayout<UInt32>.size
        guard sysctlbyname("kern.tb710fu_pen_activity", &value, &size, nil, 0) == 0,
              size == MemoryLayout<UInt32>.size else {
            previous = nil
            return
        }
        let activity = Activity(value: value)
        let last = previous
        previous = activity
        if let last, (activity.removed || activity.docked),
           (activity.value & 3) != (last.value & 3) { onDockChange?() }
        if activity.docked {
            guard last?.docked != true else { return }
            checkOwnership()
            if let display = loweredDisplay, change(display, from: 120, to: 144) {
                loweredDisplay = nil
            }
            userOverride = false
            return
        }
        // Initial reads, wake and failed reads establish a baseline. Unknown → removed
        // alone is not a removal, and lifting the tip never restores the panel.
        guard let last, !userOverride, loweredDisplay == nil,
              activity.sequence != last.sequence || (last.docked && activity.removed) else { return }
        for screen in NSScreen.screens {
            guard let number = screen.deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? NSNumber,
                  isPanel(number.uint32Value) else { continue }
            let display = number.uint32Value
            if change(display, from: 144, to: 120) { loweredDisplay = display }
            break
        }
    }

    private func isPanel(_ display: CGDirectDisplayID) -> Bool {
        // The board's NativeLegacyDisplay publishes LEN / 710F independently
        // of the built-in flag. Never infer the panel from the main screen.
        CGDisplayIsBuiltin(display) != 0 ||
            (CGDisplayVendorNumber(display) == 0x30ae && CGDisplayModelNumber(display) == 0x710f)
    }

    @objc private func displayChanged(_ note: Notification) {
        if timer != nil { checkOwnership() }
    }

    private func checkOwnership() {
        guard let display = loweredDisplay, let current = CGDisplayCopyDisplayMode(display),
              abs(current.refreshRate - 120) >= 0.5 else { return }
        loweredDisplay = nil
        userOverride = true
    }

    private func change(_ display: CGDirectDisplayID, from: Double, to: Double) -> Bool {
        guard desktopActive, isPanel(display), CGDisplayIsInMirrorSet(display) == 0,
              CGDisplayIsAsleep(display) == 0, let current = CGDisplayCopyDisplayMode(display),
              abs(current.refreshRate - from) < 0.5 else { return false }
        // Match the current orientation and scale in both directions, including any
        // rotation or HiDPI change made while writing. Never replay an old mode.
        let options = [kCGDisplayShowDuplicateLowResolutionModes: kCFBooleanTrue as Any] as CFDictionary
        guard let modes = CGDisplayCopyAllDisplayModes(display, options) as? [CGDisplayMode],
              let target = modes.first(where: {
                  $0.width == current.width && $0.height == current.height &&
                  $0.pixelWidth == current.pixelWidth && $0.pixelHeight == current.pixelHeight &&
                  abs($0.refreshRate - to) < 0.5
              }) else { return false }
        var config: CGDisplayConfigRef?
        guard CGBeginDisplayConfiguration(&config) == .success, let config else { return false }
        guard CGConfigureDisplayWithDisplayMode(config, display, target, nil) == .success else {
            CGCancelDisplayConfiguration(config)
            return false
        }
        return CGCompleteDisplayConfiguration(config, .forSession) == .success
    }
}
