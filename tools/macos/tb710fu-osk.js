// TB710FU on-screen keyboard: a split, iPad-style keyboard across the lower part of the screen.
// Runs under /usr/bin/osascript -l JavaScript (no compiler on the tablet).  With the pogo keyboard
// detached (sysctl kern.tb710fu_pogo_attached = 0) it appears when a text field gets focus and
// hides when focus leaves; with the keyboard attached it stays hidden.
// Keys are posted as HID keyboard events, so the selected input source (Korean 2-Set, ABC) applies.
// osascript needs the "Device control and data access" (Accessibility) permission to post events.
ObjC.import('Cocoa');
ObjC.import('CoreGraphics');
ObjC.import('ApplicationServices');

const HEIGHT_FRACTION = 0.46;   // of the visible screen height
const SPLIT_FRACTION = 0.08;    // empty middle between the two halves, of the screen width
const POLL_SECONDS = 0.3;       // focus check while detached; the pogo state is read every third tick
const ATTACHED_SECONDS = 1.0;   // only the pogo state is needed while the keyboard is attached
const SHIFT = 0x20000, CTRL = 0x40000, ALT = 0x80000, CMD = 0x100000;
const TAB_TAG = 100000;          // tag of the small button that brings the keyboard back

// macOS ANSI virtual key codes.
const K = {a:0,s:1,d:2,f:3,h:4,g:5,z:6,x:7,c:8,v:9,b:11,q:12,w:13,e:14,r:15,y:16,t:17,
  '1':18,'2':19,'3':20,'4':21,'6':22,'5':23,'=':24,'9':25,'7':26,'-':27,'8':28,'0':29,']':30,
  o:31,u:32,'[':33,i:34,p:35,ret:36,l:37,j:38,"'":39,k:40,';':41,'\\':42,',':43,'/':44,n:45,m:46,
  '.':47,tab:48,space:49,'`':50,del:51,esc:53,home:115,pgup:116,fdel:117,end:119,pgdn:121,left:123,right:124,down:125,up:126};

// 2-Set Korean jamo on each Latin key (plain, shifted), shown while a Korean input source is on.
const JAMO = {q:'ㅂㅃ', w:'ㅈㅉ', e:'ㄷㄸ', r:'ㄱㄲ', t:'ㅅㅆ', y:'ㅛㅛ', u:'ㅕㅕ', i:'ㅑㅑ', o:'ㅐㅒ', p:'ㅔㅖ',
  a:'ㅁㅁ', s:'ㄴㄴ', d:'ㅇㅇ', f:'ㄹㄹ', g:'ㅎㅎ', h:'ㅗㅗ', j:'ㅓㅓ', k:'ㅏㅏ', l:'ㅣㅣ',
  z:'ㅋㅋ', x:'ㅌㅌ', c:'ㅊㅊ', v:'ㅍㅍ', b:'ㅠㅠ', n:'ㅜㅜ', m:'ㅡㅡ'};

function L(ch) { return {label: ch, code: K[ch], letter: true}; }           // shift-able letter
function N(ch) { return {label: ch, code: K[ch], letter: true, digit: true}; } // digit (shift gives !@#)
function S(label, code, flags) { return {label: label, code: code, flags: flags || 0}; }
function keys(str, f) { return str.split('').map(f); }
function row(start, ks) { return {start: start, keys: ks}; }   // start: offset in key widths

