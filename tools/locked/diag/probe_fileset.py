#!/usr/bin/env python3
"""Entry probe for the TB710FU macOS fileset kernel (port of UniXNU scripts/patch-xnu-entry-probe.py).

Same stages and instructions as upstream, assembled with keystone instead of clang/lld:
  stage 1 at the kernel entry (MMU off): blue band (band 1), then continue
  stage 2 just before `msr SCTLR_EL1, x0` (MMU on): magenta band (band 2), then continue
  stage 3 right after the MMU is on: wait DELAY s, then PSCI SYSTEM_RESET
  stage 4 (--reset-after SYMBOL [--in FUNC] [--occurrence N]): instead of stage 3, make the Nth call
          to SYMBOL in FUNC, then wait DELAY s and reset. A reboot means the kernel got past that call.
usage: probe_fileset.py IN OUT [--delay 6] [--no-reset | --reset-after SYMBOL]
"""
import argparse, struct, keystone

ap = argparse.ArgumentParser()
ap.add_argument('src'); ap.add_argument('dst')
ap.add_argument('--delay', type=int, default=6)
ap.add_argument('--no-reset', action='store_true')
ap.add_argument('--reset-after'); ap.add_argument('--in', dest='func', default='_arm_init')
ap.add_argument('--occurrence', type=int, default=1)
a = ap.parse_args()
d = bytearray(open(a.src, 'rb').read())
magic, cpu, sub, kind, ncmds = struct.unpack_from('<5I', d, 0)
assert magic == 0xFEEDFACF and kind == 12, 'expected a kernel collection'
segs, pc, off = [], None, 32
for _ in range(ncmds):
    cmd, L = struct.unpack_from('<II', d, off)
    if cmd == 0x19:
        va, vs, fo, fs = struct.unpack_from('<QQQQ', d, off + 24)
        if fs: segs.append((va, fo, fs))
    elif cmd == 0x5:
        pc = struct.unpack_from('<Q', d, off + 16 + 32 * 8)[0]
    off += L
def fo(va):
    for sva, f, fs in segs:
        if sva <= va < sva + fs: return f + va - sva
    raise SystemExit(f'{va:#x} not file-backed')
word = lambda va: struct.unpack_from('<I', d, fo(va))[0]
def b(frm, to):
    delta = (to - frm) // 4
    assert (to - frm) % 4 == 0 and -(1 << 25) <= delta < (1 << 25)
    return 0x14000000 | (delta & 0x3FFFFFF)

ENTRY = pc
w = word(ENTRY); assert w >> 26 == 5, 'entry is not `b start_first_cpu`'
imm = w & 0x3FFFFFF; imm -= (1 << 26) if imm & (1 << 25) else 0
START = ENTRY + imm * 4
m = [va for va in range(START, START + 0x1000, 4)
     if word(va) == 0xD5181000 and word(va + 4) == 0xD5033FDF and word(va + 0x20) == 0xD2A00600 and word(va + 0x24) == 0xD5181040]
assert len(m) == 1, 'need one SCTLR/ISB/CPACR sequence'
MMU = m[0]; AFTER = MMU + 0x20
CAVES = {1: ENTRY + 0x78, 2: ENTRY + 0xD8, 3: ENTRY + 0x138, 4: ENTRY + 0x198}
for va in CAVES.values():
    assert not any(d[fo(va):fo(va) + 0x60]), f'cave {va:#x} not empty'

