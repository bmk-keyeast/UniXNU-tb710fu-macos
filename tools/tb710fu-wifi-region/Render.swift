import AppKit
import SwiftUI

// Off-screen checks only. These synthetic frames are not a radio test.
@main
enum Render {
    @MainActor static func main() throws {
        _ = NSApplication.shared
        let frames = [
            ("auto", "v2 12336 0 0 0 0 27 0 0 1 0 17230 0 0 0 12336 7", NSAppearance.Name.aqua),
            ("compat", "v1 12336 0 0 0 0 27 0 0 1", .aqua),
            ("refused", "v2 12336 0 17230 7 0 27 0 0 1 17230 17230 17230 2 3 12336 7", .aqua),
            ("confirmed", "v2 17230 17230 17230 3 9 4 31 0 1 17230 17230 17230 2 0 17230 7", .darkAqua),
            ("timeout", "v2 12336 0 17230 4 0 27 0 0 1 17230 17230 17230 2 0 12336 7", .aqua)
        ]
        for (name, frame, style) in frames {
            guard var status = Snapshot.parse(frame) else { fatalError("bad test frame") }
            status.accessPoint = "CN"
            let view = NSHostingView(rootView: Dashboard(snapshot: status, history: name == "auto" ? [] : ["CN","JP","SG","GB","DE"], initial: status.preference ?? "00").fixedSize())
            view.appearance = NSAppearance(named: style)
            let size = view.fittingSize
            precondition(size.width == 508 && (430...710).contains(size.height))
            let bounds = NSRect(origin: .zero, size: size)
            let win = NSWindow(contentRect: bounds, styleMask: .borderless, backing: .buffered, defer: false)
            win.appearance = view.appearance
            win.contentView = view
            win.setContentSize(size)
            view.frame = bounds
            RunLoop.main.run(until: Date().addingTimeInterval(0.18))
            view.layoutSubtreeIfNeeded()
            guard let bitmap = view.bitmapImageRepForCachingDisplay(in: bounds) else { fatalError("bitmap") }
            view.cacheDisplay(in: bounds, to: bitmap)
            let data = bitmap.representation(using: .png, properties: [:])!
            precondition(data.count > 8000)
            try data.write(to: URL(fileURLWithPath: "out/\(name).png"))
            print("Rendered", name, size)
        }
    }
}