const DEL = {label: '⌫', code: K.del, repeat: true, special: true, w: 1.5};
const TAB = {label: '⇥', code: K.tab, special: true, w: 1.5};
const LANG = {label: '한/A', act: 'lang', special: true, w: 1.75};
const SHIFT_L = {label: '⇧', act: 'shift', special: true, w: 2.25};
const SHIFT_R = {label: '⇧', act: 'shift', special: true, w: 1.75};
const RET = {label: '↵', code: K.ret, special: true, w: 2.25};
// Staggered like a real keyboard: number row at 0, Q row +0.5 (after Tab), A row +0.75 (after the
// Caps-Lock-wide 한/A key), Z row +1.25 (after Shift).  The middle column (6 7, T Y, G H, B N)
// is on both halves.  Left half rows are left-aligned; right half rows share one origin, so the
// stagger continues across the split, and end flush at the right edge.
function MOD(label, flag) { return {label: label, act: 'mod', flag: flag, special: true}; }
function NAV(label, code, w) { return {label: label, code: code, special: true, w: w || 1, repeat: code !== K.esc}; }
// Bottom row: ⌃ ⌥ ⌘ (tap: next key only, tap again: locked, third tap: off) and four arrows.
const BOTTOM = function (layerKey) {
  return [row(0, [layerKey, MOD('⌃', CTRL), MOD('⌥', ALT), MOD('⌘', CMD), {label: '', code: K.space, w: 3.75}]),
          row(0.5, [{label: '', code: K.space, w: 2.0}, NAV('◀', K.left), NAV('▲', K.up), NAV('▼', K.down), NAV('▶', K.right),
                    {label: '⌄', act: 'hide', special: true}])];
};
const NUM_L = row(0, [NAV('esc', K.esc)].concat(keys('1234567', N)));
const NUM_R = row(0.5, keys('67890', N).concat([S('-', K['-']), S('=', K['='])]));
// Each layer row is [left half, right half].
const LETTERS = [
  [NUM_L, NUM_R],
  [row(0, [TAB].concat(keys('qwerty', L))), row(0, keys('tyuiop', L).concat([DEL]))],
  [row(0, [LANG].concat(keys('asdfgh', L))), row(0.25, keys('ghjkl', L).concat([RET]))],
  [row(0, [SHIFT_L].concat(keys('zxcvbn', L))), row(0.75, keys('bnm', L).concat([S(',', K[',']), S('.', K['.']), SHIFT_R]))],
  BOTTOM({label: '#+=', act: 'symbols', w: 1.5, special: true}),
];
// Every printable ASCII symbol ('-' and '=' are on the number row) plus the navigation keys.
const SYMBOLS = [
  [NUM_L, NUM_R],
  [row(0, [TAB, S('!', K['1'], SHIFT), S('@', K['2'], SHIFT), S('#', K['3'], SHIFT), S('$', K['4'], SHIFT), S('%', K['5'], SHIFT), S('^', K['6'], SHIFT)]),
   row(0, [S('&', K['7'], SHIFT), S('*', K['8'], SHIFT), S('(', K['9'], SHIFT), S(')', K['0'], SHIFT), S('_', K['-'], SHIFT), S('+', K['='], SHIFT), DEL])],
  [row(0, [LANG, S('`', K['`']), S('~', K['`'], SHIFT), S('[', K['[']), S(']', K[']']), S('{', K['['], SHIFT), S('}', K[']'], SHIFT)]),
   row(0.25, [S('\\', K['\\']), S('|', K['\\'], SHIFT), S(';', K[';']), S(':', K[';'], SHIFT), S("'", K["'"]), RET])],
  [row(0, [SHIFT_L, S('"', K["'"], SHIFT), S(',', K[',']), S('.', K['.']), S('<', K[','], SHIFT), S('>', K['.'], SHIFT), S('/', K['/'])]),
   row(0.75, [S('?', K['/'], SHIFT), NAV('home', K.home), NAV('end', K.end), NAV('pg↑', K.pgup), NAV('pg↓', K.pgdn), NAV('⌦', K.fdel, 1.75)])],
  BOTTOM({label: 'ABC', act: 'letters', w: 1.5, special: true}),
];
function rowEnd(r) { return r.start + r.keys.reduce(function (s, k) { return s + (k.w || 1); }, 0); }

let layer = LETTERS, shift = false, panel = null, tab = null, container = null, capsView = null;
let keyTable = [], keyRects = [], heldKey = -1, repeatTimer = null, repeatStartTimer = null;
let lastAttached = null, userHidden = false, manualShown = false, visible = false, ticks = 0, lastRole = null;

