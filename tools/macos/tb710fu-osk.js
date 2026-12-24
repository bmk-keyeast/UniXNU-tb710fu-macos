// TB710FU on-screen keyboard: an iPad-style keyboard across the lower part of the screen.
// Runs under /usr/bin/osascript -l JavaScript (no compiler on the tablet). It shows itself when the
// pogo keyboard is detached (sysctl kern.tb710fu_pogo_attached = 0) and hides when it is attached.
// Keys are posted as HID keyboard events, so the selected input source (Korean 2-Set, ABC) applies.
// Needs Accessibility permission for /usr/bin/osascript (System Settings > Privacy & Security >
// Accessibility) to post events.
ObjC.import('Cocoa');
ObjC.import('CoreGraphics');
ObjC.import('ApplicationServices');

const HEIGHT_FRACTION = 0.42;   // of the screen height
const POLL_SECONDS = 0.3;       // focus check; the pogo state is read every third tick
const SHIFT = 0x20000, CTRL = 0x40000;
const TAB_TAG = 100000;          // tag of the small button that brings the keyboard back

// macOS ANSI virtual key codes.
const K = {a:0,s:1,d:2,f:3,h:4,g:5,z:6,x:7,c:8,v:9,b:11,q:12,w:13,e:14,r:15,y:16,t:17,
  '1':18,'2':19,'3':20,'4':21,'6':22,'5':23,'=':24,'9':25,'7':26,'-':27,'8':28,'0':29,']':30,
  o:31,u:32,'[':33,i:34,p:35,ret:36,l:37,j:38,"'":39,k:40,';':41,'\\':42,',':43,'/':44,n:45,m:46,
  '.':47,tab:48,space:49,'`':50,del:51,esc:53,left:123,right:124,down:125,up:126};

function letter(ch) { return {label: ch, code: K[ch], letter: true}; }
function sym(label, code, flags) { return {label: label, code: code, flags: flags || 0}; }

const LETTERS = [
  'qwertyuiop'.split('').map(letter),
  'asdfghjkl'.split('').map(letter),
  [{label: '⇧', act: 'shift', w: 1.5}].concat('zxcvbnm'.split('').map(letter), [{label: '⌫', code: K.del, w: 1.5, repeat: true}]),
  [{label: '123', act: 'symbols', w: 1.3}, {label: '한/A', act: 'lang', w: 1.3}, {label: '', code: K.space, w: 4.6},
   {label: '◀', code: K.left}, {label: '▶', code: K.right}, {label: '↵', code: K.ret, w: 1.6}, {label: '⌄', act: 'hide', w: 1.1}],
];
const SYMBOLS = [
  '1234567890'.split('').map(function (c) { return sym(c, K[c]); }),
  [sym('-', K['-']), sym('/', K['/']), sym(':', K[';'], SHIFT), sym(';', K[';']), sym('(', K['9'], SHIFT),
   sym(')', K['0'], SHIFT), sym('$', K['4'], SHIFT), sym('&', K['7'], SHIFT), sym('@', K['2'], SHIFT), sym('"', K["'"], SHIFT)],
  [sym('.', K['.']), sym(',', K[',']), sym('?', K['/'], SHIFT), sym('!', K['1'], SHIFT), sym("'", K["'"]),
   sym('=', K['=']), sym('+', K['='], SHIFT), sym('#', K['3'], SHIFT), sym('%', K['5'], SHIFT), {label: '⌫', code: K.del, w: 1.5, repeat: true}],
  [{label: 'ABC', act: 'letters', w: 1.3}, {label: '⇥', code: K.tab, w: 1.3}, {label: '', code: K.space, w: 4.6},
   {label: '▲', code: K.up}, {label: '▼', code: K.down}, {label: '↵', code: K.ret, w: 1.6}, {label: '⌄', act: 'hide', w: 1.1}],
];

let layer = LETTERS, shift = false, keyTable = [], panel = null, tab = null;
let lastAttached = null, userHidden = false, manualShown = false, visible = false, ticks = 0, lastRole = null;

function post(code, flags) {
  [true, false].forEach(function (down) {
    const ev = $.CGEventCreateKeyboardEvent($(), code, down);
    if (flags) $.CGEventSetFlags(ev, flags);
    $.CGEventPost(0, ev);                      // kCGHIDEventTap
  });
}

