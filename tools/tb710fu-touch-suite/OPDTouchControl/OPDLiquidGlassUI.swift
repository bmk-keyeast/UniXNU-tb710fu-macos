// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPDLiquidGlassUI — Native macOS 27 Liquid Glass Host App,
// Floating Clear-Glass Capsule HUD, Slim Menu Bar Hardware Popover (OPDPopoverView),
// Standalone Control Center Window (OPDMainWindow), and ControlWidget Sync.

import AppKit
import Combine
import Foundation
import SwiftUI

/// A mirror follower has no separate NSScreen. Its mirroring primary owns
/// the common desktop even though rotation still targets the physical panel.
@MainActor
func opdBuiltinNSScreen(displayID: CGDirectDisplayID = OPDPanelDisplayID()) -> NSScreen? {
    guard displayID != kCGNullDirectDisplay else { return nil }
    let mirror = CGDisplayMirrorsDisplay(displayID)
    func screen(for id: CGDirectDisplayID) -> NSScreen? {
        NSScreen.screens.first { screen in
            (screen.deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? NSNumber)?.uint32Value == id
        }
    }
    return screen(for: displayID) ?? (mirror == kCGNullDirectDisplay ? nil : screen(for: mirror))
}

let kCCBlue = Color(red: 0.04, green: 0.52, blue: 1.0)
// Matches macOS 27 ControlCenter.app dark crystal-clear Liquid Glass.
let kCCGlassTint = Color.black.opacity(0.24)

// -----------------------------------------------------------------------------
// Observable ViewModel backed by OPDTouchBridge (IOKit HID + macOS Trackpad Sync)
// -----------------------------------------------------------------------------
@MainActor
final class TouchControlStore: ObservableObject {
    let bridge = OPDTouchBridge()

    @Published var mode: UInt32 = 1
    @Published var modeSeq: UInt32 = 0
    @Published var hidConnected: Bool = false
    @Published var hasExternalHardwareKeyboard: Bool = false
    let unlockStore = OPDUnlockSettingsStore()

    @Published var trackingScale: Double = 0.875
    @Published var gainMultiplier: Double = 0.94
    @Published var scrollScale: Double = 0.45
    @Published var scrollStepPx: Int32 = 22

    @Published var naturalScroll: Bool = true
    @Published var tapToClick: Bool = true
    @Published var twoFingerRightClick: Bool = true
    @Published var tapDrag: Bool = true
    @Published var inertiaScroll: Bool = true
    @Published var threeFingerVert: Bool = true
    @Published var threeFingerHoriz: Bool = true
    @Published var fourFingerToggle: Bool = true
    @Published var edgeFilter: Bool = true
    @Published var threeFingerDrag: Bool = false
    @Published var threeFingerLookup: Bool = true
    @Published var twoFingerPinch: Bool = true
    @Published var dragLock: Bool = false
    @Published var cornerSecondaryClick: UInt8 = 0
    @Published var swipeNav: Bool = true
    @Published var fourFingerVert: Bool = true
    @Published var fourFingerHoriz: Bool = true
    @Published var rightEdgeNotif: Bool = true
    @Published var showDesktopPinch: Bool = true
    @Published var smartZoom: Bool = true
    @Published var fourFingerSingleTapToggle: Bool = false

    @Published var displayRotationDeg: Int32 = 0
    @Published var autoRotateEnable: Bool = true
    @Published var rotationLocked: Bool = false
    @Published var dynamicVolumeKeys: Bool = true
    @Published var rotationAnimation: Bool = true
    @Published var autoResizeWindowOnRotation: Bool = {
        let ud = UserDefaults.standard
        if ud.object(forKey: "AutoResizeWindowOnRotation") != nil {
            return ud.bool(forKey: "AutoResizeWindowOnRotation")
        }
        return true
    }() {
        didSet {
            onAutoResizeWindowChanged?(autoResizeWindowOnRotation)
        }
    }

    var onModeHUD: ((UInt32) -> Void)?
    var onOrientationHUD: ((Int32, Bool, Bool) -> Void)?
    var onRotationWillChange: ((Int32, @escaping () -> Bool, @escaping () -> Void) -> Void)?
    var onAutoResizeWindowChanged: ((Bool) -> Void)?
    var onStatusBarUpdate: ((UInt32) -> Void)?
    var onTogglePanel: ((String?) -> Void)?
    var onToggleKeyboard: (() -> Void)?
    var onExternalKeyboardChanged: ((Bool) -> Void)?
    var onLockScreen: (() -> Void)?
    var onControlAction: ((String, String) -> Void)?
    var onBridgeStateSynced: (() -> Void)?

    func start() {
        bridge.onStateChanged = { [weak self] in
            Task { @MainActor in self?.syncFromBridge() }
        }
        bridge.onModeSwitched = { [weak self] newMode in
            Task { @MainActor in
                guard let self, self.bridge.mode == newMode else { return }
                self.syncFromBridge()
                self.onModeHUD?(newMode)
            }
        }
        bridge.onTogglePanelRequested = { [weak self] in
            Task { @MainActor in self?.onTogglePanel?(nil) }
        }
        bridge.onToggleKeyboardRequested = { [weak self] in
            Task { @MainActor in self?.onToggleKeyboard?() }
        }
        bridge.onLockScreenRequested = { [weak self] in
            Task { @MainActor in self?.onLockScreen?() }
        }
        bridge.onExternalKeyboardChanged = { [weak self] connected in
            Task { @MainActor in
                self?.hasExternalHardwareKeyboard = connected
                self?.onExternalKeyboardChanged?(connected)
            }
        }
        bridge.onOrientationHUD = { [weak self] deg, locked, lockOnly in
            Task { @MainActor in
                // Both rotation and lock already publish onStateChanged.
                self?.onOrientationHUD?(deg, locked, lockOnly)
            }
        }
        bridge.onRotationWillChange = { [weak self] targetDeg, commit, finish in
            Task { @MainActor in
                if let handler = self?.onRotationWillChange {
                    handler(targetDeg, commit, finish)
                } else {
                    _ = commit()
                    finish()
                }
            }
        }
        bridge.onControlAction = { [weak self] action, value in
            Task { @MainActor in
                self?.syncFromBridge()
                self?.onControlAction?(action, value)
            }
        }
        bridge.start()
        syncFromBridge()
    }

    func stop() {
        bridge.stop()
    }

    // A single bridge notification used to publish every property, even for
    // a single orientation change. Keep the existing downstream callbacks.
    private func update<T: Equatable>(_ key: ReferenceWritableKeyPath<TouchControlStore, T>, _ value: T) {
        if self[keyPath: key] != value { self[keyPath: key] = value }
    }