// Modifiers are pressed and released as real keys around the key.  Setting only the flags of the
// key event left them set in the session, so every later key became a shortcut too.
const MOD_KEYS = [[CTRL, 59], [ALT, 58], [SHIFT, 56], [CMD, 55]];
// Arrows and navigation keys carry these flags on a real keyboard; without them text views ignore them.
const FN = 0x800000, KEYPAD = 0x200000;
function keyFlags(code) {
  if (code >= K.left && code <= K.up) return FN | KEYPAD;
  return [K.home, K.end, K.pgup, K.pgdn, K.fdel].indexOf(code) >= 0 ? FN : 0;
}
function postKey(code, down, flags) {
  const ev = $.CGEventCreateKeyboardEvent($(), code, down);
  $.CGEventSetFlags(ev, flags);                // always, also 0: new events inherit session flags
  $.CGEventPost(0, ev);                        // kCGHIDEventTap
}
// The key goes down with the touch and up when the finger lifts.  Posting both at once left space,
// arrows and delete waiting in the app until the next key.
let down = null;
function post(code, flags) {
  release();
  const used = MOD_KEYS.filter(function (m) { return flags & m[0]; });
  let now = 0;
  used.forEach(function (m) { now |= m[0]; postKey(m[1], true, now); });
  postKey(code, true, flags | keyFlags(code));
  down = {code: code, flags: flags, used: used};
}
function release() {
  if (!down) return;
  const d = down; down = null;
  postKey(d.code, false, d.flags | keyFlags(d.code));
  let now = d.flags;
  d.used.reverse().forEach(function (m) { now &= ~m[0]; postKey(m[1], false, now); });
}
function repeatDown() {
  const ev = $.CGEventCreateKeyboardEvent($(), down.code, true);
  $.CGEventSetFlags(ev, down.flags | keyFlags(down.code));
  $.CGEventSetIntegerValueField(ev, 8, 1);     // kCGKeyboardEventAutorepeat
  $.CGEventPost(0, ev);
}

// Input source switching.  TISSelectInputSource called from this app (it owns windows) changes
// only its own input context, not the app being typed into, so a helper process with
// no windows does the switch (checked: from such a process 2-Set Korean applies to TextEdit).
// The helper stays running (this script with --ime): starting one per switch took over a second,
// and keys typed meanwhile came out in the old language.  Commands on stdin, one byte each:
// k Korean, l Latin, q query; it answers every command with the selected source id.
function imeServer() {
  ObjC.import('Carbon');
  const sid = function (s) { return ObjC.unwrap(ObjC.castRefToObject($.TISGetInputSourceProperty(s, $.kTISPropertyInputSourceID))) || ''; };
  const input = $.NSFileHandle.fileHandleWithStandardInput, output = $.NSFileHandle.fileHandleWithStandardOutput;
  for (;;) {
    const data = input.availableData;
    if (Number(data.length) === 0) return;               // the keyboard app is gone
    const cmd = ObjC.unwrap($.NSString.alloc.initWithDataEncoding(data, 4)).slice(-1);   // only the latest matters
    $.CFRunLoopRunInMode($.kCFRunLoopDefaultMode, 0.01, false);   // take in switches made elsewhere
    let now = sid($.TISCopyCurrentKeyboardInputSource());
    const want = cmd === 'k' ? /^com\.apple\.inputmethod\.Korean\./ : cmd === 'l' ? /^com\.apple\.keylayout\.(ABC|US)$/ : null;
    if (want && !want.test(now)) {
      const list = ObjC.castRefToObject($.TISCreateInputSourceList($(), false));
      for (let i = 0; i < list.count; i++) {
        const src = list.objectAtIndex(i);
        if (want.test(sid(src))) { if ($.TISSelectInputSource(src) === 0) now = sid(src); break; }
      }
    }
    output.writeData($(now + '\n').dataUsingEncoding(4));
  }
}
let imeIn = null, imeTask = null;
function ime(cmd) {
  try {
    if (!imeTask || !imeTask.running) {
      const path = ObjC.deepUnwrap($.NSProcessInfo.processInfo.arguments).filter(function (a) { return /\.js$/.test(a); })[0];
      const inPipe = $.NSPipe.pipe, outPipe = $.NSPipe.pipe;
      imeTask = $.NSTask.alloc.init;
      imeTask.launchPath = '/usr/bin/osascript';
      imeTask.arguments = $(['-l', 'JavaScript', path, '--ime']);
      imeTask.standardInput = inPipe; imeTask.standardOutput = outPipe;
      imeTask.standardError = $.NSFileHandle.fileHandleWithNullDevice;
      const fh = outPipe.fileHandleForReading;
      $.NSNotificationCenter.defaultCenter.addObserverSelectorNameObject(target, 'imeDone:', $.NSFileHandleReadCompletionNotification, fh);
      fh.readInBackgroundAndNotify;
      imeTask.launch;
      imeIn = inPipe.fileHandleForWriting;
    }
    imeIn.writeData($(cmd).dataUsingEncoding(4));
  } catch (e) { imeTask = null; console.log('input source helper failed: ' + e); }
}
function toggleLanguage() { korean = !korean; if (visible) relabel(); ime(korean ? 'k' : 'l'); }   // labels flip at once
function imeAnswer(text) {
  const now = /Korean/.test(text);
  if (now !== korean) { korean = now; if (visible) relabel(); }
}

