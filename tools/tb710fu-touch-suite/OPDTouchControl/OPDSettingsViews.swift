// SPDX-License-Identifier: BSD-2-Clause-Patent
// Phase M4.4: Native macOS 27 grouped Form settings pages (migrated from bloated popover):
//   1. OPDTouchSettingsView
//   2. OPDKeyboardSettingsView
//   3. OPDDisplaySensorsSettingsView (with integrated HiDPI scale switcher)
//   4. TBPenSettingsView
//   5. OPDPowerSystemSettingsView (charge limit, unlock/autologin, menu bar metrics, dual-OS reboot)

import AppKit
import CoreGraphics
import SwiftUI

// MARK: - 1. Touch & Gestures

@available(macOS 26.0, *)
struct OPDTouchSettingsView: View {
    @ObservedObject var store: TouchControlStore
    @ObservedObject var kbd: OPDKeyboardController

    var body: some View {
        Form {
            Section("交互模式") {
                if !store.hidConnected {
                    Label("触控控制器未连接，暂时无法切换模式。", systemImage: "exclamationmark.triangle")
                } else if store.mode == 3 {
                    // Show the active debug mode without adding it to the picker.
                    LabeledContent("直触与鼠标双报（调试）") {
                        HStack {
                            Button("直触") { store.selectMode(1) }
                            Button("触控板") { store.selectMode(4) }
                            Button("绝对鼠标") { store.selectMode(2) }
                        }
                    }
                } else {
                    Picker("当前模式", selection: Binding(
                        get: { store.mode },
                        set: { store.selectMode($0) }
                    )) {
                        Text("直触模式（原生多点）").tag(UInt32(1))
                        Text("虚拟触控板（多指指针）").tag(UInt32(4))
                        Text("绝对鼠标（兼容模式）").tag(UInt32(2))
                    }
                    .pickerStyle(.segmented)
                }
                if store.hidConnected && (store.mode == 2 || store.mode == 3) {
                    Text(store.mode == 2
                         ? "屏幕键盘保持直触，其他区域按触点位置控制鼠标。"
                         : "屏幕键盘保持直触，其他区域同时发送触控和鼠标事件，可能触发两次操作。")
                        .foregroundStyle(.secondary)
                    if let hint = store.fourFingerHint {
                        Text("在键盘外\(hint)，重复同一手势回到直触。")
                    }
                }
            }

            Section("指针与滚动速度") {
                HStack {
                    Text("跟踪速度")
                    Slider(value: $store.trackingScale, in: 0.0...3.0) { _ in
                        store.bridge.setTrackingScaleValue(store.trackingScale)
                    }
                    .onChange(of: store.trackingScale) { _, v in
                        store.bridge.setTrackingScaleValue(v)
                    }
                    Text(String(format: "%.2fx", store.gainMultiplier))
                        .monospacedDigit()
                        .foregroundStyle(.secondary)
                        .frame(width: 48, alignment: .trailing)
                }
                HStack {
                    Text("滚动速度")
                    Slider(value: $store.scrollScale, in: 0.0...1.0)
                        .onChange(of: store.scrollScale) { _, v in
                            store.bridge.setScrollScaleValue(v)
                        }
                    Text(store.scrollScale < 0.25 ? "细腻" : (store.scrollScale < 0.65 ? "适中" : "快速"))
                        .foregroundStyle(.secondary)
                        .frame(width: 48, alignment: .trailing)
                }
            }

            Section("基础触控开关") {
                Toggle("自然滚动", isOn: Binding(get: { store.naturalScroll }, set: { store.bridge.setNaturalScrollValue($0) }))
                LabeledContent("轻点点按", value: "虚拟触控板始终开启")
                Toggle("双指右键", isOn: Binding(get: { store.twoFingerRightClick }, set: { store.bridge.setTwoFingerRightClickValue($0) }))
                Toggle("虚拟触控板双击拖移", isOn: Binding(get: { store.tapDrag }, set: { store.bridge.setTapDragValue($0) }))
            }

            Section("拖移与辅助点按") {
                Toggle("三指拖移（调度中心自动让位四指）", isOn: Binding(get: { store.threeFingerDrag }, set: { store.bridge.setThreeFingerDragValue($0) }))
                Toggle("双击拖移锁定（420ms 接力）", isOn: Binding(get: { store.dragLock }, set: { store.bridge.setDragLockValue($0) }))
                Toggle("三指轻点查询（词典 / 预览）", isOn: Binding(get: { store.threeFingerLookup }, set: { store.bridge.setThreeFingerLookupValue($0) }))
                Picker("角落点按右键", selection: Binding(
                    get: { store.cornerSecondaryClick },
                    set: { store.bridge.setCornerSecondaryClickValue($0) }
                )) {
                    Text("关").tag(UInt8(0))
                    Text("左下角").tag(UInt8(1))
                    Text("右下角").tag(UInt8(2))
                }
            }

            Section("缩放与页面导航") {
                Toggle("双指捏合缩放（Cmd +/-）", isOn: Binding(get: { store.twoFingerPinch }, set: { store.bridge.setTwoFingerPinchValue($0) }))
                Toggle("双指轻扫前进 / 后退", isOn: Binding(get: { store.swipeNav }, set: { store.bridge.setSwipeNavValue($0) }))
                Toggle("双指轻点两下智能缩放", isOn: Binding(get: { store.smartZoom }, set: { store.bridge.setSmartZoomValue($0) }))
                Toggle("双指惯性滚动", isOn: Binding(get: { store.inertiaScroll }, set: { store.bridge.setInertiaScrollValue($0) }))
            }

            Section("系统多指手势") {
                Toggle("右边缘双指左滑 · 通知中心（需设备控制权限）", isOn: Binding(get: { store.rightEdgeNotif }, set: { store.bridge.setRightEdgeNotifValue($0) }))
                Toggle("四~五指张开/捏合 · 桌面/启动台", isOn: Binding(get: { store.showDesktopPinch }, set: { store.bridge.setShowDesktopPinchValue($0) }))
                Toggle("触控板三指上下 · 调度中心", isOn: Binding(get: { store.threeFingerVert }, set: { store.bridge.setThreeFingerVertValue($0) }))
                Toggle("触控板三指左右 · 切换空间", isOn: Binding(get: { store.threeFingerHoriz }, set: { store.bridge.setThreeFingerHorizValue($0) }))
                Toggle("触控板四指上下 · 调度中心", isOn: Binding(get: { store.fourFingerVert }, set: { store.bridge.setFourFingerVertValue($0) }))
                Toggle("触控板四指左右 · 切换空间", isOn: Binding(get: { store.fourFingerHoriz }, set: { store.bridge.setFourFingerHorizValue($0) }))
            }

            Section("模式切换与防误触") {
                Toggle("四指切换交互模式", isOn: Binding(get: { store.fourFingerToggle }, set: { store.bridge.setFourFingerToggleValue($0) }))
                Picker("四指切换触发方式", selection: Binding(
                    get: { store.fourFingerSingleTapToggle },
                    set: { store.bridge.setFourFingerSingleTapToggleValue($0) }
                )) {
                    Text("双击").tag(false)
                    Text("轻点").tag(true)
                }
                .pickerStyle(.segmented)
                .disabled(!store.fourFingerToggle)
                Toggle("左右边缘防误触", isOn: Binding(get: { store.edgeFilter }, set: { store.bridge.setEdgeFilterValue($0) }))
                Toggle("直触长按右键精点辅助（520ms）", isOn: $kbd.precisionLongPressRightClick)
            }

            Section {
                HStack {
                    Button("打开系统触控板设置…") {
                        store.openNativeTrackpadSettings()
                    }
                    Spacer()
                    Button("恢复默认设置", role: .destructive) {
                        store.bridge.resetDefaults()
                    }
                }
            }
        }
        .formStyle(.grouped)
    }
}

