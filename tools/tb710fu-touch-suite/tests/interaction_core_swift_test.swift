// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host-side real-source Swift unit tests for OPDInteractionCore.swift:
//   1. Rotation normalization & Quartz <-> AppKit rect conversion
//   2. Adaptable window filtering (resizable, non-minimized, non-fullscreen, standard window)
//   3. Rotation window adaptation geometry (near-full, single-axis full, proportional, same-orientation, min floor)
//   4. Post-resize origin clamping when app enforces a larger minSize
//   5. Double-tap detector (native clickCount == 2, touch-synthesized clickCount == 1, jitter/timeout/triple-tap)
//   6. Focused input hit-testing with tolerance and empty-frame fallback
//   7. Multi-display orientation and window scoping
//   8. TB710FU pen Hall transitions and opt-in battery validity

import CoreGraphics
import Foundation

private var failures = 0

private func check(_ cond: Bool, _ msg: String, file: StaticString = #file, line: UInt = #line) {
    if !cond {
        fputs("FAIL [\(file):\(line)]: \(msg)\n", stderr)
        failures += 1
    }
}

private func checkRect(_ a: CGRect?, _ b: CGRect, tol: CGFloat = 1.5, _ msg: String, file: StaticString = #file, line: UInt = #line) {
    guard let a else {
        fputs("FAIL [\(file):\(line)]: \(msg) — got nil, expected \(b)\n", stderr)
        failures += 1
        return
    }
    let ok = abs(a.minX - b.minX) <= tol
        && abs(a.minY - b.minY) <= tol
        && abs(a.width - b.width) <= tol
        && abs(a.height - b.height) <= tol
    if !ok {
        fputs("FAIL [\(file):\(line)]: \(msg) — got \(a), expected \(b)\n", stderr)
        failures += 1
    }
}

@main
struct InteractionCoreSwiftTest {
    static func main() {
        testRotationAndCoords()
        testAdaptableWindowFilter()
        testWindowAdaptGeometry()
        testClampOriginAfterResize()
        testDoubleTapDetector()
        testPointMatchesFocusedInput()
        testMultiDisplayOrientationAndWindowScoping()
        testPenStatus()
        testLockAndFocusScheduling()

        if failures > 0 {
            fputs("FAILED: interaction_core_swift_test (\(failures) failures)\n", stderr)
            exit(1)
        }
        print("PASS: interaction_core_swift_test (9/9 suites: rotation/coords + AX filter + adapt geometry + clamp + double-tap + hit-test + multi-display + pen + lock/focus)")
    }

