// Types on the on-screen keyboard with real taps and checks the text TextEdit receives.
// Needs Accessibility ("기기 제어 및 데이터 접근") for whatever runs it, TextEdit in front with an empty
// document, input source ABC, and the keyboard shown even with the pogo keyboard attached:
//   launchctl submit -l local.tb710fu.oskshow -- /usr/bin/osascript -l JavaScript /Users/Shared/TB710FU/tb710fu-osk.js --detached
//   osascript -l JavaScript test-osk.js; launchctl remove local.tb710fu.oskshow
// Coordinates are for the 1600x1000-point screen with the Dock at the bottom.  Stops if TextEdit loses focus.
ObjC.import('CoreGraphics'); ObjC.import('ApplicationServices'); ObjC.import('AppKit');
const P = {h:[680,707], cmd:[381,857], alt:[289,857], a:[220,707], x:[358,783], c:[450,783], v:[542,783], z:[266,783],
  sh:[117,783], lang:[94,707], g:[588,707], k:[1237,707], right:[1444,857], left:[1168,857], sp:[600,857],
  del:[1512,632], '1':[152,556], sym:[83,857], bang:[197,632], q:[1007,783]};
const PID = Number($.NSRunningApplication.runningApplicationsWithBundleIdentifier('com.apple.TextEdit').objectAtIndex(0).processIdentifier);
const APP = $.AXUIElementCreateApplication(PID);
function attr(el, n) { const r = Ref(); return $.AXUIElementCopyAttributeValue(el, $(n), r) === 0 && r[0] ? ObjC.castRefToObject(r[0]) : null; }
function text() { delay(0.3); const f = attr(APP, 'AXFocusedUIElement'); return f ? String(ObjC.unwrap(attr(f, 'AXValue'))) : null; }
function tap(n) {
  if (ObjC.unwrap(attr(APP, 'AXFrontmost')) != true) throw new Error('TextEdit is not in front, stopped before ' + n);
  [1, 2].forEach(function (t) { $.CGEventPost(0, $.CGEventCreateMouseEvent($(), t, $.CGPointMake(P[n][0], P[n][1]), 0)); delay(0.05); });
}
function run() {
  let bad = 0; const out = [];
  [['select all, delete', 'cmd a del', ''], ['letters', 'h k', 'hk'], ['space, arrow, digit', 'sp h left 1', 'hk 1h'],
   ['Korean right after the switch', 'cmd a del lang g k', '하'], ['back to Latin at once', 'lang h', '하h'],
   ['copy, paste', 'cmd a cmd c right cmd v', '하h하h'], ['undo', 'cmd z', '하h'], ['shift once', 'cmd a del x sh a a', 'xAa'],
   ['word left', 'alt left 1', '1xAa'], ['locked command', 'cmd cmd a c cmd x', 'x'], ['symbols', 'sym bang q sym', 'x!?'], ['clean up', 'cmd a del', '']
  ].forEach(function (t) { t[1].split(' ').forEach(tap); const got = text(); if (got !== t[2]) bad++; out.push((got === t[2] ? 'ok   ' : 'FAIL ') + t[0] + ' "' + got + '"'); });
  return out.concat(bad ? bad + ' failed' : 'all passed').join('\n');
}