    func syncFromBridge() {
        update(\.mode, bridge.mode)
        update(\.modeSeq, bridge.modeSeq)
        update(\.hidConnected, bridge.hidConnected)
        update(\.hasExternalHardwareKeyboard, bridge.hasExternalHardwareKeyboard)
        update(\.trackingScale, bridge.trackingScale)
        update(\.gainMultiplier, bridge.gainMultiplier)
        update(\.scrollScale, bridge.scrollScale)
        update(\.scrollStepPx, bridge.scrollStepPx)
        update(\.naturalScroll, bridge.naturalScroll)
        update(\.tapToClick, bridge.tapToClick)
        update(\.twoFingerRightClick, bridge.twoFingerRightClick)
        update(\.tapDrag, bridge.tapDrag)
        update(\.inertiaScroll, bridge.inertiaScroll)
        update(\.threeFingerVert, bridge.threeFingerVert)
        update(\.threeFingerHoriz, bridge.threeFingerHoriz)
        update(\.fourFingerToggle, bridge.fourFingerToggle)
        update(\.edgeFilter, bridge.edgeFilter)
        update(\.threeFingerDrag, bridge.threeFingerDrag)
        update(\.threeFingerLookup, bridge.threeFingerLookup)
        update(\.twoFingerPinch, bridge.twoFingerPinch)
        update(\.dragLock, bridge.dragLock)
        update(\.cornerSecondaryClick, bridge.cornerSecondaryClick)
        update(\.swipeNav, bridge.swipeNav)
        update(\.fourFingerVert, bridge.fourFingerVert)
        update(\.fourFingerHoriz, bridge.fourFingerHoriz)
        update(\.rightEdgeNotif, bridge.rightEdgeNotif)
        update(\.showDesktopPinch, bridge.showDesktopPinch)
        update(\.smartZoom, bridge.smartZoom)
        update(\.fourFingerSingleTapToggle, bridge.fourFingerSingleTapToggle)
        update(\.displayRotationDeg, bridge.displayRotationDeg)
        update(\.autoRotateEnable, bridge.autoRotateEnable)
        update(\.rotationLocked, bridge.rotationLocked)
        update(\.dynamicVolumeKeys, bridge.dynamicVolumeKeys)
        update(\.rotationAnimation, bridge.rotationAnimation)
        onStatusBarUpdate?(mode)
        onBridgeStateSynced?()
    }

    func selectMode(_ m: UInt32) {
        bridge.setTouchMode(m)
        withAnimation(.snappy(duration: 0.24)) { mode = bridge.mode }
    }

    var fourFingerHint: String? {
        guard hidConnected && fourFingerToggle else { return nil }
        let gesture = fourFingerSingleTapToggle ? "四指轻点" : "四指双击"
        return gesture + (mode == 4 ? "切到直触" : "切到触控板")
    }

    func toggleMode() {
        bridge.toggleTouchTrackpadMode()
    }

    func openNativeTrackpadSettings() {
        if let url = URL(string: "x-apple.systempreferences:com.apple.Trackpad-Settings.extension") {
            NSWorkspace.shared.open(url)
        }
    }

    func openAccessibilitySettings() {
        if let url = URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility") {
            NSWorkspace.shared.open(url)
        }
    }

    func confirmAndReboot(toGbl: Bool) {
        let alert = NSAlert()
        alert.alertStyle = .warning
        if toGbl {
            alert.messageText = "重启到 GBL Fastboot？"
            alert.informativeText = "将同步磁盘缓存并写入一次性 GBL 标记（sdam@7148 = 0x3d），随后重启进入 GBL Fastboot。下次正常重启会自动恢复默认系统。"
            alert.addButton(withTitle: "重启到 GBL")
        } else {
            alert.messageText = "重启到原厂 Android？"
            alert.informativeText = "将同步磁盘缓存并重启平板进入当前默认系统（开机时按住「音量上键」可打开 Boot Menu 切换原厂 Android / macOS 27.3）。"
            alert.addButton(withTitle: "立即重启")
        }
        alert.addButton(withTitle: "取消")
        NSApp.activate(ignoringOtherApps: true)
        guard alert.runModal() == .alertFirstButtonReturn else { return }

        let targetVal: Int32 = toGbl ? 1 : 2
        DispatchQueue.global(qos: .userInitiated).async {
            Darwin.sync()
            usleep(250_000)
            var v = targetVal
            let rc = sysctlbyname("kern.opd2515_reboot_gbl", nil, nil, &v, MemoryLayout<Int32>.size)
            if rc != 0 {
                let err = errno
                DispatchQueue.main.async {
                    let fail = NSAlert()
                    fail.alertStyle = .critical
                    fail.messageText = "触发重启失败"
                    fail.informativeText = "sysctl kern.opd2515_reboot_gbl=\(targetVal) 返回 errno=\(err)"
                    fail.runModal()
                }
            }
        }
    }
}

// -----------------------------------------------------------------------------
// Floating Clear Liquid Glass Capsule HUD (ZERO Square Corner Lines!)
// -----------------------------------------------------------------------------
struct OPDHUDContent {
    let icon: String
    let title: String
    let subtitle: String

    static func touchMode(_ mode: UInt32, hint: String? = nil) -> OPDHUDContent {
        let suffix = hint.map { " · " + $0 } ?? ""
        switch mode {
        case 2:
            return .init(icon: "cursorarrow", title: "绝对鼠标", subtitle: "触点定位" + suffix)
        case 3:
            return .init(icon: "square.on.square", title: "直触与鼠标双报", subtitle: "调试模式" + suffix)
        case 4:
            return .init(icon: "rectangle.and.hand.point.up.left.filled", title: "虚拟触控板", subtitle: "单指移动 · 双指滚动" + suffix)
        default:
            return .init(icon: "hand.point.up.left.fill", title: "直触模式", subtitle: "原生多点触控" + suffix)
        }
    }
}

@available(macOS 26.0, *)
struct OPDGlassHUDView: View {
    let content: OPDHUDContent
    var pen: TBPenBanner? = nil

    var body: some View {
        if let pen {
            TBPenHUD(banner: pen).id(pen.attached)
        } else {
            systemNotice
        }
    }