let mods = {};                   // flag -> 1 (next key only) or 2 (locked)
let korean = false;               // a Korean input source is selected (from the helper's answer)
function labelFor(k) {
  if (k.letter && !k.digit) {
    if (korean && JAMO[k.label]) return JAMO[k.label][shift ? 1 : 0];
    return shift ? k.label.toUpperCase() : k.label;
  }
  if (k.act === 'shift') return shift ? '⬆' : '⇧';
  return k.label;
}

function pressKey(i) {
  const k = keyTable[i];
  if (!k) return;
  if (k.act === 'shift') { shift = !shift; relabel(); return; }
  if (k.act === 'symbols') { layer = SYMBOLS; build(); return; }
  if (k.act === 'letters') { layer = LETTERS; build(); return; }
  if (k.act === 'lang') { toggleLanguage(); return; }
  if (k.act === 'hide') { userHidden = true; manualShown = false; showKeyboard(false); return; }
  if (k.act === 'mod') { mods[k.flag] = ((mods[k.flag] || 0) + 1) % 3; redrawCaps(); return; }
  let flags = (k.flags || 0) | (k.letter && shift ? SHIFT : 0), oneShot = false;
  Object.keys(mods).forEach(function (f) { if (mods[f]) { flags |= +f; if (mods[f] === 1) { mods[f] = 0; oneShot = true; } } });
  post(k.code, flags);
  if (shift && k.letter) { shift = false; relabel(); }
  if (oneShot) redrawCaps();
}

function stopRepeat() {
  release();
  if (repeatStartTimer) { repeatStartTimer.invalidate; repeatStartTimer = null; }
  if (repeatTimer) { repeatTimer.invalidate; repeatTimer = null; }
}

