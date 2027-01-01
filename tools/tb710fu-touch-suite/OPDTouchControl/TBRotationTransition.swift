// SPDX-License-Identifier: BSD-2-Clause-Patent
import AppKit
import QuartzCore

// A display change still needs the old visible frame, even when there is
// no window we are allowed to resize. Consult AX only for eligible peers.
enum TBRotationWindowSource {
    case none, local, external

    static func choose(pid: pid_t, ownPID: pid_t, regular: Bool, ignored: Bool,
                       trusted: @autoclosure () -> Bool) -> Self {
        guard pid > 0, regular, !ignored else { return .none }
        if pid == ownPID { return .local }
        return trusted() ? .external : .none
    }
}

// The display turns clockwise according to CGDisplayRotation. On a stationary
// panel the desktop moves counterclockwise in AppKit's y-up coordinates.
struct TBRotationTurn {
    let degrees: Int
    var angle: CGFloat { CGFloat(degrees) * .pi / 180 }
    var closeDuration: TimeInterval { 0.067 }
    var openDuration: TimeInterval { abs(degrees) == 180 ? 0.205 : 0.175 }

    // WindowServer keeps the old top-left while swapping width and height.
    // A flat layer covering the union prevents the old desktop from peeking
    // through the exposed strip. Never spill onto another connected display.
    func cover(_ frame: CGRect, singlePanel: Bool) -> CGRect {
        guard singlePanel, abs(degrees) == 90, frame.origin == .zero else { return frame }
        let side = max(frame.width, frame.height)
        return CGRect(x: frame.minX, y: frame.maxY - side, width: side, height: side)
    }

    init?(from: Int, to: Int, reduceMotion: Bool) {
        guard !reduceMotion, from % 90 == 0, to % 90 == 0 else { return nil }
        let delta = (to % 360 - from % 360 + 720) % 360
        guard delta != 0 else { return nil }
        degrees = delta == 270 ? -90 : delta
    }

    func ready(previous: CGSize, current: CGSize, display: CGSize) -> Bool {
        // NSScreen may still have the old frame on the first main-queue turn.
        // A scale change can alter both dimensions, so compare orientation and
        // the live CG bounds in points instead of guessing the new frame.
        guard min(current.width, current.height) > 0,
              abs(current.width - display.width) < 1,
              abs(current.height - display.height) < 1 else { return false }
        let swapped = (previous.width > previous.height) != (current.width > current.height)
        return swapped == (abs(degrees) == 90)
    }
}

// One flat fill shields the live mode change. Only the small, asymmetric
// tablet outline rotates. No full-screen transform, mask or desktop capture.
@MainActor
final class TBRotationCurtain: NSPanel {
    private let shade = CALayer()
    private let tablet = CALayer()

    // Borderless, non-interactive backdrop. Keep the off-screen part of the
    // solid fill until the new NSScreen is ready to replace the old one.
    override func constrainFrameRect(_ frameRect: NSRect, to screen: NSScreen?) -> NSRect {
        frameRect
    }

    init(frame: CGRect) {
        super.init(contentRect: frame, styleMask: [.borderless, .nonactivatingPanel],
                   backing: .buffered, defer: false)
        isOpaque = false
        hasShadow = false
        hidesOnDeactivate = false
        ignoresMouseEvents = true
        backgroundColor = .clear
        level = .popUpMenu
        collectionBehavior = [.canJoinAllSpaces, .transient, .fullScreenAuxiliary, .ignoresCycle]
        animationBehavior = .none
        isReleasedWhenClosed = false
        let view = NSView(frame: CGRect(origin: .zero, size: frame.size))
        let host = CALayer()
        view.layer = host
        view.wantsLayer = true
        contentView = view
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        host.addSublayer(shade)
        host.addSublayer(tablet)
        shade.backgroundColor = NSColor(srgbRed: 0.12, green: 0.145, blue: 0.18, alpha: 1).cgColor
        shade.isOpaque = true
        tablet.bounds = CGRect(x: 0, y: 0, width: 72, height: 45)
        tablet.opacity = 0
        tablet.borderWidth = 2
        tablet.cornerRadius = 8
        tablet.borderColor = NSColor.white.withAlphaComponent(0.86).cgColor
        let mark = CALayer()
        mark.frame = CGRect(x: 28, y: 6, width: 16, height: 2.5)
        mark.cornerRadius = 1.25
        mark.backgroundColor = NSColor(srgbRed: 0.57, green: 0.87, blue: 1, alpha: 1).cgColor
        tablet.addSublayer(mark)
        CATransaction.commit()
    }

    func animate(_ turn: TBRotationTurn, in screenFrame: CGRect, closing: Bool) {
        let fade = closing ? turn.closeDuration : turn.openDuration
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        if frame != screenFrame { setFrame(screenFrame, display: false) }
        shade.frame = CGRect(origin: .zero, size: screenFrame.size)
        tablet.position = CGPoint(x: shade.bounds.midX, y: shade.bounds.midY)
        let opacity = CABasicAnimation(keyPath: "opacity")
        opacity.fromValue = closing ? 0.0 : 1.0
        opacity.toValue = closing ? 1.0 : 0.0
        opacity.duration = fade
        opacity.timingFunction = CAMediaTimingFunction(name: .easeInEaseOut)
        shade.opacity = closing ? 1 : 0
        shade.add(opacity, forKey: "opacity")

        // On this panel the direct-delivery counter stops for ~300 ms
        // inside the mode switch. A running animation skips that interval
        // and reappears off-centre. Only the flat fill spans the switch.
        if closing {
            tablet.removeAllAnimations()
        } else {
            let presence = CAKeyframeAnimation(keyPath: "opacity")
            presence.values = [0, 1, 1, 0]
            presence.keyTimes = [0, 0.16, 0.57, 1]
            presence.duration = fade
            tablet.add(presence, forKey: "opacity")
            let rotation = CABasicAnimation(keyPath: "transform.rotation.z")
            rotation.fromValue = -turn.angle
            rotation.toValue = CGFloat.zero
            rotation.duration = fade
            rotation.timingFunction = CAMediaTimingFunction(controlPoints: 0.25, 0.12, 0.25, 1)
            tablet.add(rotation, forKey: "transform.rotation.z")
        }
        CATransaction.commit()
    }
}