    private var systemNotice: some View {
        HStack(spacing: 12) {
            ZStack {
                Circle()
                    .fill(Color.white)
                    .frame(width: 40, height: 40)
                Image(systemName: content.icon)
                    .font(.system(size: 18, weight: .semibold))
                    .foregroundStyle(kCCBlue)
            }
            VStack(alignment: .leading, spacing: 2) {
                Text(content.title)
                    .font(.system(size: 15, weight: .semibold))
                    .foregroundStyle(.white)
                    .shadow(color: .black.opacity(0.28), radius: 2, y: 0.5)
                Text(content.subtitle)
                    .font(.system(size: 11, weight: .medium))
                    .foregroundStyle(.white.opacity(0.86))
                    .shadow(color: .black.opacity(0.24), radius: 2, y: 0.5)
                    .lineLimit(1)
            }
            Spacer(minLength: 4)
        }
        .padding(.leading, 12)
        .padding(.trailing, 20)
        .frame(width: 304, height: 64)
        .glassEffect(.clear.tint(kCCGlassTint), in: .capsule)
        .padding(8)
        .environment(\.colorScheme, .dark)
    }
}

@available(macOS 26.0, *)
@MainActor
final class OPDGlassHUDController {
    private let panel: NSPanel
    private let hosting: NSHostingView<OPDGlassHUDView>
    private var hideTimer: Timer?
    private var showingPen: Bool?
    private var presentation: UInt64 = 0

    init() {
        let rect = NSRect(x: 0, y: 0, width: 320, height: 80)
        panel = NSPanel(
            contentRect: rect,
            styleMask: [.borderless, .nonactivatingPanel],
            backing: .buffered,
            defer: false
        )
        panel.isOpaque = false
        panel.backgroundColor = .clear
        panel.appearance = NSAppearance(named: .darkAqua)
        panel.hasShadow = false
        panel.ignoresMouseEvents = true
        panel.level = NSWindow.Level(rawValue: NSWindow.Level.statusBar.rawValue + 3)
        panel.collectionBehavior = [.canJoinAllSpaces, .transient, .fullScreenAuxiliary, .ignoresCycle]

        let initContent = OPDHUDContent(icon: "hand.point.up.left.fill", title: "直触模式", subtitle: "原生多点触控")
        hosting = NSHostingView(rootView: OPDGlassHUDView(content: initContent))
        hosting.sizingOptions = []
        hosting.frame = rect
        hosting.wantsLayer = true
        hosting.layer?.backgroundColor = NSColor.clear.cgColor
        panel.contentView = hosting
    }

    func show(mode: UInt32, hint: String?) {
        show(content: .touchMode(mode, hint: hint))
    }

    func showOrientation(deg: Int32, locked: Bool, lockToggleOnly: Bool) {
        let label: String
        switch deg {
        case 90:  label = "竖屏（90°）"
        case 180: label = "倒置横屏（180°）"
        case 270: label = "反向竖屏（270°）"
        default:  label = "横屏（0°）"
        }
        let c: OPDHUDContent
        if lockToggleOnly {
            c = OPDHUDContent(
                icon: locked ? "lock.rotation" : "lock.open.rotation",
                title: locked ? "方向已锁定" : "方向锁定已关闭",
                subtitle: locked ? "保持当前 \(label)" : "已恢复随重力自动旋转"
            )
        } else {
            c = OPDHUDContent(
                icon: "rectangle.portrait.rotate",
                title: "已旋转至 \(label)",
                subtitle: locked ? "方向已锁定 · 音量键已同步" : "自动旋转开启 · 触控与音量已对齐"
            )
        }
        show(content: c)
    }

    func updatePen(_ pen: TBPenBanner?) {
        if let pen {
            show(content: .init(icon: "pencil.tip", title: pen.title, subtitle: pen.subtitle), pen: pen)
        } else if showingPen != nil {
            presentation &+= 1
            showingPen = nil
            hideTimer?.invalidate()
            hideTimer = nil
            panel.orderOut(nil)
        }
    }

    func show(content: OPDHUDContent, pen: TBPenBanner? = nil) {
        let updating = pen != nil && showingPen == pen?.attached && panel.isVisible
        showingPen = pen?.attached
        presentation &+= 1
        let current = presentation
        hideTimer?.invalidate()
        hideTimer = nil
        hosting.rootView = OPDGlassHUDView(content: content, pen: pen)
        if let scr = opdBuiltinNSScreen() {
            let vf = scr.visibleFrame
            let y = pen == nil ? vf.minY + 38 : vf.maxY - panel.frame.height - 6
            panel.setFrameOrigin(NSPoint(x: round(vf.midX - panel.frame.width * 0.5), y: round(y)))
        }
        if !updating { panel.alphaValue = 0 }
        panel.orderFrontRegardless()
        NSAnimationContext.runAnimationGroup { ctx in
            ctx.duration = 0.16
            ctx.timingFunction = CAMediaTimingFunction(name: .easeOut)
            panel.animator().alphaValue = 1.0
        }
        hideTimer = Timer.scheduledTimer(withTimeInterval: pen == nil ? 1.45 : 2.4, repeats: false) { [weak self] _ in
            Task { @MainActor [weak self] in
                guard let self, self.presentation == current else { return }
                NSAnimationContext.runAnimationGroup({ ctx in
                    ctx.duration = 0.28
                    ctx.timingFunction = CAMediaTimingFunction(name: .easeIn)
                    self.panel.animator().alphaValue = 0.0
                }, completionHandler: { [weak self] in
                    Task { @MainActor [weak self] in
                        if let self, self.presentation == current, self.panel.alphaValue < 0.05 {
                            self.showingPen = nil
                            self.panel.orderOut(nil)
                        }
                    }
                })
            }
        }
    }
}

// -----------------------------------------------------------------------------
// AppKit Completely Transparent Floating Popover Panel (ZERO Outer Box!)
// -----------------------------------------------------------------------------
@available(macOS 26.0, *)
final class KeyableGlassPanel: NSPanel {
    override var canBecomeKey: Bool { true }
    override var canBecomeMain: Bool { false }
}

@available(macOS 26.0, *)
@MainActor
final class OPDGlassPanelController {
    private let panel: KeyableGlassPanel
    private let hosting: NSHostingView<OPDPopoverView>
    private var globalMonitor: Any?
    private var localMonitor: Any?
    private weak var anchorButton: NSStatusBarButton?
    private var measuredHeight: CGFloat = 282
    private let onVisibilityChanged: (Bool) -> Void

    var isVisible: Bool { panel.isVisible }