ObjC.registerSubclass({
  name: 'TbOskTarget',
  superclass: 'NSObject',
  methods: {
    'press:': {
      types: ['void', ['id']],
      implementation: function (sender) {
        if (Number(sender.tag) === TAB_TAG) { userHidden = false; manualShown = true; showKeyboard(true); }
      },
    },
    'repeatStart:': {
      types: ['void', ['id']],
      implementation: function () {
        repeatStartTimer = null;
        repeatTimer = $.NSTimer.scheduledTimerWithTimeIntervalTargetSelectorUserInfoRepeats(0.06, target, 'repeatTick:', $(), true);
      },
    },
    'repeatTick:': {
      types: ['void', ['id']],
      implementation: function () { if (down) repeatDown(); else stopRepeat(); },
    },
    'tick:': {
      types: ['void', ['id']],
      implementation: function () { poll(); },
    },
    'imeDone:': {
      types: ['void', ['id']],
      implementation: function (note) {
        const data = note.userInfo.objectForKey($.NSFileHandleNotificationDataItem);
        if (Number(data.length) === 0) {                 // helper ended; the next command starts another
          $.NSNotificationCenter.defaultCenter.removeObserverNameObject(target, $.NSFileHandleReadCompletionNotification, note.object);
          return;
        }
        const lines = ObjC.unwrap($.NSString.alloc.initWithDataEncoding(data, 4)).trim().split('\n');
        imeAnswer(lines[lines.length - 1]);
        note.object.readInBackgroundAndNotify;
      },
    },
  },
});
const target = $.TbOskTarget.alloc.init;

// Key caps are drawn by one view: a vertical gradient per key with a light rim, brighter while held.
// (CALayer colours cannot pass through the JavaScript bridge; NSGradient and NSBezierPath can.)
function capColors(k, held) {
  if (k.act === 'mod' && mods[k.flag] === 2) return [$.NSColor.colorWithCalibratedRedGreenBlueAlpha(0.35, 0.62, 1.0, 0.9), $.NSColor.colorWithCalibratedRedGreenBlueAlpha(0.15, 0.42, 0.9, 0.9)];
  if (k.act === 'mod' && mods[k.flag] === 1) held = true;
  if (held) return [$.NSColor.colorWithWhiteAlpha(1.0, 0.70), $.NSColor.colorWithWhiteAlpha(0.85, 0.55)];
  if (k.special) return [$.NSColor.colorWithWhiteAlpha(0.42, 0.55), $.NSColor.colorWithWhiteAlpha(0.22, 0.55)];
  return [$.NSColor.colorWithWhiteAlpha(0.80, 0.42), $.NSColor.colorWithWhiteAlpha(0.55, 0.30)];
}
// (drawRect: takes a struct the bridge cannot declare, so the caps are rendered into an image.)
let capsSize = null;
function renderCaps() {
  const img = $.NSImage.alloc.initWithSize(capsSize);
  img.lockFocus;
  const rim = $.NSColor.colorWithWhiteAlpha(1.0, 0.28);
  for (let i = 0; i < keyRects.length; i++) {
    const r = keyRects[i], c = capColors(keyTable[i], false);
    const path = $.NSBezierPath.bezierPathWithRoundedRectXRadiusYRadius($.NSMakeRect(r.x, r.y, r.w, r.h), 11, 11);
    $.NSGradient.alloc.initWithStartingColorEndingColor(c[1], c[0]).drawInBezierPathAngle(path, 90);   // c[0] on top
    rim.setStroke; path.lineWidth = 1; path.stroke;
  }
  img.unlockFocus;
  return img;
}

