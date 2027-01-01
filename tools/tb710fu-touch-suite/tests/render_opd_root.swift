// SPDX-License-Identifier: BSD-2-Clause-Patent
// Draw only the board's real SwiftUI view with synthetic state.
// No windows, account lookup, input, IPC or authorization host.
import AppKit
import SwiftUI

#if TB_OPD_RENDER
// macOS exposes accessibilityReduceTransparency as a read-only environment key.
// Limit the override to this offscreen binary.
extension EnvironmentValues {
    @Entry var opdOpaqueFixture = false
}
#endif

@main
struct RenderOPDLayouts {
    enum Face: String { case pin, pattern, keyboard, cooldown, missing }
    struct Case {
        let face: Face
        let w: Int
        let h: Int
        let hand: OPDHandedness
        let dots: Int
        let hide: Bool
        let opaque: Bool
        init(_ face: Face, _ w: Int, _ h: Int, _ hand: OPDHandedness = .center,
             _ dots: Int = 6, _ hide: Bool = false, opaque: Bool = false) {
            self.face = face
            self.w = w
            self.h = h
            self.hand = hand
            self.dots = dots
            self.hide = hide
            self.opaque = opaque
        }
        var name: String {
            "\(face.rawValue)-\(w)x\(h)-\(hand.rawValue)" + (opaque ? "-opaque" : "")
        }
        var size: CGSize { CGSize(width: w, height: h) }
    }

