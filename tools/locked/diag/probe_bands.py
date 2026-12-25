#!/usr/bin/env python3
"""Progress bands for the TB710FU fileset kernel, after the video console exists.

For each checkpoint (FUNC, CALLEE, N): the Nth `bl CALLEE` inside FUNC is redirected to a stub that
makes the call, paints band K into the kernel's console framebuffer (vinfo.v_baseaddr, mapped by
PE_create_console), and returns to the instruction after the call. Bands are BAND_H rows tall,
BAND_STEP apart, starting at half the screen height; one boot shows how far the kernel got.
Only caller-saved x9-x15 are touched after the call, so the call's results (x0/x1) survive.

usage: probe_bands.py IN OUT   (IN normally already carries probe_fileset.py --no-reset stages 1-2)
"""
import argparse, bisect, pickle, struct, keystone

ap = argparse.ArgumentParser()
ap.add_argument('src'); ap.add_argument('dst')
ap.add_argument('--syms', required=True)
ap.add_argument('--panic-text', action='store_true', help='draw every panic() message at the top of the screen')
ap.add_argument('--panic-vars', default='', help='sym[:u32|u64|str],... printed after the panic message')
ap.add_argument('--set', default='boot', choices=['boot', 'bsd', 'ss'])
a = ap.parse_args()
d = bytearray(open(a.src, 'rb').read())
syms = pickle.load(open(a.syms, 'rb')); names = {v: k for k, v in syms.items()}; starts = sorted(syms)
segs, pc, off = [], None, 32
for _ in range(struct.unpack_from('<I', d, 16)[0]):
    cmd, L = struct.unpack_from('<II', d, off)
    if cmd == 0x19:
        va, vs, f, fs = struct.unpack_from('<QQQQ', d, off + 24)
        if fs: segs.append((va, f, fs))
    elif cmd == 0x5:
        pc = struct.unpack_from('<Q', d, off + 16 + 32 * 8)[0]
    off += L
def fo(va):
    for s, f, z in segs:
        if s <= va < s + z: return f + va - s
    raise SystemExit(f'{va:#x} not file-backed')
orig = bytes(d)
word = lambda va: struct.unpack_from('<I', orig, fo(va))[0]
def b(frm, to, link=False):
    delta = (to - frm) // 4
    assert (to - frm) % 4 == 0 and -(1 << 25) <= delta < (1 << 25)
    return (0x94000000 if link else 0x14000000) | (delta & 0x3FFFFFF)

ENTRY = pc
VINFO = names['_vinfo']
BAND_H, BAND_STEP = 50, 70
CHECKPOINTS = [
    ('_arm_init', '_PE_create_console', 1),
    ('_kernel_bootstrap', '_vm_mem_bootstrap', 1),
    ('_kernel_bootstrap', '_console_init', 1),
    ('_kernel_bootstrap', '_machine_init', 1),
    ('_kernel_bootstrap', '_clock_init', 1),
    ('_kernel_bootstrap', '_task_init', 1),
    ('_kernel_bootstrap', '_thread_init', 1),
    ('_kernel_bootstrap', '_sfi_init', 1),
    ('_kernel_bootstrap_thread', '_sched_startup', 1),
    ('_kernel_bootstrap_thread', '_PE_init_iokit', 1),
    ('_kernel_bootstrap_thread', '_ml_set_interrupts_enabled', 1),
    ('_kernel_bootstrap_thread', '_machine_lockdown', 1),
    ('_kernel_bootstrap_thread', '_bsd_init', 1),
]
if a.set == 'bsd':
    CHECKPOINTS = [('_bsd_init', c, 1) for c in (
        '_kauth_init', '_bsd_bufferinit', '_IOKitInitializeTime', '_tb710fu_cdc_start', '_vfsinit',
        '_native_source_storage_start', '_native_tb710fu_services_start', '_native_iogpu_probe_checkpoint',
        '_memorystatus_init', '_IOKitBSDInit', '_net_init_run', '_IOFindBSDRoot', '_vfs_mountroot',
        '_devfs_kernel_mount')]
if a.set == 'ss':
    F = '_native_source_storage_start'
    CHECKPOINTS = [(F, c, n) for c, n in (
        ('_printf', 1), ('_OSKextLoadKextWithIdentifier', 1), ('__ZN11OSMetaClass20getMetaClassWithNameEPK8OSSymbol', 1),
        ('_native_source_root_policies_load', 1), ('_OSKextLoadKextWithIdentifier', 2), ('__ZN11OSMetaClass10preModLoadEPKc', 1),
        ('__GLOBAL__sub_I_IOBlockStorageDevice.cpp', 1), ('__GLOBAL__sub_I_NativeUfs.cpp', 1), ('__GLOBAL__sub_I_NativeRamBlock.cpp', 1),
        ('__ZN11OSMetaClass11postModLoadEPv', 1), ('__ZN9IOService22waitForMatchingServiceEP12OSDictionaryy', 1),
        ('_native_ufs_source_create', 1), ('_printf', 25), ('_printf', 27), ('_printf', 29), ('_printf', 32))]
    BAND_H, BAND_STEP = 36, 48
