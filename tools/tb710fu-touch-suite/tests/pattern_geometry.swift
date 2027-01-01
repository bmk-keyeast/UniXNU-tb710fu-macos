// SPDX-License-Identifier: BSD-2-Clause-Patent
import Foundation
import CoreGraphics

@main
struct PatternGeometryTests {
    static func main() {
        let small = OPDPatternGeometry(size: 192, radius: 24)
        let large = OPDPatternGeometry(size: 300, radius: 36)
        let lines = [[0,1,2], [3,4,5], [6,7,8], [0,3,6], [1,4,7], [2,5,8], [0,4,8], [2,4,6]]
        for grid in [small, large] {
            var stroke = OPDPatternStroke()
            for node in 0..<9 {
                let center = grid.center(for: node)
                precondition(grid.hit(center) == node)
                precondition(grid.hit(CGPoint(x: center.x + grid.radius, y: center.y)) == node)
                precondition(grid.hit(CGPoint(x: center.x + grid.radius + 0.01, y: center.y)) == nil)
            }
            for line in lines {
                for expected in [line, Array(line.reversed())] {
                    let start = grid.center(for: expected[0])
                    let end = grid.center(for: expected[2])
                    stroke.move(from: start, to: start, in: grid)
                    // The final sample can arrive only with the lift.
                    precondition(stroke.finish(at: end, in: grid) == expected)
                    precondition(stroke.location == nil && stroke.nodes.isEmpty)
                    precondition(stroke.finish(at: end, in: grid).isEmpty)
                }
            }

            // Coalesced initial movement, crossing an already selected midpoint,
            // then returning to a visited endpoint without inserting a new point.
            let a = grid.center(for: 0), b = grid.center(for: 2)
            stroke.move(from: a, to: b, in: grid)
            stroke.move(from: a, to: grid.center(for: 7), in: grid)
            stroke.move(from: a, to: grid.center(for: 1), in: grid)
            precondition(stroke.finish(at: b, in: grid) == [0,1,2,7])
            stroke.move(from: grid.center(for: 4), to: a, in: grid)
            precondition(stroke.finish(at: grid.center(for: 8), in: grid) == [4,0,8])
            stroke.move(from: a, to: a, in: grid)
            precondition(stroke.finish(at: a, in: grid) == [0])

            stroke.move(from: .zero, to: .zero, in: grid)
            precondition(stroke.finish(at: .zero, in: grid).isEmpty)
            precondition(grid.hit(CGPoint(x: CGFloat.nan, y: 1)) == nil)
            precondition(grid.hit(CGPoint(x: -1, y: 1)) == nil)

            stroke.move(from: a, to: b, in: grid)
            stroke.interrupt()
            stroke.interrupt()
            precondition(stroke.nodes.isEmpty && stroke.location == nil)
            stroke.move(from: a, to: b, in: grid)
            precondition(stroke.finish(at: b, in: grid).isEmpty)
            stroke.move(from: a, to: b, in: grid)
            stroke.reset() // SwiftUI cancellation or view removal without lift
            precondition(stroke.finish(at: b, in: grid).isEmpty)
            stroke.move(from: b, to: b, in: grid)
            precondition(stroke.finish(at: .zero, in: grid) == [2])
            stroke.ignoreUntilLift()
            stroke.move(from: a, to: b, in: grid)
            precondition(stroke.finish(at: b, in: grid).isEmpty)
            stroke.interrupt() // An idle resize should never block a new contact.
            stroke.move(from: a, to: b, in: grid)
            precondition(stroke.finish(at: b, in: grid) == [0,1,2])
            let invalid = CGPoint(x: CGFloat.infinity, y: 1)
            stroke.move(from: a, to: invalid, in: grid)
            precondition(stroke.location == nil && stroke.finish(at: b, in: grid).isEmpty)
            stroke.move(from: a, to: b, in: grid)
            precondition(stroke.finish(at: invalid, in: grid).isEmpty)
        }

        let overlapping = OPDPatternGeometry(size: 90, radius: 30)
        precondition(overlapping.hit(CGPoint(x: 30, y: 15)) == 0)
        precondition(overlapping.hit(CGPoint(x: 31, y: 15)) == 1)
        precondition(overlapping.hit(CGPoint(x: -1, y: 15)) == nil)
        precondition(OPDPatternGeometry(size: 0, radius: 24).hit(.zero) == nil)
        precondition(OPDPatternGeometry.midpoint(-1, 1) == nil)
        precondition(OPDPatternGeometry.midpoint(0, 9) == nil)
        var stroke = OPDPatternStroke()
        let p = small.center(for: 0), q = large.center(for: 8)
        stroke.move(from: p, to: p, in: small)
        stroke.move(from: p, to: q, in: large)
        precondition(stroke.finish(at: p, in: small).isEmpty)
        stroke.move(from: p, to: p, in: small)
        precondition(stroke.finish(at: q, in: large).isEmpty)
        print("PASS pattern geometry: both grids, 8 lines both ways, lift, overlap, cancellation, resize")
    }
}