    init(store: TouchControlStore,
         telemetry: OPDTelemetryStore,
         onOpenMainWindow: @escaping (OPDControlCenterSection) -> Void,
         onDismiss: @escaping () -> Void,
         onVisibilityChanged: @escaping (Bool) -> Void) {
        self.onVisibilityChanged = onVisibilityChanged
        let initRect = NSRect(x: 0, y: 0, width: 348, height: 282)
        panel = KeyableGlassPanel(
            contentRect: initRect,
            styleMask: [.borderless, .nonactivatingPanel],
            backing: .buffered,
            defer: false
        )
        panel.isOpaque = false
        panel.backgroundColor = .clear
        panel.appearance = NSAppearance(named: .darkAqua)
        panel.hasShadow = false
        panel.level = NSWindow.Level(rawValue: Int(CGWindowLevelForKey(.assistiveTechHighWindow)) + 1)
        panel.collectionBehavior = [.canJoinAllSpaces, .transient, .fullScreenAuxiliary, .ignoresCycle]

        var onHeight: ((CGFloat) -> Void)?
        let root = OPDPopoverView(
            store: store,
            telemetry: telemetry,
            onDismiss: onDismiss,
            onOpenMainWindow: onOpenMainWindow,
            onHeightChange: { h in onHeight?(h) }
        )
        hosting = NSHostingView(rootView: root)
        hosting.sizingOptions = []
        hosting.wantsLayer = true
        hosting.layer?.backgroundColor = NSColor.clear.cgColor
        panel.contentView = hosting

        onHeight = { [weak self] newH in
            Task { @MainActor [weak self] in
                guard let self, newH > 120 else { return }
                let targetH = ceil(newH)
                if abs(targetH - self.measuredHeight) >= 1 {
                    self.measuredHeight = targetH
                    self.relayout()
                }
            }
        }
    }

    func show(relativeTo button: NSStatusBarButton?) {
        anchorButton = button
        relayout()
        panel.alphaValue = 0
        panel.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps: true)
        onVisibilityChanged(true)
        NSAnimationContext.runAnimationGroup { ctx in
            ctx.duration = 0.16
            ctx.timingFunction = CAMediaTimingFunction(name: .easeOut)
            panel.animator().alphaValue = 1.0
        }
        installDismissMonitors()
    }

    func hide() {
        removeDismissMonitors()
        onVisibilityChanged(false)
        guard panel.isVisible else { return }
        NSAnimationContext.runAnimationGroup({ ctx in
            ctx.duration = 0.12
            panel.animator().alphaValue = 0.0
        }, completionHandler: { [weak self] in
            Task { @MainActor [weak self] in
                self?.panel.orderOut(nil)
                self?.anchorButton?.highlight(false)
            }
        })
    }

    private func relayout() {
        let w: CGFloat = 348
        let scr = anchorButton?.window?.screen ?? NSScreen.main ?? NSScreen.screens.first
        let maxH: CGFloat = scr.map { $0.visibleFrame.height - 16 } ?? 640
        let h: CGFloat = min(max(measuredHeight, 220), maxH)

        var x: CGFloat = 200
        var y: CGFloat = 300
        if let scr {
            let vf = scr.visibleFrame
            x = min(max(vf.maxX - w - 6, vf.minX + 6), vf.maxX - w - 6)
            y = max(vf.maxY - h - 4, vf.minY + 10)
        }
        panel.setFrame(NSRect(x: round(x), y: round(y), width: w, height: h), display: true)
        hosting.frame = NSRect(x: 0, y: 0, width: w, height: h)
    }

    private func installDismissMonitors() {
        removeDismissMonitors()
        globalMonitor = NSEvent.addGlobalMonitorForEvents(matching: [.leftMouseDown, .rightMouseDown]) { [weak self] _ in
            Task { @MainActor [weak self] in self?.hide() }
        }
        localMonitor = NSEvent.addLocalMonitorForEvents(matching: [.keyDown]) { [weak self] ev in
            if ev.keyCode == 53 { self?.hide(); return nil }
            return ev
        }
    }

    private func removeDismissMonitors() {
        if let m = globalMonitor { NSEvent.removeMonitor(m); globalMonitor = nil }
        if let m = localMonitor  { NSEvent.removeMonitor(m); localMonitor = nil }
    }
}

// -----------------------------------------------------------------------------
// AppDelegate + Entry Point
// -----------------------------------------------------------------------------
@available(macOS 26.0, *)
@MainActor
final class OPDTouchAppDelegate: NSObject, NSApplicationDelegate {
    private let store = TouchControlStore()
    private let telemetry = OPDTelemetryStore()
    private var kbdController: OPDKeyboardController?
    private var focusMonitor: OPDFocusMonitor?
    private var statusItem: NSStatusItem?
    private var lastStatusPresentation: (mode: UInt32, hid: Bool, metrics: String)?
    private var keyboardStatusItem: NSStatusItem?
    private var hudController: OPDGlassHUDController?
    private var panelController: OPDGlassPanelController?
    private var mainWindowController: OPDMainWindowController?
    private var transitionController: OPDRotationTransitionController?
    private var windowAdapter: OPDRotationWindowAdapter?
    private var lockKeyMonitor: Any?
    private var sessionActiveObserver: NSObjectProtocol?
    private var sessionInactiveObserver: NSObjectProtocol?
    private var screenSleepObserver: NSObjectProtocol?
    private var screenWakeObserver: NSObjectProtocol?
    private var powerObservers: [NSObjectProtocol] = []
    private var lockKeyboard: OPDLockKeyboard?
    private var penRefresh: LenovoPenRefresh?

