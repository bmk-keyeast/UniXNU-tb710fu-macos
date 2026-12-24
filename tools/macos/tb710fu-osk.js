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
const SPLIT_FRACTION = 0.16;    // empty middle between the two halves, of the screen width
const HALF_UNITS = 6;           // key widths per half
const POLL_SECONDS = 0.3;       // focus check; the pogo state is read every third tick
const SHIFT = 0x20000;
const TAB_TAG = 100000;          // tag of the small button that brings the keyboard back

// macOS ANSI virtual key codes.
const K = {a:0,s:1,d:2,f:3,h:4,g:5,z:6,x:7,c:8,v:9,b:11,q:12,w:13,e:14,r:15,y:16,t:17,
  '1':18,'2':19,'3':20,'4':21,'6':22,'5':23,'=':24,'9':25,'7':26,'-':27,'8':28,'0':29,']':30,
  o:31,u:32,'[':33,i:34,p:35,ret:36,l:37,j:38,"'":39,k:40,';':41,'\\':42,',':43,'/':44,n:45,m:46,
  '.':47,tab:48,space:49,'`':50,del:51,esc:53,left:123,right:124,down:125,up:126};

function L(ch) { return {label: ch, code: K[ch], letter: true}; }           // shift-able letter
function N(ch) { return {label: ch, code: K[ch], letter: true, digit: true}; } // digit (shift gives !@#)
function S(label, code, flags) { return {label: label, code: code, flags: flags || 0}; }
function keys(str, f) { return str.split('').map(f); }

const DEL = {label: '⌫', code: K.del, repeat: true, special: true};
const RET = {label: '↵', code: K.ret, w: 1.4, special: true};
const SPACE_L = {label: '', code: K.space, w: 2.6};
const SPACE_R = {label: '', code: K.space, w: 2.6};
const NUMBERS = [keys('12345', N), keys('67890', N).concat([S('-', K['-'])])];
const BOTTOM = function (layerKey) {
  return [[layerKey, {label: '한/A', act: 'lang', w: 1.4, special: true}, SPACE_L],
          [SPACE_R, {label: '◀', code: K.left, special: true}, {label: '▶', code: K.right, special: true},
           {label: '⌄', act: 'hide', special: true}]];
};
// Each row is [left half, right half].
const LETTERS = [
  NUMBERS,
  [keys('qwert', L), keys('yuiop', L).concat([DEL])],
  [keys('asdfg', L), keys('hjkl', L).concat([RET])],
  [[{label: '⇧', act: 'shift', special: true}].concat(keys('zxcvb', L)),
   keys('nm', L).concat([S(',', K[',']), S('.', K['.']), {label: '⇧', act: 'shift', special: true}])],
  BOTTOM({label: '#+=', act: 'symbols', w: 1.4, special: true}),
];
const SYMBOLS = [
  NUMBERS,
  [[S('-', K['-']), S('/', K['/']), S(':', K[';'], SHIFT), S(';', K[';']), S('(', K['9'], SHIFT)],
   [S(')', K['0'], SHIFT), S('$', K['4'], SHIFT), S('&', K['7'], SHIFT), S('@', K['2'], SHIFT), S('"', K["'"], SHIFT), DEL]],
  [[S('.', K['.']), S(',', K[',']), S('?', K['/'], SHIFT), S('!', K['1'], SHIFT), S("'", K["'"])],
   [S('*', K['8'], SHIFT), S('=', K['=']), S('+', K['='], SHIFT), S('#', K['3'], SHIFT), S('%', K['5'], SHIFT), RET]],
  [[{label: '⇥', code: K.tab, special: true}, S('_', K['-'], SHIFT), S('\\', K['\\']), S('|', K['\\'], SHIFT), S('~', K['`'], SHIFT), S('<', K[','], SHIFT)],
   [S('>', K['.'], SHIFT), S('[', K['[']), S(']', K[']']), S('{', K['['], SHIFT), S('}', K[']'], SHIFT), S('^', K['6'], SHIFT)]],
  BOTTOM({label: 'ABC', act: 'letters', w: 1.4, special: true}),
];

let layer = LETTERS, shift = false, panel = null, tab = null, container = null, capsView = null;
let keyTable = [], keyRects = [], heldKey = -1, repeatTimer = null, repeatStartTimer = null;
let lastAttached = null, userHidden = false, manualShown = false, visible = false, ticks = 0, lastRole = null;

function post(code, flags) {
  [true, false].forEach(function (down) {
    const ev = $.CGEventCreateKeyboardEvent($(), code, down);
    if (flags) $.CGEventSetFlags(ev, flags);
    $.CGEventPost(0, ev);                      // kCGHIDEventTap
  });
}

