// SPDX-License-Identifier: BSD-2-Clause-Patent
// Phase M4.1: Standalone macOS 27 Liquid Glass "TB710FU 控制中心" Window
// Keep the title bar, sidebar and content header outside the scrolling detail.
// The detail alone subscribes to the models it displays.

import AppKit
import SwiftUI

enum OPDControlCenterSection: String, CaseIterable, Identifiable {
    case overview
    case touch
    case pen
    case keyboard
    case display
    case audio
    case power

    var id: String { rawValue }
    var title: String {
        switch self {
        case .overview: return "硬件总览"
        case .touch:    return "触控与手势"
        case .pen:      return "手写笔"
        case .keyboard: return "虚拟键盘"
        case .display:  return "显示与传感"
        case .audio:    return "声音输出"
        case .power:    return "电源与系统"
        }
    }
    var symbol: String {
        switch self {
        case .overview: return "gauge.with.dots.needle.67percent"
        case .touch:    return "hand.point.up.left.and.text"
        case .pen:      return "pencil.tip"
        case .keyboard: return "keyboard"
        case .display:  return "display"
        case .audio:    return "hifispeaker.2"
        case .power:    return "battery.75percent"
        }
    }
}

@available(macOS 26.0, *)
struct OPDMainWindowView: View {
    let store: TouchControlStore
    let kbd: OPDKeyboardController
    let telemetry: OPDTelemetryStore
    @Binding var selection: OPDControlCenterSection

    @State private var exportAlertTitle = ""
    @State private var exportAlertMsg = ""
    @State private var showExportAlert = false
    @State private var exporting = false

    var body: some View {
        // On the tablet, NSScrollView's titlebar separator tracking entered
        // CAHostingLayer during layout and waited on SwiftUI's update lock.
        // Keep scrolling forms out of the unified toolbar and its edge material.
        HSplitView {
            List(OPDControlCenterSection.allCases, selection: $selection) { sec in
                Label(sec.title, systemImage: sec.symbol)
                    .frame(minHeight: 30)
                    .tag(sec)
            }
            .listStyle(.plain)
            .frame(minWidth: 152, idealWidth: 176, maxWidth: 222)
            VStack(spacing: 0) {
                HStack(spacing: 12) {
                    Text(selection.title).font(.headline)
                    Spacer(minLength: 4)
                    if selection == .overview {
                        OPDHistoryPicker(telemetry: telemetry)
                    }
                    Button(action: exportReport) {
                        Label("导出报告", systemImage: "square.and.arrow.up")
                    }
                    .help("在桌面生成脱敏硬件体检报告 (.json + .md)")
                    .disabled(exporting)
                }
                .padding(.horizontal, 16)
                .frame(height: 48)
                Divider()
                detail
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
            }
            .frame(minWidth: 400)
        }
        .scrollEdgeEffectHidden()
        .onChange(of: selection, initial: true) { _, section in
            telemetry.setMainWindowSection(section)
        }
        .alert(exportAlertTitle, isPresented: $showExportAlert) {
            Button("好", role: .cancel) {}
        } message: {
            Text(exportAlertMsg)
        }
    }

    @ViewBuilder private var detail: some View {
        switch selection {
        case .overview: OPDHardwareMonitorView(telemetry: telemetry)
        case .touch: OPDTouchSettingsView(store: store, kbd: kbd)
        case .pen: TBPenSettingsView(telemetry: telemetry)
        case .keyboard: OPDKeyboardSettingsView(store: store, kbd: kbd)
        case .display: OPDDisplaySensorsSettingsView(store: store, telemetry: telemetry)
        case .audio: TBOutputPanel(model: telemetry.audioOutput)
        case .power: OPDPowerSystemSettingsView(store: store, telemetry: telemetry)
        }
    }

    private func exportReport() {
        guard !exporting else { return }
        exporting = true
        telemetry.bridge.exportReport { base, error in
            exporting = false
            if let base {
                let name = URL(fileURLWithPath: base).lastPathComponent
                exportAlertTitle = "体检报告已导出"
                exportAlertMsg = "已保存至桌面（已脱敏）：\n\(name).json\n\(name).md"
            } else {
                exportAlertTitle = "导出失败"
                exportAlertMsg = error?.localizedDescription ?? "无法生成体检报告"
            }
            showExportAlert = true
        }
    }
}

@available(macOS 26.0, *)
private struct OPDHistoryPicker: View {
    @ObservedObject var telemetry: OPDTelemetryStore
    var body: some View {
        Picker("时间窗", selection: $telemetry.historyWindow) {
            ForEach(OPDHistoryWindow.allCases) { w in
                Text(w.label).tag(w)
            }
        }
        .pickerStyle(.segmented)
        .labelsHidden()
        .frame(width: 148)
    }
}