// MARK: - 2. Virtual Keyboard

@available(macOS 26.0, *)
struct OPDKeyboardSettingsView: View {
    @ObservedObject var store: TouchControlStore
    @ObservedObject var kbd: OPDKeyboardController
    @AppStorage("TBLockAccessibilityKeyboard") private var lockKeyboard = false

    var body: some View {
        Form {
            Section("状态") {
                HStack {
                    Label(kbd.isVisible ? "虚拟键盘当前已显示" : "虚拟键盘已收起",
                          systemImage: kbd.isVisible ? "keyboard.fill" : "keyboard")
                    Spacer()
                    Button(kbd.isVisible ? "收起键盘" : "呼出键盘") {
                        kbd.toggle()
                    }
                }
                if store.hasExternalHardwareKeyboard {
                    Label("检测到外接物理键盘在线", systemImage: "keyboard.badge.ellipsis")
                        .foregroundStyle(.secondary)
                }
            }

            Section("外观与形态") {
                Picker("键盘外观", selection: $kbd.themeMode) {
                    ForEach(OPDKeyboardThemeMode.allCases, id: \.rawValue) { tm in
                        Label(tm.label, systemImage: tm.symbol).tag(tm)
                    }
                }
                .pickerStyle(.segmented)

                Picker("键盘形态", selection: $kbd.presentationMode) {
                    ForEach(OPDKeyboardPresentationMode.allCases, id: \.rawValue) { pm in
                        Label(pm.label, systemImage: pm.symbol).tag(pm)
                    }
                }
                .pickerStyle(.segmented)

                Picker("横屏布局", selection: $kbd.landscapeLayoutStyle) {
                    ForEach(OPDLandscapeLayoutStyle.allCases, id: \.rawValue) { ls in
                        Text(ls.label).tag(ls)
                    }
                }
                .pickerStyle(.segmented)
            }

            Section("输入与弹出行为") {
                Toggle("按键敲击音效", isOn: $kbd.keySoundEnabled)
                Toggle("QuickType 候选预测栏（英文）", isOn: $kbd.quickTypeEnabled)
                Toggle("QuickPath 滑行输入（实验性）", isOn: $kbd.quickPathEnabled)
                Toggle("动态相邻热区偏移（实验性）", isOn: $kbd.dynamicHitBiasEnabled)
                Toggle("输入框防遮挡自动避让", isOn: $kbd.viewportAvoidanceEnabled)
                Toggle("屏幕边缘呼出胶囊", isOn: $kbd.showEdgeCapsule)
                Toggle("输入框自动弹出（设备控制权限）", isOn: $kbd.autoPopupEnabled)
                Toggle("双击已聚焦输入框呼出键盘", isOn: $kbd.doubleTapToShowEnabled)
                Toggle("外接物理键盘时自动静默", isOn: $kbd.silenceOnExternalKeyboard)

                let trusted = AXIsProcessTrusted()
                HStack {
                    Label(trusted ? "设备控制已授权 · 自动弹出就绪" : "自动弹出需开启「设备控制和数据访问」",
                          systemImage: trusted ? "checkmark.shield.fill" : "exclamationmark.shield")
                        .foregroundStyle(trusted ? .green : .orange)
                    Spacer()
                    if !trusted {
                        Button("去授权…") {
                            store.openAccessibilitySettings()
                        }
                    }
                }
            }

            Section("系统锁屏与登录") {
                Toggle("系统锁屏时自动弹出辅助功能键盘", isOn: $lockKeyboard)
                Text("仅在确认触控解锁已关闭且没有外接键盘时生效。PIN 和手势界面已有独立的系统密码键盘。")
                    .foregroundStyle(.secondary)
                Text("如未显示键盘，请轻点密码框重试。仍未显示时可在支持的内核上同时按住两个音量键约 1.2 秒，或在外接键盘上按 ⌥⌘F5，选择辅助功能键盘。")
                    .foregroundStyle(.secondary)
            }

            Section("macOS 无障碍键盘") {
                VStack(alignment: .leading, spacing: 4) {
                    if let url = URL(string: "x-apple.systempreferences:com.apple.Accessibility-Settings.extension?Keyboard") {
                        Link("打开当前用户的键盘设置…", destination: url)
                    }
                    Text("在「无障碍」→「键盘」中可为当前用户开启「无障碍键盘」。")
                        .font(.caption)
                        .foregroundStyle(.secondary)
                }
                VStack(alignment: .leading, spacing: 4) {
                    if let url = URL(string: "x-apple.systempreferences:com.apple.Lock-Screen-Settings.extension") {
                        Link("打开登录窗口设置（所有用户）…", destination: url)
                    }
                    Text("在「锁屏」→「无障碍选项」中开启「无障碍键盘」会影响所有用户的登录窗口，可能需要管理员授权。")
                        .font(.caption)
                        .foregroundStyle(.secondary)
                }
                Text("登录后的锁屏与登录窗口不同。以上链接仅打开系统设置。使用 OPPO 的 PIN 或手势时，关闭登录窗口的无障碍键盘可避免额外弹出键盘。桌面自动弹出仍由上方单独设置。")
                    .foregroundStyle(.secondary)
                if Locale.preferredLanguages.first?.hasPrefix("en") == true {
                    Text(verbatim: "Lock Screen → Accessibility Options → Accessibility Keyboard")
                        .font(.callout)
                        .foregroundStyle(.secondary)
                }
            }

            Section("自定义快捷组合键（3 槽）") {
                ForEach(0..<min(kbd.customShortcuts.count, 3), id: \.self) { idx in
                    let slot = kbd.customShortcuts[idx]
                    HStack {
                        Text("槽位 \(idx + 1)")
                        Spacer()
                        Button {
                            let presets = OPDCustomShortcut.presets
                            let curIdx = presets.firstIndex(where: { $0.id == slot.id }) ?? 0
                            var next = kbd.customShortcuts
                            next[idx] = presets[(curIdx + 1) % presets.count]
                            kbd.customShortcuts = next
                        } label: {
                            HStack(spacing: 4) {
                                if let sym = slot.symbol {
                                    Image(systemName: sym)
                                }
                                Text(slot.label)
                            }
                        }
                    }
                }
            }
        }
        .formStyle(.grouped)
    }
}