// Input source switching through Text Input Sources (the Carbon bridge's own constants;
// a hand-bound TIS call silently did nothing, and Control-Space is disabled on this system).
ObjC.import('Carbon');
function sourceId(src) {
  return ObjC.unwrap(ObjC.castRefToObject($.TISGetInputSourceProperty(src, $.kTISPropertyInputSourceID)));
}
function toggleLanguage() {
  try {
    const cur = sourceId($.TISCopyCurrentKeyboardInputSource()) || '';
    const list = ObjC.castRefToObject($.TISCreateInputSourceList($(), false));
    let korean = null, latin = null;
    for (let i = 0; i < list.count; i++) {
      const src = list.objectAtIndex(i), id = sourceId(src) || '';
      if (!korean && /^com\.apple\.inputmethod\.Korean\./.test(id)) korean = src;
      if (!latin && /^com\.apple\.keylayout\.(ABC|US)$/.test(id)) latin = src;
    }
    const want = /Korean/.test(cur) ? latin : korean;
    if (want) { const rc = $.TISSelectInputSource(want); console.log('input source -> ' + sourceId(want) + ' rc ' + rc); }
    else console.log('no input source to switch to from ' + cur);
  } catch (e) { console.log('input source switch failed: ' + e); }
}

function setTitle(button, text) {
  button.font = $.NSFont.systemFontOfSizeWeight(26, 0.2);
  button.title = $(text);
  button.contentTintColor = $.NSColor.whiteColor;
}

function labelFor(k) {
  if (k.letter) return shift ? k.label.toUpperCase() : k.label;
  return k.label;
}

function pressKey(i) {
  const k = keyTable[i];
  if (!k) return;
  if (k.act === 'shift') { shift = !shift; build(); return; }
  if (k.act === 'symbols') { layer = SYMBOLS; build(); return; }
  if (k.act === 'letters') { layer = LETTERS; build(); return; }
  if (k.act === 'lang') { toggleLanguage(); return; }
  if (k.act === 'hide') { userHidden = true; manualShown = false; showKeyboard(false); return; }
  post(k.code, (k.flags || 0) | (k.letter && shift ? SHIFT : 0));
  if (shift && k.letter) { shift = false; build(); }
}

ObjC.registerSubclass({
  name: 'TbOskTarget',
  superclass: 'NSObject',
  methods: {
    'press:': {
      types: ['void', ['id']],
      implementation: function (sender) {
        if (sender.tag === TAB_TAG) { userHidden = false; manualShown = true; showKeyboard(true); return; }
        pressKey(sender.tag);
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
      implementation: function () { if (heldKey >= 0) pressKey(heldKey); else stopRepeat(); },
    },
    'tick:': {
      types: ['void', ['id']],
      implementation: function () { poll(); },
    },
  },
});
const target = $.TbOskTarget.alloc.init;

// Keys act on mouse down (no wait for the finger to lift) and light up while held.  The key under
// the touch is found from the event position, so the handler does not depend on `self`.
let keyRects = [], keyBoxes = [], heldKey = -1, repeatTimer = null, repeatStartTimer = null;
function keyAt(event) {
  const p = event.locationInWindow;
  for (let i = 0; i < keyRects.length; i++) {
    const r = keyRects[i];
    if (p.x >= r.x && p.x < r.x + r.w && p.y >= r.y && p.y < r.y + r.h) return i;
  }
  return -1;
}
function stopRepeat() {
  if (repeatStartTimer) { repeatStartTimer.invalidate; repeatStartTimer = null; }
  if (repeatTimer) { repeatTimer.invalidate; repeatTimer = null; }
}
function setHeld(i, on) {
  const box = keyBoxes[i], k = keyTable[i];
  if (!box || !k) return;
  const special = !!k.act || k.code === K.del || k.code === K.ret;
  box.fillColor = $.NSColor.colorWithWhiteAlpha(on ? 0.8 : (special ? 0.33 : 0.52), 0.95);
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
        stopRepeat(); heldKey = i; setHeld(i, true);
        const k = keyTable[i];
        pressKey(i);
        if (k && k.repeat) {
          repeatStartTimer = $.NSTimer.scheduledTimerWithTimeIntervalTargetSelectorUserInfoRepeats(0.4, target, 'repeatStart:', $(), false);
        }
      },
    },
    'mouseUp:': {
      types: ['void', ['id']],
      implementation: function () { stopRepeat(); if (heldKey >= 0) setHeld(heldKey, false); heldKey = -1; },
    },
  },
});

// A non-activating panel is never key, and a plain NSButton ignores the click that would make
// its window key; this one acts on the first touch.
ObjC.registerSubclass({
  name: 'TbOskButton',
  superclass: 'NSButton',
  methods: {
    'acceptsFirstMouse:': { types: ['bool', ['id']], implementation: function () { return true; } },
  },
});

