"""Offline source checks. macOS must verify permission, visibility and input."""
from pathlib import Path
import re
import unittest


APP = Path(__file__).resolve().parents[1] / "tools/tb710fu-touch-suite/OPDTouchControl"
LOCK = (APP / "Keyboard/OPDLockKeyboard.swift").read_text(encoding="utf-8")
UI = (APP / "OPDLiquidGlassUI.swift").read_text(encoding="utf-8")
HID = (APP / "OPDHidBridge.mm").read_text(encoding="utf-8")
BUILD = (APP / "build_and_install.sh").read_text(encoding="utf-8")


def section(source, start, end):
    return source.split(start, 1)[1].split(end, 1)[0]


class LockKeyboard(unittest.TestCase):
    def test_only_main_app_after_prelogin_return(self):
        self.assertEqual(BUILD.count('"$SCRIPT_DIR/Keyboard/OPDLockKeyboard.swift"'), 1)
        self.assertIn('"$SCRIPT_DIR/Keyboard/OPDLockKeyboard.swift"',
                      section(BUILD, "control_args=(-parse-as-library", 'swiftc "${control_args[@]}" -o "$APP/Contents/MacOS/OPDTouchControl"'))
        self.assertNotIn("TBLockKeyboard.o", BUILD)
        self.assertNotIn("com.apple.private.accessibility.visuals", BUILD)
        startup = section(UI, "if Self.isLoginWindowSession {", "func applicationShouldHandleReopen")
        self.assertNotIn("lockKeyboard", startup.split("return\n        }", 1)[0])
        self.assertNotIn("TBLockKeyboard()", UI)
        self.assertEqual(UI.count("OPDLockKeyboard("), 1)
        settings = (APP / "OPDSettingsViews.swift").read_text(encoding="utf-8")
        self.assertIn('@AppStorage("TBLockAccessibilityKeyboard") private var lockKeyboard = false', settings)
        self.assertRegex(startup, r"store\.start\(\)\s+lockKeyboard = OPDLockKeyboard\(bridge: store\.bridge\) \{")
        gate = section(startup, "lockKeyboard = OPDLockKeyboard(", "lockKeyboard?.start()")
        self.assertRegex(gate, r'UserDefaults\.standard\.bool\(forKey: "TBLockAccessibilityKeyboard"\) &&\s+'
                         r'OPDUnlockDaemonClient\.getCachedAuthDBEnabled\(\) == false\s+\}')
        self.assertIn("private lazy var keyboard = SystemKeyboard()", LOCK)
        self.assertIn("self.allowed = allowed", LOCK)
        self.assertIn("guard !running, geteuid() >= 500", LOCK)

    def test_notifications_are_hints_and_session_is_authoritative(self):
        for start, end in (("func handleScreenIsLockedNotification(", "func handleScreenIsUnlockedNotification("),
                           ("func handleScreenIsUnlockedNotification(", "func redirectNativeLockToOPDUnlock("),
                           ("focus.onScreenLockedDetected =", "kbd.onVisibilityChanged =")):
            self.assertIn("lockKeyboard?.reconcile()", section(UI, start, end))
        guard = section(LOCK, "func reconcile() {", "guard !offered")
        for condition in ("running, !sleeping, !screensAsleep, !inactive",
                          "allowed(),",
                          "CGSessionCopyCurrentDictionary()",
                          "session[kCGSessionOnConsoleKey as String] as? Bool == true",
                          "session[kCGSessionLoginDoneKey as String] as? Bool == true",
                          "session[kCGSessionUserIDKey as String] as? NSNumber)?.uint32Value == geteuid()",
                          'session["CGSSessionScreenIsLocked"] as? Bool == true',
                          "CGDisplayIsAsleep(CGMainDisplayID()) == 0", "!bridge.hasLockScreenTypingKeyboard"):
            self.assertIn(condition, guard)
        self.assertRegex(guard, r"else \{\s+restore\(\)\s+return")

    def test_independent_sleep_screen_and_session_events_and_quit(self):
        for flag, suspend, resume in (("sleeping", "willSleep", "didWake"),
                                      ("screensAsleep", "screensDidSleep", "screensDidWake"),
                                      ("inactive", "sessionDidResignActive", "sessionDidBecomeActive")):
            for name, value in ((suspend, "true"), (resume, "false")):
                event = f"NSWorkspace.{name}Notification"
                self.assertIn(event, section(LOCK, "for name in [", "workspace.addObserver"))
                self.assertIn(f"case {event}: {flag} = {value}", LOCK)
        self.assertIn("reconcile()", section(LOCK, "func workspaceChanged(", "func settingsChanged("))
        self.assertIn("lockKeyboard?.stop()", section(UI, "func applicationWillTerminate(", "store.stop()"))
        self.assertIn("restore()", section(LOCK, "func stop()", "@objc"))

    def test_only_own_a_read_back_transition_and_respect_user_changes(self):
        enable = section(LOCK, "guard !offered", "private func restore()")
        self.assertRegex(enable, r"offered = true\s+guard let keyboard, !keyboard.switchControl, !keyboard.enabled else \{ return \}\s+"
                         r"activation = .requested\s+keyboard.request\(true\)\s+if activation != .idle && keyboard.enabled && !keyboard.switchControl \{"
                         r"\s+activation = .owned")
        restore = LOCK.split("private func restore()", 1)[1]
        self.assertIn("guard activation == .owned || activation == .acknowledged else { return }", restore)
        self.assertIn("guard let keyboard, !keyboard.switchControl else", restore)
        self.assertRegex(restore, r"guard keyboard.enabled else \{[^\n]*\n\s+if activation == .owned \{ activation = .idle \}\s+return\s+\}"
                         r"\s+activation = .idle\s+keyboard.request\(false\)")
        self.assertEqual(LOCK.count("keyboard.request("), 2)

    def test_external_close_then_reopen_relinquishes_even_when_still_enabled(self):
        change = section(LOCK, "func settingsChanged(", "func reconcile()")
        before_readback = change.split("if keyboard.enabled", 1)[0]
        self.assertIn("guard running, activation != .idle, let keyboard", before_readback)
        self.assertIn('guard (note.userInfo?["pid"] as? NSNumber)?.int32Value == getpid(),', before_readback)
        self.assertRegex(before_readback, r"!keyboard.switchControl else \{\s+activation = .idle\s+return\s+\}")
        self.assertNotIn("offered = false", change)
        self.assertNotIn("request(", change)

    def test_late_enable_requires_pending_request_own_notification_and_readback(self):
        change = section(LOCK, "func settingsChanged(", "func reconcile()")
        self.assertIn('guard (note.userInfo?["pid"] as? NSNumber)?.int32Value == getpid(),', change)
        self.assertRegex(change, r"if keyboard.enabled \{\s+activation = .owned\s+\} else \{\s+"
                         r"activation = activation == .owned \? .idle : .acknowledged")
        self.assertIn("if !offered && !terminating { restore() }", change)
        self.assertEqual(LOCK.count("activation = .owned"), 2)

    def test_only_pending_requests_delay_quit_and_observer_survives_final_read(self):
        self.assertEqual(UI.count("func applicationShouldTerminate("), 1)
        self.assertIn("lockKeyboard?.prepareToQuit() ?? .terminateNow", UI)
        quit_path = section(LOCK, "func prepareToQuit()", "func stop()")
        self.assertIn("guard activation == .requested || activation == .acknowledged else { return .terminateNow }", quit_path)
        self.assertIn("Timer(timeInterval: 0.1,", quit_path)
        self.assertIn("repeats: false", quit_path)
        self.assertIn("RunLoop.main.add(timer, forMode: .modalPanel)", quit_path)
        self.assertIn("NSApp.reply(toApplicationShouldTerminate: true)", quit_path)
        self.assertNotIn("removeObserver", quit_path)
        self.assertIn("guard !terminating else { return }", section(LOCK, "func reconcile()", "guard !offered"))
        stop = section(LOCK, "func stop()", "@objc")
        self.assertLess(stop.index("restore()"), stop.index("running = false"))
        self.assertLess(stop.index("restore()"), stop.index("removeObserver"))

    def test_private_symbols_required_and_no_alternate_input_or_setting_write(self):
        backend = section(LOCK, "guard let get =", "getEnabled = unsafeBitCast")
        self.assertEqual(re.findall(r'dlsym\(handle, "([^"]+)"\)', backend),
                         ["UAVirtualKeyboardIsEnabled", "UASwitchControlIsEnabled", "UAVirtualKeyboardSetEnabled"])
        self.assertIn("return nil", backend)
        self.assertIn("setEnabled(enable ? 1 : 0, 0, 1, 0)", LOCK)
        for token in ("CGEvent", "NSEvent", "IOHIDUserDevice", "AXUIElement", "OPDUnlock", "NSPanel",
                      "NSWindow", "UserDefaults", "CFPreferences", "Process(", "com.apple.loginwindow"):
            self.assertNotIn(token, LOCK)

    def test_pogo_checked_while_locked_and_usb_ble_changes_are_immediate(self):
        timer = section(HID, "_pollTimer = [NSTimer", "[s pollKernelModeAndPrefsLight]")
        self.assertIn("s.onLockKeyboardCheck()", timer)
        self.assertIn("bridge.onLockKeyboardCheck =", LOCK)
        hid = section(HID, "static BOOL isLockScreenTypingKeyboard(", "- (void)refreshHardwareKeyboard")
        for token in ('[transport isEqual:@"Virtual"]', "[builtIn isEqual:@YES]", 'CFSTR("HIDVirtualDevice")',
                      "[virtualDevice isEqual:@YES]", "[page isEqual:@1] && [usage isEqual:@6]",
                      "isLockScreenTypingKeyboard(d)", "isLockScreenTypingKeyboard(dev)",
                      "removeObjectForKey:key", "self.onLockKeyboardCheck()", "kern.tb710fu_pogo_attached",
                      "kern.tb710fu_pogo", "pogoKeyboardConnected() || [_extKbdDevices.allValues containsObject:@YES]"):
            self.assertIn(token, hid)
        self.assertIn("pogoKeyboardConnected() || _extKbdDevices.count > 0", HID)
        self.assertIn("vid == 0x17ef && pid == 0x0004", HID)


if __name__ == "__main__":
    unittest.main()