// Input source switching.  TISSelectInputSource called from this app (it owns windows) changes
// only its own input context, not the app being typed into, so a short-lived helper process with
// no windows does the switch (checked: from such a process 2-Set Korean applies to TextEdit).
const IME_TOGGLE = [
  "ObjC.import('Carbon');",
  "function sid(s){return ObjC.unwrap(ObjC.castRefToObject($.TISGetInputSourceProperty(s,$.kTISPropertyInputSourceID)))||'';}",
  "var cur=sid($.TISCopyCurrentKeyboardInputSource()),l=ObjC.castRefToObject($.TISCreateInputSourceList($(),false)),ko=null,la=null;",
  "for(var i=0;i<l.count;i++){var s=l.objectAtIndex(i),id=sid(s);",
  " if(!ko&&/^com\\.apple\\.inputmethod\\.Korean\\./.test(id))ko=s; if(!la&&/^com\\.apple\\.keylayout\\.(ABC|US)$/.test(id))la=s;}",
  "var w=/Korean/.test(cur)?la:ko; if(w)$.TISSelectInputSource(w); (w?sid(w):'none')",
].join('\n');
function toggleLanguage() {
  try {
    const t = $.NSTask.alloc.init;
    t.launchPath = '/usr/bin/osascript';
    t.arguments = $(['-l', 'JavaScript', '-e', IME_TOGGLE]);
    t.standardOutput = $.NSFileHandle.fileHandleWithNullDevice;
    t.standardError = $.NSFileHandle.fileHandleWithNullDevice;
    t.launch;                                     // not waited for: the run loop keeps going
  } catch (e) { console.log('input source switch failed: ' + e); }
}

function labelFor(k) {
  if (k.letter && !k.digit) return shift ? k.label.toUpperCase() : k.label;
  if (k.act === 'shift') return shift ? '⬆' : '⇧';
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

function stopRepeat() {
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
        if (sender.tag === TAB_TAG) { userHidden = false; manualShown = true; showKeyboard(true); }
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

// Key caps are drawn by one view: a vertical gradient per key with a light rim, brighter while held.
// (CALayer colours cannot pass through the JavaScript bridge; NSGradient and NSBezierPath can.)
function capColors(k, held) {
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
    const r = keyRects[i], c = capColors(keyTable[i], i === heldKey);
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
function redrawCaps() { if (capsView) capsView.image = renderCaps(); }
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
        stopRepeat(); heldKey = i; redrawCaps();
        const k = keyTable[i];
        pressKey(i);
        if (k && k.repeat) {
          repeatStartTimer = $.NSTimer.scheduledTimerWithTimeIntervalTargetSelectorUserInfoRepeats(0.4, target, 'repeatStart:', $(), false);
        }
      },
    },
    'mouseUp:': {
      types: ['void', ['id']],
      implementation: function () { stopRepeat(); heldKey = -1; redrawCaps(); },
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
  const halfW = (PW - pad * 2 - split) / 2;
  const paneW = halfW + pad * 2 - 4;
  const root = backdrop(PW, PH, [$.NSMakeRect(0, 0, paneW, PH), $.NSMakeRect(PW - paneW, 0, paneW, PH)], 26);
  const unitW = (halfW - gap * (HALF_UNITS - 1)) / HALF_UNITS;
  const rowH = (PH - pad * 2 - gap * (rows - 1)) / rows;
  const buttons = [];
  layer.forEach(function (halves, r) {
    const y = PH - pad - (r + 1) * rowH - r * gap;
    halves.forEach(function (row, side) {
      const units = row.reduce(function (s, k) { return s + (k.w || 1); }, 0);
      const rowW = units * unitW + gap * (row.length - 1);
      // left half hugs the left edge, right half the right edge (thumb reach)
      let x = side === 0 ? pad : PW - pad - rowW;
      row.forEach(function (k) {
        const w = (k.w || 1) * unitW + gap * ((k.w || 1) - 1);
        keyTable.push(k);
        keyRects.push({x: x, y: y, w: w, h: rowH});
        buttons.push([k, $.NSMakeRect(x, y, w, rowH)]);
        x += w + gap;
      });
    });
  });
  capsSize = $.NSMakeSize(PW, PH);
  capsView = $.NSImageView.alloc.initWithFrame($.NSMakeRect(0, 0, PW, PH));
  capsView.imageScaling = 0;                  // NSImageScaleNone
  capsView.image = renderCaps();
  container.addSubview(capsView);
  buttons.forEach(function (bk, i) {
    const b = $.TbOskKey.alloc.initWithFrame(bk[1]);
    b.bezelStyle = 0; b.bordered = false; b.tag = i;
    setTitle(b, labelFor(bk[0]), bk[0].digit ? 22 : 24);
    container.addSubview(b);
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
  if (role !== lastRole) { lastRole = role; if (!TEXT_ROLES[role]) userHidden = false; }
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
    }
  } catch (e) { console.log('AX check failed: ' + e); }
  panel = makePanel($.NSMakeRect(0, 0, 100, 100));
  buildTab();
  poll();
  $.NSTimer.scheduledTimerWithTimeIntervalTargetSelectorUserInfoRepeats(POLL_SECONDS, target, 'tick:', $(), true);
  if (/(^|\s)--show(\s|$)/.test(ObjC.deepUnwrap($.NSProcessInfo.processInfo.arguments).join(' '))) { manualShown = true; showKeyboard(true); }
  app.run;
}
