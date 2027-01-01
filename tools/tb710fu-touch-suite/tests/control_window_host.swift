// SPDX-License-Identifier: BSD-2-Clause-Patent
// Exercise the shipping controller and SwiftUI hierarchy on an unshown window.
// Do not start the HID bridge, take focus or submit any settings.
import AppKit
import Combine
import SwiftUI

// Fake only the device boundary. Run the shipping lifecycle against lock,
// wake, temporary device loss, permission and settings changes with no HID IO.
@MainActor
private final class PenSessionFixture: TBPenDriver {
    var changed: (() -> Void)?
    var running = false, trusted = true, desktopReady = true, restorePending = false, hasCompanion = false
    var statusText = "笔压与双击已生效", metricText = "落笔 10 次 · 压力峰值 100.0% · 补双击 3 次 · 分开 2 次"
    var starts = 0, stops = 0, updates = 0, clicks = false, strict = false
    func requestPermission() { preconditionFailure("unexpected permission prompt") }
    func begin(clicks: Bool, strict: Bool) -> Bool {
        precondition(!running && trusted && desktopReady && !hasCompanion && !restorePending)
        starts += 1
        running = true
        configure(clicks: clicks, strict: strict)
        return true
    }
    func configure(clicks: Bool, strict: Bool) {
        precondition(running && (clicks || !strict))
        self.clicks = clicks
        self.strict = strict
        updates += 1
        changed?()
    }
    func stop() {
        guard running else { return }
        stops += 1
        running = false
        changed?()
    }
    func pause() { stop() }
    func showPaper() -> Bool { running }
}

@main
struct ControlWindowHost {
    @MainActor private static func checkSecureWatch() {
        let watch = OPDSecureInputWatch()
        var calls = 0
        @MainActor func apply(_ locked: Bool, deferred: Bool = false, started: Bool = true) {
            watch.reconcile(started: started, locked: locked, deferredUnlock: deferred) { calls += 1 }
        }
        apply(false)
        let first = watch.timer!
        first.fire()
        apply(false)
        precondition(watch.timer === first && calls == 1)
        apply(true)
        apply(true)
        precondition(!first.isValid && watch.timer == nil)
        apply(true, deferred: true)
        let retry = watch.timer!
        retry.fire()
        precondition(calls == 2)
        apply(true) // A late lock supersedes the early unlock.
        precondition(!retry.isValid && watch.timer == nil)
        apply(true, deferred: true)
        let confirmed = watch.timer!
        apply(false)
        precondition(watch.timer === confirmed && confirmed.isValid)
        apply(false, started: false)
        apply(true, deferred: true, started: false)
        precondition(!confirmed.isValid && watch.timer == nil)
        print("PASS secure watch: lock, deferred unlock, duplicate edges and stop")
    }

    @MainActor private static func checkAudio(_ telemetry: OPDTelemetryStore,
                                              _ controller: OPDMainWindowController,
                                              _ window: NSWindow) {
        var reads = 0, entries = 0
        let polling = TBOutputRefresh(onForeground: { entries += 1 }) { reads += 1 }
        telemetry.audioOutput.polling = polling // Count requests without calling CoreAudio.
        @MainActor func checkRead(_ expected: Int) {
            let end = Date().addingTimeInterval(0.8)
            while reads < expected && Date() < end {
                RunLoop.main.run(until: Date().addingTimeInterval(0.005))
            }
            precondition(reads == expected && entries == expected, "missing or duplicate foreground refresh")
        }
        let key = Notification(name: NSWindow.didBecomeKeyNotification, object: window)
        controller.windowDidBecomeKey(key)
        polling.appActive = true
        telemetry.setMainWindowSection(.audio)
        telemetry.setMainWindowCovered(false)
        precondition(polling.task == nil) // Retained but hidden.
        telemetry.setMainWindowVisible(true)
        let active = polling.task!
        telemetry.reconcilePolling()
        checkRead(1)
        precondition(!active.isCancelled)
        telemetry.setMainWindowCovered(true)
        precondition(active.isCancelled && polling.task == nil)
        telemetry.setDesktopPaused("lock", true)
        telemetry.setMainWindowCovered(false)
        polling.systemSleeping = true
        telemetry.setDesktopPaused("lock", false)
        precondition(polling.task == nil)
        polling.systemSleeping = false
        checkRead(2)
        controller.windowDidResignKey(Notification(name: NSWindow.didResignKeyNotification, object: window))
        precondition(polling.task == nil)
        polling.appActive = false
        controller.windowDidBecomeKey(key)
        precondition(polling.task == nil)
        polling.appActive = true
        let queued = polling.task!
        telemetry.setMainWindowSection(.touch) // Same telemetry mode, no audio page.
        precondition(queued.isCancelled && polling.task == nil)
        telemetry.setMainWindowSection(.audio)
        checkRead(3)
        telemetry.setMainWindowVisible(false)
        precondition(polling.task == nil)
        print("PASS audio page: foreground refresh, cover, lock, sleep, focus, page change and close")
    }