    private static var isLoginWindowSession: Bool {
        geteuid() < 500
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        if Self.isLoginWindowSession {
            // The unlock plugin owns its PIN, pattern and password controls.
            // Never attach an automatic desktop focus watcher to LoginWindow.
            // Only an explicit keyboard toggle may instantiate this fallback.
            store.onToggleKeyboard = { [weak self] in
                guard let self else { return }
                if self.kbdController == nil {
                    let keyboard = OPDKeyboardController(bridge: self.store.bridge)
                    self.kbdController = keyboard
                    keyboard.start()
                }
                self.kbdController?.toggle()
            }
            store.start()
            return
        }

        let kbd = OPDKeyboardController(bridge: store.bridge)
        let focus = OPDFocusMonitor(keyboard: kbd, bridge: store.bridge)
        kbd.focusMonitor = focus
        kbdController = kbd
        focusMonitor = focus
        kbd.onManualDismiss = { [weak focus] in focus?.noteManualDismiss() }
        kbd.onLockPreset = { [weak self, weak focus] in
            // A synthetic shortcut would request the native lock first and
            // wait for a second notification before showing the login UI.
            guard let lock = self?.store.onLockScreen,
                  focus?.isSessionScreenLocked() == false,
                  OPDUnlockDaemonClient.canRequestDirectLock else { return false }
            lock()
            return true
        }
        kbd.onAutoPopupSettingChanged = { [weak focus] _ in focus?.refreshSettingAndTrust() }

        // Import only the old per-user choices, never transient torch requests.
        let prefs = UserDefaults.standard
        if !prefs.bool(forKey: "TBControlsMigrated") {
            let legacy = "/Users/Shared/tb710fu_controls/"
            for (file, key) in [("autorotate", "AutoRotateEnable"), ("nosleep", "TBKeepAwake"),
                                ("dtw", "TB.doubleTap"), ("pen", "TB.pen")] {
                // Never let a stale shared setting override a preference the
                // signed-in user has already chosen, including an explicit false.
                guard prefs.object(forKey: key) == nil else { continue }
                if let raw = try? String(contentsOfFile: legacy + file, encoding: .utf8)
                    .trimmingCharacters(in: .whitespacesAndNewlines), raw == "0" || raw == "1" {
                    prefs.set(raw == "1", forKey: key)
                }
            }
            prefs.set(true, forKey: "TBControlsMigrated")
        }
        OPDUnlockDaemonClient.primeCacheAsync()
        focus.onScreenLockedDetected = { [weak self] in
            self?.transitionController?.dismiss()
            self?.penRefresh?.setLocked(true)
            self?.telemetry.setDesktopPaused("lock", true)
            self?.redirectNativeLockToOPDUnlock(source: "secure_watch")
            self?.lockKeyboard?.reconcile()
        }
        kbd.onVisibilityChanged = { [weak self] _ in
            Task { @MainActor [weak self] in
                self?.syncControlWidgets()
                self?.updateKeyboardStatusItem()
            }
        }

        hudController = OPDGlassHUDController()
        telemetry.onPenNotice = { [weak self] in self?.hudController?.updatePen($0) }
        transitionController = OPDRotationTransitionController()
        let adapter = OPDRotationWindowAdapter()
        adapter.isEnabled = store.autoResizeWindowOnRotation
        windowAdapter = adapter
        mainWindowController = OPDMainWindowController(store: store, kbd: kbd, telemetry: telemetry) { [weak self] vis in
            self?.telemetry.setMainWindowVisible(vis)
            self?.updateActivationPolicy(windowVisible: vis)
        }
        adapter.localMainWindowProvider = { [weak self] in self?.mainWindowController?.currentWindow }
        store.onAutoResizeWindowChanged = { [weak adapter] enabled in
            adapter?.isEnabled = enabled
        }
        store.bridge.onBeforeDisplayRotation = { [weak adapter] _, animated in
            if Thread.isMainThread {
                MainActor.assumeIsolated {
                    adapter?.capturePreRotationSnapshot(animated: animated)
                }
            } else {
                Task { @MainActor [weak adapter] in
                    adapter?.capturePreRotationSnapshot(animated: animated)
                }
            }
        }
        panelController = OPDGlassPanelController(
            store: store,
            telemetry: telemetry,
            onOpenMainWindow: { [weak self] sec in self?.mainWindowController?.show(section: sec) },
            onDismiss: { [weak self] in self?.panelController?.hide() },
            onVisibilityChanged: { [weak self] vis in self?.telemetry.setPopoverVisible(vis) }
        )
        setupStatusItem()
        setupKeyboardStatusItem()

        telemetry.onMenuBarMetricsChanged = { [weak self] _ in
            guard let self else { return }
            self.updateStatusIcon(mode: self.store.mode)
        }
        telemetry.onControlSwitchesChanged = { [weak self] in
            self?.syncControlWidgets()
        }

        store.onModeHUD = { [weak self] mode in
            guard let self else { return }
            self.hudController?.show(mode: mode, hint: self.store.fourFingerHint)
        }
        store.onOrientationHUD = { [weak self] deg, locked, lockOnly in
            guard let self else { return }
            self.hudController?.showOrientation(deg: deg, locked: locked, lockToggleOnly: lockOnly)
        }
        store.onRotationWillChange = { [weak self, weak adapter] target, commit, finish in
            guard let self, let tc = self.transitionController else { _ = commit(); finish(); return }
            self.panelController?.hide()
            tc.performTransition(displayID: OPDPanelDisplayID(), targetDegrees: Int(target),
                                 screen: { id in
                guard id == OPDPanelDisplayID(), CGDisplayIsAsleep(id) == 0,
                      CGDisplayIsInMirrorSet(id) == 0 else { return nil }
                return opdBuiltinNSScreen(displayID: id)
            }, commit: { [weak adapter] in
                adapter?.sealPreRotationSnapshot()
                return commit()
            }, finish: finish)
        }
        store.onStatusBarUpdate = { [weak self] mode in
            self?.updateStatusIcon(mode: mode)
        }
        store.onBridgeStateSynced = { [weak self] in
            self?.syncControlWidgets()
        }
        store.onTogglePanel = { [weak self] _ in self?.togglePanel() }
        store.onToggleKeyboard = { [weak self] in self?.kbdController?.toggle() }
        store.onLockScreen = { [weak self] in
            self?.panelController?.hide()
            self?.kbdController?.hide(animated: false, manual: false)
            OPDUnlockDaemonClient.triggerLockScreen()
        }
        store.onExternalKeyboardChanged = { [weak self] connected in
            guard let self, let kbd = self.kbdController else { return }
            kbd.notifyExternalKeyboardChanged(connected)
            self.updateKeyboardStatusItem()
            if connected && kbd.silenceOnExternalKeyboard && kbd.isVisible {
                kbd.hide(animated: true, manual: false)
            }
        }
        store.onControlAction = { [weak self] action, value in
            guard let self else { return }
            switch action {
            case "keyboard":
                let want = (value == "1")
                if want != (self.kbdController?.isVisible ?? false) {
                    self.kbdController?.toggle()
                }
            case "als_enable":
                self.telemetry.setAlsEnable(value == "1")
            case "torch", "doubleTap", "pen":
                self.telemetry.setAccessory(action, value == "1")
            case "keepAwake":
                self.telemetry.setHallEnable(value != "1")
            default:
                break
            }
            self.syncControlWidgets()
        }

        let dnc = DistributedNotificationCenter.default()
        dnc.addObserver(forName: Notification.Name("org.unixnu.opdtouch.OpenWindow"), object: nil, queue: .main) { [weak self] note in
            let raw = (note.object as? String) ?? "overview"
            let sec = OPDControlCenterSection(rawValue: raw) ?? .overview
            Task { @MainActor [weak self] in
                self?.panelController?.hide()
                self?.mainWindowController?.show(section: sec)
            }
        }
        dnc.addObserver(forName: Notification.Name("org.unixnu.opdtouch.HidePanel"), object: nil, queue: .main) { [weak self] _ in
            Task { @MainActor [weak self] in
                self?.panelController?.hide()
                self?.statusItem?.button?.highlight(false)
            }
        }
        // Use .deliverImmediately (NOT default .coalesce) so distnoted never holds
        // com.apple.screenIsLocked until the user wakes/taps the native lock screen!
        dnc.addObserver(
            self,
            selector: #selector(handleScreenIsLockedNotification(_:)),
            name: Notification.Name("com.apple.screenIsLocked"),
            object: nil,
            suspensionBehavior: .deliverImmediately
        )
        dnc.addObserver(
            self,
            selector: #selector(handleScreenIsUnlockedNotification(_:)),
            name: Notification.Name("com.apple.screenIsUnlocked"),
            object: nil,
            suspensionBehavior: .deliverImmediately
        )
        let wsnc = NSWorkspace.shared.notificationCenter
        // Do not use setDesktopPaused for system power messages. A display
        // or console edge owns the existing BLE session and battery policy.
        for (name, sleeping) in [(NSWorkspace.willSleepNotification, true),
                                 (NSWorkspace.didWakeNotification, false)] {
            powerObservers.append(wsnc.addObserver(forName: name, object: nil, queue: .main) { [weak self] _ in
                if sleeping {
                    OPDUnlockDaemonClient.noteSystemWillSleep()
                } else {
                    OPDAudioIdleService.requestRelease()
                    OPDUnlockDaemonClient.noteSystemDidWake()
                }
                MainActor.assumeIsolated {
                    self?.telemetry.penAssist.systemSleepChanged(sleeping)
                    self?.telemetry.audioOutput.polling.systemSleeping = sleeping
                }
            })
        }
        sessionActiveObserver = wsnc.addObserver(
            forName: NSWorkspace.sessionDidBecomeActiveNotification,
            object: nil,
            queue: .main
        ) { [weak self] _ in
            OPDAudioIdleService.requestRelease()
            MainActor.assumeIsolated {
                self?.focusMonitor?.desktopSessionBecameActive()
                if self?.focusMonitor?.isSessionScreenLocked() == false {
                    self?.kbdController?.desktopAudioRestored()
                    self?.penRefresh?.setLocked(false)
                    self?.telemetry.setDesktopPaused("lock", false)
                }
            }
            OPDUnlockDaemonClient.resetLockSwitchLatch(source: "session_active")
        }
        sessionInactiveObserver = wsnc.addObserver(
            forName: NSWorkspace.sessionDidResignActiveNotification, object: nil, queue: .main
        ) { [weak self] _ in
            OPDUnlockDaemonClient.noteSessionResigned()
            MainActor.assumeIsolated {
                self?.focusMonitor?.desktopSessionResigned()
                self?.transitionController?.dismiss()
                self?.kbdController?.hide(animated: false, manual: false)
            }
        }
        screenSleepObserver = wsnc.addObserver(
            forName: NSWorkspace.screensDidSleepNotification,
            object: nil,
            queue: .main
        ) { [weak self] _ in
            MainActor.assumeIsolated {
                self?.transitionController?.dismiss()
            }
            OPDUnlockDaemonClient.noteDisplayDidSleep()
        }
        screenWakeObserver = wsnc.addObserver(
            forName: NSWorkspace.screensDidWakeNotification,
            object: nil,
            queue: .main
        ) { _ in
            OPDAudioIdleService.requestRelease()
            OPDUnlockDaemonClient.noteDisplayDidWake()
        }
        // Start checking at Ctrl+Cmd+Q. The system lock still needs to be confirmed.
        lockKeyMonitor = NSEvent.addGlobalMonitorForEvents(matching: [.keyDown]) { [weak self] ev in
            let flags = ev.modifierFlags.intersection(.deviceIndependentFlagsMask)
            if ev.keyCode == 12 && flags == [.control, .command] {
                Task { @MainActor [weak self] in
                    self?.redirectNativeLockToOPDUnlock(source: "ctrl_cmd_q")
                }
            }
        }
        // Backward-compatible section-open shortcuts
        dnc.addObserver(forName: Notification.Name("org.unixnu.opdtouch.SetExpanded"), object: nil, queue: .main) { [weak self] _ in
            Task { @MainActor [weak self] in self?.mainWindowController?.show(section: .touch) }
        }
        dnc.addObserver(forName: Notification.Name("org.unixnu.opdtouch.SetUnlockExpanded"), object: nil, queue: .main) { [weak self] _ in
            Task { @MainActor [weak self] in self?.mainWindowController?.show(section: .power) }
        }
        dnc.addObserver(forName: Notification.Name("org.unixnu.opdtouch.SetRotationExpanded"), object: nil, queue: .main) { [weak self] _ in
            Task { @MainActor [weak self] in self?.mainWindowController?.show(section: .display) }
        }
        dnc.addObserver(forName: Notification.Name("org.unixnu.opdtouch.SetAutoResizeWindow"), object: nil, queue: .main) { [weak self] note in
            let obj = (note.object as? String) ?? "1"
            let on = (obj == "1" || obj.lowercased() == "true" || obj.lowercased() == "on")
            Task { @MainActor [weak self] in
                self?.store.autoResizeWindowOnRotation = on
            }
        }

        setupStandardMainMenu()
        telemetry.restoreBoardSettings()
        penRefresh = LenovoPenRefresh()
        penRefresh?.onDockChange = { [weak self] in self?.telemetry.refreshPenDock() }
        penRefresh?.start()
        store.start()
        lockKeyboard = OPDLockKeyboard(bridge: store.bridge) {
            // Unknown or late status must never open a second keyboard over the unlock UI.
            UserDefaults.standard.bool(forKey: "TBLockAccessibilityKeyboard") &&
                OPDUnlockDaemonClient.getCachedAuthDBEnabled() == false
        }
        lockKeyboard?.start()
        adapter.start()
        kbd.start()
        focus.start()
        telemetry.reconcilePolling()
        syncControlWidgets()
        updateKeyboardStatusItem()
    }

