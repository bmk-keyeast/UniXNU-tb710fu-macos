
// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host only. Use actual PCM preparation, never open a physical audio output.
final class AVAudioPlayerNode {
    var isPlaying = false
    var clicks = 0
    func play() { isPlaying = true }
    func stop() { isPlaying = false }
    func scheduleBuffer(_ pcm: AVAudioPCMBuffer, at: AVAudioTime?,
                        options: AVAudioPlayerNodeBufferOptions, completionHandler: (() -> Void)?) {
        precondition(pcm.frameLength > 0 && options == .interrupts)
        clicks += 1
    }
}

final class AVAudioEngine {
    final class Mixer { var outputVolume: Float = 0 }
    let mainMixerNode = Mixer()
    static let entered = DispatchSemaphore(value: 0)
    static let allow = DispatchSemaphore(value: 0)
    func attach(_ player: AVAudioPlayerNode) {}
    func connect(_ player: AVAudioPlayerNode, to: Mixer, format: AVAudioFormat) {}
    func start() throws {
        Self.entered.signal()
        precondition(Self.allow.wait(timeout: .now() + 2) == .success)
    }
    func stop() {}
    func reset() {}
}

extension OPDKeySoundAudioCore {
    fileprivate func assertState(active: Bool, clicks: Int) {
        queue.sync {
            precondition(bufLetter != nil && desiredActive == active)
            precondition((player?.clicks ?? 0) == clicks)
            precondition(isStarted == (clicks > 0) && (engine != nil) == isStarted)
            precondition((idleStop != nil) == isStarted)
            precondition(outputInUse == isStarted)
        }
    }

    fileprivate func onQueue(_ f: () -> Void) { queue.sync(execute: f) }
    fileprivate static var deadline: DispatchTime? {
        registryLock.lock()
        defer { registryLock.unlock() }
        return lockDeadline
    }

    fileprivate func holdQueue() -> DispatchSemaphore {
        let gate = DispatchSemaphore(value: 0)
        queue.async { precondition(gate.wait(timeout: .now() + 2) == .success) }
        return gate
    }
}

extension OPDKeySoundEngine {
    fileprivate func check(active: Bool, clicks: Int) {
        core.assertState(active: active, clicks: clicks)
    }
}