    private static func testLockAndFocusScheduling() {
        let immediate = OPDSleepLockCycle.immediate
        check(immediate(NSNumber(value: 0)) == true, "explicit immediate requirement")
        check(immediate(NSNumber(value: 3)) == false, "honor deferred lock")
        check(immediate(NSNumber(value: Int32.max)) == false, "honor never")
        check(immediate(nil) == nil && immediate("0") == nil && immediate(false) == nil, "no implicit lock policy")
        check(immediate(-1) == nil && immediate(0.0) == nil, "malformed grace period")
        var cycle = OPDSleepLockCycle()
        func checkWake(_ ticket: UInt64, _ lit: Bool? = true, visible: Bool = true, owner: Bool = true,
                       locked: Bool = false, grace: Bool? = true, switching: Bool = false,
                       settled: Bool = true) -> OPDSleepLockCycle.Decision {
            cycle.decide(ticket, now: 12, panelLit: lit, visible: visible, owner: owner,
                         locked: locked, immediate: grace, switching: switching, settled: settled)
        }
        check(cycle.systemWake(now: 9) == nil, "ordinary display sleep")
        check(cycle.announce(now: 10, eligible: true) && cycle.holdsSwitch(now: 10), "hold first")
        check(!cycle.announce(now: 11, eligible: true), "deduplicate system sleep")
        cycle.displayChanged(lit: true)
        check(checkWake(cycle.generation) == .ignore, "no handoff on a stray early display wake")
        let firstTicket = cycle.systemWake(now: 11)!
        check(cycle.systemWake(now: 11) == nil, "deduplicate system resume")
        check(checkWake(firstTicket, false) == .wait, "physical LCD still blank")
        check(checkWake(firstTicket, visible: false) == .wait, "curtain still on screen")
        check(checkWake(firstTicket, locked: true, settled: false) == .wait, "transient lock")
        check(checkWake(firstTicket) == .lock && checkWake(firstTicket) == .ignore, "one native lock")
        func resume(_ enabled: Bool = true) -> UInt64 {
            check(cycle.announce(now: 10, eligible: enabled), "new cycle")
            return cycle.systemWake(now: 11)!
        }
        let reversed = resume()
        func request(_ ticket: UInt64, _ lit: Bool?, owner: Bool = true, locked: Bool = false,
                     grace: Bool? = true, switching: Bool = false) -> Bool {
            cycle.takeNativeRequest(ticket, now: 12, panelLit: lit, owner: owner,
                                    locked: locked, immediate: grace, switching: switching)
        }
        check(!request(reversed, false) && !request(reversed, nil), "no native request in dark wake")
        check(!request(reversed, true, locked: true) && !request(reversed, true, owner: false),
              "do not ask twice or lock another console")
        check(!request(reversed, true, grace: false) && !request(reversed, true, grace: nil)
              && !request(reversed, true, switching: true), "policy must still apply at wake")
        check(request(reversed, true) && !request(reversed, true), "one early native lock per wake")
        check(checkWake(reversed, visible: false) == .wait, "never switch under a curtain")
        check(checkWake(reversed, nil) == .wait, "older kernel waits for display notification")
        cycle.displayChanged(lit: true)
        check(checkWake(reversed, nil, locked: true) == .locked, "already locked")
        check(!request(reversed, true), "expired tickets cannot lock")
        let pending = resume()
        check(request(pending, true) && checkWake(pending) == .finish, "no double native lock")
        check(checkWake(resume(), grace: false) == .finish, "respect delayed setting")
        check(checkWake(resume(), grace: nil) == .finish, "unknown policy")
        check(checkWake(resume(), owner: false) == .finish, "other console")
        check(checkWake(resume(), switching: true) == .finish, "existing handoff")
        check(checkWake(resume(false)) == .finish, "no new lock for previously locked console")
        let staleTicket = resume()
        cycle.end()
        check(checkWake(staleTicket) == .ignore, "session departure cancels retry")
        check(cycle.announce(now: 13, eligible: true) && cycle.holdsSwitch(now: 72.9), "fresh hold")
        check(!cycle.holdsSwitch(now: 73) && cycle.announce(now: 74, eligible: true), "abandoned sleep")
        print("PASS immediate sleep lock: zero grace, confirmed LCD, session, system and display ordering")
        check(OPDLoginStatus().coldBoot == .unknown, "missing login fields")
        check(OPDLoginStatus(system: true, boot: nil, used: false).coldBoot == .unknown, "old daemon")
        check(OPDLoginStatus(system: false, boot: true, used: false).coldBoot == .inactive, "system login off")
        check(OPDLoginStatus(system: true, boot: false, used: false).coldBoot == .inactive, "boot option off")
        check(OPDLoginStatus(system: true, boot: true, used: false).coldBoot == .configured, "configured, not run")
        check(OPDLoginStatus(system: false, boot: true, used: true).coldBoot == .completed, "setting changed since boot")
        var query = OPDLockStatusQuery()
        let warm = query.request(redirectFrom: nil)!
        check(query.finish(warm) == nil, "cache priming cannot request a session switch")
        let first = query.request(redirectFrom: nil)!
        check(query.request(redirectFrom: "lock") == nil, "lock joins existing status query")
        check(query.finish(first) == "lock", "joined lock receives status")
        check(query.finish(first) == nil, "no repeated redirect")
        let stale = query.request(redirectFrom: "before_unlock")!
        query.cancel()
        let current = query.request(redirectFrom: "after_unlock")!
        check(query.finish(stale) == nil, "old completion cannot redirect a new session")
        check(query.finish(current) == "after_unlock", "new request survives delayed completion")

        let decide = OPDLockWakeAction.decide
        let wakePreflight = query.request(redirectFrom: nil)!
        check(query.request(redirectFrom: "display_wake") == nil, "wake joins launch preflight")
        check(query.finish(wakePreflight) == "display_wake", "warm reply retains the wake edge")
        check(decide(0, nil, false, false) == .retry(after: 0.016), "wake before console record")
        check(decide(1, true, false, false) == .retry(after: 0.032), "console before lock flag")
        check(decide(2, true, true, true) == .retry(after: 0.064), "lock before visible display")
        check(decide(3, true, true, false) == .redirect, "continue immediately when visible")
        let cancelled = query.request(redirectFrom: "display_wake")!
        query.cancel()
        check(query.finish(cancelled) == nil, "unlock cancels a pending wake")
        check(query.request(redirectFrom: nil) != nil, "preflight may restart after a cancelled wake")
        query.cancel()
        check(decide(0, true, true, false) == .redirect, "clear display has no mandatory delay")
        check(decide(0, false, true, false) == .cancel, "do not switch off-console")
        check(decide(0, nil, true, false) == .retry(after: 0.016), "wait for an actual console")
        check(decide(4, nil, true, false) == .cancel, "unavailable console cannot trigger a switch")
        check(decide(0, true, false, false) == .retry(after: 0.016), "allow delayed session flag")
        check(decide(4, true, false, false) == .cancel, "never redirect an unlocked session")
        var delay: TimeInterval = 0
        for attempt in 0..<16 {
            if case .retry(let interval) = decide(attempt, true, true, true) {
                delay += interval
            } else {
                check(false, "never redirect through the sleep curtain")
            }
        }
        check(delay >= 1.9 && delay < 2.1, "bounded wake retries")
        check(decide(16, true, true, true) == .cancel, "abort while still asleep")
        check(decide(8, true, true, false) == .redirect, "resume when curtain clears")
        check(!opdCanAdjustFocusedWindow(active: 7, focused: 9, own: 9), "old app cannot move our settings")
        check(!opdCanAdjustFocusedWindow(active: 7, focused: 4, own: 9), "stale focus")
        check(!opdCanAdjustFocusedWindow(active: 0, focused: 0, own: 9), "unknown focus")
        check(opdCanAdjustFocusedWindow(active: 7, focused: 7, own: 9), "active external editor")
    }

