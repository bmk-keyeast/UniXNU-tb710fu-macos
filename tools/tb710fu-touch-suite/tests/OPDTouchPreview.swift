// SPDX-License-Identifier: BSD-2-Clause-Patent
import AppKit
import Combine
import SwiftUI

#if !TB_LOCK_RENDER
@MainActor
private final class PreviewDelegate: NSObject, NSApplicationDelegate {
    func applicationDidFinishLaunching(_ notification: Notification) {
        NSApp.setActivationPolicy(.regular)
        NSApp.activate()
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }
}

@main
struct OPDTouchPreview: App {
    @NSApplicationDelegateAdaptor(PreviewDelegate.self) private var delegate

    var body: some Scene {
        Window("触摸试用 · 不会解锁设备", id: "preview") {
            OPDLockTrial()
                .frame(minWidth: 560, minHeight: 540)
                .preferredColorScheme(.dark)
                .toolbar {
                    ToolbarItem(placement: .automatic) {
                        Button("退出") { NSApp.terminate(nil) }
                            .keyboardShortcut(.cancelAction)
                    }
                }
        }
        .defaultSize(width: 1060, height: 680)
    }
}

#endif