PAINT = """
  ldr x1, [{args}, #0x28]
  ldr x2, [{args}, #0x38]
  ldr x3, [{args}, #0x48]
  mul x2, x2, x3
  lsr x2, x2, #4
  bic x2, x2, #7
  mov x4, #{band}
  mul x5, x2, x4
  add x1, x1, x5
  movz w6, #{lo}
  movk w6, #{hi}, lsl #16
loop{band}:
  stp w6, w6, [x1], #8
  subs x2, x2, #8
  b.hi loop{band}
  dsb sy
"""
ticks = 19200000 * a.delay
SRC = {
    1: PAINT.format(args='x0', band=1, lo='0x00FF', hi='0xFF00') + f"  b {START:#x}\n",
    2: PAINT.format(args='x20', band=2, lo='0x00FF', hi='0xFFFF') + f"  msr SCTLR_EL1, x0\n  b {MMU + 4:#x}\n",
    3: f"""
  mov x0, #0x300000
  mrs x1, cntpct_el0
  movz x2, #{ticks & 0xFFFF}
  movk x2, #{(ticks >> 16) & 0xFFFF}, lsl #16
  add x2, x1, x2
wait3:
  isb
  mrs x1, cntpct_el0
  cmp x1, x2
  b.lo wait3
  movz w0, #0x0009
  movk w0, #0x8400, lsl #16
  mov x1, xzr
  mov x2, xzr
  mov x3, xzr
  smc #0
park3:
  wfe
  b park3
""",
}
WAIT_RESET = SRC[3].split('mrs x1, cntpct_el0', 1)[1].replace('wait3', 'wait4').replace('park3', 'park4')
def kernel_symbols():
    """com.apple.kernel's LC_SYMTAB (offsets are collection file offsets)."""
    off = 32; kb = None
    for _ in range(ncmds):
        cmd, L = struct.unpack_from('<II', d, off)
        if cmd == 0x80000035:
            va, f, no = struct.unpack_from('<QQI', d, off + 8)
            if d[off + no:off + L].split(b'\0')[0] == b'com.apple.kernel': kb = f
        off += L
    off = kb + 32
    for _ in range(struct.unpack_from('<I', d, kb + 16)[0]):
        cmd, L = struct.unpack_from('<II', d, off)
        if cmd == 2: symoff, nsyms, stroff, _ = struct.unpack_from('<IIII', d, off + 8)
        off += L
    out = {}
    for i in range(nsyms):
        nx, typ, sect, desc, val = struct.unpack_from('<IBBHQ', d, symoff + 16 * i)
        if typ & 0x0E == 0x0E and val:
            out.setdefault(val, d[stroff + nx:d.index(b'\0', stroff + nx)].decode('latin1'))
    return out
ks = keystone.Ks(keystone.KS_ARCH_ARM64, keystone.KS_MODE_LITTLE_ENDIAN)
sites = [(ENTRY, 1), (MMU, 2)]
expect = {ENTRY: b(ENTRY, START), MMU: 0xD5181000, AFTER: 0xD2A00600}
if a.reset_after:
    syms = kernel_symbols(); names = {v: k for k, v in syms.items()}; starts = sorted(syms)
    import bisect
    f0 = names[a.func]; f1 = starts[bisect.bisect_right(starts, f0)]
    hits = []
    for va in range(f0, f1, 4):
        w = word(va)
        if w >> 26 == 0x25:
            imm = w & 0x3FFFFFF; imm -= (1 << 26) if imm & (1 << 25) else 0
            if syms.get(va + imm * 4) == a.reset_after: hits.append((va, va + imm * 4))
    if len(hits) < a.occurrence: raise SystemExit(f'{a.func} has {len(hits)} call(s) to {a.reset_after}')
    call, callee = hits[a.occurrence - 1]
    SRC[4] = f"  bl {callee:#x}\n  mrs x1, cntpct_el0" + WAIT_RESET
    expect[call] = word(call)
    sites.append((call, 4))
    print(f'stage 4: reset after call #{a.occurrence} to {a.reset_after} in {a.func} at {call:#x}')
elif not a.no_reset:
    sites.append((AFTER, 3))
for site, stage in sites:
    assert word(site) == expect[site], f'{site:#x} unexpected {word(site):#x}'
    code = bytes(ks.asm(SRC[stage], CAVES[stage])[0])
    assert len(code) <= 0x60, f'stage {stage} too large'
    d[fo(CAVES[stage]):fo(CAVES[stage]) + len(code)] = code
    struct.pack_into('<I', d, fo(site), b(site, CAVES[stage]))
    print(f'stage {stage}: site {site:#x} -> cave {CAVES[stage]:#x} ({len(code)} bytes)')
open(a.dst, 'wb').write(d)
print('entry', hex(ENTRY), 'start_first_cpu', hex(START), 'mmu', hex(MMU), 'reset', 'off' if a.no_reset else f'{a.delay}s after MMU on')