    private static func testPenStatus() {
        let legacy = TBPenStatus("enabled=1 battery_source=nvt battery=87 charging=unknown")
        check(!legacy.hasHall && legacy.mask == nil && legacy.strokes == nil, "legacy pen status")
        check(legacy.route == nil, "do not offer a pointer command on a legacy kernel")
        let counters = "pointer_down=4294967295 pointer_up=0"
        for line in ["in_range=0 pointer_requested=1 pointer_active=0",
                     "in_range=1 pointer_requested=2 pointer_active=0 \(counters)",
                     "in_range=1 pointer_requested=0 pointer_active=1 pointer_down=11 pointer_up=-1",
                     "pointer_requested=1 pointer_active=0 \(counters)"] {
            check(TBPenStatus(line).route == nil, "refuse incomplete or malformed pen path")
        }
        for near in 0...1 { for request in 0...1 { for active in 0...1 {
            let line = "enabled=1 in_range=\(near) pointer_requested=\(request) pointer_active=\(active) \(counters)"
            guard let r = TBPenStatus(line).route else {
                check(false, "missing pointer telemetry")
                continue
            }
            check(r.down == UInt32.max && r.up == 0, "do not subtract independent counters")
            check(r.command == "sudo /usr/sbin/sysctl -w kern.tb710fu_pen_pointer=\(1 - request)",
                  "offer the opposite requested setting")
            check(r.status.hasPrefix(near == 1 ? "当前" : "下次靠近"), "route scope")
            check(r.status.contains("移开") == (near == 1 && active != request), "route handover")
        } } }
        let dual = TBPenStatus("hall_age_ms=500 hall_mask=3 tip_down=9 tip_up=8 light_down=2")
        check(dual.mask == 3 && dual.strokes != nil, "dual magnet and stroke counters")
        var test = TBPenTestCounts()
        test.begin(legacy)
        test.begin(dual)
        let missed = TBPenStatus("tip_down=12 tip_up=12")
        check(test.contacts(missed) == "3 / 4" && test.clicks == 0 && test.doubles == 0,
              "driver edges cannot synthesize an AppKit click")
        test.begin(missed)
        check(test.contacts(missed) == "3 / 4" && test.contacts(legacy) == "—", "stable baseline")
        test.down(1, pressure: nil)
        test.up()
        test.down(1, pressure: 0.25)
        test.moved(0.63)
        test.moved(0.20)
        test.point(0, quartz: 0.44, standalone: false)
        test.point(0.40, quartz: 0.32, standalone: true)
        check(test.peak == 63 && test.quartzPeak == 44 && test.pointEvents == 1, "independent event paths")
        test.up()
        test.moved(0.85)
        check(test.peak == 63 && !test.pressed && test.doubles == 0, "track pressure only during contact")
        test.down(2, pressure: nil)
        check(test.quartzPeak == nil && test.pointEvents == 0, "per stroke reset")
        test.point(0.71, quartz: .nan, standalone: true)
        check(test.peak == 71 && test.quartzPeak == nil, "standalone tablet point")
        let spi = TBPenStatus("enabled=1 pro_manual=1 pro_link=0 pro_ack=1 spi_peak=4095 hid_peak=4095")
        check(spi.manualProfile == true && spi.proProfile != nil && spi.pressurePath != nil, "SPI profile independent of BLE")
        check(legacy.manualProfile == nil && legacy.pressurePath == nil, "old kernel lacks profile selection")
        test.up()
        test.down(3, pressure: .nan)
        test.up()
        check(test.clicks == 4 && test.doubles == 1 && test.peak == nil, "macOS double click count exactly two")
        check(test.contacts(TBPenStatus("tip_down=0 tip_up=0")) == "—", "reject counter reset")
        for line in ["hall_mask=3", "hall_mask=0 hall_age_ms=501", "hall_mask=2 hall_age_ms=-1",
                     "hall_mask=4 hall_age_ms=5", "hall_mask=-1 hall_age_ms=-1"] {
            check(TBPenStatus(line).mask == nil, "reject invalid Hall reading \(line)")
        }
        var notices = TBPenNotice()
        check(notices.update(mask: 3, charging: nil) == nil, "silent first reading")
        check(notices.update(mask: 0, charging: nil) != nil, "detach")
        check(notices.update(mask: 1, charging: nil) == "手写笔已吸附", "single sensor")
        for channel in 1...3 {
            let status = TBPenStatus("hall_age_ms=30 hall_mask=\(channel)")
            check(status.position == "已吸附", "either contact is enough for the docked indication")
            let power = TBPenPower(enabled: true, connected: true, level: 47, charging: nil, mask: channel)
            check(power.charging == nil && power.summary == "47%", "Hall is not a charging indication")
        }
        let stale = TBPenPower(enabled: true, connected: true, level: 47, charging: true, mask: nil)
        check(stale.charging == nil, "unknown magnetic state hides stale charging indications")
        check(notices.update(mask: 2, charging: nil) == nil, "no repeated attachment")
        check(notices.update(mask: 3, charging: nil) == nil, "settling does not repeat")
        check(notices.update(mask: 3, charging: true) == "手写笔正在充电", "late charging signal")
        check(notices.update(mask: 3, charging: true) == nil, "no repeated charge")
        check(notices.update(mask: nil, charging: nil) == nil, "missing is not detached")
        check(notices.update(mask: 0, charging: nil) == nil, "silent recovery")
        check(notices.update(mask: 3, charging: nil) == "手写笔已吸附", "dual attachment")
        for (enabled, connected) in [(false, true), (true, false)] {
            let power = TBPenPower(enabled: enabled, connected: connected, level: 72, charging: true, mask: 3)
            check(power.level == nil && power.charging == nil, "ignore stale battery after opt-out or disconnect")
        }
        for level in [nil, -1, 101, 255] as [Int?] {
            let power = TBPenPower(enabled: true, connected: true, level: level, charging: nil, mask: 3)
            check(power.summary == "电量未知", "invalid battery cannot imply empty or charging")
        }
        let empty = TBPenPower(enabled: true, connected: true, level: 0, charging: true, mask: 0)
        check(empty.summary == "0%", "real zero, no lingering charge after detach")
        let full = TBPenPower(enabled: true, connected: true, level: 100, charging: nil, mask: 3)
        check(full.summary == "100%", "full battery alone cannot imply active charging")
        testPenBatterySources()
        testPenDock()
    }

