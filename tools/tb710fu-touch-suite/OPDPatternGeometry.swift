// SPDX-License-Identifier: BSD-2-Clause-Patent
import Foundation

/// Coordinates are local points. The small and large grids retain their own hit radii.
struct OPDPatternGeometry: Equatable {
    let size: CGFloat
    let radius: CGFloat

    func center(for node: Int) -> CGPoint {
        let step = size / 3
        return CGPoint(x: (CGFloat(node % 3) + 0.5) * step,
                       y: (CGFloat(node / 3) + 0.5) * step)
    }

    func hit(_ point: CGPoint) -> Int? {
        guard size.isFinite, size > 0, radius.isFinite, radius > 0,
              point.x >= 0, point.y >= 0, point.x <= size, point.y <= size else { return nil }
        // A small frame can overlap hit circles. Prefer the nearest center,
        // with a stable row-major tie break exactly on the bisector.
        var best: Int?
        var bestDistance = radius * radius
        for node in 0..<9 {
            let c = center(for: node)
            let dx = point.x - c.x, dy = point.y - c.y
            let distance = dx * dx + dy * dy
            if distance < bestDistance || (best == nil && distance == bestDistance) {
                best = node
                bestDistance = distance
            }
        }
        return best
    }

    static func midpoint(_ a: Int, _ b: Int) -> Int? {
        guard a != b, (0..<9).contains(a), (0..<9).contains(b) else { return nil }
        let rowSum = a / 3 + b / 3, colSum = a % 3 + b % 3
        guard rowSum % 2 == 0, colSum % 2 == 0 else { return nil }
        return (rowSum / 2) * 3 + colSum / 2
    }
}

/// Transient drawing state. Only a matching, uninterrupted lift completes a stroke.
struct OPDPatternStroke {
    private(set) var nodes: [Int] = []
    private(set) var location: CGPoint?
    private var initialGeometry: OPDPatternGeometry?
    private var interrupted = false

    private mutating func sample(_ point: CGPoint, in geometry: OPDPatternGeometry) {
        guard let node = geometry.hit(point), !nodes.contains(node) else { return }
        if let last = nodes.last, let mid = OPDPatternGeometry.midpoint(last, node),
           !nodes.contains(mid) {
            nodes.append(mid)
        }
        nodes.append(node)
    }

    mutating func move(from start: CGPoint, to point: CGPoint, in geometry: OPDPatternGeometry) {
        guard !interrupted else { return }
        guard start.x.isFinite, start.y.isFinite, point.x.isFinite, point.y.isFinite else {
            ignoreUntilLift()
            return
        }
        if initialGeometry == nil {
            initialGeometry = geometry
            sample(start, in: geometry)
        }
        guard initialGeometry == geometry else { interrupt(); return }
        location = point
        sample(point, in: geometry)
    }

    mutating func finish(at point: CGPoint, in geometry: OPDPatternGeometry) -> [Int] {
        defer { reset() }
        guard !interrupted, initialGeometry == geometry, point.x.isFinite, point.y.isFinite else { return [] }
        sample(point, in: geometry)
        return nodes
    }

    // A view can be disabled and re-enabled before this finger lifts.
    mutating func interrupt() {
        guard initialGeometry != nil else { return }
        ignoreUntilLift()
    }

    // A disabled first drag sample still belongs to this contact.
    mutating func ignoreUntilLift() {
        reset()
        interrupted = true
    }

    mutating func reset() { self = OPDPatternStroke() }
}