    @MainActor
    static func verifyPreparation() {
        // Shared status fields from earlier and current daemons. Extra display
        // and desktop-only settings must not change the selected input surface.
        func reply(_ overrides: [String: Any] = [:], omitting: String? = nil) -> String {
            var fields: [String: Any] = [
                "ok": true, "vaultPresent": true, "vaultCorrupt": false, "username": "布局检查",
                "pinEnabled": false, "pinLength": 4, "patternEnabled": true,
                "defaultMode": "pattern", "handedness": "center", "hidePattern": false,
                "failCount": 0, "cooldownRemaining": 0, "triesUntilNextLock": 5,
                "forceNativePassword": false, "displayStatePresent": false
            ]
            fields.merge(overrides) { _, new in new }
            if let omitting { fields.removeValue(forKey: omitting) }
            return String(decoding: try! JSONSerialization.data(withJSONObject: fields), as: UTF8.self)
        }
        let patternReply = reply()
        let pin = OPDUnlockStatusModel.parse(json: reply([
            "pinEnabled": true, "patternEnabled": false, "pinLength": 6,
            "defaultMode": "pin", "cooldownRemaining": 15, "authdbEnabled": true
        ]))
        let forced = OPDUnlockStatusModel.parse(json: reply(["forceNativePassword": true]))
        let missing = OPDUnlockStatusModel.parse(json: reply(["vaultPresent": false, "patternEnabled": false]))
        guard pin.pinEnabled, !pin.patternEnabled, !pin.forceNativePassword,
              pin.pinLength == 6, pin.cooldownRemaining == 15,
              forced.forceNativePassword, !forced.vaultCorrupt,
              !missing.pinEnabled, !missing.patternEnabled, !missing.vaultCorrupt
        else { fatalError("valid daemon status changed") }
        let invalid = [
            "", "{", "{}", "[]", patternReply + "\u{0000}x", #"{"ok":false,"error":"unavailable"}"#,
            reply(["ok": false]), reply(["ok": 1]), reply(omitting: "forceNativePassword"),
            reply(omitting: "pinEnabled"), reply(["vaultPresent": false]), reply(["vaultCorrupt": true]),
            reply(["pinLength": 9]), reply(["cooldownRemaining": -1]), reply(["hidePattern": "true"])
        ]
        for (index, json) in invalid.enumerated() {
            let status = OPDUnlockStatusModel.parse(json: json)
            guard status.forceNativePassword, status.vaultCorrupt,
                  !status.pinEnabled, !status.patternEnabled else { fatalError("bad status case \(index)") }
        }
        let unavailable = OPDUnlockStatusModel.parse(json: #"{"ok":false,"username":"布局检查"}"#)
        guard unavailable.forceNativePassword, unavailable.username == "布局检查" else {
            fatalError("missing system login form hint")
        }
        print("OPD status fallback cases=\(invalid.count) passed")

        let empty = OPDPrepareUnlockHost().takeRetainedValue()
        guard let host = empty as? NSHostingView<OPDUnlockRootView?>,
              host.window == nil, host.rootView == nil, host.sizingOptions.isEmpty
        else { fatalError("unlock prewarm must be empty and unattached") }
        let installed = OPDCreateUnlockRootView(
            host, patternReply as NSString,
            { _, _ in fatalError("unexpected callback") },
            { _, _ in fatalError("unexpected callback") },
            { _, _, _ in fatalError("unexpected callback") },
            { _, _, _ in fatalError("unexpected write") },
            { _ in fatalError("unexpected service lookup") }
        ).takeRetainedValue()
        guard installed === host, host.window == nil,
              host.rootView?.initialStatus.patternEnabled == true,
              host.rootView?.initialStatus.pinEnabled == false
        else { fatalError("prepared host did not take the fresh status") }

        func stepImage(_ width: Int) -> CGImage {
            let ctx = CGContext(data: nil, width: width, height: 32, bitsPerComponent: 8,
                                bytesPerRow: width * 4, space: CGColorSpaceCreateDeviceRGB(),
                                bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
            ctx.setFillColor(gray: 0, alpha: 1)
            ctx.fill(CGRect(x: 0, y: 0, width: width, height: 32))
            ctx.setFillColor(gray: 1, alpha: 1)
            ctx.fill(CGRect(x: width / 2, y: 0, width: width / 2, height: 32))
            return ctx.makeImage()!
        }
        guard let image = filteredLockBackdrop(stepImage(64)), image.width == 64, image.height == 32,
              filteredLockBackdrop(stepImage(321)) == nil,
              filteredLockBackdrop(stepImage(4)) == nil
        else { fatalError("unexpected lock backdrop limits") }
        let rep = NSBitmapImageRep(cgImage: image)
        func luminance(_ x: Int) -> CGFloat {
            rep.colorAt(x: x, y: 16)!.usingColorSpace(.sRGB)!.redComponent
        }
        guard luminance(0) < 0.05, luminance(63) > 0.95,
              luminance(31) > 0.1, luminance(32) < 0.9
        else { fatalError("backdrop must soften edges without darkening the perimeter") }
        print("OPD empty host, fresh status and bounded backdrop filter passed")
    }

    @MainActor
    static func frame(_ item: Case) -> CGImage {
        var mock = OPDUnlockStatusModel()
        mock.ok = true
        mock.vaultPresent = item.face != .missing
        mock.pinEnabled = true
        mock.username = "布局检查"
        mock.pinLength = item.dots
        mock.patternEnabled = true
        mock.defaultMode = item.face == .pattern ? "pattern" : "pin"
        mock.hidePattern = item.hide
        mock.handedness = item.hand.rawValue
        mock.cooldownRemaining = item.face == .cooldown ? 15 : 0
        mock.forceNativePassword = item.face == .keyboard
        mock.vaultCorrupt = item.face == .missing
        let root = OPDUnlockRootView(initialStatus: mock,
            onVerifyPin: { _, _ in fatalError("unexpected callback") },
            onVerifyPattern: { _, _ in fatalError("unexpected callback") },
            onVerifyNative: { _, _, _ in fatalError("unexpected callback") },
            onUpdatePrefs: { _, _, _ in fatalError("unexpected write") },
            onFetchStatus: { _ in fatalError("unexpected service lookup") })
            .frame(width: item.size.width, height: item.size.height)
            .environment(\.colorScheme, .dark)
            .environment(\.opdOpaqueFixture, item.opaque)
            .environment(\.locale, Locale(identifier: "zh_CN"))
            .allowsHitTesting(false)
        let render = ImageRenderer(content: root)
        render.scale = 1
        guard let cg = render.cgImage, cg.width == item.w, cg.height == item.h else {
            fatalError("render \(item.name)")
        }
        return cg
    }

    // Sample only synthetic foreground. Skip the AppKit-backed SecureField.
    // SwiftUI ImageRenderer can use a system placeholder for platform controls.
    private static func visible(_ image: CGImage, _ rect: CGRect, _ name: String,
                                minInk: Int = 24, threshold: CGFloat = 0.59) -> Bool {
        guard let crop = image.cropping(to: rect.integral) else { return false }
        let rep = NSBitmapImageRep(cgImage: crop)
        var ink = 0
        for y in 0..<crop.height {
            for x in 0..<crop.width {
                if let c = rep.colorAt(x: x, y: y)?.usingColorSpace(.sRGB),
                   min(c.redComponent, c.greenComponent, c.blueComponent) > threshold,
                   c.alphaComponent > 0.75 {
                    ink += 1
                    if ink >= minInk { return true }
                }
            }
        }
        print("MISSING \(name) ink=\(ink)")
        return false
    }

    static func verify(_ image: CGImage, _ c: Case) -> (checked: Int, failures: Int) {
        let keyboard = c.face == .keyboard || c.face == .missing
        let l = OPDLockLayout(size: c.size, hand: c.hand, keyboard: keyboard)
        let x = l.pad.midX, y = l.pad.midY
        let gap = l.diameter + l.gap
        var checked = 0, failures = 0
        func expect(_ title: String, _ cx: CGFloat, _ cy: CGFloat, width: CGFloat = 34, height: CGFloat = 34,
                    ink: Int = 24, threshold: CGFloat = 0.59) {
            checked += 1
            let r = CGRect(x: cx - width/2, y: cy - height/2, width: width, height: height)
            if !visible(image, r, "\(c.name) \(title)", minInk: ink, threshold: threshold) { failures += 1 }
        }
        expect("time", l.clock.midX, l.clock.midY, width: 188, height: 70, ink: 200)
        if !keyboard {
            for dx: CGFloat in [-160, 0, 160] {
                expect("action \(dx)", l.toolbar.midX + dx, l.toolbar.midY, width: 86, height: 28)
            }
        }
        switch c.face {
        case .pin, .cooldown:
            let cy = y + 19.5 + (c.face == .cooldown ? 24.5 : 0)
            for row in 0..<4 {
                for col in -1...1 {
                    let erase = row == 3 && col == 1
                    expect("pin \(row),\(col)", x + CGFloat(col)*gap, cy + (CGFloat(row)-1.5)*gap,
                           ink: 14, threshold: erase ? 0.35 : 0.55)
                }
            }
            let top = cy - (4*l.diameter + 3*l.gap)/2
            for index in 0..<c.dots {
                expect("dot \(index)", x + (CGFloat(index)-CGFloat(c.dots-1)/2)*33, top-31.5,
                       width: 21, height: 21, ink: 14)
            }
            if c.face == .cooldown {
                expect("timer", x, top-71, width: 160, height: 24, ink: 160)
            }
        case .pattern:
            for row in -1...1 {
                for col in -1...1 {
                    expect("node \(row),\(col)", x + CGFloat(col)*l.grid/3,
                           y + 17 + CGFloat(row)*l.grid/3, width: 20, height: 20)
                }
            }
            expect("legend", x, y-l.grid/2-21, width: 154, height: 24, ink: 100)
        case .keyboard, .missing:
            // The native password row sits above this 224 pt four-row keyboard.
            for row in 0..<4 {
                let cy = y + 60 - 78 + CGFloat(row)*52
                expect("QWERTY \(row)", x, cy, width: l.keyboardWidth-32, height: 28, ink: 120)
            }
            expect("warning", x, y-157, width: 220, height: 32, ink: 150)
            if c.face == .missing { expect("return", l.toolbar.midX, l.toolbar.midY, width: 80, height: 26) }
        }
        return (checked, failures)
    }

    @MainActor
    static func main() throws {
        guard CommandLine.arguments.count == 2 else { fatalError("pass a fresh output directory or --check-only") }
        let writeImages = CommandLine.arguments[1] != "--check-only"
        let path = URL(fileURLWithPath: CommandLine.arguments[1], isDirectory: true)
        _ = NSApplication.shared
        NSApp.setActivationPolicy(.prohibited)
        verifyPreparation()
        var cases: [Case] = [
            Case(.pin, 1600, 1000), Case(.pattern, 1000, 1600, .right),
            Case(.pin, 1000, 1600, .left, 4), Case(.pattern, 1600, 1000, .left, 6, true),
            Case(.cooldown, 820, 540, .left), Case(.keyboard, 820, 540, .right),
            Case(.pin, 820, 540, .right), Case(.pattern, 820, 540),
            Case(.missing, 560, 760), Case(.keyboard, 1600, 1000), Case(.cooldown, 1000, 1600),
            Case(.pin, 920, 448), Case(.pattern, 820, 420, .left),
            Case(.cooldown, 820, 420, .right), Case(.cooldown, 1026, 514, .left),
        ]
        for scale: CGFloat in [1, 1.5, 2, 2.5, 2.625, 3] {
            let w = Int(3200/scale), h = Int(2000/scale)
            for (width, height) in [(w,h), (h,w)] {
                for face in [Face.pin, .pattern, .keyboard, .cooldown, .missing] {
                    let item = Case(face, width, height, .center)
                    if !cases.contains(where: { $0.name == item.name }) { cases.append(item) }
                }
            }
        }
        cases += [Case(.pin, 1600, 1000, opaque: true), Case(.pattern, 1000, 1600, opaque: true),
                  Case(.cooldown, 820, 540, opaque: true), Case(.keyboard, 820, 540, opaque: true)]
        var checks = 0, failures = 0
        for c in cases {
            try autoreleasepool {
                let cg = frame(c)
                let result = verify(cg, c)
                checks += result.checked
                failures += result.failures
                // Keep only the representative images, plus any failed inspection.
                if !writeImages || (result.failures == 0 && max(c.w, c.h) > 1600) { return }
                guard let data = NSBitmapImageRep(cgImage: cg).representation(using: .png, properties: [:])
                else { fatalError(c.name) }
                try data.write(to: path.appendingPathComponent(c.name+".png"), options: .withoutOverwriting)
            }
        }
        print("OPD root cases=\(cases.count) checks=\(checks) missing=\(failures)")
        if failures > 0 { exit(1) }
    }
}