// Keys act on mouse down (no wait for the finger to lift).  The key is found from the touch
// position in the container, so the handler does not depend on `self`.
function keyAt(event) {
  const p = container.convertPointFromView(event.locationInWindow, $());
  for (let i = 0; i < keyRects.length; i++) {
    const r = keyRects[i];
    if (p.x >= r.x && p.x < r.x + r.w && p.y >= r.y && p.y < r.y + r.h) return i;
  }
  return -1;
}
function roundedBox(frame, white, alpha, radius) {
  const box = $.NSBox.alloc.initWithFrame(frame);
  box.boxType = 4; box.borderWidth = 0; box.cornerRadius = radius; box.titlePosition = 0;
  box.fillColor = $.NSColor.colorWithWhiteAlpha(white, alpha);
  return box;
}
function redrawCaps() { if (capsView) capsView.image = renderCaps(); }
// The held key is lit by one small overlay; redrawing every cap per touch delayed typing.
let glow = null, keyButtons = [];
function lightKey(i) {
  if (!glow) return;
  if (i < 0) { glow.hidden = true; return; }
  const r = keyRects[i];
  glow.frame = $.NSMakeRect(r.x, r.y, r.w, r.h); glow.hidden = false;
}
function relabel() {
  keyButtons.forEach(function (b, i) { const k = keyTable[i]; if (k.letter || k.act === 'shift') b.title = $(labelFor(k)); });
}
ObjC.registerSubclass({
  name: 'TbOskKey',
  superclass: 'NSButton',
  methods: {
    'acceptsFirstMouse:': { types: ['bool', ['id']], implementation: function () { return true; } },
    'mouseDown:': {
      types: ['void', ['id']],
      implementation: function (event) {
        const i = keyAt(event);
        if (i < 0) return;
        stopRepeat(); heldKey = i;
        const k = keyTable[i];
        pressKey(i);                    // send first, draw after
        if (heldKey === i) lightKey(i);  // -1 when the press rebuilt the layer
        if (k && k.repeat) {
          repeatStartTimer = $.NSTimer.scheduledTimerWithTimeIntervalTargetSelectorUserInfoRepeats(0.4, target, 'repeatStart:', $(), false);
        }
      },
    },
    'mouseUp:': {
      types: ['void', ['id']],
      implementation: function () { stopRepeat(); heldKey = -1; lightKey(-1); },
    },
  },
});
// The restore button: a non-activating panel is never key, so accept the first touch.
ObjC.registerSubclass({
  name: 'TbOskButton',
  superclass: 'NSButton',
  methods: {
    'acceptsFirstMouse:': { types: ['bool', ['id']], implementation: function () { return true; } },
  },
});

function setTitle(button, text, size) {
  button.font = $.NSFont.systemFontOfSizeWeight(size || 24, 0.23);
  button.title = $(text);
  button.contentTintColor = $.NSColor.whiteColor;
}

function screenFrame() { return $.NSScreen.mainScreen.visibleFrame; }

// Glass pane: NSGlassEffectView (Liquid Glass) when the system has it, else a HUD blur.
function glassPane(frame, radius) {
  if (typeof $.NSGlassEffectView === 'function' && $.NSClassFromString('NSGlassEffectView')) {
    try { const g = $.NSGlassEffectView.alloc.initWithFrame(frame); g.cornerRadius = radius; return g; }
    catch (e) { console.log('glass view failed: ' + e); }
  }
  const blur = $.NSVisualEffectView.alloc.initWithFrame(frame);
  blur.material = 13; blur.blendingMode = 0; blur.state = 1;   // HUD window, behind window, active
  return blur;
}
// Backdrop of the given size: glass panes behind a transparent key container.  Areas with no
// pane stay fully transparent, so touches there go to the app behind.
function backdrop(W, H, panes, radius) {
  const root = $.NSView.alloc.initWithFrame($.NSMakeRect(0, 0, W, H));
  panes.forEach(function (f) { root.addSubview(glassPane(f, radius)); });
  container = $.NSView.alloc.initWithFrame($.NSMakeRect(0, 0, W, H));
  root.addSubview(container);
  return root;
}