    private static func testPenDock() {
        let valid = "enabled=1 hall_mask=1 hall_age_ms=40 dock=2 dock_phase=on dock_reason=none " +
                    "charging=yes cps_level=46 cps_age_ms=29999"
        func status(_ overrides: String = "") -> TBPenStatus { TBPenStatus(valid + " " + overrides) }
        func power(_ s: TBPenStatus, ble: Bool = false, charge: Bool? = nil) -> TBPenPower {
            TBPenPower(enabled: ble, connected: ble, level: 79, charging: charge, mask: s.mask, dock: s.dock)
        }
        func radio(_ mode: Int, count: Int = 5, seen: Int = 1, errors: Int = 0) -> TBPenScanProgress? {
            TBPenScanProgress("requested=1 mode=\(mode) reports=32 extended=\(count) pen=\(seen) " +
                              "starts=3 errors=\(errors) last=0x0")
        }
        var trigger = TBPenDockTrigger()
        let attached = status("dock_peer=1")
        let dockCutoff = status("dock_peer=1 dock=3 dock_phase=stopped dock_reason=limit cps_level=-1")
        let removed = status("dock_peer=2 dock=1 hall_mask=0")
        check(!trigger.begin(attached, allowed: false), "disabled by default")
        for invalid in ["", "dock_peer=1 cps_age_ms=30000", "dock_peer=1 hall_age_ms=501",
                        "dock_peer=1 dock_phase=stopped dock_reason=hot",
                        "dock_peer=1 dock=0 dock_phase=waiting", "dock_peer=2", "dock_peer=1 cps_level=-1"] {
            check(!trigger.begin(status(invalid), allowed: true), "dock needs address plus status " + invalid)
        }
        check(trigger.begin(attached, allowed: true), "first confirmed attachment")
        for again in [attached, TBPenStatus(), status("dock_peer=1 hall_mask=3"), dockCutoff] {
            check(!trigger.begin(again, allowed: true), "no repeat or new link on stale Hall")
        }
        check(!trigger.begin(removed, allowed: true), "detach rearms")
        check(trigger.begin(dockCutoff, allowed: true), "100 percent cutoff is a real status packet")
        check(!trigger.begin(dockCutoff, allowed: false), "explicit opt out")
        func sample(_ value: Int, matched: Int, other: Int = 0, link: Int = 0,
                    errors: Int = 0, mode: Int = 3) -> TBPenScanProgress {
            TBPenScanProgress("mode=\(mode) reports=\(value+8) extended=\(value+7) starts=3 " +
                              "errors=\(errors) pen=\(value) dock_link=\(link) " +
                              "dock_match=\(matched) dock_other=\(other)")!
        }
        let base = sample(3, matched: 2)
        let match = sample(5, matched: 4)
        let real = sample(5, matched: 4, link: 1)
        check(match.onlyDockReports(since: base), "fresh matching radio reports")
        check(real.oneDockLink(since: match), "one successful matching central link")
        for rejected in [base, sample(4, matched: 2), sample(6, matched: 4),
                         sample(5, matched: 4, other: 1), sample(5, matched: 4, errors: 1),
                         sample(5, matched: 4, mode: 2), real] {
            check(!rejected.onlyDockReports(since: base), "stale, mixed or concurrent radio session")
        }
        for rejected in [base, match, sample(6, matched: 4, link: 1), sample(5, matched: 4, link: 2),
                         sample(5, matched: 4, other: 1, link: 1), sample(5, matched: 4, link: 1, mode: 1)] {
            check(!rejected.oneDockLink(since: match), "no unique address-checked link")
        }
        check(!real.oneDockLink(since: nil) && !match.onlyDockReports(since: radio(3)),
              "missing driver counters cannot authorize a link")
        let common = "mode=3 starts=1 errors=0 dock_link=0 dock_other=0 tip_link=0 "
        let tipStart = TBPenScanProgress(common + "reports=8 extended=7 pen=0 dock_match=0 tip_match=0 tip_other=0")
        let tipOK = TBPenScanProgress(common + "reports=9 extended=8 pen=1 dock_match=0 tip_match=1 tip_other=0")
        let tipMixed = TBPenScanProgress(common + "reports=10 extended=9 pen=1 dock_match=1 tip_match=0 tip_other=1")
        check(tipOK?.noCandidates(since: tipStart)?.contains("笔尖地址一致") == true &&
              tipOK?.onlyDockReports(since: tipStart) == false &&
              tipMixed?.onlyDockReports(since: tipStart) == false, "tip and dock cannot authorize each other")
        check(status("tip_peer=1 command=2 pending=0 ack=1 rc=0 dock=1 hall_mask=0")
            .discovery?.contains("笔尖") == true, "tip address confirmation while searching off the dock")
        let peer = "mode=3 reports=8 extended=7 starts=1 errors=0 dock_link=0 "
        let first = TBPenScanProgress(peer + "pen=0 dock_match=0 dock_other=0")
        let same = TBPenScanProgress(peer + "pen=1 dock_match=1 dock_other=0")
        let other = TBPenScanProgress(peer + "pen=0 dock_match=0 dock_other=1")
        check(same?.noCandidates(since: first)?.contains("地址一致") == true &&
              other?.noCandidates(since: first)?.contains("不符") == true &&
              same?.noCandidates(since: same) == nil, "dock comparison belongs to this search")
        check(status("dock_peer=1").dockPeerHint != nil &&
              status("dock_peer=2").dockPeerHint == nil &&
              status("dock_peer=2 dock=1 hall_mask=0").dockPeerHint != nil &&
              status("dock_peer=1 hall_age_ms=501").dockPeerHint == nil &&
              status("dock_peer=1 enabled=0").dockPeerHint == nil, "respect dock state and freshness")
        let initial = radio(3)
        check(radio(1)?.noCandidates(since: initial)?.contains("传统") == true, "legacy scan guidance")
        check(radio(3, count: 6)?.noCandidates(since: initial)?.contains("扩展广播") == true,
              "extended traffic without a matching pen")
        check(radio(3, count: 6, seen: 2)?.noCandidates(since: initial)?.contains("Tab Pen Pro") == true,
              "current manual search saw a pen only on the radio")
        check(initial?.noCandidates(since: initial) == nil && initial?.noCandidates(since: nil) == nil &&
              radio(3, seen: 0)?.noCandidates(since: initial) == nil, "never reuse a previous radio sighting")
        check(radio(3, errors: 1)?.noCandidates(since: initial)?.contains("错误") == true,
              "stalled scan with a new error")
        check(radio(4) == nil && radio(3, count: 0) == nil && TBPenScanProgress("mode=3") == nil,
              "malformed radio counters")
        let good = power(status())
        check(good.level == 46 && good.charging == true && good.detail == "46% · 笔座", "CPS without Bluetooth")
        check(power(status("dock=3 charging=no cps_level=0"), ble: true, charge: true).summary == "0% · 未在充电",
              "fresh zero and explicit no from receiver take precedence over Bluetooth")
        for condition in ["dock=0", "dock=1", "dock=4", "hall_mask=0", "enabled=0", "hall_age_ms=501",
                          "dock_phase=starting", "dock_phase=off", "charging=full", "charging=bad",
                          "cps_level=-1", "cps_level=101", "cps_age_ms=30000", "cps_age_ms=-1"] {
            let p = power(status(condition))
            check(p.charging == nil && p.level == nil, "reject invalid CPS status \(condition)")
        }
        let settling = status("dock=0 dock_phase=waiting")
        check(settling.mask == nil && settling.dock.settling, "pending single Hall cannot announce contact")
        check(power(status("dock=1 hall_mask=0"), ble: true, charge: true).charging == nil, "removal wins over BLE")
        check(power(status("cps_age_ms=30000"), ble: true, charge: true).charging == true, "independent live BAS")
        check(power(status("charging=unknown")).charging == nil, "percentage cannot imply current")
        let stopped = "dock_phase=stopped charging=unknown "
        for (reason, expected) in [("hot", TBPenCharge.hot), ("cold", .cold), ("dock-fault", .misplaced),
                                   ("limit", .limit), ("ept", .stopped), ("irq-ack", .stopped)] {
            let p = power(status(stopped + "dock_reason=" + reason), ble: true, charge: true)
            check(p.charging == false && p.state == expected && p.level == 79, "blocked transmitter \(reason)")
        }
        let cutoff = status(stopped + "dock_reason=limit cps_level=-1 cps_age_ms=-1")
        let past = power(cutoff)
        check(past.historical && past.level == nil && past.charging == false &&
              past.detail == "上次 100% · 笔座" && past.summary == "上次 100% · 笔座 · 已停充",
              "limit preserves the reason without an invented live percentage")
        let pastBanner = TBPenBanner("手写笔充电已暂停", attached: true, power: past)
        check(pastBanner.level == nil && pastBanner.subtitle.contains("上次"), "no stale battery gauge")
        check(power(status(stopped + "dock_reason=limit hall_age_ms=501")).detail == nil,
              "expired Hall data cannot revive an old cutoff")
        let verified = power(cutoff, ble: true, charge: true)
        check(!verified.historical && verified.detail == "79% · 蓝牙" && verified.summary == "79% · 已停充",
              "real BLE percentage wins over the historical limit")
        let old = TBPenNVT.Reading(level: 62, type: 5, at: .now, historical: true)
        let stale = TBPenPower(enabled: false, connected: false, level: nil, charging: nil,
                               mask: cutoff.mask, nvt: old, dock: cutoff.dock)
        check(stale.detail == past.detail, "current attachment cutoff supersedes the writing history")
        let full = power(status(stopped + "dock_reason=full charging=full cps_level=100"))
        check(full.summary == "100% · 已充满" && full.charging == false, "fresh terminal packet")
        check(power(status(stopped + "dock_reason=full charging=full cps_age_ms=30000")).level == nil,
              "terminal packet also expires")
        var notice = TBPenNotice()
        check(notice.update(mask: 0, charging: nil) == nil, "initial removal is silent")
        check(notice.update(mask: 1, charging: nil) == "手写笔已吸附", "one confirmed attach")
        check(notice.update(mask: 3, charging: true, hasLevel: true, state: .charging) == "手写笔正在充电",
              "late ACK and percentage update together")
        check(notice.update(mask: 2, charging: false, hasLevel: true, state: .full) == "手写笔已充满",
              "charging to full")
        check(notice.update(mask: 2, charging: false, hasLevel: true, state: .full) == nil, "full once")
        check(notice.update(mask: 2, charging: false, state: .stopped) == nil, "silent full expiry")
        check(notice.update(mask: 0, charging: nil) == "已取下手写笔", "single detach")
        let wrong = power(status(stopped + "dock_reason=dock-fault"))
        let banner = TBPenBanner("手写笔充电已暂停", attached: true, power: wrong)
        check(banner.subtitle == "请重新对准笔座" && banner.level == nil, "actionable fault without fake percentage")
        check(status("command=1 pending=0 ack=1 rc=0").discovery == nil, "support ACK is not pairing")
        check(status("command=2 pending=1 ack=1 rc=0").discovery?.contains("正在请求") == true, "pending search")
        check(status("command=2 pending=0 ack=1 rc=0").discovery?.contains("已确认") == true, "search confirmed")
        check(status("command=2 pending=0 ack=0 rc=-3").discovery?.contains("未确认") == true, "search rejected")
    }