// MARK: - 3. Display & Sensors

@available(macOS 26.0, *)
struct OPDDisplaySensorsSettingsView: View {
    @ObservedObject var store: TouchControlStore
    @ObservedObject var telemetry: OPDTelemetryStore
    @State private var scaleStatus: String = ""

    var body: some View {
        Form {
            Section("屏幕旋转") {
                Picker("手动旋转角度", selection: Binding(
                    get: { store.displayRotationDeg },
                    set: { store.bridge.setDisplayRotationDeg($0, fromUser: true) }
                )) {
                    Text("0° 横屏").tag(Int32(0))
                    Text("90° 竖屏").tag(Int32(90))
                    Text("180° 倒置").tag(Int32(180))
                    Text("270° 反向").tag(Int32(270))
                }
                .pickerStyle(.segmented)

                Toggle("IMU 重力自动旋转", isOn: Binding(get: { store.autoRotateEnable }, set: { store.bridge.setAutoRotateEnableValue($0) }))
                Toggle("方向锁定", isOn: Binding(get: { store.rotationLocked }, set: { store.bridge.setRotationLockedValue($0) }))
                Toggle("动态音量键（随方向自动对齐）", isOn: Binding(get: { store.dynamicVolumeKeys }, set: { store.bridge.setDynamicVolumeKeysValue($0) }))
                Toggle("旋转过渡动画", isOn: Binding(get: { store.rotationAnimation }, set: { store.bridge.setRotationAnimationValue($0) }))
                    .help("沿转向收拢和展开画面。开启系统“减少动态效果”时直接切换。")
                Toggle("旋转后自动适应窗口大小", isOn: $store.autoResizeWindowOnRotation)
            }

            Section("HiDPI 缩放倍率（11.1\" 3200×2000）") {
                HStack(spacing: 10) {
                    Button("2.0× 标准") { applyHiDpiScale(2.0) }
                    Button("3.1× 更大") { applyHiDpiScale(3.125) }
                    Button("3.3× 特大") { applyHiDpiScale(3.333) }
                }
                if !scaleStatus.isEmpty {
                    Text(scaleStatus)
                        .font(.caption)
                        .foregroundStyle(.secondary)
                }
            }

            Section("环境光与电源行为") {
                Toggle("STK6B9X 自动亮度", isOn: Binding(
                    get: { telemetry.alsEnable },
                    set: { telemetry.setAlsEnable($0) }
                ))
                Toggle("熄屏保持联网", isOn: Binding(
                    get: { !telemetry.hallEnable },
                    set: { telemetry.setHallEnable(!$0) }
                ))
                Text("短按电源键或合盖时只关闭屏幕，Wi-Fi 和远程登录可继续使用。待机耗电会增加。")
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }
        }
        .formStyle(.grouped)
        .onAppear {
            telemetry.refreshSwitchesFromKernel()
            refreshScaleStatus()
        }
    }