    @MainActor private static func checkPen() {
        let io = PenSessionFixture()
        let model = TBPenAssistModel(driver: io, defaults: nil)
        model.refresh()
        precondition(io.starts == 0)
        io.trusted = false
        model.follow(pen: true, paused: false)
        precondition(!io.running && !model.allowed)
        io.trusted = true
        io.hasCompanion = true
        model.refresh()
        precondition(!io.running && model.companion)
        io.hasCompanion = false
        io.desktopReady = false
        model.refresh()
        precondition(!io.running)
        io.desktopReady = true
        model.refresh()
        model.refresh()
        precondition(io.starts == 1 && io.clicks && io.strict)
        model.split = false
        precondition(!io.strict && io.clicks)
        model.clicks = false
        model.split = true
        precondition(!io.clicks && !io.strict && io.starts == 1 && io.stops == 0)
        model.clicks = true
        precondition(io.clicks && io.strict)
        model.follow(pen: true, paused: true)
        model.refresh()
        precondition(!io.running && io.stops == 1)
        model.follow(pen: true, paused: false)
        precondition(io.running && io.starts == 2)
        io.stop()
        model.refresh()
        precondition(io.running && io.starts == 3)
        io.trusted = false
        model.refresh()
        precondition(!io.running && io.stops == 3)
        model.follow(pen: false, paused: false)
        io.trusted = true
        model.refresh()
        precondition(!io.running && io.starts == 3)

        model.follow(pen: true, paused: false)
        precondition(io.running && io.starts == 4)
        io.stop() // Driver saw WillSleep first. Its completion scheduled retry.
        model.systemSleepChanged(true)
        model.systemSleepChanged(true)
        io.changed?()
        model.follow(pen: true, paused: false) // A late activation cannot undo sleep.
        model.refresh()
        precondition(!io.running && io.starts == 4)
        model.follow(pen: true, paused: true)
        model.systemSleepChanged(false) // System awake, display still dark.
        precondition(!io.running && io.starts == 4)
        model.follow(pen: true, paused: false)
        model.systemSleepChanged(false)
        precondition(io.running && io.starts == 5 && io.clicks && io.strict)
        model.systemSleepChanged(true) // Power observer arrived before the driver.
        precondition(!io.running)
        model.follow(pen: false, paused: false)
        model.systemSleepChanged(false)
        precondition(!io.running && io.starts == 5)
        print("PASS pen sleep: independent desktop and system pauses, late retry, wake and disabled pen")
        print("PASS OPD pen: signed-in switch, authorization, companion exclusion, pause, recovery and live options")
    }