    private static func testPenBatterySources() {
        let start = ContinuousClock.now
        func frame(_ samples: Int, _ value: Int, type: Int? = nil, age: Int = 0,
                   source: String = "nvt", visible: Int = 1, mask: Int = 0) -> TBPenStatus {
            let model = type.map { " pen_type=\($0)" } ?? ""
            return TBPenStatus("enabled=1 in_range=\(visible) samples=\(samples) age_ms=\(age) " +
                "battery_source=\(source) battery=\(value) hall_mask=\(mask) hall_age_ms=1" + model)
        }
        for type in [1, 2, 3, 5, 6] {
            var nvt = TBPenNVT()
            nvt.observe(frame(1, 1, type: type, age: 39), at: start)
            check(nvt.current(at: start)?.level == 1, "identified Bluetooth model may report one percent")
        }
        for bad in [frame(1, 0, type: 5), frame(1, 101, type: 5), frame(1, 70, type: 5, age: 40),
                    frame(1, 70, type: 5, source: "unknown"), frame(1, 70, type: 5, visible: 0),
                    TBPenStatus("enabled=0 pen_type=5 battery_source=nvt battery=70 age_ms=1 in_range=1")] {
            var nvt = TBPenNVT()
            nvt.observe(bad, at: start)
            check(nvt.current(at: start) == nil, "reject absent, stale, disabled or invalid readings")
        }
        for type in [4, 7, 0, 8, 255] {
            var nvt = TBPenNVT()
            nvt.observe(frame(1, 70, type: type), at: start)
            nvt.observe(frame(2, 70, type: type), at: start + .seconds(1))
            check(nvt.current(at: start + .seconds(1)) == nil, "exclude non-percentage pen type \(type)")
        }
        for type in [nil, -1] as [Int?] {
            var nvt = TBPenNVT()
            nvt.observe(frame(1, 1, type: type), at: start)
            nvt.observe(frame(2, 1, type: type), at: start + .seconds(1))
            check(nvt.current(at: start + .seconds(1)) == nil, "do not turn a low flag into one percent")
            nvt.observe(frame(3, 70, type: type), at: start + .seconds(2))
            nvt.observe(frame(3, 70, type: type), at: start + .seconds(2))
            check(nvt.current(at: start + .seconds(2)) == nil, "same packet is not a second observation")
            nvt.observe(frame(4, 69, type: type), at: start + .seconds(3))
            check(nvt.current(at: start + .seconds(3)) == nil, "changed level restarts confirmation")
            nvt.observe(frame(5, 69, type: type), at: start + .seconds(4))
            let estimate = nvt.current(at: start + .seconds(4))
            check(estimate?.level == 69 && estimate?.source == "触控估计", "confirmed legacy estimate")
            nvt.observe(frame(1, 69, type: type), at: start + .seconds(5))
            check(nvt.current(at: start + .seconds(5)) == nil, "counter reset clears the old reading")
        }
        var nvt = TBPenNVT()
        nvt.observe(frame(10, 70, type: 5), at: start)
        let live = nvt.current(at: start)
        let ble = TBPenPower(enabled: true, connected: true, level: 0, charging: nil, mask: 0, nvt: live)
        check(ble.detail == "0% · 蓝牙", "valid Bluetooth zero takes precedence")
        let fallback = TBPenPower(enabled: true, connected: true, level: nil, charging: nil, mask: 0, nvt: live)
        check(fallback.detail == "70% · 笔上报" && fallback.charging == nil, "fresh panel fallback")
        var duplicate = nvt
        duplicate.observe(frame(10, 70, type: 5), at: start + .seconds(4))
        check(duplicate.current(at: start + .seconds(4)) == nil, "repeat polling cannot refresh the same sample")
        var switched = nvt
        switched.observe(frame(11, 70, type: -1), at: start + .seconds(1))
        check(switched.current(at: start + .seconds(1)) == nil, "do not inherit confidence after losing type")
        switched.observe(frame(12, 70, type: -1), at: start + .seconds(2))
        check(switched.current(at: start + .seconds(2))?.source == "触控估计", "unknown type needs new evidence")
        nvt.observe(frame(10, 0, type: -1, visible: 0), at: start + .seconds(1))
        check(nvt.current(at: start + .seconds(1)) == nil, "hide a departed pen while away from the dock")
        let departed = nvt.forDisplay(at: start + .seconds(1))
        check(departed?.historical == true && departed?.level == 70 &&
              nvt.forDisplay(at: start + .seconds(120)) == nil, "departure only preserves bounded display history")
        var again = nvt
        again.observe(frame(11, 0, visible: 1), at: start + .seconds(2))
        check(again.forDisplay(at: start + .seconds(2)) == nil, "do not carry history to a new proximity")
        again = nvt
        again.observe(TBPenStatus(), at: start + .seconds(2))
        check(again.forDisplay(at: start + .seconds(2)) == nil, "missing measurements clear display history")
        nvt.observe(frame(10, 0, type: -1, visible: 0, mask: 1), at: start + .seconds(3))
        let past = TBPenPower(enabled: false, connected: false, level: 5, charging: true, mask: 1,
                              nvt: nvt.current(at: start + .seconds(119)))
        check(past.detail == "上次 70% · 笔上报" && past.charging == nil, "dock uses labelled history")
        check(nvt.current(at: start + .seconds(120)) == nil, "history age includes time before docking")
        var replaced = nvt
        replaced.observe(frame(11, 0, type: 6, visible: 0, mask: 1), at: start + .seconds(4))
        check(replaced.current(at: start + .seconds(4)) == nil, "different model invalidates history")
        nvt.observe(frame(10, 0, visible: 0), at: start + .seconds(4))
        nvt.observe(frame(10, 0, visible: 0, mask: 3), at: start + .seconds(5))
        check(nvt.current(at: start + .seconds(5)) == nil, "redocking cannot revive a detached pen")

        var notice = TBPenNotice()
        _ = notice.update(mask: 0, charging: nil, now: start)
        _ = notice.update(mask: 1, charging: nil, now: start)
        check(notice.update(mask: 3, charging: nil, hasLevel: true, now: start + .seconds(2)) == "手写笔电量",
              "allow one delayed battery reading")
        check(notice.update(mask: 3, charging: nil, hasLevel: true, now: start + .seconds(3)) == nil,
              "no repeated battery notifications")
        _ = notice.update(mask: 0, charging: nil, now: start + .seconds(4))
        check(notice.update(mask: 0, charging: nil, hasLevel: true, now: start + .seconds(15)) == nil,
              "no surprise notice far from a transition")
    }

