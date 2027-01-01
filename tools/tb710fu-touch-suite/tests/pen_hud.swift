// SPDX-License-Identifier: BSD-2-Clause-Patent
// Render the actual HUD with simulated receiver packets. No window or device.
import AppKit
import SwiftUI

@main
struct TBPenHUDTest {
    @MainActor static func main() throws {
        _ = NSApplication.shared
        let out = URL(fileURLWithPath: CommandLine.arguments[1])
        var thumbnail: NSImage?
        if CommandLine.arguments.count > 2 {
            thumbnail = NSImage(contentsOfFile: CommandLine.arguments[2])
            precondition(thumbnail?.isValid == true)
        }
        let prefix = "enabled=1 hall_mask=1 hall_age_ms=25 dock=2 dock_phase=on cps_age_ms=10 "
        let cases = [
            ("waiting", "dock_phase=starting", 1.0),
            ("approach", "charging=yes cps_level=72", 0.0),
            ("charging", "charging=yes cps_level=72", 1.0),
            ("full", "dock_phase=stopped dock_reason=full charging=full cps_level=100", 1.0),
            ("fault", "dock_phase=stopped dock_reason=dock-fault", 1.0),
            ("limit", "dock_phase=stopped dock_reason=limit cps_level=-1", 1.0),
            ("hot", "dock_phase=stopped dock_reason=hot cps_level=-1", 1.0),
            ("cold", "dock_phase=stopped dock_reason=cold cps_level=-1", 1.0),
            ("limit-live", "dock_phase=stopped dock_reason=limit cps_level=-1", 1.0),
            ("removed-estimate", "dock=1 dock_phase=off hall_mask=0", 0.0),
            ("removed", "dock=1 dock_phase=off hall_mask=0", 1.0)
        ]
        var images = Set<Data>()
        for (name, line, t) in cases {
            let s = TBPenStatus(prefix + line)
            let connected = name == "limit-live"
            let power = TBPenPower(enabled: connected, connected: connected, level: connected ? 100 : nil, charging: nil,
                                   mask: s.mask, dock: s.dock)
            var notice = TBPenNotice()
            _ = notice.update(mask: s.mask == 0 ? 1 : 0, charging: nil)
            let event = notice.update(mask: s.mask, charging: power.charging, state: power.state)!
            let banner = TBPenBanner(event, attached: s.mask != 0, power: power,
                                     previous: name == "removed-estimate" ? "上次 100% · 触控估计" : nil)
            // Measure the actual SwiftUI fonts at their natural width, not
            // the clipped outer frame. This catches the previous overflow.
            let text = ImageRenderer(content: TBPenCaption(banner: banner, accent: .blue).fixedSize())
            text.scale = 3
            guard let ink = text.cgImage else { fatalError("missing caption") }
            print("HUD \(name) text=\(ink.width)x\(ink.height) max=618x60")
            precondition(ink.width <= Int(TBPenCaption.width * 3) && ink.height <= 60, name)
            for fraction in [-0.05, 0.0, 0.5, 1.0, 1.12] {
                let moving = ImageRenderer(content: TBPenCard(banner: banner, progress: fraction, thumbnail: thumbnail))
                moving.scale = 2
                precondition(moving.cgImage?.width == 640 && moving.cgImage?.height == 160)
            }
            let renderer = ImageRenderer(content: TBPenCard(banner: banner, progress: t, thumbnail: thumbnail))
            renderer.scale = 3
            guard let image = renderer.cgImage, image.width == 960, image.height == 240,
                  let png = NSBitmapImageRep(cgImage: image).representation(using: .png, properties: [:])
            else { fatalError("Bad HUD frame \(name)") }
            precondition(png.count > 8000 && images.insert(png).inserted)
            if thumbnail != nil {
                let plain = ImageRenderer(content: TBPenCard(banner: banner, progress: t))
                plain.scale = renderer.scale
                let fallback = NSBitmapImageRep(cgImage: plain.cgImage!).representation(using: .png, properties: [:])!
                precondition(fallback.count > 8000 && fallback != png)
            }
            try png.write(to: out.appendingPathComponent("pen-\(name).png"))
        }
        print("PASS pen approach, attach, charge, full, fault and detach renders")
    }
}