    private func refreshScaleStatus() {
        let d = OPDPanelDisplayID()
        guard d != kCGNullDirectDisplay, let cur = CGDisplayCopyDisplayMode(d) else {
            scaleStatus = "未识别到内置屏幕"
            return
        }
        let w = cur.width, h = cur.height
        let eff = min(w, h) > 0 ? 2000.0 / Double(min(w, h)) : 0
        scaleStatus = String(format: "当前：%zux%zu pt @ %.0f Hz（有效 %.2f×）", w, h, cur.refreshRate, eff)
    }

    private func applyHiDpiScale(_ factor: Double) {
        let d = OPDPanelDisplayID()
        guard d != kCGNullDirectDisplay, let cur = CGDisplayCopyDisplayMode(d) else {
            scaleStatus = "未识别到内置屏幕"
            return
        }
        let landscape = cur.width >= cur.height
        let (tw, th): (Int, Int)
        if abs(factor - 2.0) < 0.05 {
            (tw, th) = landscape ? (1600, 1000) : (1000, 1600)
        } else if abs(factor - 3.125) < 0.05 {
            (tw, th) = landscape ? (1024, 640) : (640, 1024)
        } else {
            (tw, th) = landscape ? (960, 600) : (600, 960)
        }
        let opts = [kCGDisplayShowDuplicateLowResolutionModes: kCFBooleanTrue as Any] as CFDictionary
        guard let modes = CGDisplayCopyAllDisplayModes(d, opts) as? [CGDisplayMode] else { return }
        let targetHz = cur.refreshRate
        let best = modes.first { $0.width == tw && $0.height == th &&
            $0.pixelWidth == tw * 2 && $0.pixelHeight == th * 2 && abs($0.refreshRate - targetHz) < 0.5 }
        guard let best else {
            scaleStatus = "未找到 \(tw)×\(th) HiDPI 模式"
            return
        }
        var cfg: CGDisplayConfigRef?
        guard CGBeginDisplayConfiguration(&cfg) == .success, let cfg else { return }
        guard CGConfigureDisplayWithDisplayMode(cfg, d, best, nil) == .success else {
            CGCancelDisplayConfiguration(cfg)
            scaleStatus = "无法应用该显示模式"
            return
        }
        let err = CGCompleteDisplayConfiguration(cfg, .permanently)
        scaleStatus = err == .success ? String(format: "已切换至 %zux%zu pt @ %.0f Hz", tw, th, best.refreshRate) : "切换失败 err=\(err.rawValue)"
    }
}

