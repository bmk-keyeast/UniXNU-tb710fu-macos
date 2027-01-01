// SPDX-License-Identifier: BSD-2-Clause-Patent
// Shared with the controller for offline interaction trials. See LICENSE.OPPO.
import AppKit
import Combine
import SwiftUI

// No account, native password prompt, verifier, persistence or service connection.
// Digit values and node identities are discarded at the control boundary.
struct OPDLockTrial: View {
    @State var pattern = false
    @State var hand: OPDHandedness = .center
    @State private var hideTrail = false
    @State private var count = 0
    @State private var nodeCount = 0

    private func clear() {
        count = 0
        nodeCount = 0
    }

    var body: some View {
        GeometryReader { geo in
            let layout = OPDLockLayout(size: geo.size, hand: hand, keyboard: false)
            ZStack {
                LinearGradient(colors: [Color(red: 0.08, green: 0.27, blue: 0.29),
                                        Color(red: 0.07, green: 0.12, blue: 0.22),
                                        Color(red: 0.19, green: 0.12, blue: 0.23)],
                               startPoint: .topLeading, endPoint: .bottomTrailing)
                OPDLockFace(layout: layout) {
                    OPDLockClock(compact: layout.twoColumns, caption: "触摸试用 · 请勿输入密码",
                                 symbol: "hand.tap.fill")
                } pad: {
                    Group {
                        if pattern {
                            trialGrid(layout)
                        } else {
                            trialDigits(layout)
                        }
                    }
                    .id(geo.size)
                } actions: {
                    HStack(spacing: 18) {
                        Button {
                            clear()
                            pattern.toggle()
                        } label: {
                            Label(pattern ? "数字键" : "九宫格",
                                  systemImage: pattern ? "circle.grid.3x3.fill" : "point.3.connected.trianglepath.dotted")
                                .frame(minWidth: 116, minHeight: 46)
                                .opdLockMaterial(Capsule(), interactive: true)
                        }
                        .buttonStyle(.plain)
                        OPDHandSelector(selection: hand) { hand = $0 }
                        if pattern {
                            Button { hideTrail.toggle() } label: {
                                Label(hideTrail ? "显示轨迹" : "隐藏轨迹",
                                      systemImage: hideTrail ? "eye" : "eye.slash")
                                    .frame(minWidth: 116, minHeight: 46)
                                    .opdLockMaterial(Capsule(), interactive: true)
                            }
                            .buttonStyle(.plain)
                        } else {
                            Button(action: clear) {
                                Label("清空", systemImage: "arrow.counterclockwise")
                                    .frame(minWidth: 116, minHeight: 46)
                                    .opdLockMaterial(Capsule(), interactive: true)
                            }
                            .buttonStyle(.plain)
                        }
                    }
                    .controlSize(.large)
                }
            }
            .foregroundStyle(.white)
            .onChange(of: geo.size) { _, _ in clear() }
            .onChange(of: hand) { _, _ in clear() }
            .onDisappear { clear() }
            .onReceive(NotificationCenter.default.publisher(for: NSApplication.didResignActiveNotification)) { _ in
                clear()
            }
        }
    }

    private func trialDigits(_ layout: OPDLockLayout) -> some View {
        VStack(spacing: 20) {
            HStack(spacing: 18) {
                ForEach(0..<4, id: \.self) { i in
                    Circle().fill(i < count ? .white : .clear)
                        .overlay(Circle().strokeBorder(.white.opacity(0.85), lineWidth: 1.8))
                        .frame(width: 15, height: 15)
                }
            }
            .accessibilityLabel("已轻点 \(count) 次")
            OPDPinSurface(diameter: layout.diameter, gap: layout.gap,
                          disabled: false, onDigit: { _ in count = (count % 4) + 1 }) {
                corner("point.3.connected.trianglepath.dotted", "九宫格", layout) {
                    clear()
                    pattern = true
                }
            } trailing: {
                corner("delete.left", "退格", layout) { count = max(0, count - 1) }
            }
        }
    }

    private func corner(_ symbol: String, _ label: String, _ layout: OPDLockLayout,
                        _ action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Image(systemName: symbol)
                .font(.system(size: layout.diameter * 0.28, weight: .semibold))
                .frame(width: layout.diameter, height: layout.diameter)
                .opdLockMaterial(Circle(), interactive: true)
        }
        .accessibilityLabel(label).buttonStyle(.plain)
    }

    private func trialGrid(_ layout: OPDLockLayout) -> some View {
        VStack(spacing: 14) {
            Text(hideTrail ? "隐藏轨迹" : nodeCount == 0 ? "任意连线，抬手清空" : "本次经过 \(nodeCount) 个点")
                .font(.system(size: 16, weight: .medium, design: .rounded))
            OPDPatternGridView(gridSize: layout.grid, hideTrail: hideTrail, isDisabled: false,
                               isError: false, onComplete: { nodeCount = hideTrail ? 0 : $0.count })
                .padding(14)
                .opdLockMaterial(RoundedRectangle(cornerRadius: 32))
                .id(hand)
        }
        .onChange(of: hideTrail) { _, _ in nodeCount = 0 }
    }
}

// The close control belongs to the sheet, outside the scrollable trial canvas.
struct OPDLockTrialSheet: View {
    @Environment(\.dismiss) private var dismiss
    @State private var viewport = NSScreen.main?.visibleFrame.size ?? CGSize(width: 1060, height: 680)

    var body: some View {
        let size = OPDLockLayout.trialSheetSize(visible: viewport)
        VStack(spacing: 0) {
            HStack {
                Label("触控锁屏试用", systemImage: "hand.tap")
                    .font(.headline)
                Text("请使用示例数字或图案").foregroundStyle(.secondary).lineLimit(1)
                Spacer()
                Button("关闭") { dismiss() }
                    .keyboardShortcut(.cancelAction)
                    .controlSize(.large)
            }
            .padding(.horizontal, 20)
            .frame(height: 60)
            OPDLockTrial()
                .environment(\.colorScheme, .dark)
        }
        .frame(width: size.width, height: size.height)
        .onReceive(NotificationCenter.default.publisher(for: NSApplication.didChangeScreenParametersNotification)) { _ in
            if let screen = NSScreen.main { viewport = screen.visibleFrame.size }
        }
        .onReceive(NSWorkspace.shared.notificationCenter.publisher(for: NSWorkspace.screensDidSleepNotification)) { _ in
            dismiss()
        }
        .onReceive(DistributedNotificationCenter.default().publisher(for: .init("com.apple.screenIsLocked"))) { _ in
            dismiss()
        }
    }
}