@main
struct KeyAudioIdleTest {
    @MainActor static func main() {
        let a = OPDKeySoundAudioCore(), b = OPDKeySoundAudioCore()
        for _ in 0..<48 { a.resumeAsync(); b.resumeAsync() }
        a.assertState(active: true, clicks: 0)
        b.assertState(active: true, clicks: 0)
        precondition(AVAudioEngine.entered.wait(timeout: .now()) == .timedOut)

        // An old queued click must not open the route in a new session.
        let gate = a.holdQueue()
        a.playAsync(.letter)
        a.suspendAsync()
        a.resumeAsync()
        gate.signal()
        a.assertState(active: true, clicks: 0)
        precondition(AVAudioEngine.entered.wait(timeout: .now()) == .timedOut)

        // Neither a warm-up nor a queued click owns a speaker yet. No drain
        // should be enqueued behind a blocked buffer-only queue.
        let pending = b.holdQueue()
        b.playAsync(.letter)
        precondition(OPDKeySoundAudioCore.suspendAllSync(timeout: 0))
        pending.signal()
        b.assertState(active: false, clicks: 0)
        precondition(OPDKeySoundAudioCore.desktopRestored())
        precondition(!OPDKeySoundAudioCore.desktopRestored())

        // Both starts are in flight. The login redirect shares the native
        // lock deadline, and even a new instance stays silent until unlock.
        a.resumeAsync()
        b.resumeAsync()
        a.playAsync(.space)
        b.playAsync(.modifier)
        precondition(AVAudioEngine.entered.wait(timeout: .now() + 1) == .success)
        precondition(AVAudioEngine.entered.wait(timeout: .now() + 1) == .success)
        precondition(!OPDKeySoundAudioCore.suspendAllSync(timeout: 0.025))
        let deadline = OPDKeySoundAudioCore.deadline
        precondition(!OPDKeySoundAudioCore.suspendAllSync(timeout: 0.1))
        precondition(deadline != nil && OPDKeySoundAudioCore.deadline == deadline)
        let late = OPDKeySoundAudioCore()
        late.warmUpAsync()
        late.resumeAsync()
        late.playAsync(.space)
        late.assertState(active: false, clicks: 0)
        a.resumeAsync()
        AVAudioEngine.allow.signal()
        AVAudioEngine.allow.signal()
        a.assertState(active: false, clicks: 0)
        b.assertState(active: false, clicks: 0)
        b.playAsync(.modifier)
        b.assertState(active: false, clicks: 0)

        precondition(OPDKeySoundAudioCore.desktopRestored())
        a.resumeAsync()
        AVAudioEngine.allow.signal()
        a.playAsync(.letter)
        a.playAsync(.delete)
        a.assertState(active: true, clicks: 2)
        precondition(AVAudioEngine.entered.wait(timeout: .now()) == .success)
        precondition(AVAudioEngine.entered.wait(timeout: .now()) == .timedOut)
        // Re-entering from the first core must respect the second core's queue.
        b.resumeAsync()
        AVAudioEngine.allow.signal()
        b.playAsync(.letter)
        b.assertState(active: true, clicks: 1)
        precondition(AVAudioEngine.entered.wait(timeout: .now()) == .success)
        let stalled = b.holdQueue()
        a.onQueue { precondition(!OPDKeySoundAudioCore.suspendAllSync(timeout: 0.03)) }
        stalled.signal()
        a.assertState(active: false, clicks: 0)
        b.assertState(active: false, clicks: 0)
        precondition(OPDKeySoundAudioCore.suspendAllSync(timeout: 0))
        precondition(OPDKeySoundAudioCore.desktopRestored())

        // Display sleep without hiding the panel, a late show, native input
        // restoration, and the first key in the same turn as a fresh show.
        let sound = OPDKeySoundEngine()
        let releases = DispatchSemaphore(value: 0)
        sound.beforeOpening = { releases.signal() }
        sound.resume()
        sound.check(active: true, clicks: 0)
        precondition(releases.wait(timeout: .now()) == .timedOut)
        AVAudioEngine.allow.signal()
        sound.play(.letter)
        sound.play(.modifier)
        sound.check(active: true, clicks: 2)
        precondition(releases.wait(timeout: .now()) == .success)
        precondition(releases.wait(timeout: .now()) == .timedOut)
        precondition(AVAudioEngine.entered.wait(timeout: .now()) == .success)
        sound.setInputSuspended(true)
        sound.resume()
        sound.enabled = false
        sound.enabled = true
        sound.play(.delete)
        sound.check(active: false, clicks: 0)
        sound.setInputSuspended(false)
        sound.setInputSuspended(false)
        sound.check(active: true, clicks: 0)
        precondition(AVAudioEngine.entered.wait(timeout: .now()) == .timedOut)
        precondition(releases.wait(timeout: .now()) == .timedOut)
        AVAudioEngine.allow.signal()
        sound.play(.letter)
        sound.check(active: true, clicks: 1)
        precondition(AVAudioEngine.entered.wait(timeout: .now()) == .success)
        precondition(releases.wait(timeout: .now()) == .success)
        sound.setInputSuspended(true)
        sound.suspend()
        sound.setInputSuspended(false)
        sound.check(active: false, clicks: 0)
        precondition(releases.wait(timeout: .now()) == .timedOut)
        print("PASS key audio: release once per cold open, no warm-up or per-key posts")
        print("PASS key audio: 96 shows without output, stale click, stalled route, shared timeout and two-queue recovery")
        print("PASS key audio: lock gate, display sleep, hidden wake and first press")
    }
}