    @MainActor static func main() {
        let app = NSApplication.shared
        app.setActivationPolicy(.prohibited)
        checkSecureWatch()
        checkPen()
        let store = TouchControlStore()
        let keyboard = OPDKeyboardController(bridge: store.bridge)
        let telemetry = OPDTelemetryStore()
        let controller = OPDMainWindowController(store: store, kbd: keyboard, telemetry: telemetry) { visible in
            precondition(!visible, "offscreen window became visible")
        }
        store.syncFromBridge()
        var invalidations = 0
        let token = store.objectWillChange.sink { invalidations += 1 }
        for _ in 0..<100 { store.syncFromBridge() }
        precondition(invalidations == 0, "identical samples invalidated the view hierarchy")
        token.cancel()

        let sections = OPDControlCenterSection.allCases
        precondition(sections.contains(.pen) && OPDControlCenterSection(rawValue: "pen")?.title == "手写笔")
        let assist = telemetry.penAssist
        precondition(!assist.session.running && !assist.session.restorePending)
        precondition(!assist.session.showPaper(), "paper must not start a filter on its own")
        let window = controller.prepareWindow(section: .overview)
        let count = sections.count * 16
        var worst = 0.0
        for i in 0..<count {
            autoreleasepool {
                let begin = ProcessInfo.processInfo.systemUptime
                let win = controller.prepareWindow(section: sections[i % sections.count])
                precondition(win === window && !win.isVisible)
                let cycle = i / sections.count
                win.appearance = NSAppearance(named: cycle.isMultiple(of: 2) ? .aqua : .darkAqua)
                win.setContentSize(i.isMultiple(of: 3) || cycle.isMultiple(of: 3)
                    ? NSSize(width: 600, height: 480) : NSSize(width: 920, height: 660))
                guard let view = win.contentView else { fatalError("missing window content") }
                view.needsLayout = true
                view.layoutSubtreeIfNeeded()
                RunLoop.main.run(until: Date().addingTimeInterval(0.008))
                view.layoutSubtreeIfNeeded()
                precondition(view.bounds.width >= 590 && view.bounds.height >= 440)
                worst = max(worst, ProcessInfo.processInfo.systemUptime - begin)
            }
        }
        precondition(!window.isVisible)
        precondition(telemetry.audioOutput.polling.task == nil)
        precondition(!assist.session.running, "browsing settings must not attach to input")
        store.onLockScreen = { preconditionFailure("layout invoked a lock action") }
        let sample = OPDCoreTelemetrySample()
        sample.tbPower = true
        sample.dpuRefreshHz = 120
        telemetry.sample = sample
        let menu = OPDPopoverView(store: store, telemetry: telemetry, onDismiss: {},
                                   onOpenMainWindow: { _ in }, onHeightChange: { _ in })
        let row = NSHostingView(rootView: menu.healthAndEntryRow.fixedSize()).fittingSize
        let size = NSHostingView(rootView: menu).fittingSize
        precondition(size.width == 348 && row.width <= size.width - 16 && row.height == 28,
                     "menu row \(row) overflows panel \(size)")

        checkAudio(telemetry, controller, window)
        // A covered window may retain the independent menu bar / torch timer.
        // Resuming one reason must never override another pause.
        telemetry.setMainWindowSection(.power)
        telemetry.setMainWindowCovered(false)
        telemetry.setMainWindowVisible(true)
        precondition(telemetry.bridge.isPolling)
        telemetry.setMainWindowSection(.pen)
        precondition(telemetry.bridge.isPolling)
        telemetry.setMainWindowCovered(true)
        precondition(telemetry.bridge.isPolling == (telemetry.showMenuBarMetrics || telemetry.torch))
        telemetry.setDesktopPaused("lock", true)
        telemetry.setMainWindowCovered(false)
        precondition(!telemetry.bridge.isPolling)
        telemetry.setDesktopPaused("session", true)
        telemetry.setDesktopPaused("lock", false)
        precondition(!telemetry.bridge.isPolling)
        telemetry.setDesktopPaused("display", true)
        telemetry.setDesktopPaused("session", false)
        precondition(!telemetry.bridge.isPolling)
        telemetry.setDesktopPaused("display", false)
        precondition(telemetry.bridge.isPolling)
        telemetry.setMainWindowVisible(false)
        telemetry.stop()
        precondition(!telemetry.bridge.isPolling)
        print("menu: row=\(row) panel=\(size) pause=ok")
        print("control window: sections=\(sections.count) layouts=\(count) unchanged_publishes=\(invalidations) max_ms=\(Int(worst * 1000))")
    }
}