// MARK: - 4. Power & System

@available(macOS 26.0, *)
private struct TBPenRouteView: View {
    let route: TBPenRoute
    @State private var copyResult: String?

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            Text(route.status).font(.callout.weight(.medium))
            Text("指针累计按下 \(route.down) · 松开 \(route.up)")
                .font(.caption.monospacedDigit()).foregroundStyle(.secondary)
            DisclosureGroup("切换笔模式（实验性）") {
                VStack(alignment: .leading, spacing: 6) {
                    Text("桌面指针可测试轻点、双击和拖动。要使用压感、倾角和侧键，请选原生笔。")
                    Text("移开手写笔，在终端粘贴命令并由管理员确认。重启后恢复原生笔。")
                    Text(route.command).font(.caption.monospaced()).textSelection(.enabled)
                    Button(route.requested ? "复制切回原生笔的命令" : "复制切到桌面指针的命令") {
                        let board = NSPasteboard.general
                        board.clearContents()
                        copyResult = board.setString(route.command, forType: .string) ?
                            "已复制，等待在终端执行" : "复制失败，请选中上方命令"
                    }
                    .buttonStyle(.bordered)
                    if let copyResult { Text(copyResult).foregroundStyle(.secondary) }
                }
                .padding(.top, 4)
            }
            .font(.caption)
            .fixedSize(horizontal: false, vertical: true)
            .onChange(of: route.requested) { _, _ in copyResult = nil }
        }
    }
}

@available(macOS 26.0, *)
struct TBPenAccessoryView: View {
    @ObservedObject var telemetry: OPDTelemetryStore
    var compact = false
    @ObservedObject var battery = TBPenBattery.shared