COLORS = [0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0x00FFFF, 0xFF00FF, 0xFFFFFF,
          0xFF8000, 0x8000FF, 0x80FF00, 0xFF80C0, 0x808080, 0x00FF80, 0x8080FF, 0xFFFF80, 0x80FFFF]
CAVE = ENTRY + 0x200
assert not any(d[fo(CAVE):fo(ENTRY + 0xB70)]), 'cave not empty'

ks = keystone.Ks(keystone.KS_ARCH_ARM64, keystone.KS_MODE_LITTLE_ENDIAN)
def asm(src, at):
    return bytes(ks.asm(src, at)[0])

paint = CAVE
table = paint + 0x100
PAINT = f"""
  movz x10, #{VINFO & 0xffff:#x}
  movk x10, #{VINFO >> 16 & 0xffff:#x}, lsl #16
  movk x10, #{VINFO >> 32 & 0xffff:#x}, lsl #32
  movk x10, #{VINFO >> 48 & 0xffff:#x}, lsl #48
  ldr x11, [x10, #0x10]
  cbz x11, done
  ldr w12, [x10, #0xc]
  ldr w13, [x10]
  lsr w14, w13, #1
  mov w15, #{BAND_STEP}
  madd w14, w9, w15, w14
  add w15, w14, #{BAND_H}
  cmp w15, w13
  b.hi done
  umull x14, w14, w12
  add x11, x11, x14
  mov w14, #{BAND_H}
  umull x14, w14, w12
  movz x15, #{table & 0xffff:#x}
  movk x15, #{table >> 16 & 0xffff:#x}, lsl #16
  movk x15, #{table >> 32 & 0xffff:#x}, lsl #32
  movk x15, #{table >> 48 & 0xffff:#x}, lsl #48
  ldr w15, [x15, x9, lsl #2]
loop:
  str w15, [x11], #4
  subs x14, x14, #4
  b.hi loop
  dsb sy
done:
  ret
"""
code = asm(PAINT, paint); assert len(code) <= table - paint
d[fo(paint):fo(paint) + len(code)] = code
d[fo(table):fo(table) + 4 * len(COLORS)] = b''.join(struct.pack('<I', c) for c in COLORS)

stub = table + 0x40
for k, (func, callee, n) in enumerate(CHECKPOINTS):
    f0 = names[func]; f1 = starts[bisect.bisect_right(starts, f0)]; target = names[callee]
    hits = [va for va in range(f0, f1, 4) if word(va) == b(va, target, link=True)]
    assert len(hits) >= n, f'{func}: {len(hits)} bl {callee}'
    site = hits[n - 1]
    s = asm(f"bl {target:#x}\n mov x9, #{k}\n bl {paint:#x}\n b {site + 4:#x}", stub)
    assert len(s) == 16
    d[fo(stub):fo(stub) + 16] = s
    struct.pack_into('<I', d, fo(site), b(site, stub))
    print(f'band {k + 1:2} {COLORS[k]:06x}: after {callee} in {func} at {site:#x} (stub {stub:#x})')
    stub += 16
