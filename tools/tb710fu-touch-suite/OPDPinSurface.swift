// SPDX-License-Identifier: BSD-2-Clause-Patent
// Based on OPPO Pad Mini OPDUnlock, see LICENSE.OPPO.
import SwiftUI

// MARK: - Zero-Latency Touch-Down Circular Liquid Glass Digit Key

struct OPDPinDigitKey: View {
    let digit: String
    let letters: String
    let diameter: CGFloat
    let disabled: Bool
    let onTouchDown: () -> Void

    @Environment(\.isEnabled) private var isEnabled
    @GestureState private var tracking = false
    @State private var handledContact = false
    private var isPressed: Bool { tracking && handledContact && isEnabled && !disabled }

    var body: some View {
        VStack(spacing: 1) {
            Text(digit)
                .font(.system(size: diameter * 0.40, weight: .regular, design: .rounded))
                .foregroundStyle(.white)
                .shadow(color: .black.opacity(0.45), radius: 2, y: 1)
            if !letters.isEmpty {
                Text(letters)
                    .font(.system(size: max(9, diameter * 0.125), weight: .semibold, design: .rounded))
                    .tracking(1.2)
                    .foregroundStyle(.white.opacity(0.68))
            }
        }
        .frame(width: diameter, height: diameter)
        .background(
            Circle().fill(isPressed ? Color.white.opacity(0.28) : Color.clear)
        )
        .contentShape(Circle())
        .opdLockMaterial(Circle(), interactive: true)
        .overlay(
            Circle()
                .strokeBorder(
                    Color.white.opacity(isPressed ? 0.65 : 0.22),
                    lineWidth: isPressed ? 1.5 : 0.75
                )
        )
        .scaleEffect(isPressed ? 0.94 : 1.0)
        .animation(.easeOut(duration: 0.08), value: isPressed)
        .gesture(
            DragGesture(minimumDistance: 0)
                .updating($tracking) { _, active, _ in active = true }
                .onChanged { _ in
                    guard !handledContact else { return }
                    handledContact = true
                    guard isEnabled && !disabled else { return }
                    onTouchDown()
                }
                .onEnded { _ in handledContact = false }
        )
        // SwiftUI can cancel a drag without delivering onEnded.
        .onChange(of: tracking) { _, active in
            if !active { handledContact = false }
        }
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(digit)
        .accessibilityAddTraits(.isButton)
        .accessibilityAction {
            if isEnabled && !disabled && !tracking { onTouchDown() }
        }
        .onDisappear { handledContact = false }
    }
}

// Touch layout shared by the production view and the desktop hardware trial.
// State and corner controls belong to the host. The surface stores no digits.
struct OPDPinSurface<Leading: View, Trailing: View>: View {
    let diameter: CGFloat
    let gap: CGFloat
    let disabled: Bool
    let onDigit: (String) -> Void
    @ViewBuilder let leading: () -> Leading
    @ViewBuilder let trailing: () -> Trailing

    private static var letters: [String] {
        ["", "", "ABC", "DEF", "GHI", "JKL", "MNO", "PQRS", "TUV", "WXYZ"]
    }

    private func digit(_ n: Int) -> some View {
        OPDPinDigitKey(digit: String(n), letters: Self.letters[n], diameter: diameter,
                       disabled: disabled) { onDigit(String(n)) }
    }

    var body: some View {
        VStack(spacing: gap) {
            ForEach(0..<3, id: \.self) { row in
                HStack(spacing: gap) {
                    ForEach(0..<3, id: \.self) { column in
                        digit(1 + 3 * row + column)
                    }
                }
            }
            HStack(spacing: gap) {
                leading()
                digit(0)
                trailing()
            }
        }
    }
}