    private static func testRotationAndCoords() {
        check(opdNormalizeRotationDeg(0) == 0, "norm 0")
        check(opdNormalizeRotationDeg(90) == 90, "norm 90")
        check(opdNormalizeRotationDeg(180) == 180, "norm 180")
        check(opdNormalizeRotationDeg(270) == 270, "norm 270")
        check(opdNormalizeRotationDeg(-90) == 270, "norm -90")
        check(opdNormalizeRotationDeg(450) == 90, "norm 450")

        check(opdIsLandscapeRotation(0), "0 is landscape")
        check(!opdIsLandscapeRotation(90), "90 is portrait")
        check(opdIsLandscapeRotation(180), "180 is landscape")
        check(!opdIsLandscapeRotation(270), "270 is portrait")

        let q = CGRect(x: 100, y: 24, width: 1000, height: 700)
        let ak = opdQuartzToAppKitRect(q, primaryScreenMaxY: 840)
        checkRect(ak, CGRect(x: 100, y: 116, width: 1000, height: 700), "quartz -> appkit")
        let back = opdAppKitToQuartzRect(ak, primaryScreenMaxY: 840)
        checkRect(back, q, "appkit -> quartz roundtrip")

        let landVF = CGRect(x: 0, y: 60, width: 1260, height: 756)
        let portVF = CGRect(x: 0, y: 60, width: 840, height: 1176)
        check(opdShouldTriggerRotationAdapt(oldDeg: 0, newDeg: 90, oldVisible: landVF, newVisible: portVF), "0->90 triggers")
        check(!opdShouldTriggerRotationAdapt(oldDeg: 0, newDeg: 0, oldVisible: landVF, newVisible: CGRect(x: 0, y: 50, width: 1008, height: 600)), "same deg scale change ignored")
    }

