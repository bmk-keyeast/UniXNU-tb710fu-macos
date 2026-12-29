// Halves the Pogo trackpad's scroll speed: osascript -l JavaScript tb710fu-scroll-speed.js [step]
// The kernel starts at its fast default on every boot, so a LaunchAgent runs this at login.
// Everything except the step repeats defaultGestureConfig() (package/Tb710fuInput/Opd2515TouchGesture.h).
ObjC.import('Foundation');
ObjC.bindFunction('IOHIDManagerCreate', ['id', ['id', 'unsigned int']]);
ObjC.bindFunction('IOHIDManagerSetDeviceMatching', ['void', ['id', 'id']]);
ObjC.bindFunction('IOHIDManagerCopyDevices', ['id', ['id']]);
ObjC.bindFunction('IOHIDDeviceOpen', ['int', ['id', 'unsigned int']]);
ObjC.bindFunction('IOHIDDeviceSetReport', ['int', ['id', 'int', 'long', 'void *', 'long']]);

function run(argv) {
  // 22 = kernel default speed, 24 = half, 32 = slowest (the kernel widens 23..32 to 33..128 px per tick).
  const step = argv.length ? Number(argv[0]) : 24;
  if (!Number.isInteger(step) || step < 8 || step > 32) throw new Error('step must be 8..32');
  const report = [6, 2, 0, 0xff, 0xdb, 14, step, 18, 0, 0, 0, 0, 0x8f, 0, 2];
  report.push(report.reduce((x, b) => x ^ b, 0xa5));

  const match = $.NSMutableDictionary.alloc.init;
  match.setObjectForKey($.NSNumber.numberWithInt(0x27c6), $('VendorID'));
  match.setObjectForKey($.NSNumber.numberWithInt(0x9969), $('ProductID'));
  const manager = $.IOHIDManagerCreate($(), 0);
  $.IOHIDManagerSetDeviceMatching(manager, match);
  const found = $.IOHIDManagerCopyDevices(manager);
  if (found.isNil() || !Number(found.count)) throw new Error('OPD2515 Touch Control not found');
  const device = found.anyObject;
  let rc = $.IOHIDDeviceOpen(device, 0);
  if (rc) throw new Error('open failed: 0x' + (rc >>> 0).toString(16));
  const data = $(String.fromCharCode(...report)).dataUsingEncoding($.NSISOLatin1StringEncoding);
  rc = $.IOHIDDeviceSetReport(device, 2, 6, data.bytes, report.length);
  if (rc) throw new Error('set report failed: 0x' + (rc >>> 0).toString(16));
  return 'scroll step ' + step;
}
