// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPPO Pad Mini OPDUnlock clock, glass and hand controls, adapted for TB710FU.
// See LICENSE.OPPO. This view has no knowledge of the authentication mechanism.
import SwiftUI

extension EnvironmentValues {
    // Login has a short-lived compositor. Keep the desktop trial's live glass.
    @Entry var opdLockStaticMaterial = false
}

// Keep the foreground independent from the compositor. Glass may be unavailable
// in an offscreen renderer, with reduced transparency or during a display switch.
private struct OPDLockMaterial<S: Shape>: ViewModifier {
    let shape: S
    let interactive: Bool
    let tint: Color
    let base: Color
    @Environment(\.accessibilityReduceTransparency) private var reduceTransparency
    @Environment(\.opdLockStaticMaterial) private var staticMaterial
    #if TB_OPD_RENDER
    @Environment(\.opdOpaqueFixture) private var opaqueFixture
    #else
    private var opaqueFixture: Bool { false }
    #endif

    func body(content: Content) -> some View {
        content.background {
            if reduceTransparency || opaqueFixture {
                shape.fill(Color(red: 0.18, green: 0.21, blue: 0.28))
            } else {
                shape.fill(base)
                if staticMaterial {
                    shape.fill(LinearGradient(colors: [.white.opacity(0.12), tint],
                                              startPoint: .topLeading, endPoint: .bottomTrailing))
                } else if interactive {
                    Color.clear.glassEffect(.clear.tint(tint).interactive(), in: shape)
                } else {
                    Color.clear.glassEffect(.clear.tint(tint), in: shape)
                }
            }
        }
    }
}

extension View {
    func opdLockMaterial<S: Shape>(_ shape: S, interactive: Bool = false,
                                   tint: Color = .black.opacity(0.14),
                                   base: Color = .white.opacity(0.085)) -> some View {
        modifier(OPDLockMaterial(shape: shape, interactive: interactive, tint: tint, base: base))
    }
}

struct OPDLockFace<Header: View, Pad: View, Actions: View>: View {
    let layout: OPDLockLayout
    @ViewBuilder var header: () -> Header
    @ViewBuilder var pad: () -> Pad
    @ViewBuilder var actions: () -> Actions

    private func place<Content: View>(_ rect: CGRect, _ content: Content) -> some View {
        content.frame(width: rect.width, height: rect.height)
            .position(x: rect.midX, y: rect.midY)
    }

    private var content: some View {
        ZStack(alignment: .topLeading) {
            place(layout.clock, header())
            place(layout.pad, pad())
            place(layout.toolbar, actions())
        }
        .frame(width: layout.canvas.width, height: layout.canvas.height)
    }

    var body: some View {
        GeometryReader { geo in
            if geo.size.width < layout.canvas.width || geo.size.height < layout.canvas.height {
                ScrollView([.horizontal, .vertical]) { content }
            } else {
                content
            }
        }
    }
}

struct OPDLockClock: View {
    let compact: Bool
    let caption: String
    let symbol: String

    var body: some View {
        // The display shows minutes. Keep clock updates out of the input tree.
        TimelineView(.everyMinute) { context in
            VStack(spacing: compact ? 6 : 8) {
                Text(context.date, format: .dateTime.month().day().weekday(.wide))
                    .font(.system(size: compact ? 18 : 20, weight: .semibold, design: .rounded))
                    .lineLimit(1).minimumScaleFactor(0.75)
                    .foregroundStyle(.white.opacity(0.92))
                Text(context.date, format: .dateTime.hour().minute())
                    .font(.system(size: compact ? 68 : 78, weight: .bold, design: .rounded))
                    .monospacedDigit().lineLimit(1).minimumScaleFactor(0.62)
                    .foregroundStyle(.white)
                    .shadow(color: .black.opacity(0.42), radius: 8, y: 2)
                Label(caption, systemImage: symbol)
                    .font(.system(size: 15, weight: .semibold, design: .rounded))
                    .foregroundStyle(.white.opacity(0.92))
                    .lineLimit(1).truncationMode(.middle)
                    .padding(.horizontal, 14).padding(.vertical, 7)
                    .opdLockMaterial(Capsule())
            }
        }
        .allowsHitTesting(false)
    }
}

struct OPDHandSelector: View {
    let selection: OPDHandedness
    let change: (OPDHandedness) -> Void
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    var body: some View {
        HStack(spacing: 0) {
            ForEach(OPDHandedness.allCases, id: \.self) { hand in
                Button {
                    guard selection != hand else { return }
                    withAnimation(reduceMotion ? nil : .spring(response: 0.28, dampingFraction: 0.85)) {
                        change(hand)
                    }
                } label: {
                    Image(systemName: hand.symbolName)
                        .font(.system(size: 15, weight: .semibold))
                        .foregroundStyle(selection == hand ? Color.black : .white.opacity(0.9))
                        .frame(width: 48, height: 44)
                        .background(Capsule().fill(selection == hand ? Color.white.opacity(0.94) : .clear))
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityLabel(hand.label)
                .accessibilityAddTraits(selection == hand ? .isSelected : [])
            }
        }
        .padding(4)
        .opdLockMaterial(Capsule())
    }
}