    func applicationDidBecomeActive(_ notification: Notification) {
        telemetry.audioOutput.polling.appActive = true
    }

    func applicationDidResignActive(_ notification: Notification) {
        telemetry.audioOutput.polling.appActive = false
    }

    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows flag: Bool) -> Bool {
        if !flag {
            mainWindowController?.show(section: .overview)
        }
        return true
    }

    @objc private func handleScreenIsLockedNotification(_ note: Notification) {
        Task { @MainActor [weak self] in
            self?.focusMonitor?.screenLockChanged(true)
            self?.transitionController?.dismiss()
            self?.penRefresh?.setLocked(true)
            self?.telemetry.setDesktopPaused("lock", true)
            self?.redirectNativeLockToOPDUnlock(source: "dist_screenIsLocked")
            self?.lockKeyboard?.reconcile()
        }
    }

    @objc private func handleScreenIsUnlockedNotification(_ note: Notification) {
        // A release hint is safe even when the console handoff is incomplete.
        OPDAudioIdleService.requestRelease()
        Task { @MainActor [weak self] in
            guard let self else { return }
            self.lockKeyboard?.reconcile()
            guard let dict = CGSessionCopyCurrentDictionary() as? [String: Any],
                  dict[kCGSessionOnConsoleKey as String] as? Bool == true else {
                self.focusMonitor?.deferKeyboardUnlock()
                return
            }
            self.focusMonitor?.screenLockChanged(false)
            self.penRefresh?.setLocked(false)
            self.telemetry.setDesktopPaused("lock", false)
            OPDUnlockDaemonClient.resetLockSwitchLatch(source: "dist_screenIsUnlocked")
        }
    }

    private func redirectNativeLockToOPDUnlock(source: String) {
        panelController?.hide()
        kbdController?.hide(animated: false, manual: false)
        OPDUnlockDaemonClient.switchToLoginWindowIfAuthDBEnabled(source: source)
    }

    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        lockKeyboard?.prepareToQuit() ?? .terminateNow
    }

    func applicationWillTerminate(_ notification: Notification) {
        OPDAudioIdleService.requestRelease()
        lockKeyboard?.stop()
        penRefresh?.stop()
        DistributedNotificationCenter.default().removeObserver(self)
        let wsnc = NSWorkspace.shared.notificationCenter
        for observer in powerObservers { wsnc.removeObserver(observer) }
        powerObservers.removeAll()
        if let obs = sessionActiveObserver {
            wsnc.removeObserver(obs)
            sessionActiveObserver = nil
        }
        if let obs = sessionInactiveObserver {
            wsnc.removeObserver(obs)
            sessionInactiveObserver = nil
        }
        if let obs = screenSleepObserver {
            wsnc.removeObserver(obs)
            screenSleepObserver = nil
        }
        if let obs = screenWakeObserver {
            wsnc.removeObserver(obs)
            screenWakeObserver = nil
        }
        if let m = lockKeyMonitor {
            NSEvent.removeMonitor(m)
            lockKeyMonitor = nil
        }
        if let item = keyboardStatusItem {
            NSStatusBar.system.removeStatusItem(item)
            keyboardStatusItem = nil
        }
        telemetry.stop()
        focusMonitor?.stop()
        kbdController?.stop()
        windowAdapter?.stop()
        store.stop()
    }

    private func updateActivationPolicy(windowVisible: Bool) {
        NSApp.setActivationPolicy(windowVisible ? .regular : .accessory)
        if windowVisible {
            NSApp.activate(ignoringOtherApps: true)
        }
    }

    private func syncControlWidgets() {
        store.bridge.syncControlWidgetState(
            withKeyboardVisible: kbdController?.isVisible ?? false,
            alsEnable: telemetry.alsEnable,
            torch: telemetry.torch,
            doubleTap: telemetry.doubleTap,
            pen: telemetry.pen,
            keepAwake: !telemetry.hallEnable,
            chargeLimitOn: telemetry.chargeLimitOn,
            chargeLimitPct: Int32(telemetry.chargeLimitPct)
        )
    }

    private func setupStandardMainMenu() {
        let mainMenu = NSMenu()
        let appItem = NSMenuItem()
        let appMenu = NSMenu()
        appMenu.addItem(withTitle: "关闭窗口", action: #selector(NSWindow.performClose(_:)), keyEquivalent: "w")
        appItem.submenu = appMenu
        mainMenu.addItem(appItem)

        let editItem = NSMenuItem()
        let editMenu = NSMenu(title: "编辑")
        editMenu.addItem(withTitle: "撤销", action: Selector(("undo:")), keyEquivalent: "z")
        editMenu.addItem(withTitle: "重做", action: Selector(("redo:")), keyEquivalent: "Z")
        editMenu.addItem(.separator())
        editMenu.addItem(withTitle: "剪切", action: #selector(NSText.cut(_:)), keyEquivalent: "x")
        editMenu.addItem(withTitle: "拷贝", action: #selector(NSText.copy(_:)), keyEquivalent: "c")
        editMenu.addItem(withTitle: "粘贴", action: #selector(NSText.paste(_:)), keyEquivalent: "v")
        editMenu.addItem(withTitle: "删除", action: #selector(NSText.delete(_:)), keyEquivalent: "")
        editMenu.addItem(withTitle: "全选", action: #selector(NSText.selectAll(_:)), keyEquivalent: "a")
        editItem.submenu = editMenu
        mainMenu.addItem(editItem)
        NSApp.mainMenu = mainMenu
    }

    private func setupStatusItem() {
        let item = NSStatusBar.system.statusItem(withLength: NSStatusItem.variableLength)
        if let btn = item.button {
            btn.target = self
            btn.action = #selector(onStatusBarClicked(_:))
            btn.sendAction(on: [.leftMouseUp, .rightMouseUp])
        }
        statusItem = item
        lastStatusPresentation = nil
        updateStatusIcon(mode: store.mode)
    }

    private func setupKeyboardStatusItem() {
        let item = NSStatusBar.system.statusItem(withLength: NSStatusItem.squareLength)
        item.autosaveName = "OPDVirtualKeyboardStatusItem"
        item.isVisible = false // Revealed by updateKeyboardStatusItem() after store.start() to avoid flash when external keyboard is attached
        if let btn = item.button {
            btn.target = self
            btn.action = #selector(onKeyboardStatusBarClicked(_:))
            btn.sendAction(on: [.leftMouseUp])
            btn.imagePosition = .imageOnly
        }
        keyboardStatusItem = item
    }

    private func updateKeyboardStatusItem() {
        guard let item = keyboardStatusItem else { return }
        let hasExt = store.bridge.hasExternalHardwareKeyboard
        item.isVisible = !hasExt
        guard !hasExt, let btn = item.button else { return }
        let visible = kbdController?.isVisible ?? false
        let sym = visible ? "keyboard.chevron.compact.down" : "keyboard"
        let desc = visible ? "收起虚拟键盘" : "呼出虚拟键盘"
        let cfg = NSImage.SymbolConfiguration(pointSize: 14.5, weight: .medium)
        if let img = NSImage(systemSymbolName: sym, accessibilityDescription: desc)?.withSymbolConfiguration(cfg) {
            img.isTemplate = true
            btn.image = img
        }
        btn.toolTip = visible ? "点击收起虚拟键盘" : "点击呼出虚拟键盘"
    }

    @objc private func onKeyboardStatusBarClicked(_ sender: Any?) {
        guard !store.bridge.hasExternalHardwareKeyboard else {
            updateKeyboardStatusItem()
            return
        }
        panelController?.hide()
        kbdController?.toggle()
    }

    private func updateStatusIcon(mode: UInt32) {
        guard let btn = statusItem?.button else { return }
        let metrics = telemetry.menuBarMetricsTitle
        let nextPresentation = (mode, store.hidConnected, metrics)
        if let previous = lastStatusPresentation, previous == nextPresentation { return }
        lastStatusPresentation = nextPresentation
        let content = OPDHUDContent.touchMode(mode)
        let cfg = NSImage.SymbolConfiguration(pointSize: 14.0, weight: .medium)
        if let img = NSImage(systemSymbolName: content.icon, accessibilityDescription: content.title)?.withSymbolConfiguration(cfg) {
            img.isTemplate = true
            btn.image = img
        }
        if !metrics.isEmpty {
            btn.imagePosition = .imageLeading
            btn.title = " " + metrics
            btn.font = NSFont.monospacedDigitSystemFont(ofSize: 11.5, weight: .medium)
        } else {
            btn.imagePosition = .imageOnly
            btn.title = ""
        }
        let next = mode == 4 ? "直触" : "触控板"
        btn.toolTip = store.hidConnected
            ? "TB710FU 控制中心（\(content.title) · 左键速览 · 右键切到\(next)）"
            : "TB710FU 控制中心（触控设备未连接 · 左键速览）"
    }

    @objc private func onStatusBarClicked(_ sender: Any?) {
        if let ev = NSApp.currentEvent,
           ev.type == .rightMouseUp || ev.modifierFlags.contains(.option) {
            panelController?.hide()
            store.toggleMode()
            return
        }
        togglePanel()
    }

    private func togglePanel() {
        guard let panelController else { return }
        if panelController.isVisible {
            panelController.hide()
            statusItem?.button?.highlight(false)
        } else {
            store.bridge.refreshNow()
            statusItem?.button?.highlight(true)
            panelController.show(relativeTo: statusItem?.button)
        }
    }
}

#if !OPD_WINDOW_HOST_TEST
@main
#endif
struct OPDTouchControlMain {
    static func main() {
        let args = CommandLine.arguments
        if args.count == 2 && args[1] == "--sleep-lock-status" {
            let immediate = OPDNativeSleepPolicy.immediate().map { $0 ? "yes" : "no" } ?? "unknown"
            print("immediate=\(immediate) owner=\(OPDNativeSleepPolicy.personalConsole())")
            return
        }
        if args.count == 2 && args[1] == "--audio-idle-status" {
            print(OPDAudioIdlePackage.diagnostic())
            return
        }
        if args.count >= 3 && args[1] == "--set-mode" {
            OPDTouchBridge.postRemoteCommand("org.unixnu.opdtouch.SetMode", object: args[2]); return
        }
        if args.count >= 2 && args[1] == "--toggle-panel" {
            OPDTouchBridge.postRemoteCommand("org.unixnu.opdtouch.TogglePanel", object: nil); return
        }
        if args.count >= 2 && args[1] == "--hide-panel" {
            OPDTouchBridge.postRemoteCommand("org.unixnu.opdtouch.HidePanel", object: nil); return
        }
        if args.count >= 2 && args[1] == "--open-window" {
            let sec = args.count >= 3 ? args[2] : "overview"
            OPDTouchBridge.postRemoteCommand("org.unixnu.opdtouch.OpenWindow", object: sec); return
        }
        if args.count >= 3 && args[1] == "--set-rotation" {
            OPDTouchBridge.postRemoteCommand("org.unixnu.opdtouch.SetRotation", object: args[2]); return
        }
        if args.count >= 2 && args[1] == "--toggle-rotation-lock" {
            OPDTouchBridge.postRemoteCommand("org.unixnu.opdtouch.ToggleRotationLock", object: args.count >= 3 ? args[2] : nil); return
        }
        if args.count >= 3 && args[1] == "--set-auto-rotate" {
            OPDTouchBridge.postRemoteCommand("org.unixnu.opdtouch.SetAutoRotate", object: args[2]); return
        }
        if args.count >= 3 && args[1] == "--set-auto-resize-window" {
            OPDTouchBridge.postRemoteCommand("org.unixnu.opdtouch.SetAutoResizeWindow", object: args[2]); return
        }
        if args.count >= 3 && args[1] == "--control-action" {
            OPDTouchBridge.postRemoteCommand("org.unixnu.opdtouch.ControlAction", object: args[2]); return
        }
        if args.count >= 2 && args[1] == "--show-keyboard" {
            OPDTouchBridge.postRemoteCommand("org.unixnu.opdkbd.Command", object: "show"); return
        }
        if args.count >= 2 && args[1] == "--hide-keyboard" {
            OPDTouchBridge.postRemoteCommand("org.unixnu.opdkbd.Command", object: "hide"); return
        }
        if args.count >= 2 && args[1] == "--toggle-keyboard" {
            OPDTouchBridge.postRemoteCommand("org.unixnu.opdkbd.Command", object: "toggle"); return
        }
        if args.count >= 3 && args[1] == "--kbd-cmd" {
            OPDTouchBridge.postRemoteCommand("org.unixnu.opdkbd.Command", object: args[2]); return
        }
        if #available(macOS 26.0, *) {
            redirectLogsIfNeeded()
            MainActor.assumeIsolated {
                let app = NSApplication.shared
                app.setActivationPolicy(.accessory)
                let delegate = OPDTouchAppDelegate()
                app.delegate = delegate
                withExtendedLifetime(delegate) { app.run() }
            }
        }
    }

    /// Redirects stdout/stderr to /tmp/opd-touch-ui.log when launched without a tty or regular
    /// file redirection (e.g. via launchd). Done in-process instead of LaunchAgent StandardOutPath
    /// so a root-owned 0644 file created during LoginWindow never causes launchd to loop with
    /// EX_CONFIG (78) for the Aqua user session (uid 501).
    private static func redirectLogsIfNeeded() {
        let primary = "/tmp/opd-touch-ui.log"
        if geteuid() < 500 {
            _ = chmod(primary, mode_t(0o666))
        }
        if isatty(STDOUT_FILENO) != 0 { return }
        var st = stat()
        if fstat(STDOUT_FILENO, &st) == 0 && (st.st_mode & S_IFMT) == S_IFREG {
            return
        }
        let flags = O_WRONLY | O_CREAT | O_APPEND
        var fd = open(primary, flags, mode_t(0o666))
        if fd >= 0 && geteuid() < 500 {
            _ = fchmod(fd, mode_t(0o666))
        }
        if fd < 0 {
            let fallback = "/tmp/opd-touch-ui-\(geteuid()).log"
            fd = open(fallback, flags, mode_t(0o644))
        }
        if fd >= 0 {
            _ = dup2(fd, STDOUT_FILENO)
            _ = dup2(fd, STDERR_FILENO)
            if fd > STDERR_FILENO {
                close(fd)
            }
        }
    }
}
