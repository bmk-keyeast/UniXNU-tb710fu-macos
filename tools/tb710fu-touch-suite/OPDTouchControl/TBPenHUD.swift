// SPDX-License-Identifier: BSD-2-Clause-Patent
import AppKit
import SwiftUI

/// One spring for the physical edge. A late battery or charge update changes
/// the contents of the same card, without replaying the pen movement.
struct TBPenHUD: View {
    static let thumbnail = Bundle.main.url(forResource: "TabPenPro", withExtension: "png")
        .flatMap { NSImage(contentsOf: $0) }
    let banner: TBPenBanner
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @State private var settled = false

    var body: some View {
        TBPenCard(banner: banner, progress: settled || reduceMotion ? 1 : 0, thumbnail: Self.thumbnail)
            .onAppear {
                withAnimation(reduceMotion ? nil : .spring(duration: 0.56, bounce: 0.31)) {
                    settled = true
                }
            }
    }
}

struct TBPenCard: View, Animatable {
    let banner: TBPenBanner
    var progress: Double
    var thumbnail: NSImage? = nil
    var animatableData: Double {
        get { progress }
        set { progress = newValue }
    }

    private var accent: Color {
        if banner.state.fault { return Color(red: 1, green: 0.71, blue: 0.32) }
        if banner.state == .charging || banner.state == .full {
            return Color(red: 0.39, green: 0.94, blue: 0.69)
        }
        return Color(red: 0.50, green: 0.78, blue: 1)
    }

    // The optional original Parker PNG stays in the signed local bundle.
    // Builds without the manufacturer's artwork draw a neutral pen instead.
    @ViewBuilder private var barrel: some View {
        if let thumbnail {
            Image(nsImage: thumbnail).resizable().interpolation(.high).scaledToFit()
                .frame(width: 198, height: 16)
        } else {
            let metal = LinearGradient(colors: [Color(white: 0.40), Color(white: 0.84),
                                                Color(white: 0.30), Color(white: 0.65)],
                                       startPoint: .top, endPoint: .bottom)
            ZStack(alignment: .leading) {
                Path { p in
                    p.move(to: CGPoint(x: 0, y: 5.5))
                    p.addLine(to: CGPoint(x: 23, y: 0))
                    p.addLine(to: CGPoint(x: 23, y: 11))
                    p.closeSubpath()
                }.fill(metal).frame(width: 23, height: 11)
                UnevenRoundedRectangle(topLeadingRadius: 1, bottomLeadingRadius: 1,
                                       bottomTrailingRadius: 6, topTrailingRadius: 6)
                    .fill(metal).frame(width: 171, height: 11).offset(x: 22)
                Rectangle().fill(.black.opacity(0.36)).frame(width: 0.7, height: 6).offset(x: 12)
                Rectangle().fill(.black.opacity(0.26)).frame(width: 1, height: 11).offset(x: 140)
            }
            .frame(width: 193, height: 11, alignment: .leading)
        }
    }

    private var stylus: some View {
        let lift = banner.attached ? 1 - progress : progress
        let contact = 1 - min(1, abs(lift))
        return ZStack {
            HStack(spacing: 40) {
                ForEach(0..<2) { _ in
                    Capsule().fill(accent).frame(width: 24, height: 1.5)
                        .shadow(color: accent, radius: 3)
                }
            }
            .offset(x: 8, y: -9)
            .opacity(0.24 + 0.76 * contact)
            barrel
                .shadow(color: .black.opacity(0.5), radius: 2, y: 2)
                .rotationEffect(.degrees(-4 * lift))
                .offset(x: -3 * lift, y: 3 * lift + 1)
        }.frame(width: 204, height: 24)
    }

    private var gauge: some View {
        ZStack {
            Circle().stroke(.white.opacity(0.16), lineWidth: 3)
            if let level = banner.level {
                Circle().trim(from: 0, to: CGFloat(level) / 100)
                    .stroke(accent, style: StrokeStyle(lineWidth: 3, lineCap: .round))
                    .rotationEffect(.degrees(-90))
                Text("\(level)%")
                    .font(.system(size: 11, weight: .semibold, design: .rounded))
                    .monospacedDigit()
                    .lineLimit(1)
                    .minimumScaleFactor(0.86)
                    .frame(width: 32, height: 16)
            } else {
                Image(systemName: banner.state.fault ? "exclamationmark" :
                        (banner.state == .charging ? "bolt.fill" : (banner.attached ? "ellipsis" : "pencil.tip")))
                    .font(.system(size: 16, weight: .medium))
                    .foregroundStyle(accent)
            }
        }.frame(width: 40, height: 40)
    }

    var body: some View {
        HStack(spacing: 12) {
            VStack(spacing: 3) {
                stylus
                TBPenCaption(banner: banner, accent: accent)
                    .frame(width: TBPenCaption.width, height: 20)
                    .clipped()
            }
            .frame(width: 212)
            gauge
        }
        .foregroundStyle(.white)
        .frame(width: 304, height: 64)
        .background {
            Capsule().fill(Color(red: 0.065, green: 0.076, blue: 0.10).opacity(0.97))
                .overlay(Capsule().fill(RadialGradient(colors: [accent.opacity(0.16), .clear],
                    center: UnitPoint(x: 0.42, y: 0), startRadius: 0, endRadius: 135)))
                .overlay(Capsule().strokeBorder(.white.opacity(0.17), lineWidth: 0.7))
                .shadow(color: .black.opacity(0.20), radius: 4, y: 2)
        }
        .padding(8)
        .accessibilityElement(children: .combine)
    }
}

// Keep the pen, caption and gauge in independent layout bounds. Only the
// artwork animates. A late update must not move or overlap the gauge.
struct TBPenCaption: View {
    static let width: CGFloat = 206
    let banner: TBPenBanner
    let accent: Color

    var body: some View {
        HStack(spacing: 5) {
            if banner.state == .charging && banner.level != nil {
                Image(systemName: "bolt.fill").font(.system(size: 12)).foregroundStyle(accent)
            }
            Text(banner.title)
                .font(.system(size: 14, weight: .semibold))
                .layoutPriority(1)
            Text(banner.subtitle)
                .font(.system(size: 11, weight: .medium))
                .foregroundStyle(banner.state.fault ? accent : .white.opacity(0.78))
        }
        .lineLimit(1)
        .allowsTightening(true)
        .minimumScaleFactor(0.84)
    }
}