function build() {
  const sf = screenFrame(), W = sf.size.width, H = Math.round(sf.size.height * HEIGHT_FRACTION);
  const margin = 6;
  panel.setFrameDisplay($.NSMakeRect(sf.origin.x + margin, sf.origin.y + margin, W - margin * 2, H - margin), true);
  const PW = W - margin * 2, PH = H - margin;
  stopRepeat(); heldKey = -1;
  keyTable = []; keyRects = [];
  const pad = 12, gap = 8, rows = layer.length;
  const split = Math.round(W * SPLIT_FRACTION);
  const leftUnits = Math.max.apply(null, layer.map(function (h) { return rowEnd(h[0]); }));
  const rightUnits = Math.max.apply(null, layer.map(function (h) { return rowEnd(h[1]); }));
  const U = (PW - pad * 2 - split + gap * 2) / (leftUnits + rightUnits);   // one key width plus its gap
  const leftW = leftUnits * U - gap, rightW = rightUnits * U - gap;
  const x0 = [pad, PW - pad - rightW];
  const root = backdrop(PW, PH, [$.NSMakeRect(0, 0, leftW + pad * 2, PH), $.NSMakeRect(x0[1] - pad, 0, rightW + pad * 2, PH)], 26);
  const rowH = (PH - pad * 2 - gap * (rows - 1)) / rows;
  const buttons = [];
  layer.forEach(function (halves, r) {
    const y = PH - pad - (r + 1) * rowH - r * gap;
    halves.forEach(function (rw, side) {
      let pos = rw.start;
      rw.keys.forEach(function (k) {
        const x = x0[side] + pos * U, w = (k.w || 1) * U - gap;
        keyTable.push(k);
        keyRects.push({x: x, y: y, w: w, h: rowH});
        buttons.push([k, $.NSMakeRect(x, y, w, rowH)]);
        pos += (k.w || 1);
      });
    });
  });
  capsSize = $.NSMakeSize(PW, PH);
  capsView = $.NSImageView.alloc.initWithFrame($.NSMakeRect(0, 0, PW, PH));
  capsView.imageScaling = 0;                  // NSImageScaleNone
  capsView.image = renderCaps();
  container.addSubview(capsView);
  glow = roundedBox($.NSMakeRect(0, 0, 10, 10), 1.0, 0.45, 11); glow.hidden = true;
  container.addSubview(glow);
  keyButtons = [];
  buttons.forEach(function (bk, i) {
    const b = $.TbOskKey.alloc.initWithFrame(bk[1]);
    b.bezelStyle = 0; b.bordered = false; b.tag = i;
    const lab = labelFor(bk[0]);
    setTitle(b, lab, bk[0].digit ? 22 : (lab.length >= 3 && lab !== '한/A' ? 18 : 24));
    container.addSubview(b);
    keyButtons.push(b);
  });
  panel.contentView = root;
}

function makePanel(rect) {
  // Borderless (0) + non-activating (1 << 7): taps never take focus from the app being typed into.
  const p = $.NSPanel.alloc.initWithContentRectStyleMaskBackingDefer(rect, 0 | (1 << 7), 2, false);
  p.level = 101;                                    // above normal and floating windows
  p.hidesOnDeactivate = false; p.floatingPanel = true; p.becomesKeyOnlyIfNeeded = true;
  p.collectionBehavior = (1 << 0) | (1 << 4) | (1 << 8);   // all spaces, stationary, full-screen auxiliary
  p.opaque = false; p.backgroundColor = $.NSColor.clearColor; p.hasShadow = true;
  return p;
}

function buildTab() {
  const sf = screenFrame(), w = 84, h = 52;
  tab = makePanel($.NSMakeRect(sf.origin.x + sf.size.width - w - 16, sf.origin.y + 16, w, h));
  const root = backdrop(w, h, [$.NSMakeRect(0, 0, w, h)], 16);
  const v = container;
  const b = $.TbOskButton.alloc.initWithFrame($.NSMakeRect(0, 0, w, h));
  b.bezelStyle = 0; b.bordered = false;
  b.tag = TAB_TAG; setTitle(b, '⌨', 26); b.target = target; b.action = 'press:';
  v.addSubview(b); tab.contentView = root;
}

function showKeyboard(on) {
  visible = on;
  stopRepeat();
  if (on) { build(); panel.orderFrontRegardless; tab.orderOut($()); ime('q'); }
  else { panel.orderOut($()); if (lastAttached === false) tab.orderFrontRegardless; else tab.orderOut($()); }
}