    var body: some View {
        let status = telemetry.penStatus
        let power = telemetry.penPower(battery)
        let reading = telemetry.readPenBattery
        HStack(spacing: 6) {
            Label(compact ? "手写笔" : status.position, systemImage: "pencil.tip")
            if compact {
                Text(!status.hasHall && !reading && power.level == nil ? telemetry.sample.tbPenText :
                    (power.state == .unknown ? status.position : power.stateText))
                    .lineLimit(1).minimumScaleFactor(0.85)
            }
            Spacer(minLength: 2)
            if reading || power.detail != nil || !compact {
                if power.charging == true {
                    Image(systemName: "bolt.fill").foregroundStyle(.green).accessibilityLabel("正在充电")
                }
                Text(compact && !power.historical ? (power.level.map { "\($0)%" } ?? "电量未知") :
                       (power.detail ?? "电量未知")).monospacedDigit().layoutPriority(1)
            } else if compact && status.hasHall {
                Text(telemetry.pen ? "已开启" : "已关闭")
            }
            if compact { Image(systemName: "chevron.right").accessibilityHidden(true) }
        }
        .accessibilityElement(children: .combine)
        if !compact {
            if (status.mask ?? 0) > 0 {
                Label(power.stateText, systemImage: power.state.fault ? "exclamationmark.triangle" :
                        (power.state == .charging ? "bolt.fill" : "powerplug"))
                    .foregroundStyle(power.state.fault ? Color.orange : .secondary)
            }
            if let profile = status.proProfile {
                Text(profile).font(.caption).foregroundStyle(.secondary)
            }
        }
    }
}

// A regular local NSView receives AppKit's click count. No event tap, no
// global monitor, no input permission and no reconstruction of missed clicks.
private struct TBPenTarget: NSViewRepresentable {
    @Binding var counts: TBPenTestCounts
    final class Pad: NSView {
        var counts: Binding<TBPenTestCounts>?
        override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }
        private func measure(_ event: NSEvent, standalone: Bool = false) {
            guard standalone || event.subtype == .tabletPoint else { return }
            counts?.wrappedValue.point(event.pressure,
                quartz: event.cgEvent?.getDoubleValueField(.tabletEventPointPressure),
                standalone: standalone)
        }
        override func mouseDown(with event: NSEvent) {
            counts?.wrappedValue.down(event.clickCount, pressure: nil)
            measure(event)
        }
        override func mouseDragged(with event: NSEvent) { measure(event) }
        override func tabletPoint(with event: NSEvent) { measure(event, standalone: true) }
        override func mouseUp(with event: NSEvent) { counts?.wrappedValue.up() }
    }
    func makeNSView(context: Context) -> Pad { Pad() }
    func updateNSView(_ view: Pad, context: Context) { view.counts = $counts }
}

@available(macOS 26.0, *)
struct TBPenSettingsView: View {
    @ObservedObject var telemetry: OPDTelemetryStore
    @ObservedObject private var battery = TBPenBattery.shared
    @State private var counts = TBPenTestCounts()
    @State private var testing = false
    @State private var pressureResult = ""
    @State private var profileError = false

