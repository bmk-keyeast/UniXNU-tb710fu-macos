// SPDX-License-Identifier: BSD-2-Clause-Patent
// Shared by OPDUnlock and the isolated touch trial. See LICENSE.OPPO.
import Foundation
import CoreGraphics

enum OPDHandedness: String, CaseIterable {
    case left, center, right

    var symbolName: String {
        switch self {
        case .left: return "arrow.left.to.line"
        case .center: return "align.horizontal.center.fill"
        case .right: return "arrow.right.to.line"
        }
    }

    var label: String {
        switch self {
        case .left: return "靠左"
        case .center: return "居中"
        case .right: return "靠右"
        }
    }
}

// Logical points. The backing scale alone cannot distinguish the scaled panel modes.
// The controls keep their intrinsic size on small screens via a scrollable canvas.
struct OPDLockLayout {
    let canvas: CGSize
    let twoColumns: Bool
    let clock: CGRect
    let pad: CGRect
    let toolbar: CGRect
    let diameter: CGFloat
    let gap: CGFloat
    let grid: CGFloat
    let keyboardWidth: CGFloat
    var pinWidth: CGFloat { diameter * 3 + gap * 2 }
    var pinHeight: CGFloat { diameter * 4 + gap * 3 + 35 }

    static func trialSheetSize(visible: CGSize) -> CGSize {
        // Reserve the parent toolbar and the always-accessible sheet controls.
        let w = visible.width.isFinite ? max(visible.width - 40, 0) : 0
        let h = visible.height.isFinite ? max(visible.height - 92, 0) : 0
        let portrait = visible.height > visible.width
        return CGSize(width: min(portrait ? 740 : 1060, w), height: min(portrait ? 940 : 740, h))
    }

    init(size: CGSize, hand: OPDHandedness, keyboard: Bool) {
        let w = size.width.isFinite ? size.width : 0
        let h = size.height.isFinite ? size.height : 0
        let sideBySide = w > h && w >= 820
        twoColumns = sideBySide
        let width = max(560, w)
        // Short landscape sheets lose the action row below the first viewport.
        // Give the pad its own column and place actions below the clock. A full
        // QWERTY card still needs the wider, scrollable two-column arrangement.
        let short = sideBySide && !keyboard && h < 540
        let minLandscapeHeight: CGFloat = short ? 420 : 540
        let height = max(sideBySide ? minLandscapeHeight : 760, h)
        canvas = CGSize(width: width, height: height)
        let edge: CGFloat = 24
        let bar = CGRect(x: edge, y: height - 80, width: width - edge * 2, height: 60)
        let bottom = bar.minY - 12
        let shortEdge = min(width, height)
        let scale = max(1, min(3.5, 2000 / shortEdge))
        let padLimit: CGFloat = keyboard ? 540 : 414
        if short {
            let headerWidth: CGFloat = 500
            let room = width - 2 * edge - headerWidth - 16
            let padWidth = min(padLimit, room)
            let inset = hand == .center ? (room - padWidth) / 2 : 0
            let padX = hand == .left ? edge : width - edge - padWidth - inset
            let headerX = hand == .left ? width - edge - headerWidth : edge + inset
            pad = CGRect(x: padX, y: 8, width: padWidth, height: height - 16)
            clock = CGRect(x: headerX, y: 12, width: headerWidth, height: bottom - 12)
            toolbar = CGRect(x: headerX, y: bar.minY, width: headerWidth, height: bar.height)
        } else if sideBySide {
            toolbar = bar
            let span = width - 2 * edge
            let padWidth = min(padLimit, span - 262)
            let headerWidth = min(390, span - padWidth - 24)
            let inset = hand == .center ? (span - padWidth - 24 - headerWidth) * 0.5 : 0
            let inputX = hand == .left ? edge : width - edge - padWidth - inset
            let clockX = hand == .left ? width - edge - headerWidth : edge + inset
            pad = CGRect(x: inputX, y: 12, width: padWidth, height: bottom - 12)
            clock = CGRect(x: clockX, y: 12, width: headerWidth, height: bottom - 12)
        } else {
            toolbar = bar
            let padWidth = min(width - edge * 2, padLimit)
            let inputX = hand == .left ? edge :
                (hand == .right ? width - edge - padWidth : (width - padWidth) / 2)
            let headerHeight = min(252, max(176, height * 0.18))
            clock = CGRect(x: edge, y: 16, width: width - edge * 2, height: headerHeight)
            let padTop = clock.maxY + 14
            pad = CGRect(x: inputX, y: padTop, width: padWidth, height: bottom - padTop)
        }
        // Reserve an error pill even while it is hidden. A failed attempt must
        // not push the last row under the mode selector.
        let usable = pad.height - 78
        gap = min(sideBySide ? 16 : 20, max(10, floor(usable * 0.034)))
        let targetDiameter: CGFloat = min(94, max(74, 188 / scale))
        let widthLimit = (pad.width - 2 * gap) / 3
        let heightLimit = (usable - 35 - 3 * gap) / 4
        diameter = floor(min(targetDiameter, widthLimit, heightLimit))
        let targetGrid: CGFloat = max(280, min(336, 670 / scale))
        grid = floor(min(targetGrid, pad.width - 28, usable - 68))
        keyboardWidth = min(pad.width, 520)
    }
}