    private static func testAdaptableWindowFilter() {
        check(opdIsAdaptableWindow(role: "AXWindow", subrole: "AXStandardWindow", isMinimized: false, isFullScreen: false, isSizeSettable: true), "standard resizable")
        check(opdIsAdaptableWindow(role: "AXWindow", subrole: "", isMinimized: false, isFullScreen: false, isSizeSettable: true), "empty subrole resizable")
        check(!opdIsAdaptableWindow(role: "AXWindow", subrole: "AXStandardWindow", isMinimized: false, isFullScreen: false, isSizeSettable: false), "fixed size rejected")
        check(!opdIsAdaptableWindow(role: "AXWindow", subrole: "AXStandardWindow", isMinimized: true, isFullScreen: false, isSizeSettable: true), "minimized rejected")
        check(!opdIsAdaptableWindow(role: "AXWindow", subrole: "AXStandardWindow", isMinimized: false, isFullScreen: true, isSizeSettable: true), "fullscreen rejected")
        check(!opdIsAdaptableWindow(role: "AXWindow", subrole: "AXDialog", isMinimized: false, isFullScreen: false, isSizeSettable: true), "dialog rejected")
        check(!opdIsAdaptableWindow(role: "AXWindow", subrole: "AXFloatingWindow", isMinimized: false, isFullScreen: false, isSizeSettable: true), "floating rejected")
        check(!opdIsAdaptableWindow(role: "AXSheet", subrole: "AXStandardWindow", isMinimized: false, isFullScreen: false, isSizeSettable: true), "sheet rejected")
    }

    private static func testWindowAdaptGeometry() {
        let landVF = CGRect(x: 0, y: 60, width: 1260, height: 756)
        let portVF = CGRect(x: 0, y: 60, width: 840, height: 1176)

        // 1. Near-full window fills new visible frame in both directions
        let nearFullLand = CGRect(x: 8, y: 66, width: 1244, height: 740)
        checkRect(opdComputeAdaptedWindowFrame(current: nearFullLand, oldVisible: landVF, newVisible: portVF), portVF, "near-full land -> port")
        checkRect(opdComputeAdaptedWindowFrame(current: portVF, oldVisible: portVF, newVisible: landVF), landVF, "full port -> land")

        // 2. Same-orientation (90 <-> 270): in-bounds stays nil, out-of-bounds clamps
        let mid = CGRect(x: 200, y: 120, width: 600, height: 500)
        check(opdComputeAdaptedWindowFrame(current: mid, oldVisible: landVF, newVisible: landVF) == nil, "same orient in-bounds unchanged")
        let oob = CGRect(x: 900, y: 120, width: 600, height: 500)
        checkRect(opdComputeAdaptedWindowFrame(current: oob, oldVisible: landVF, newVisible: landVF), CGRect(x: 660, y: 120, width: 600, height: 500), "same orient oob clamped")

        // 3. Single-axis near-full width: stays full width, height scales proportionally
        let wideOnly = CGRect(x: 0, y: 400, width: 1260, height: 378) // ratioH = 0.5
        if let adapted = opdComputeAdaptedWindowFrame(current: wideOnly, oldVisible: landVF, newVisible: portVF) {
            check(abs(adapted.width - 840) <= 1, "wideOnly stays full width: \(adapted)")
            check(abs(adapted.height - 588) <= 2, "wideOnly scales height to 50%: \(adapted)")
            check(adapted.minX >= portVF.minX && adapted.maxX <= portVF.maxX && adapted.minY >= portVF.minY && adapted.maxY <= portVF.maxY, "wideOnly inside portVF")
        } else {
            check(false, "wideOnly should adapt")
        }

        // 4. Centered non-full window preserves centered alignment and scales cleanly
        let centered = CGRect(x: 315, y: 249, width: 630, height: 378) // 50% x 50%, centered
        if let adapted = opdComputeAdaptedWindowFrame(current: centered, oldVisible: landVF, newVisible: portVF) {
            check(abs(adapted.width - 420) <= 2 && abs(adapted.height - 588) <= 2, "centered 50% scaled: \(adapted)")
            check(abs(adapted.midX - portVF.midX) <= 2 && abs(adapted.midY - portVF.midY) <= 2, "centered stays centered: \(adapted)")
        } else {
            check(false, "centered should adapt")
        }

        // 5. Left-docked window stays left-docked
        let leftWin = CGRect(x: 0, y: 60, width: 630, height: 756) // 50% x 100%, left
        if let adapted = opdComputeAdaptedWindowFrame(current: leftWin, oldVisible: landVF, newVisible: portVF) {
            check(abs(adapted.minX - 0) <= 1, "leftWin stays left: \(adapted)")
            check(abs(adapted.height - 1176) <= 1, "leftWin stays full height: \(adapted)")
        } else {
            check(false, "leftWin should adapt")
        }

        // 6. Small window avoids getting crushed below min floor (360x320)
        let smallPort = CGRect(x: 170, y: 400, width: 500, height: 400) // ratioH = 400/1176 = 0.34 -> 257 < 320
        if let adapted = opdComputeAdaptedWindowFrame(current: smallPort, oldVisible: portVF, newVisible: landVF) {
            check(adapted.height >= 320, "small window height floor respected: \(adapted)")
        } else {
            check(false, "smallPort should adapt")
        }
    }