    var body: some View {
        Form {
            Section {
                Toggle("手写笔", isOn: Binding(get: { telemetry.pen },
                    set: { telemetry.setAccessory("pen", $0) }))
                    .toggleStyle(.switch)
                if let pen = TBPenHUD.thumbnail {
                    Image(nsImage: pen).resizable().interpolation(.high).scaledToFit()
                        .frame(maxWidth: 326, maxHeight: 28)
                        .shadow(color: .black.opacity(0.22), radius: 3, y: 3)
                        .frame(maxWidth: .infinity).padding(.vertical, 8)
                        .accessibilityHidden(true)
                }
                TBPenAccessoryView(telemetry: telemetry)
                Toggle("磁吸提示", isOn: $telemetry.penNotices)
                    .toggleStyle(.switch)
            }
            Section("笔尖与点按") {
                if telemetry.penStatus.manualProfile != nil {
                    Toggle("使用 Tab Pen Pro 压感配置", isOn: Binding(
                        get: { telemetry.penStatus.manualProfile == true },
                        set: { profileError = !telemetry.bridge.setPenProfile($0) }))
                        .toggleStyle(.switch).disabled(!telemetry.pen || testing)
                    Text(profileError ? "未能切换，请确认手写笔已开启。" :
                         "仅限 Tab Pen Pro。关闭后自动识别，重启或关闭手写笔后重置。")
                        .font(.caption).foregroundStyle(.secondary)
                }
                if let route = telemetry.penStatus.route, telemetry.pen {
                    TBPenRouteView(route: route)
                }
            }
            TBPenSessionView(model: telemetry.penAssist, enabled: telemetry.pen)
            Section("试笔与读数") {
                testArea
            }
            LenovoPenPairingView(enabled: telemetry.pen, status: telemetry.penStatus,
                                 autoConnect: $telemetry.autoConnectPen, connection: telemetry.penConnection)
            Section("电量") {
                Toggle("读取蓝牙笔电量", isOn: $telemetry.readPenBattery)
                    .toggleStyle(.switch)
                let power = telemetry.penPower(battery)
                if let detail = power.detail {
                    LabeledContent("笔电量", value: detail).monospacedDigit()
                } else {
                    Text("暂无实时读数。用笔写几秒，或将笔吸回充电位。").font(.callout)
                }
                Text(telemetry.readPenBattery ? "蓝牙 · \(battery.stateText)" :
                        "书写时可读取笔上报的电量。开启蓝牙读取需要授权。")
                    .font(.caption).foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
            }
        }
        .formStyle(.grouped)
        .onAppear { telemetry.refreshSwitchesFromKernel() }
        .onChange(of: telemetry.penStatus.tipDown, initial: true) { _, _ in
            counts.begin(telemetry.penStatus)
        }
        .onReceive(NotificationCenter.default.publisher(for: NSApplication.didResignActiveNotification)) { _ in
            counts.up()
            stopTest()
        }
        .onDisappear { stopTest() }
        .task(id: testing) {
            guard testing else { return }
            let test = telemetry.penPressureTest
            while test.running {
                showPeak()
                do { try await Task.sleep(for: .milliseconds(100)) } catch { return }
            }
            if !Task.isCancelled { stopTest() }
        }
    }

    private func showPeak() {
        let test = telemetry.penPressureTest
        pressureResult = test.contacts > 0 ?
            "原生峰值 \(test.peak) / \(test.maximum) · 有压接触 \(test.contacts) 次" :
            (test.running ? "等待笔尖压力…" : "未收到有效的笔压读数")
    }

    private func stopTest() {
        guard testing else { return }
        telemetry.penPressureTest.stop()
        testing = false
        showPeak()
    }

    private func clearTest() {
        counts = TBPenTestCounts()
        counts.begin(TBPenStatus(telemetry.bridge.readPenStatus()))
        pressureResult = ""
    }

    private var testArea: some View {
        VStack(spacing: 10) {
            let tint = counts.pressed ? Color.green : Color.accentColor
            RoundedRectangle(cornerRadius: 12).fill(tint.opacity(0.11))
                .frame(height: 84)
                .overlay {
                    Label(counts.pressed ? "已按下" : "在这里轻点或双击", systemImage: "scope")
                        .font(.headline).foregroundStyle(tint)
                }
                .overlay { TBPenTarget(counts: $counts) }
            HStack {
                Text("落笔 / 抬笔  \(counts.contacts(telemetry.penStatus))")
                Spacer()
                Text("区内按下  \(counts.clicks)")
                Spacer()
                Text("双击  \(counts.doubles)")
            }
            .monospacedDigit().font(.callout)
            HStack {
                Text("窗口笔压  " + (counts.peak.map { "\($0)%" } ?? "—"))
                    .monospacedDigit()
                Spacer()
                Button(testing ? "结束测试" : "测原生笔压 30 秒") {
                    if testing { stopTest(); return }
                    guard telemetry.penPressureTest.start() else {
                        pressureResult = "无法打开唯一的内置笔，请确认本窗口在前台。"
                        return
                    }
                    clearTest()
                    testing = true
                }.disabled(!telemetry.pen)
                .controlSize(.small)
                Button("清零") { clearTest() }.disabled(testing).controlSize(.small)
            }
            HStack {
                Text("Quartz 笔压  " + (counts.quartzPeak.map { "\($0)%" } ?? "—"))
                Spacer()
                Text("独立笔事件  \(counts.pointEvents)")
            }.font(.caption).monospacedDigit().foregroundStyle(.secondary)
            if let path = telemetry.penStatus.pressurePath {
                Text(path).font(.caption).monospacedDigit().foregroundStyle(.secondary)
            }
            if !pressureResult.isEmpty {
                Text(pressureResult).monospacedDigit().foregroundStyle(Color.accentColor)
            }
            Text("落笔和抬笔统计全屏接触，按下和双击只统计上方区域。原生测压在离开本页时停止，系统笔压可继续用于其他应用。")
                .frame(maxWidth: .infinity, alignment: .leading)
                .font(.caption).foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
        }.padding(.vertical, 4)
    }


}