function roundedBox(frame, white, alpha, radius) {
  // NSBox draws the key cap; CALayer colours cannot be passed through the JavaScript bridge.
  const box = $.NSBox.alloc.initWithFrame(frame);
  box.boxType = 4; box.borderWidth = 0; box.cornerRadius = radius; box.titlePosition = 0;
  box.fillColor = $.NSColor.colorWithWhiteAlpha(white, alpha);
  return box;
}

function makeKeyButton(k, frame, parent) {
  const special = !!k.act || k.code === K.del || k.code === K.ret;
  const box = roundedBox(frame, special ? 0.33 : 0.52, 0.95, 9);
  parent.addSubview(box);
  const b = $.TbOskKey.alloc.initWithFrame(frame);
  b.bezelStyle = 0; b.bordered = false;
  keyTable.push(k); b.tag = keyTable.length - 1;
  keyBoxes.push(box);
  keyRects.push({x: frame.origin.x, y: frame.origin.y, w: frame.size.width, h: frame.size.height});
  setTitle(b, labelFor(k));
  parent.addSubview(b);
  return b;
}

function screenFrame() { return $.NSScreen.mainScreen.visibleFrame; }

function build() {
  const sf = screenFrame(), W = sf.size.width, H = Math.round(sf.size.height * HEIGHT_FRACTION);
  panel.setFrameDisplay($.NSMakeRect(sf.origin.x, sf.origin.y, W, H), true);
  const content = $.NSVisualEffectView.alloc.initWithFrame($.NSMakeRect(0, 0, W, H));
  content.material = 21; content.blendingMode = 0; content.state = 1;   // under-window, behind, active
  stopRepeat(); heldKey = -1;
  keyTable = []; keyRects = []; keyBoxes = [];
  const pad = 8, gap = 8, rows = layer.length, rowH = (H - pad * 2 - gap * (rows - 1)) / rows;
  layer.forEach(function (row, r) {
    const units = row.reduce(function (s, k) { return s + (k.w || 1); }, 0);
    const maxUnits = 10;                                       // letter rows share one key width
    const unitW = (W - pad * 2 - gap * (maxUnits - 1)) / maxUnits;
    let rowW = units * unitW + gap * (row.length - 1);
    let scale = rowW > W - pad * 2 ? (W - pad * 2 - gap * (row.length - 1)) / (units * unitW) : 1;
    rowW = units * unitW * scale + gap * (row.length - 1);
    let x = (W - rowW) / 2;
    const y = H - pad - (r + 1) * rowH - r * gap;
    row.forEach(function (k) {
      const w = (k.w || 1) * unitW * scale;
      makeKeyButton(k, $.NSMakeRect(x, y, w, rowH), content);
      x += w + gap;
    });
  });
  panel.contentView = content;
}

function makePanel(rect) {
  // Borderless (0) + non-activating (1 << 7): taps never take focus from the app being typed into.
  const p = $.NSPanel.alloc.initWithContentRectStyleMaskBackingDefer(rect, 0 | (1 << 7), 2, false);
  p.level = 101;                                    // above normal and floating windows
  p.hidesOnDeactivate = false; p.floatingPanel = true; p.becomesKeyOnlyIfNeeded = true;
  p.collectionBehavior = (1 << 0) | (1 << 4) | (1 << 8);   // all spaces, stationary, full-screen auxiliary
  p.opaque = false; p.backgroundColor = $.NSColor.clearColor;
  return p;
}

function buildTab() {
  const sf = screenFrame(), w = 84, h = 52;
  tab = makePanel($.NSMakeRect(sf.origin.x + sf.size.width - w - 16, sf.origin.y + 16, w, h));
  const v = $.NSView.alloc.initWithFrame($.NSMakeRect(0, 0, w, h));
  v.addSubview(roundedBox($.NSMakeRect(0, 0, w, h), 0.25, 0.85, 14));
  const b = $.TbOskButton.alloc.initWithFrame($.NSMakeRect(0, 0, w, h));
  b.bezelStyle = 0; b.bordered = false;
  b.tag = TAB_TAG; setTitle(b, '⌨'); b.target = target; b.action = 'press:';
  v.addSubview(b); tab.contentView = v;
}

function showKeyboard(on) {
  visible = on;
  if (on) { build(); panel.orderFrontRegardless; tab.orderOut($()); }
  else { panel.orderOut($()); if (lastAttached === false) tab.orderFrontRegardless; else tab.orderOut($()); }
}