// Own one turn. Neither an animation completion nor an AppKit notification
// is required for cleanup. Dismissal and late callbacks are idempotent.
@MainActor
private final class TBRotationPlayback: NSObject {
    private enum Phase { case covering, committing, waiting, revealing, finished }
    private var phase = Phase.covering
    private let display: CGDirectDisplayID
    private let original: CGRect
    private let cover: CGRect
    private let window: TBRotationCurtain
    private let turn: TBRotationTurn
    private let screen: (CGDirectDisplayID) -> NSScreen?
    private let commit: () -> Bool
    private var finish: (() -> Void)?
    private let targetDegrees: Int
    private var deadline: CFTimeInterval = 0
    private var checking = false
    private var retryScheduled = false

    init(display: CGDirectDisplayID, original: CGRect, turn: TBRotationTurn, targetDegrees: Int,
         screen: @escaping (CGDirectDisplayID) -> NSScreen?, commit: @escaping () -> Bool) {
        self.display = display
        self.original = original
        self.cover = turn.cover(original, singlePanel: NSScreen.screens.count == 1)
        self.window = TBRotationCurtain(frame: cover)
        self.turn = turn
        self.targetDegrees = targetDegrees
        self.screen = screen
        self.commit = commit
        super.init()
    }

    func start(finish: @escaping () -> Void) {
        self.finish = finish
        window.animate(turn, in: cover, closing: true)
        guard phase == .covering else { return }
        window.orderFrontRegardless()
        CATransaction.flush()
        DispatchQueue.main.asyncAfter(deadline: .now() + turn.closeDuration) { [weak self] in
            self?.apply()
        }
    }

    private func apply() {
        guard phase == .covering else { return }
        guard screen(display) != nil, phase == .covering else { stop(); return }
        phase = .committing
        let accepted = commit()
        if phase == .finished { complete(); return }
        phase = .waiting
        guard accepted else { stop(); return }
        deadline = CACurrentMediaTime() + 0.128
        NotificationCenter.default.addObserver(self, selector: #selector(screenChanged(_:)),
            name: NSApplication.didChangeScreenParametersNotification, object: nil)
        // Do not enqueue behind pending widget updates when the screen is
        // already ready. Otherwise the first settled notification gets a try.
        checkGeometry()
    }

    @objc private func screenChanged(_ note: Notification) { checkGeometry() }

    private func checkGeometry() {
        guard phase == .waiting, !checking else { return }
        checking = true
        defer { checking = false }
        if let frame = screen(display)?.frame,
           Int(CGDisplayRotation(display).rounded()) == targetDegrees,
           turn.ready(previous: original.size, current: frame.size, display: CGDisplayBounds(display).size) {
            guard phase == .waiting else { return }
            phase = .revealing
            window.animate(turn, in: frame, closing: false)
            CATransaction.flush()
            DispatchQueue.main.asyncAfter(deadline: .now() + turn.openDuration) { [weak self] in
                self?.stop()
            }
        } else if CACurrentMediaTime() >= deadline {
            stop()
        } else if !retryScheduled {
            retryScheduled = true
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.016) { [weak self] in
                self?.retryScheduled = false
                self?.checkGeometry()
            }
        }
    }

    func stop() {
        guard phase != .finished else { return }
        let committing = phase == .committing
        phase = .finished
        NotificationCenter.default.removeObserver(self)
        window.orderOut(nil)
        // A reentrant lock/sleep hides the curtain immediately, but must not
        // release a queued manual request inside the old display commit.
        if !committing { complete() }
    }

    private func complete() {
        let callback = finish
        finish = nil
        callback?()
    }
}

@MainActor
final class OPDRotationTransitionController {
    private var playback: TBRotationPlayback?

    func dismiss() { playback?.stop() }

    func performTransition(displayID: CGDirectDisplayID, targetDegrees: Int,
                           screen: @escaping (CGDirectDisplayID) -> NSScreen?,
                           commit: @escaping () -> Bool, finish: @escaping () -> Void) {
        dismiss()
        guard displayID != kCGNullDirectDisplay, let before = screen(displayID)
        else { _ = commit(); finish(); return }
        let from = Int(CGDisplayRotation(displayID).rounded())
        guard let turn = TBRotationTurn(from: from, to: targetDegrees,
            reduceMotion: NSWorkspace.shared.accessibilityDisplayShouldReduceMotion)
        else { _ = commit(); finish(); return }
        let run = TBRotationPlayback(display: displayID, original: before.frame, turn: turn,
            targetDegrees: targetDegrees,
            screen: screen, commit: commit)
        playback = run
        run.start { [weak self, weak run] in
            if self?.playback === run { self?.playback = nil }
            finish()
        }
    }
}