    private static func testClampOriginAfterResize() {
        let vf = CGRect(x: 0, y: 60, width: 672, height: 924)
        // Fits cleanly -> nil
        check(opdClampOriginAfterResize(actual: CGRect(x: 10, y: 100, width: 600, height: 500), targetVisible: vf) == nil, "fits cleanly -> nil")
        // Overflows right edge due to minSize
        if let pt = opdClampOriginAfterResize(actual: CGRect(x: 200, y: 100, width: 600, height: 500), targetVisible: vf) {
            check(abs(pt.x - 72) <= 1 && abs(pt.y - 100) <= 1, "right overflow pushed left: \(pt)")
        } else {
            check(false, "right overflow should clamp")
        }
        // Wider than visible frame -> pin left edge at minX
        if let pt = opdClampOriginAfterResize(actual: CGRect(x: 50, y: 100, width: 720, height: 500), targetVisible: vf) {
            check(abs(pt.x - 0) <= 1, "wider than screen pinned left: \(pt)")
        } else {
            check(false, "wider than screen should clamp")
        }
    }

    private static func testDoubleTapDetector() {
        var det = OPDDoubleTapDetector()
        // Native clickCount == 2
        check(!det.recordMouseDown(timestamp: 1.00, location: CGPoint(x: 100, y: 200), clickCount: 1), "native 1st click")
        check(det.recordMouseDown(timestamp: 1.15, location: CGPoint(x: 102, y: 198), clickCount: 2), "native 2nd click")
        // Triple click does not re-trigger
        check(!det.recordMouseDown(timestamp: 1.28, location: CGPoint(x: 102, y: 198), clickCount: 3), "triple click ignored")

        // Touch-synthesized clickCount == 1 pair within interval & jitter tolerance
        check(!det.recordMouseDown(timestamp: 2.00, location: CGPoint(x: 300, y: 400), clickCount: 1), "touch 1st tap")
        check(det.recordMouseDown(timestamp: 2.22, location: CGPoint(x: 314, y: 412), clickCount: 1), "touch 2nd tap (18.4pt jitter)")
        // Immediate 3rd tap starts a fresh sequence (not another double tap)
        check(!det.recordMouseDown(timestamp: 2.38, location: CGPoint(x: 314, y: 412), clickCount: 1), "touch 3rd tap resets")

        // Too far apart in distance
        det.reset()
        check(!det.recordMouseDown(timestamp: 3.00, location: CGPoint(x: 100, y: 100), clickCount: 1), "far 1st")
        check(!det.recordMouseDown(timestamp: 3.15, location: CGPoint(x: 160, y: 100), clickCount: 1), "far 2nd rejected")

        // Too slow
        det.reset()
        check(!det.recordMouseDown(timestamp: 4.00, location: CGPoint(x: 100, y: 100), clickCount: 1, maxInterval: 0.40), "slow 1st")
        check(!det.recordMouseDown(timestamp: 4.55, location: CGPoint(x: 101, y: 100), clickCount: 1, maxInterval: 0.40), "slow 2nd rejected")

        // Reset cancels pending tap
        det.reset()
        check(!det.recordMouseDown(timestamp: 5.00, location: CGPoint(x: 100, y: 100), clickCount: 1), "reset 1st")
        det.reset()
        check(!det.recordMouseDown(timestamp: 5.10, location: CGPoint(x: 100, y: 100), clickCount: 1), "after reset 2nd")
    }

    private static func testPointMatchesFocusedInput() {
        let box = CGRect(x: 200, y: 600, width: 400, height: 36)
        check(opdPointMatchesFocusedInput(clickPoint: CGPoint(x: 350, y: 618), focusedFrame: box), "inside box")
        check(opdPointMatchesFocusedInput(clickPoint: CGPoint(x: 190, y: 644), focusedFrame: box, tolerance: 16), "within tolerance")
        check(!opdPointMatchesFocusedInput(clickPoint: CGPoint(x: 50, y: 100), focusedFrame: box, tolerance: 16), "outside box")
        check(opdPointMatchesFocusedInput(clickPoint: CGPoint(x: 50, y: 100), focusedFrame: .zero), "empty frame allowed")
    }

    private static func testMultiDisplayOrientationAndWindowScoping() {
        // Internal panel to the left and below the external main display.
        let panel = CGRect(x: -1600, y: -180, width: 1600, height: 1000)
        check(opdTouchPosition(x: 0, y: 0, screen: panel) == CGPoint(x: -1600, y: 820),
              "top-left origin must follow the internal panel")
        check(opdTouchPosition(x: 1, y: 1, screen: panel) == CGPoint(x: 0, y: -180),
              "bottom-right must retain the negative desktop origin")
        for deg in [0, 90, 180, 270] {
            let landscape = opdIsLandscapeRotation(deg)
            let frame = CGRect(x: landscape ? -1600 : -1000, y: -180,
                               width: landscape ? 1600 : 1000, height: landscape ? 1000 : 1600)
            let center = opdTouchPosition(x: 0.5, y: 0.5, screen: frame)
            check(center == CGPoint(x: frame.midX, y: frame.midY), "panel center")
            let quartz = opdAppKitToQuartzRect(frame, primaryScreenMaxY: 1080)
            checkRect(opdQuartzToAppKitRect(quartz, primaryScreenMaxY: 1080), frame,
                      "Quartz origin must be the external main screen")
            let inside = CGRect(x: -900, y: 100, width: 700, height: 500)
            let outside = CGRect(x: 100, y: 100, width: 1400, height: 900)
            let spanning = CGRect(x: -200, y: 100, width: 1200, height: 600)
            check(opdShouldAdaptWindowOnBuiltinRotation(windowFrameAppKit: inside, builtinScreenFrame: frame),
                  "tablet window must adapt")
            for other in [outside, spanning, CGRect.zero] {
                check(!opdShouldAdaptWindowOnBuiltinRotation(windowFrameAppKit: other, builtinScreenFrame: frame),
                      "external or empty window must stay unchanged")
            }
        }
    }
}