private final class OPDControlCenterWindow: NSWindow {
    override func sendEvent(_ event: NSEvent) {
        if event.type == .keyDown && event.keyCode == 51 {
            let mods = event.modifierFlags.intersection([.command, .control, .option])
            if mods.isEmpty, let tv = firstResponder as? NSTextView, tv.isEditable {
                let beforeLen = (tv.string as NSString).length
                super.sendEvent(event)
                if (tv.string as NSString).length == beforeLen && beforeLen > 0 {
                    tv.deleteBackward(nil)
                    if (tv.string as NSString).length == beforeLen {
                        let sel = tv.selectedRange()
                        let delRange = sel.length > 0
                            ? sel
                            : (sel.location > 0 ? NSRange(location: sel.location - 1, length: 1) : NSRange(location: NSNotFound, length: 0))
                        if delRange.location != NSNotFound,
                           tv.shouldChangeText(in: delRange, replacementString: "") {
                            tv.replaceCharacters(in: delRange, with: "")
                            tv.didChangeText()
                        }
                    }
                }
                return
            }
        }
        super.sendEvent(event)
    }
}

@available(macOS 26.0, *)
@MainActor
final class OPDMainWindowController: NSObject, NSWindowDelegate {
    private var window: NSWindow?
    var currentWindow: NSWindow? { window }
    private let store: TouchControlStore
    private let kbd: OPDKeyboardController
    private let telemetry: OPDTelemetryStore
    private let selectionBox = SelectionBox()
    private var onVisibilityChanged: (Bool) -> Void

    @MainActor
    final class SelectionBox: ObservableObject {
        @Published var section: OPDControlCenterSection = .overview
    }

    init(store: TouchControlStore,
         kbd: OPDKeyboardController,
         telemetry: OPDTelemetryStore,
         onVisibilityChanged: @escaping (Bool) -> Void) {
        self.store = store
        self.kbd = kbd
        self.telemetry = telemetry
        self.onVisibilityChanged = onVisibilityChanged
    }

    func show(section: OPDControlCenterSection) {
        let win = prepareWindow(section: section)
        if win.isMiniaturized { win.deminiaturize(nil) }
        win.makeKeyAndOrderFront(nil)
        telemetry.audioOutput.polling.windowIsKey = win.isKeyWindow
        telemetry.audioOutput.polling.appActive = NSApp.isActive
        telemetry.setMainWindowCovered(!win.occlusionState.contains(.visible))
        NSApp.activate(ignoringOtherApps: true)
        onVisibilityChanged(true)
    }

    func prepareWindow(section: OPDControlCenterSection) -> NSWindow {
        if selectionBox.section != section { selectionBox.section = section }
        telemetry.setMainWindowSection(section)
        if section == .power {
            store.unlockStore.refresh()
        }
        if let window { return window }
        let created = createWindow()
        window = created
        return created
    }

    func hide() {
        window?.orderOut(nil)
        onVisibilityChanged(false)
    }

    private func createWindow() -> NSWindow {
        let scr = opdBuiltinNSScreen() ?? NSScreen.main ?? NSScreen.screens.first
        let vf = scr?.visibleFrame ?? NSRect(x: 0, y: 0, width: 1008, height: 672)
        let w = min(max(vf.width * 0.90, 620), 920)
        let h = min(max(vf.height * 0.88, 520), 680)
        let rect = NSRect(x: vf.midX - w * 0.5, y: vf.midY - h * 0.5, width: w, height: h)

        let win = OPDControlCenterWindow(
            contentRect: rect,
            styleMask: [.titled, .closable, .miniaturizable, .resizable],
            backing: .buffered,
            defer: false
        )
        win.title = "TB710FU 控制中心"
        win.isReleasedWhenClosed = false
        win.minSize = NSSize(width: 600, height: 480)
        win.delegate = self

        let wrapper = WrapperView(store: store, kbd: kbd, telemetry: telemetry, box: selectionBox)
        let host = NSHostingController(rootView: wrapper)
        host.sizingOptions = []
        win.contentViewController = host
        win.setFrame(rect, display: false)
        return win
    }

    func windowWillClose(_ notification: Notification) {
        onVisibilityChanged(false)
    }

    func windowDidMiniaturize(_ notification: Notification) {
        onVisibilityChanged(false)
    }

    func windowDidDeminiaturize(_ notification: Notification) {
        onVisibilityChanged(true)
    }

    func windowDidBecomeKey(_ notification: Notification) {
        guard let win = notification.object as? NSWindow, win === window else { return }
        telemetry.audioOutput.polling.windowIsKey = true
    }

    func windowDidResignKey(_ notification: Notification) {
        guard let win = notification.object as? NSWindow, win === window else { return }
        telemetry.audioOutput.polling.windowIsKey = false
    }

    func windowDidChangeOcclusionState(_ notification: Notification) {
        guard let win = notification.object as? NSWindow, win === window else { return }
        // A covered window is still open. Keep its Dock icon and current section.
        telemetry.setMainWindowCovered(!win.occlusionState.contains(.visible))
    }

    private struct WrapperView: View {
        let store: TouchControlStore
        let kbd: OPDKeyboardController
        let telemetry: OPDTelemetryStore
        @ObservedObject var box: SelectionBox
        var body: some View {
            OPDMainWindowView(store: store, kbd: kbd, telemetry: telemetry, selection: $box.section)
        }
    }
}
