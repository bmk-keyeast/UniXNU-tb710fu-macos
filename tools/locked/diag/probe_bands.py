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
word = lambda va: struct.unpack_from('<I', d, fo(va))[0]
def b(frm, to, link=False):
    delta = (to - frm) // 4
    assert (to - frm) % 4 == 0 and -(1 << 25) <= delta < (1 << 25)
    return (0x94000000 if link else 0x14000000) | (delta & 0x3FFFFFF)

ENTRY = pc
VINFO = names['_vinfo']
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
COLORS = [0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0x00FFFF, 0xFF00FF, 0xFFFFFF,
          0xFF8000, 0x8000FF, 0x80FF00, 0xFF80C0, 0x808080, 0x00FF80]
BAND_H, BAND_STEP = 50, 70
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
assert stub <= ENTRY + 0xB70
open(a.dst, 'wb').write(d)
