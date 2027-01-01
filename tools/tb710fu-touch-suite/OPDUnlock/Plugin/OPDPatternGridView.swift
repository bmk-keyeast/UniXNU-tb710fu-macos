// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPDPatternGridView — 3x3 Liquid Glass Pattern Lock View for OPPO Pad Mini (OPD2515).
// Matches OPDUnlockCore.h exact 8 collinear midpoint auto-insertions, 120 Hz Canvas trail,
// >= 60 pt hit circles, privacy (hide trail) option, and instant lift-to-verify.

import AppKit
import Combine
import SwiftUI

struct OPDPatternGridView: View {
    let gridSize: CGFloat
    let hideTrail: Bool
    let isDisabled: Bool
    let isError: Bool
    let onComplete: ([Int]) -> Void

    @Environment(\.isEnabled) private var isEnabled
    @GestureState private var touching = false
    @State private var stroke = OPDPatternStroke()

    private var cellSpacing: CGFloat { gridSize / 3.0 }
    private var nodeDiameter: CGFloat { max(56.0, cellSpacing * 0.56) }
    private var geometry: OPDPatternGeometry {
        OPDPatternGeometry(size: gridSize, radius: max(30.0, cellSpacing * 0.36))
    }

    var body: some View {
        ZStack {
            // 120 Hz smooth trail line
            Canvas { ctx, _ in
                guard !hideTrail, !stroke.nodes.isEmpty else { return }
                var path = Path()
                path.move(to: geometry.center(for: stroke.nodes[0]))
                for idx in stroke.nodes.dropFirst() {
                    path.addLine(to: geometry.center(for: idx))
                }
                if let pt = stroke.location {
                    path.addLine(to: pt)
                }
                let strokeColor: Color = isError
                    ? Color.red.opacity(0.85)
                    : Color.white.opacity(0.88)
                ctx.stroke(
                    path,
                    with: .color(strokeColor),
                    style: StrokeStyle(lineWidth: 5.0, lineCap: .round, lineJoin: .round)
                )
            }
            .allowsHitTesting(false)

            // 9 Liquid Glass nodes
            ForEach(0..<9, id: \.self) { idx in
                let active = !hideTrail && stroke.nodes.contains(idx)
                let pos = geometry.center(for: idx)
                ZStack {
                    Circle()
                        .fill(
                            active
                                ? (isError ? Color.red.opacity(0.32) : Color.white.opacity(0.24))
                                : Color.clear
                        )
                        .frame(width: nodeDiameter, height: nodeDiameter)
                        .opdLockMaterial(Circle(), tint: .black.opacity(0.18), base: .clear)
                        .overlay(
                            Circle()
                                .strokeBorder(
                                    active
                                        ? (isError ? Color.red.opacity(0.95) : Color.white.opacity(0.92))
                                        : Color.white.opacity(0.22),
                                    lineWidth: active ? 2.5 : 1.0
                                )
                        )

                    Circle()
                        .fill(
                            active
                                ? (isError ? Color.red : Color.white)
                                : Color.white.opacity(0.72)
                        )
                        .frame(width: active ? 16 : 11, height: active ? 16 : 11)
                        .shadow(color: .black.opacity(0.45), radius: 2, y: 1)
                }
                .scaleEffect(active ? 1.08 : 1.0)
                .animation(.spring(response: 0.14, dampingFraction: 0.72), value: active)
                .position(pos)
                .allowsHitTesting(false)
            }
        }
        .frame(width: gridSize, height: gridSize)
        .contentShape(Rectangle())
        .gesture(
            DragGesture(minimumDistance: 0, coordinateSpace: .local)
                .updating($touching) { _, active, _ in active = true }
                .onChanged { value in
                    guard isEnabled && !isDisabled else { stroke.ignoreUntilLift(); return }
                    stroke.move(from: value.startLocation, to: value.location, in: geometry)
                }
                .onEnded { value in
                    guard isEnabled && !isDisabled else { stroke.reset(); return }
                    let nodes = stroke.finish(at: value.location, in: geometry)
                    if !nodes.isEmpty { onComplete(nodes) }
                }
        )
        .onChange(of: touching) { _, active in
            // SwiftUI resets GestureState even if a cancelled drag has no onEnded.
            if !active { stroke.reset() }
        }
        .onChange(of: isEnabled && !isDisabled) { _, allowed in
            if !allowed { stroke.interrupt() }
        }
        .onChange(of: gridSize) { _, _ in stroke.interrupt() }
        .onChange(of: hideTrail) { _, _ in stroke.interrupt() }
        .onReceive(NSWorkspace.shared.notificationCenter.publisher(for: NSWorkspace.screensDidSleepNotification)) { _ in
            stroke.interrupt()
        }
        .onReceive(NotificationCenter.default.publisher(for: NSApplication.didResignActiveNotification)) { _ in
            stroke.interrupt()
        }
        .onReceive(NotificationCenter.default.publisher(for: NSApplication.didChangeScreenParametersNotification)) { _ in
            stroke.interrupt()
        }
        .onDisappear { stroke.reset() }
    }
}