@available(macOS 26.0, *)
struct OPDPowerSystemSettingsView: View {
    @ObservedObject var store: TouchControlStore
    @ObservedObject var telemetry: OPDTelemetryStore
    @State private var unlockExpanded = true
    @State private var showingLockTrial = false

    var body: some View {
        Form {
            Section("设备控制") {
                Toggle("手电筒", isOn: Binding(get: { telemetry.torch }, set: { telemetry.setAccessory("torch", $0) }))
                Toggle("双击亮屏", isOn: Binding(get: { telemetry.doubleTap }, set: { telemetry.setAccessory("doubleTap", $0) }))
                Toggle("熄屏保持联网", isOn: Binding(get: { !telemetry.hallEnable }, set: { telemetry.setHallEnable(!$0) }))
            }

            Section("菜单栏状态指示") {
                Toggle("菜单栏显示精简功耗与温度", isOn: $telemetry.showMenuBarMetrics)
                Text("开启后每 3 秒采样一次功耗和温度，息屏时暂停。")
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }

            Section("触控锁屏") {
                Button {
                    showingLockTrial = true
                } label: {
                    Label("试用数字键与九宫格…", systemImage: "square.grid.3x3")
                }
                .controlSize(.large)
                Text("可试按、连线和切换左右手。试用不会更改登录方式，请勿输入密码。")
                    .font(.caption).foregroundStyle(.secondary)
                OPDLockServiceSettings(unlock: store.unlockStore, expanded: $unlockExpanded) {
                    if let lock = store.onLockScreen { lock() }
                    else { OPDUnlockDaemonClient.triggerLockScreen() }
                }
            }

        }
        .formStyle(.grouped)
        .sheet(isPresented: $showingLockTrial) { OPDLockTrialSheet() }
        .onAppear {
            telemetry.refreshSwitchesFromKernel()
            store.unlockStore.refresh()
        }
    }
}

// Observe the nested store directly. Until an actual status arrives, the
// control panel cannot infer system auto-login or authentication settings.
private struct OPDLockServiceSettings: View {
    @ObservedObject var unlock: OPDUnlockSettingsStore
    @Binding var expanded: Bool
    let requestLock: () -> Void

    private var bootSummary: String {
        switch unlock.loginStatus.coldBoot {
        case .inactive: return "未启用"
        case .configured: return "已配置，本次未执行"
        case .completed: return "本次开机已执行"
        case .unknown: return "状态未知"
        }
    }

    var body: some View {
        if unlock.daemonReachable {
            LabeledContent("macOS 自动登录", value: unlock.loginStatus.system.map { $0 ? "已开启" : "未开启" } ?? "状态未知")
            LabeledContent("OPD 冷启动自动登录", value: bootSummary)
            OPDUnlockControlCard(unlockStore: unlock, expanded: $expanded, requestLock: requestLock)
                .background(Color.black.opacity(0.62), in: RoundedRectangle(cornerRadius: 22, style: .continuous))
                .environment(\.colorScheme, .dark)
                .padding(.vertical, 4)
        } else {
            Label("自定义锁屏服务未连接", systemImage: "lock")
                .foregroundStyle(.secondary)
            Text("系统锁屏的触摸键盘可在「虚拟键盘 → 系统锁屏与登录」中设置。")
                .font(.caption).foregroundStyle(.secondary)
            Button("重新检查") { unlock.refresh() }
                .disabled(unlock.busy)
        }
    }
}