// Read in-process: a sysctl child every second cost about 2 % CPU around the clock.
ObjC.bindFunction('sysctlbyname', ['int', ['char *', 'void *', 'void *', 'void *', 'unsigned long']]);
const sysVal = $.NSMutableData.dataWithLength(4), sysLen = $.NSMutableData.dataWithLength(8);
const LEN4 = $.NSData.alloc.initWithBase64EncodedStringOptions($('BAAAAAAAAAA='), 0);   // size_t 4
let pretendDetached = false;     // --detached: for testing with the pogo keyboard on
function attached() {
  if (pretendDetached) return false;
  sysLen.setData(LEN4);
  if ($.sysctlbyname('kern.tb710fu_pogo_attached', sysVal.mutableBytes, sysLen.mutableBytes, $(), 0) !== 0) return true;
  return ObjC.unwrap(sysVal.base64EncodedStringWithOptions(0)) !== 'AAAAAA==';   // no driver: as if attached
}

// Role of the focused UI element of the frontmost app, through the Accessibility API.
// null when it cannot be read (no permission, app not answering).  The bridge hands the element
// back as an opaque pointer; castRefToObject makes it acceptable to the next call.
let axSystem = null, lastAxErr = null;
function focusedRole() {
  try {
    if (axSystem === null) { axSystem = $.AXUIElementCreateSystemWide(); $.AXUIElementSetMessagingTimeout(axSystem, 0.25); }
    const r = Ref();
    const rc = $.AXUIElementCopyAttributeValue(axSystem, $('AXFocusedUIElement'), r);
    if (rc !== lastAxErr) { lastAxErr = rc; if (rc !== 0 && rc !== -25204) console.log('AX focused element rc ' + rc); }
    if (rc !== 0 || !r[0]) return null;
    const o = Ref();
    if ($.AXUIElementCopyAttributeValue(ObjC.castRefToObject(r[0]), $('AXRole'), o) !== 0 || !o[0]) return null;
    return ObjC.unwrap(ObjC.castRefToObject(o[0]));
  } catch (e) { return null; }
}
const TEXT_ROLES = {AXTextField: 1, AXTextArea: 1, AXComboBox: 1, AXSearchField: 1, AXSecureTextField: 1};

let timer = null;
function startTimer(seconds) {
  if (timer) timer.invalidate;
  timer = $.NSTimer.scheduledTimerWithTimeIntervalTargetSelectorUserInfoRepeats(seconds, target, 'tick:', $(), true);
  timer.tolerance = seconds / 4;         // lets the system batch the wake-up
}

function poll() {
  if (lastAttached !== false || ticks++ % 3 === 0) {
    const now = attached();
    if (now !== lastAttached) {
      lastAttached = now; userHidden = false; manualShown = false; lastRole = null;
      console.log('pogo keyboard ' + (now ? 'attached' : 'detached'));
      startTimer(now ? ATTACHED_SECONDS : POLL_SECONDS);
      showKeyboard(false);               // detached: only the small button until a text field is focused
    }
  }
  if (lastAttached !== false) return;
  const role = focusedRole();
  if (role !== lastRole) { lastRole = role; if (!TEXT_ROLES[role]) userHidden = false; }
  if (role === null) return;             // unknown: leave the keyboard as it is
  const text = !!TEXT_ROLES[role];
  if (text && !visible && !userHidden) showKeyboard(true);
  else if (!text && visible && !manualShown) showKeyboard(false);
}

function run(argv) {
  if (argv && argv.indexOf('--ime') >= 0) return imeServer();
  pretendDetached = !!argv && argv.indexOf('--detached') >= 0;
  const app = $.NSApplication.sharedApplication;
  app.setActivationPolicy(1);                       // accessory: no Dock icon, no menu bar
  try {
    if (!$.AXIsProcessTrusted()) {
      console.log('no Accessibility permission for osascript: keys will not reach other apps');
      const opts = $.NSDictionary.dictionaryWithObjectForKey($.NSNumber.numberWithBool(true), $('AXTrustedCheckOptionPrompt'));
      $.AXIsProcessTrustedWithOptions(opts);
    }
  } catch (e) { console.log('AX check failed: ' + e); }
  panel = makePanel($.NSMakeRect(0, 0, 100, 100));
  buildTab();
  poll();
  app.run;
}
