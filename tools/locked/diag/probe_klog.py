#!/usr/bin/env python3
"""Quiet kernel-log saver for the TB710FU fileset kernel: nothing is drawn on screen.
The kernel msgbuf is written to the ShengUfs log window (boot arg log=1) by native_ufs_log_*:
  - on an abnormal process exit (exit_with_reason with a nonzero reason), at most once every 10 s
    (the last dump time lives in the last 8 bytes of framebuffer row 0, because kernel text is
    read-only after lockdown);
  - always in the reboot syscall and in reboot_kernel, so a shutdown or restart from macOS
    leaves the newest log on disk.
usage: probe_klog.py IN OUT --syms SYMS
"""
import argparse, pickle, struct, keystone

ap = argparse.ArgumentParser()
ap.add_argument('src'); ap.add_argument('dst')
ap.add_argument('--syms', required=True)
ap.add_argument('--extra-args', default='', help='more boot args, searched when the 1023-byte command line lacks an argument')
ap.add_argument('--interval', type=int, default=10, help='seconds between exit-triggered dumps')
a = ap.parse_args()
d = bytearray(open(a.src, 'rb').read())
syms = pickle.load(open(a.syms, 'rb')); names = {v: k for k, v in syms.items()}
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
def b(frm, to):
    delta = (to - frm) // 4
    assert (to - frm) % 4 == 0 and -(1 << 25) <= delta < (1 << 25), hex(to)
    return 0x14000000 | (delta & 0x3FFFFFF)
ks = keystone.Ks(keystone.KS_ARCH_ARM64, keystone.KS_MODE_LITTLE_ENDIAN)
def asm(src, at):
    enc, _ = ks.asm(src, at); return bytes(enc)
def mov64(r, v):
    return '\n'.join([f'movz {r}, #{v & 0xffff:#x}'] + [f'movk {r}, #{v >> s & 0xffff:#x}, lsl #{s}' for s in (16, 32, 48)])

ENTRY = pc
CAVE, CAVE_END = ENTRY + 0x200, ENTRY + 0xB70
assert not any(d[fo(CAVE):fo(CAVE_END)]), 'cave not empty'
VINFO = names['_vinfo']
LOGOPEN, LOGWRITE, LOGSYNC = names['_native_ufs_log_open'], names['_native_ufs_log_write'], names['_native_ufs_log_sync']
MSGBUF, MSGBUFP = names['_msgbuf'], names['_msgbufp']
HOOKS = ['_exit_with_reason', '_reboot', '_reboot_kernel']
for f in HOOKS: assert word(names[f]) == 0xD503237F, f'{f} does not start with pacibsp'
TICKS = 19200000 * a.interval          # the generic timer counts at 19.2 MHz on SM8650

SAVE = '\n'.join(f'  stp x{i}, x{i + 1}, [sp, #{8 * i:#x}]' for i in range(0, 18, 2))
LOAD = '\n'.join(f'  ldp x{i}, x{i + 1}, [sp, #{8 * i:#x}]' for i in range(0, 18, 2))
SRC = f"""
dumplog:
  stp x29, x30, [sp, #-0x30]!
  add x0, sp, #0x10
  add x1, sp, #0x18
  add x2, sp, #0x20
  bl {LOGOPEN:#x}
  mov x0, #0
  mov w1, #1
  {mov64('x2', MSGBUF & ~0xfff)}
  bl {LOGWRITE:#x}
  {mov64('x8', MSGBUFP)}
  ldr x8, [x8]
  cbz x8, dlsync
  ldr w1, [x8, #4]
  lsr w1, w1, #12
  cbz w1, dlsync
  mov w9, #8000
  cmp w1, w9
  csel w1, w1, w9, ls
  ldr x2, [x8, #16]
  mov x0, #1
  bl {LOGWRITE:#x}
dlsync:
  bl {LOGSYNC:#x}
  ldp x29, x30, [sp], #0x30
  ret
xhook:
  stp x29, x30, [sp, #-16]!
  sub sp, sp, #0xa0
{SAVE}
  cbz w1, xout
  {mov64('x8', VINFO)}
  ldr x11, [x8, #0x10]
  cbz x11, xout
  ldr w12, [x8, #0xc]
  add x3, x11, x12
  isb
  mrs x4, cntpct_el0
  ldur x5, [x3, #-8]
  sub x6, x4, x5
  {mov64('x7', TICKS)}
  cbz x5, xdump
  cmp x6, x7
  b.lo xout
xdump:
  stur x4, [x3, #-8]
  dsb sy
  bl dumplog
xout:
{LOAD}
  add sp, sp, #0xa0
  ldp x29, x30, [sp], #16
  hint #27
  b {names['_exit_with_reason'] + 4:#x}
"""
for k, f in enumerate(HOOKS[1:]):
    SRC += f"""
rhook{k}:
  stp x29, x30, [sp, #-16]!
  sub sp, sp, #0xa0
{SAVE}
  bl dumplog
{LOAD}
  add sp, sp, #0xa0
  ldp x29, x30, [sp], #16
  hint #27
  b {names[f] + 4:#x}
"""
EXTRA = ENTRY + 0x1300
PARSERS = [('_PE_parse_boot_argn', 0), ('_PE_parse_boot_arg_str', 1)]
if a.extra_args:
    blob = a.extra_args.strip().encode() + b'\0'
    assert not any(d[fo(EXTRA):fo(ENTRY + 0x1b70)]) and EXTRA + len(blob) <= ENTRY + 0x1b70, 'extra args do not fit'
    d[fo(EXTRA):fo(EXTRA) + len(blob)] = blob
    BA, INTERNAL = names['_PE_boot_args'], names['_PE_parse_boot_argn_internal']
    for f, force in PARSERS:
        assert word(names[f]) == 0xD503237F, f
        SRC += f'''
ahook{force}:
  stp x29, x30, [sp, #-0x30]!
  mov x29, sp
  stp x0, x1, [sp, #0x10]
  str x2, [sp, #0x20]
  bl {BA:#x}
  ldp x1, x2, [sp, #0x10]
  ldr x3, [sp, #0x20]
  mov w4, #{force}
  bl {INTERNAL:#x}
  cbnz w0, aret{force}
  {mov64('x0', EXTRA)}
  ldp x1, x2, [sp, #0x10]
  ldr x3, [sp, #0x20]
  mov w4, #{force}
  bl {INTERNAL:#x}
aret{force}:
  ldp x29, x30, [sp], #0x30
  ret
'''
assert '.ascii' not in SRC and '.byte' not in SRC  # keystone misplaces absolute branch targets after inline data
code = asm(SRC, CAVE)
assert CAVE + len(code) <= CAVE_END, hex(len(code))
d[fo(CAVE):fo(CAVE) + len(code)] = code
def label(l):
    return CAVE + len(asm(SRC.split(f'\n{l}:')[0], CAVE))
for f, lab in list(zip(HOOKS, ['xhook', 'rhook0', 'rhook1'])) + ([(f, f'ahook{k}') for f, k in PARSERS] if a.extra_args else []):
    at = label(lab)
    struct.pack_into('<I', d, fo(names[f]), b(names[f], at))
    print(f'{f} {names[f]:#x} -> {lab} {at:#x}')
open(a.dst, 'wb').write(d)
print(f'extra args {len(a.extra_args.strip())} bytes at {EXTRA:#x}' if a.extra_args else 'no extra args'); print(f'klog saver {len(code)} bytes at {CAVE:#x}, exit dumps every >= {a.interval} s, reboot dumps always')
