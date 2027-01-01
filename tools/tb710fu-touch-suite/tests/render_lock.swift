// SPDX-License-Identifier: BSD-2-Clause-Patent
// Render only the isolated sample. No window capture or authentication services.
import AppKit
import SwiftUI

@main
struct RenderLock {
    // A glass layer can render at the correct size while swallowing its label.
    // Check each foreground independently, away from the button rim.
    static func requireInk(_ cg: CGImage, _ x: CGFloat, _ y: CGFloat, _ name: String) {
        let box = CGRect(x: x - 20, y: y - 20, width: 40, height: 40).integral
        guard let crop = cg.cropping(to: box) else { fatalError("off canvas \(name)") }
        let rep = NSBitmapImageRep(cgImage: crop)
        var ink = 0
        for row in 0..<crop.height {
            for col in 0..<crop.width {
                if let c = rep.colorAt(x: col, y: row)?.usingColorSpace(.sRGB),
                   min(c.redComponent, c.greenComponent, c.blueComponent) > 0.60,
                   c.alphaComponent > 0.75 { ink += 1 }
            }
        }
        guard ink >= 24 else { fatalError("missing foreground \(name) at \(x),\(y)") }
    }

    @MainActor
    static func main() throws {
        guard CommandLine.arguments.count == 2 else { fatalError("missing output directory") }
        let output = URL(fileURLWithPath: CommandLine.arguments[1], isDirectory: true)
        _ = NSApplication.shared
        let cases: [(String, Int, Int, Bool, OPDHandedness)] = [
            ("pin-landscape", 1060, 680, false, .center),
            ("pattern-portrait", 600, 880, true, .right),
            ("pin-left", 820, 540, false, .left),
            ("pattern-wide", 1600, 1000, true, .center),
            ("pin-short", 920, 448, false, .center),
            ("pattern-short-left", 820, 420, true, .left),
            ("pin-short-right", 1026, 514, false, .right),
        ]
        for (name, w, h, grid, hand) in cases {
            let view = OPDLockTrial(pattern: grid, hand: hand)
                .frame(width: CGFloat(w), height: CGFloat(h))
                .environment(\.colorScheme, .dark)
            let renderer = ImageRenderer(content: view)
            guard let cg = renderer.cgImage, cg.width == w, cg.height == h,
                  let data = NSBitmapImageRep(cgImage: cg).representation(using: .png, properties: [:])
            else { fatalError("render failed: \(name)") }
            let layout = OPDLockLayout(size: CGSize(width: w, height: h), hand: hand, keyboard: false)
            precondition(layout.canvas == CGSize(width: w, height: h))
            let step = grid ? layout.grid / 3 : layout.diameter + layout.gap
            let cy = layout.pad.midY + 17.5
            for row in 0..<(grid ? 3 : 4) {
                for col in -1...1 {
                    requireInk(cg, layout.pad.midX + CGFloat(col) * step,
                               cy + (CGFloat(row) - (grid ? 1 : 1.5)) * step, name)
                }
            }
            for offset in [-152.0, 0, 152.0] {
                requireInk(cg, layout.toolbar.midX + CGFloat(offset), layout.toolbar.midY, name)
            }
            try data.write(to: output.appendingPathComponent("\(name).png"), options: [.withoutOverwriting])
            print("PASS \(name) \(cg.width)x\(cg.height)")
        }
    }
}