function attached() {
  const t = $.NSTask.alloc.init, pipe = $.NSPipe.pipe;
  t.launchPath = '/usr/sbin/sysctl'; t.arguments = $(['-n', 'kern.tb710fu_pogo_attached']);
  t.standardOutput = pipe; t.standardError = $.NSFileHandle.fileHandleWithNullDevice;
  t.launch; t.waitUntilExit;
  const s = $.NSString.alloc.initWithDataEncoding(pipe.fileHandleForReading.readDataToEndOfFile, 4);
  const v = ObjC.unwrap(s).trim();
  return v === '' ? true : v !== '0';   // no driver: behave as if a keyboard were attached
}

// Role of the focused UI element of the frontmost app, through the Accessibility API.
// null when it cannot be read (no permission, app not answering).
let axSystem = null;
function focusedRole() {
  try {
    if (axSystem === null) { axSystem = $.AXUIElementCreateSystemWide(); $.AXUIElementSetMessagingTimeout(axSystem, 0.25); }
    const r = Ref();
    const rc = $.AXUIElementCopyAttributeValue(axSystem, $('AXFocusedUIElement'), r);
    if (rc !== lastAxErr) { lastAxErr = rc; console.log('AX focused element rc ' + rc); }
    if (rc !== 0 || !r[0]) return null;
    return roleOf(r[0]);
  } catch (e) { if (!axThrew) { axThrew = true; console.log('AX error: ' + e); } return null; }
}
let lastAxErr = null, axThrew = false, roleVariant = -1;
// The bridge hands the focused element back as an opaque pointer; find once which form of it
// AXUIElementCopyAttributeValue accepts again.
const ROLE_VARIANTS = [
  function (el) { const o = Ref(); return [$.AXUIElementCopyAttributeValue(ObjC.castRefToObject(el), $('AXRole'), o), o]; },
  function (el) { const o = Ref(); return [$.AXUIElementCopyAttributeValue(el, 'AXRole', o), o]; },
  function (el) { const o = Ref(); return [$.AXUIElementCopyAttributeValue(ObjC.castObjectToRef(ObjC.castRefToObject(el)), $('AXRole'), o), o]; },
];
function roleOf(el) {
  if (roleVariant === 99) return null;
  const order = roleVariant >= 0 ? [roleVariant] : [0, 1, 2];
  for (let i = 0; i < order.length; i++) {
    try {
      const res = ROLE_VARIANTS[order[i]](el);
      if (res[0] !== 0 || !res[1][0]) return null;
      const v = res[1][0];
      const s = typeof v === 'string' ? v : ObjC.unwrap(ObjC.castRefToObject(v));
      if (roleVariant < 0) { roleVariant = order[i]; console.log('AX role variant ' + roleVariant); }
      return s;
    } catch (e) { if (roleVariant < 0) console.log('AX role variant ' + order[i] + ' failed: ' + e); }
  }
  if (roleVariant < 0) roleVariant = 99;
  return null;
}
const TEXT_ROLES = {AXTextField: 1, AXTextArea: 1, AXComboBox: 1, AXSearchField: 1, AXSecureTextField: 1};

function poll() {
  if (ticks++ % 3 === 0) {
    const now = attached();
    if (now !== lastAttached) {
      lastAttached = now; userHidden = false; manualShown = false; lastRole = null;
      console.log('pogo keyboard ' + (now ? 'attached' : 'detached'));
      showKeyboard(false);               // detached: only the small button until a text field is focused
    }
  }
  if (lastAttached !== false) return;
  const role = focusedRole();
  if (role !== lastRole) { console.log('focus role ' + role); lastRole = role; if (!TEXT_ROLES[role]) userHidden = false; }
  if (role === null) return;             // unknown: leave the keyboard as it is
  const text = !!TEXT_ROLES[role];
  if (text && !visible && !userHidden) showKeyboard(true);
  else if (!text && visible && !manualShown) showKeyboard(false);
}

function run() {
  const app = $.NSApplication.sharedApplication;
  app.setActivationPolicy(1);                       // accessory: no Dock icon, no menu bar
  try {
    if (!$.AXIsProcessTrusted()) {
      console.log('no Accessibility permission for osascript: keys will not reach other apps');
      const opts = $.NSDictionary.dictionaryWithObjectForKey($.NSNumber.numberWithBool(true), $('AXTrustedCheckOptionPrompt'));
      $.AXIsProcessTrustedWithOptions(opts);
    } else {
      console.log('Accessibility permission present');
    }
  } catch (e) { console.log('AX check failed: ' + e); }
  panel = makePanel($.NSMakeRect(0, 0, 100, 100));
  buildTab();
  poll();
  $.NSTimer.scheduledTimerWithTimeIntervalTargetSelectorUserInfoRepeats(POLL_SECONDS, target, 'tick:', $(), true);
  app.run;
}
