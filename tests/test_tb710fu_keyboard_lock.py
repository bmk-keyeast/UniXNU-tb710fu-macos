"""Source checks for the Aqua keyboard. These do not exercise loginwindow."""
from pathlib import Path
import unittest


APP = Path(__file__).resolve().parents[1] / "tools/tb710fu-touch-suite/OPDTouchControl"
FOCUS = (APP / "Keyboard/OPDFocusMonitor.swift").read_text(encoding="utf-8")
PANEL = (APP / "Keyboard/OPDKeyboardPanel.swift").read_text(encoding="utf-8")
UI = (APP / "OPDLiquidGlassUI.swift").read_text(encoding="utf-8")


def section(source, start, end):
    first = source.index(start)
    return source[first:source.index(end, first + len(start))]


class KeyboardLock(unittest.TestCase):
    def test_tap_probes_route_before_ax_hit_testing(self):
        # Checking a returned PID is too late if SwiftUI is already re-entered.
        self.assertNotIn("AXUIElementCreateSystemWide(", FOCUS)
        self.assertEqual(FOCUS.count("AXUIElementCopyElementAtPosition("), 2)
        for start, end in (("func evaluateDoubleTapShowAsync(", "func scheduleEarlyMouseDownCheck("),
                           ("func evaluateSystemFocusedElementAsync(", "func evaluateFocusedElementAsync(")):
            probe = section(FOCUS, start, end)
            order = ["NSApp.window(withWindowNumber:", "axQueue.async", "Self.externalTarget(",
                     "AXUIElementCreateApplication(", "AXUIElementSetMessagingTimeout(app,",
                     "Self.externalFocus(app)", "AXUIElementCopyElementAtPosition(app,",
                     "Self.externalOwner(el)", "kAXParentAttribute"]
            offsets = [probe.index(step) for step in order]
            self.assertEqual(offsets, sorted(offsets))
        target = section(FOCUS, "func externalTarget(", "func externalFocus(")
        self.assertIn("pid > 0 && pid != getpid()", target)
        local = section(FOCUS, "func showForLocalEditor(", "func evaluateDoubleTapShowAsync(")
        self.assertIn("editor.isEditable", local)
        self.assertIn("lastFocusedElement = nil", local)
        self.assertNotIn("AXUIElement", local)
        self.assertNotIn("editor.string", local)

    def test_missing_observer_retries_only_on_trusted_desktop_refresh(self):
        desktop = section(FOCUS, "private var isUnlockedDesktop:", "private func handleFrontAppChanged(")
        self.assertIn("geteuid() >= 500 && !isSessionScreenLocked()", desktop)
        front = section(FOCUS, "private func handleFrontAppChanged(", "private func attachObserver(")
        self.assertIn("guard AXIsProcessTrusted() else {\n            detachObserver()\n            return", front)
        self.assertIn("let switched = (pid != activePID)\n        if switched {\n            suppressedElementHash = 0", front)
        retry = "if switched || (observer == nil && observerInstall == nil && isUnlockedDesktop) {\n            attachObserver(to: pid)"
        self.assertLess(front.index("guard AXIsProcessTrusted()"), front.index(retry))
        up = section(FOCUS, "func reevaluateAfterExternalTap(", "func scheduleShortFollowupCheck(")
        self.assertIn("&& pid != activePID {", up)
        self.assertNotIn("observer == nil", up)
        self.assertEqual(FOCUS.count("attachObserver(to: pid)"), 2)

    def test_create_or_both_subscriptions_can_fail_without_losing_fallback_pid(self):
        attach = section(FOCUS, "private func attachObserver(", "private func detachObserver(")
        ordered = ["detachObserver()", "activePID = pid", "let revision = observerRevision",
                   "let install = DispatchWorkItem", "AXObserverCreate(",
                   "guard err == .success, let obs = created else {",
                   "guard self.observerRevision == revision else { return }",
                   "self.observerInstall = nil",
                   "let focusStatus = AXObserverAddNotification(obs, app, kAXFocusedUIElementChangedNotification",
                   "let windowStatus = AXObserverAddNotification(obs, app, kAXFocusedWindowChangedNotification",
                   "guard self.observerRevision == revision, self.isStarted else {",
                   "if focusStatus != .success && windowStatus != .success { return }",
                   "self.observer = obs", "self.observedApp = app", "CFRunLoopAddSource(",
                   "observerInstall = install", "queue.async(execute: install)"]
        offsets = [attach.index(statement) for statement in ordered]
        self.assertEqual(offsets, sorted(offsets))
        self.assertEqual(attach.count("detachObserver()"), 1)
        self.assertNotIn("activePID = 0", attach)
        completion = section(attach, "let windowStatus =", "if focusStatus != .success")
        self.assertIn("DispatchQueue.main.async", completion)
        self.assertIn("Self.unregister(obs, from: app)", completion)
        self.assertIn("self.observerInstall = nil", completion)
        detach = section(FOCUS, "private func detachObserver(", "private func handleAXNotification(")
        for statement in ("observerRevision &+= 1", "observerInstall?.cancel()", "observer = nil"):
            self.assertIn(statement, detach)

    def test_secure_double_tap_and_async_completion(self):
        tap = section(FOCUS, "func evaluateDoubleTapShowAsync(", "func scheduleEarlyMouseDownCheck(")
        prefix = tap[:tap.index("if IsSecureEventInputEnabled()")]
        self.assertIn("guard !isSessionScreenLocked()", prefix)
        self.assertIn("kbd.silenceOnExternalKeyboard", prefix)
        self.assertIn('"doubleTap_secure"', tap)
        self.assertIn("self.doubleTapGeneration == gen, !self.isSessionScreenLocked()",
                      section(tap, "doubleTapGeneration &+= 1", "kbd.show("))

    def test_focus_and_final_show_check_before_side_effects(self):
        focus = section(FOCUS, "func applyInspectionResult(", "lastFocusedElement = res.element")
        self.assertIn("guard !isSessionScreenLocked()", focus)
        show = section(PANEL, "func show(animated:", "visibilityGeneration &+= 1")
        self.assertIn("guard focusMonitor?.isSessionScreenLocked() != true", show)

    def test_both_session_edges_cancel_old_work(self):
        lock = section(UI, "func handleScreenIsLockedNotification(", "func handleScreenIsUnlockedNotification(")
        unlock = section(UI, "func handleScreenIsUnlockedNotification(", "func redirectNativeLockToOPDUnlock(")
        self.assertIn("focusMonitor?.screenLockChanged(true)", lock)
        self.assertIn("focusMonitor?.screenLockChanged(false)", unlock)
        edge = section(FOCUS, "func screenLockChanged(", "func isSessionScreenLocked(")
        self.assertIn("notifiedScreenLocked = locked", edge)
        self.assertIn("invalidateSessionRequests()", edge)
        reset = section(FOCUS, "func invalidateSessionRequests(", "func screenLockChanged(")
        for statement in ("cancelPendingDebounces()", "evalGeneration &+= 1",
                          "doubleTapGeneration &+= 1", "doubleTapDetector.reset()",
                          "lastSessionChange = CACurrentMediaTime()"):
            self.assertIn(statement, reset)
        self.assertIn("self.lastSessionChange == sessionChange", FOCUS)
        self.assertIn("timestamp > lastSessionChange", FOCUS)

    def test_login_window_session_is_separate(self):
        state = section(FOCUS, "func isSessionScreenLocked(", "func checkSecureInputTransition(")
        self.assertLess(state.index("guard geteuid() >= 500 else { return false }"),
                        state.index("if notifiedScreenLocked { return true }"))
        self.assertIn('dict["CGSSessionScreenIsLocked"]', state)

    def test_delayed_events_use_original_session(self):
        self.assertEqual(FOCUS.count("let tDown = ev.timestamp"), 2)
        self.assertIn("let tUp = ev.timestamp", FOCUS)
        direct = section(FOCUS, "directTouchMonitor = NSEvent", "bridge?.onTouchScreenEdge =")
        self.assertIn("let tNow = ev.timestamp", direct)
        self.assertIn("tNow > self.lastSessionChange", direct)
        self.assertEqual(FOCUS.count("received > self.lastSessionChange"), 2)
        self.assertIn("awaitingNewClickSequence = true", FOCUS)
        self.assertIn("if clickCount == 1 { awaitingNewClickSequence = false }", FOCUS)
        self.assertIn("clickCount: awaitingNewClickSequence ? 1 : clickCount", FOCUS)

    def test_unlock_before_console_activation(self):
        self.assertIn("focusMonitor?.deferKeyboardUnlock()", UI)
        self.assertIn("focusMonitor?.desktopSessionBecameActive()", UI)
        reconcile = section(FOCUS, "func desktopSessionBecameActive(", "func isSessionScreenLocked(")
        self.assertIn("session[kCGSessionOnConsoleKey as String] as? Bool == true", reconcile)
        self.assertIn("if !locked { screenLockChanged(false) }", reconcile)
        self.assertIn("unlockWhileInactive && session[key] == nil", reconcile)
        self.assertIn("unlockWhileInactive = notifiedScreenLocked", FOCUS)
        self.assertIn("if unlockWhileInactive { reconcileConsoleUnlock() }", FOCUS)
        retry = section(FOCUS, "private func reconcileConsoleUnlock(", "func isSessionScreenLocked(")
        self.assertNotIn("invalidateSessionRequests()", retry)
        watch = section(FOCUS, "private func checkSecureInputTransition(", "onScreenLockedDetected?()")
        self.assertIn("session[kCGSessionOnConsoleKey as String] as? Bool == true else { return }", watch)
        self.assertIn('session["CGSSessionScreenIsLocked"]', watch)


if __name__ == "__main__":
    unittest.main()
