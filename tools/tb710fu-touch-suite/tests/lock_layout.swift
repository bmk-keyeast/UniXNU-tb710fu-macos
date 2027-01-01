// SPDX-License-Identifier: BSD-2-Clause-Patent
import Foundation
import CoreGraphics

@main
struct LockLayoutTests {
    static func main() {
        var cases = 0
        func check(_ viewport: CGSize, realPanel: Bool) {
            for hand in OPDHandedness.allCases {
                for keyboard in [false, true] {
                    let m = OPDLockLayout(size: viewport, hand: hand, keyboard: keyboard)
                    let canvas = CGRect(origin: .zero, size: m.canvas)
                    let regions = [m.clock, m.pad, m.toolbar]
                    for r in regions {
                        precondition(r.width > 0 && r.height > 0 && canvas.contains(r))
                    }
                    precondition(!m.pad.intersects(m.clock) && !m.pad.intersects(m.toolbar))
                    precondition(!m.clock.intersects(m.toolbar))
                    precondition(m.pinWidth <= m.pad.width && m.pinHeight + 78 <= m.pad.height)
                    precondition(m.grid + 28 <= m.pad.width && m.grid + 68 + 78 <= m.pad.height)
                    precondition(m.diameter >= 62 && m.grid >= 216)
                    precondition(m.toolbar.width >= 500 && m.toolbar.height >= 52)
                    if keyboard {
                        precondition(m.keyboardWidth >= 480 && m.keyboardWidth <= m.pad.width)
                        precondition(m.pad.height >= 394)
                    }
                    if m.twoColumns && !keyboard && viewport.height >= 420 && viewport.height < 540 {
                        precondition(viewport == m.canvas)
                        precondition(m.toolbar.midX == m.clock.midX && m.toolbar.minY > m.clock.maxY)
                        precondition(m.pad.maxY <= viewport.height && m.toolbar.maxY <= viewport.height)
                    }
                    if realPanel {
                        precondition(m.canvas == viewport && m.diameter >= 74 && m.grid >= 280)
                        precondition(m.twoColumns == (viewport.width > viewport.height))
                    }
                    if hand == .left { precondition(m.pad.minX == 24) }
                    if hand == .right { precondition(abs(m.pad.maxX - m.canvas.width + 24) < 0.001) }
                    if !m.twoColumns && hand == .center {
                        precondition(abs(m.pad.midX - m.canvas.width / 2) < 0.001)
                    }
                    cases += 1
                }
            }
        }
        for scale: CGFloat in [1, 1.5, 2, 2.5, 2.625, 3] {
            let w = floor(3200 / scale), h = floor(2000 / scale)
            check(CGSize(width: w, height: h), realPanel: true)
            check(CGSize(width: h, height: w), realPanel: true)
            for screen in [CGSize(width: w, height: h), CGSize(width: h, height: w)] {
                let sheet = OPDLockLayout.trialSheetSize(visible: screen)
                precondition(sheet.height + 92 <= screen.height && sheet.width + 40 <= screen.width)
                let content = CGSize(width: sheet.width, height: sheet.height - 60)
                let model = OPDLockLayout(size: content, hand: .center, keyboard: false)
                precondition(model.twoColumns == (screen.width > screen.height))
                precondition(model.canvas == content)
                check(content, realPanel: false)
            }
        }
        for visible in [CGSize(width: 860, height: 572), CGSize(width: 960, height: 600),
                        CGSize(width: 1100, height: 665)] {
            let sheet = OPDLockLayout.trialSheetSize(visible: visible)
            let content = CGSize(width: sheet.width, height: sheet.height - 60)
            check(content, realPanel: false)
            for hand in OPDHandedness.allCases {
                let model = OPDLockLayout(size: content, hand: hand, keyboard: false)
                precondition(model.canvas == content)
                precondition(CGRect(origin: .zero, size: content).contains(model.toolbar))
            }
        }
        for w in [0, 320, 540, 559, 560, 600, 768, 819, 820, 900, 1024, 1600, 1920] {
            for h in [0, 420, 539, 540, 580, 660, 759, 760, 768, 1000, 1600] {
                check(CGSize(width: w, height: h), realPanel: false)
            }
        }
        check(CGSize(width: CGFloat.nan, height: CGFloat.infinity), realPanel: false)
        print("PASS OPDLockLayout, \(cases) frame and control checks")
    }
}