assert stub <= ENTRY + 0x600
if a.panic_text:
    PANIC = names['_panic']; FONT = names['_iso_font']; hook = ENTRY + 0x600
    assert word(PANIC) == 0xD503237F, 'panic does not start with pacibsp'
    def mov64(r, v):
        return '\n'.join([f'movz {r}, #{v & 0xffff:#x}'] + [f'movk {r}, #{v >> s & 0xffff:#x}, lsl #{s}' for s in (16, 32, 48)])
    HOOK = f"""
  stp x29, x30, [sp, #-16]!
  stp x0, x1, [sp, #-16]!
  {mov64('x8', VINFO)}
  ldr x11, [x8, #0x10]
  cbz x11, out
  ldr w12, [x8, #0xc]
  ldr w15, [x8, #4]
  sub w15, w15, #24
  ldr w7, [x8]
  lsr w7, w7, #1
  mov w13, #24
  mov w14, #24
  mov x9, x0
  add x10, sp, #32
  mov w1, #0x50
  bl putc
  mov w1, #0x41
  bl putc
  mov w1, #0x4e
  bl putc
  mov w1, #0x49
  bl putc
  mov w1, #0x43
  bl putc
  mov w1, #0x3a
  bl putc
  mov w1, #0x20
  bl putc
loop:
  ldrb w1, [x9], #1
  cbz w1, done
  cmp w1, #0x25
  b.ne emit
spec:
  ldrb w1, [x9], #1
  cbz w1, done
  cmp w1, #0x25
  b.eq emit
  cmp w1, #0x73
  b.eq dos
  cmp w1, #0x63
  b.eq doc
  cmp w1, #0x64
  b.eq dox
  cmp w1, #0x69
  b.eq dox
  cmp w1, #0x75
  b.eq dox
  cmp w1, #0x78
  b.eq dox
  cmp w1, #0x58
  b.eq dox
  cmp w1, #0x70
  b.eq dox
  cmp w1, #0x6f
  b.eq dox
  b spec
emit:
  bl putc
  b loop
doc:
  ldr x1, [x10], #8
  bl putc
  b loop
dos:
  ldr x2, [x10], #8
  cbz x2, loop
sloop:
  ldrb w1, [x2], #1
  cbz w1, loop
  bl putc
  b sloop
dox:
  ldr x2, [x10], #8
  mov w1, #0x30
  bl putc
  mov w1, #0x78
  bl putc
  mov w8, #60
  mov w0, #0
hexloop:
  lsr x1, x2, x8
  and w1, w1, #15
  cbnz w1, hexemit
  cbnz w0, hexemit
  cbz w8, hexemit
  b hexnext
hexemit:
  mov w0, #1
  cmp w1, #10
  b.lo hexdig
  add w1, w1, #0x27
hexdig:
  add w1, w1, #0x30
  bl putc
hexnext:
  subs w8, w8, #4
  b.ge hexloop
  b loop
done:
  bl pvars
  dsb sy
out:
  ldp x0, x1, [sp], #16
  ldp x29, x30, [sp], #16
  hint #27
  b {PANIC + 4:#x}
putc:
  and w1, w1, #0xff
  cmp w1, #10
  b.eq newline
  add w3, w13, #16
  cmp w3, w15
  b.ls fits
  mov w13, #24
  add w14, w14, #34
fits:
  add w3, w14, #32
  cmp w3, w7
  b.hi pret
  {mov64('x16', FONT)}
  add x16, x16, x1, lsl #4
  mov w4, #0
rowloop:
  ldrb w5, [x16, x4]
  add w6, w14, w4, lsl #1
  umull x6, w6, w12
  add x6, x6, x11
  add x6, x6, w13, uxtw #2
  mov w17, #0
colloop:
  lsr w3, w5, w17
  tst w3, #1
  csetm w3, ne
  str w3, [x6]
  str w3, [x6, x12]
  add x6, x6, #4
  str w3, [x6]
  str w3, [x6, x12]
  add x6, x6, #4
  add w17, w17, #1
  cmp w17, #8
  b.lo colloop
  add w4, w4, #1
  cmp w4, #16
  b.lo rowloop
  add w13, w13, #16
pret:
  ret
newline:
  mov w13, #24
  add w14, w14, #34
  ret
"""
    TABLE = ENTRY + 0x1300
    assert not any(d[fo(TABLE):fo(ENTRY + 0x1b70)]), 'table cave not empty'
    vars_ = [v.split(':') + ['u32'] for v in a.panic_vars.split(',') if v]
    strs = TABLE + 24 * (len(vars_) + 1); blob = b''; rows = b''
    for v in vars_:
        nm, kind = v[0], v[1]
        rows += struct.pack('<QQQ', strs + len(blob), names[nm], {'u32': 0, 'u64': 1, 'str': 2}[kind])
        blob += nm.lstrip('_').replace('native_owner_', '').encode() + b'\0'
    rows += b'\0' * 24
    assert strs + len(blob) <= ENTRY + 0x1b70
    d[fo(TABLE):fo(TABLE) + len(rows)] = rows; d[fo(strs):fo(strs) + len(blob)] = blob
    HOOK += f"""
pvars:
  str x30, [sp, #-16]!
  {mov64('x10', TABLE)}
  mov w1, #10
  bl putc
pvloop:
  ldr x2, [x10], #8
  cbz x2, pvend
  bl pstr
  mov w1, #0x3d
  bl putc
  ldp x2, x8, [x10], #16
  cmp x8, #2
  b.eq pvstr
  cmp x8, #1
  b.eq pvu64
  ldr w2, [x2]
  b pvhex
pvu64:
  ldr x2, [x2]
pvhex:
  bl phex
  b pvsep
pvstr:
  bl pstr
pvsep:
  mov w1, #0x20
  bl putc
  mov w1, #0x20
  bl putc
  b pvloop
pvend:
  ldr x30, [sp], #16
  ret
pstr:
  mov x9, x30
pstrl:
  ldrb w1, [x2], #1
  cbz w1, pstre
  bl putc
  b pstrl
pstre:
  mov x30, x9
  ret
phex:
  mov x9, x30
  mov w1, #0x30
  bl putc
  mov w1, #0x78
  bl putc
  mov w8, #60
  mov w0, #0
phl:
  lsr x1, x2, x8
  and w1, w1, #15
  cbnz w1, phe
  cbnz w0, phe
  cbz w8, phe
  b phn
phe:
  mov w0, #1
  cmp w1, #10
  b.lo phd
  add w1, w1, #0x27
phd:
  add w1, w1, #0x30
  bl putc
phn:
  subs w8, w8, #4
  b.ge phl
  mov x30, x9
  ret
"""
    code = asm(HOOK, hook); assert hook + len(code) <= ENTRY + 0xB70, hex(len(code))
    d[fo(hook):fo(hook) + len(code)] = code
    struct.pack_into('<I', d, fo(PANIC), b(PANIC, hook))
    print(f'panic text: panic {PANIC:#x} -> hook {hook:#x} ({len(code)} bytes), font {FONT:#x}, top half of the screen')
open(a.dst, 'wb').write(d)
