#!/usr/bin/env python3
"""On-screen text console for the TB710FU fileset kernel: every execve/posix_spawn path and every
panic message is drawn at 3x scale (24x48 cells) into the kernel's console framebuffer, one line each,
top to bottom, wrapping to the top. The cursor row lives in the last 4 bytes of framebuffer row 0
(tagged 0x5A in the top byte), because kernel text is read-only after lockdown.

usage: probe_console.py IN OUT --syms SYMS   (IN normally already carries probe_fileset.py stages 1-2)
"""
import argparse, pickle, struct, keystone

ap = argparse.ArgumentParser()
ap.add_argument('src'); ap.add_argument('dst')
ap.add_argument('--syms', required=True)
ap.add_argument('--write-capture', action='store_true', help='printf WindowServer stdout/stderr and ReportCrash* writes into the kernel log')
ap.add_argument('--pkill', action='store_true', help='on WindowServer SIGABRT: printf the user frame chain and the code around the first return addresses')
ap.add_argument('--reboot-after', type=int, default=0, help='PSCI reset after this many abnormal WindowServer exits (log dumped first)')
ap.add_argument('--ws-vars', default='', help='sym,... (u32) printed when WindowServer exits abnormally')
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
VINFO, FONT, PANIC = names['_vinfo'], names['_iso_font'], names['_panic']
COPYINSTR = names['_copyinstr']
EXECS = [('_execve', 0), ('_posix_spawn', 8)]   # (function, offset of the user path in its uap)
SKIP = CAVE_END - 0x20
WSNAME = SKIP - 0x20
TABLE = ENTRY + 0x1300
assert not any(d[fo(TABLE):fo(ENTRY + 0x1b70)]), 'table cave not empty'
wsvars = [v for v in a.ws_vars.split(',') if v]
strs = TABLE + 16 * (len(wsvars) + 1); blob = b''; rows = b''
for v in wsvars:
    rows += struct.pack('<QQ', strs + len(blob), names[v])
    blob += v.lstrip('_').replace('native_', '').encode() + b'\0'
rows += b'\0' * 16
assert strs + len(blob) <= ENTRY + 0x1b70
d[fo(TABLE):fo(TABLE) + len(rows)] = rows; d[fo(strs):fo(strs) + len(blob)] = blob
LOGOPEN, LOGWRITE, LOGSYNC = names['_native_ufs_log_open'], names['_native_ufs_log_write'], names['_native_ufs_log_sync']
MSGBUF, MSGBUFP = names['_msgbuf'], names['_msgbufp']
EXIT, BEST = names['_exit_with_reason'], names['_proc_best_name']
for f in ['_panic', '_exit_with_reason'] + [e for e, _ in EXECS]:
    assert word(names[f]) == 0xD503237F, f'{f} does not start with pacibsp'

px3 = """  str w3, [x6]
  str w3, [x6, x12]
  add x6, x6, x12, lsl #1
  str w3, [x6]
  sub x6, x6, x12, lsl #1
  add x6, x6, #4
"""
SRC = f"""
con_begin:
  {mov64('x8', VINFO)}
  ldr x11, [x8, #0x10]
  cbz x11, cbret
  ldr w12, [x8, #0xc]
  ldr w15, [x8, #4]
  sub w15, w15, #8
  ldr w7, [x8]
  mov w13, #24
  add x3, x11, x12
  ldur w4, [x3, #-4]
  lsr w5, w4, #24
  cmp w5, #0x5a
  b.ne cbfresh
  and w14, w4, #0xffffff
  add w5, w14, #52
  cmp w5, w7
  b.hi cbfresh
cbret:
  ret
cbfresh:
  mov w14, #24
  b nlclr
con_end:
  mov x17, x30
  bl nl
  mov x30, x17
  movz w4, #0x5a00, lsl #16
  orr w4, w4, w14
  add x3, x11, x12
  stur w4, [x3, #-4]
  dsb sy
  ret
nl:
  mov w13, #24
  add w14, w14, #52
  add w3, w14, #52
  cmp w3, w7
  b.ls nlclr
  mov w14, #24
nlclr:
  umull x6, w14, w12
  add x6, x6, x11
  mov w3, #50
  mul w3, w3, w12
  add x3, x6, w3, uxtw
nlloop:
  stp xzr, xzr, [x6], #16
  cmp x6, x3
  b.lo nlloop
  ret
putc:
  and w1, w1, #0xff
  cmp w1, #10
  b.eq nl
  add w3, w13, #24
  cmp w3, w15
  b.ls fits
  mov x17, x30
  bl nl
  mov x30, x17
fits:
  {mov64('x16', FONT)}
  add x16, x16, x1, lsl #4
  mov w4, #0
rowloop:
  ldrb w5, [x16, x4]
  add w6, w4, w4, lsl #1
  add w6, w6, w14
  umull x6, w6, w12
  add x6, x6, x11
  add x6, x6, w13, uxtw #2
  mov w17, #0
colloop:
  lsr w3, w5, w17
  tst w3, #1
  csetm w3, ne
{px3}{px3}{px3}  add w17, w17, #1
  cmp w17, #8
  b.lo colloop
  add w4, w4, #1
  cmp w4, #16
  b.lo rowloop
  add w13, w13, #24
  ret
cstr:
  str x30, [sp, #-16]!
cs1:
  ldrb w1, [x9], #1
  cbz w1, cs2
  bl putc
  b cs1
cs2:
  ldr x30, [sp], #16
  ret
phook:
  stp x29, x30, [sp, #-16]!
  stp x0, x1, [sp, #-16]!
  mov x9, x0
  add x10, sp, #32
  bl con_begin
  cbz x11, pout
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
ploop:
  ldrb w1, [x9], #1
  cbz w1, pdone
  cmp w1, #0x25
  b.ne pemit
pspec:
  ldrb w1, [x9], #1
  cbz w1, pdone
  cmp w1, #0x25
  b.eq pemit
  cmp w1, #0x73
  b.eq pdos
  cmp w1, #0x63
  b.eq pdoc
  cmp w1, #0x64
  b.eq pdox
  cmp w1, #0x69
  b.eq pdox
  cmp w1, #0x75
  b.eq pdox
  cmp w1, #0x78
  b.eq pdox
  cmp w1, #0x58
  b.eq pdox
  cmp w1, #0x70
  b.eq pdox
  cmp w1, #0x6f
  b.eq pdox
  b pspec
pemit:
  bl putc
  b ploop
pdoc:
  ldr x1, [x10], #8
  bl putc
  b ploop
pdos:
  ldr x2, [x10], #8
  cbz x2, ploop
psl:
  ldrb w1, [x2], #1
  cbz w1, ploop
  bl putc
  b psl
pdox:
  ldr x2, [x10], #8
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
  b ploop
pdone:
  bl con_end
pout:
  ldp x0, x1, [sp], #16
  ldp x29, x30, [sp], #16
  hint #27
  b {PANIC + 4:#x}
"""
SRC += f"""
phex:
  str x30, [sp, #-16]!
  mov w1, #0x30
  bl putc
  mov w1, #0x78
  bl putc
  mov w8, #60
  mov w0, #0
xhl:
  lsr x1, x2, x8
  and w1, w1, #15
  cbnz w1, xhe
  cbnz w0, xhe
  cbz w8, xhe
  b xhn
xhe:
  mov w0, #1
  cmp w1, #10
  b.lo xhd
  add w1, w1, #0x27
xhd:
  add w1, w1, #0x30
  bl putc
xhn:
  subs w8, w8, #4
  b.ge xhl
  ldr x30, [sp], #16
  ret
dumplog:
  stp x29, x30, [sp, #-0x30]!
  add x0, sp, #0x10
  add x1, sp, #0x18
  add x2, sp, #0x20
  bl {LOGOPEN:#x}
  str w0, [sp, #0x28]
  mov x0, #0
  mov w1, #1
  {mov64('x2', MSGBUF & ~0xfff)}
  bl {LOGWRITE:#x}
  ldr w3, [sp, #0x28]
  orr w3, w3, w0, lsl #4
  str w3, [sp, #0x28]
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
  ldr w3, [sp, #0x28]
  orr w3, w3, w0, lsl #8
  str w3, [sp, #0x28]
dlsync:
  bl {LOGSYNC:#x}
  ldr w3, [sp, #0x28]
  orr w0, w3, w0, lsl #12
  ldp x29, x30, [sp], #0x30
  ret
skipcmp:
  {mov64('x4', SKIP)}
scl:
  ldrb w5, [x4], #1
  ldrb w6, [x9], #1
  cmp w5, w6
  b.ne scne
  cbnz w5, scl
  mov w0, #1
  ret
scne:
  mov w0, #0
  ret
xhook:
  stp x29, x30, [sp, #-16]!
  sub sp, sp, #0xa0
  stp x0, x1, [sp, #0]
  stp x2, x3, [sp, #0x10]
  stp x4, x5, [sp, #0x20]
  stp x6, x7, [sp, #0x30]
  stp x8, x9, [sp, #0x40]
  stp x10, x11, [sp, #0x50]
  stp x12, x13, [sp, #0x60]
  stp x14, x15, [sp, #0x70]
  stp x16, x17, [sp, #0x80]
  cbz w1, xout
  bl {BEST:#x}
  mov x9, x0
  bl con_begin
  cbz x11, xout
  mov w1, #0x58
  bl putc
  mov w1, #0x20
  bl putc
  bl cstr
  mov w1, #0x20
  bl putc
  ldr w2, [sp, #8]
  bl phex
  ldr x0, [sp, #0]
  bl {BEST:#x}
  mov x9, x0
  {mov64('x4', WSNAME)}
wsl:
  ldrb w5, [x4], #1
  ldrb w6, [x9], #1
  cmp w5, w6
  b.ne wsno
  cbnz w5, wsl
  {mov64('x10', TABLE)}
wsv:
  ldr x9, [x10], #8
  cbz x9, wsdump
  mov w1, #0x20
  bl putc
  bl cstr
  mov w1, #0x3d
  bl putc
  ldr x2, [x10], #8
  ldr w2, [x2]
  bl phex
  b wsv
wsno:
  bl con_end
  b xout
wsdump:
  bl con_end
  bl dumplog
  str x0, [sp, #0x90]
  bl con_begin
  cbz x11, xout
  mov w1, #0x4c
  bl putc
  mov w1, #0x4f
  bl putc
  mov w1, #0x47
  bl putc
  mov w1, #0x20
  bl putc
  ldr x2, [sp, #0x90]
  bl phex
  bl con_end
{{REBOOT}}
xout:
  ldp x0, x1, [sp, #0]
  ldp x2, x3, [sp, #0x10]
  ldp x4, x5, [sp, #0x20]
  ldp x6, x7, [sp, #0x30]
  ldp x8, x9, [sp, #0x40]
  ldp x10, x11, [sp, #0x50]
  ldp x12, x13, [sp, #0x60]
  ldp x14, x15, [sp, #0x70]
  ldp x16, x17, [sp, #0x80]
  add sp, sp, #0xa0
  ldp x29, x30, [sp], #16
  hint #27
  b {EXIT + 4:#x}
"""
for i, (fn, uoff) in enumerate(EXECS):
    SRC += f"""
ehook{i}:
  stp x29, x30, [sp, #-16]!
  sub sp, sp, #0x1a0
  stp x0, x1, [sp, #0]
  stp x2, x3, [sp, #0x10]
  stp x4, x5, [sp, #0x20]
  stp x6, x7, [sp, #0x30]
  stp x8, x9, [sp, #0x40]
  stp x10, x11, [sp, #0x50]
  stp x12, x13, [sp, #0x60]
  stp x14, x15, [sp, #0x70]
  stp x16, x17, [sp, #0x80]
  ldr x0, [x1, #{uoff}]
  add x1, sp, #0xa0
  mov x2, #0xf0
  add x3, sp, #0x90
  bl {COPYINSTR:#x}
  cbz w0, e{i}ok
  cmp w0, #63
  b.ne e{i}out
e{i}ok:
  strb wzr, [sp, #0x18f]
  add x9, sp, #0xa0
  bl skipcmp
  cbnz w0, e{i}out
  bl con_begin
  cbz x11, e{i}out
  mov w1, #0x3e
  bl putc
  mov w1, #0x20
  bl putc
  add x9, sp, #0xa0
  bl cstr
  bl con_end
e{i}out:
  ldp x0, x1, [sp, #0]
  ldp x2, x3, [sp, #0x10]
  ldp x4, x5, [sp, #0x20]
  ldp x6, x7, [sp, #0x30]
  ldp x8, x9, [sp, #0x40]
  ldp x10, x11, [sp, #0x50]
  ldp x12, x13, [sp, #0x60]
  ldp x14, x15, [sp, #0x70]
  ldp x16, x17, [sp, #0x80]
  add sp, sp, #0x1a0
  ldp x29, x30, [sp], #16
  hint #27
  b {names[fn] + 4:#x}
"""
REBOOT = ''
if a.reboot_after:
    REBOOT = f'''  add x3, x11, x12
  ldur w4, [x3, #-8]
  lsr w5, w4, #24
  cmp w5, #0x5b
  b.eq rbhave
  movz w4, #0x5b00, lsl #16
rbhave:
  add w4, w4, #1
  stur w4, [x3, #-8]
  and w5, w4, #0xff
  cmp w5, #{a.reboot_after}
  b.lo xout
  bl con_begin
  mov w1, #0x52
  bl putc
  mov w1, #0x45
  bl putc
  mov w1, #0x53
  bl putc
  mov w1, #0x45
  bl putc
  mov w1, #0x54
  bl putc
  bl con_end
  dsb sy
  movz x0, #0x9
  movk x0, #0x8400, lsl #16
  smc #0
rbspin:
  b rbspin'''
SRC = SRC.replace('{REBOOT}', REBOOT)
code = asm(SRC, CAVE)
assert CAVE + len(code) <= SKIP, hex(len(code))
assert '.ascii' not in SRC and '.byte' not in SRC  # keystone misplaces absolute branch targets after inline data
d[fo(SKIP):fo(SKIP) + 22] = b'/usr/libexec/xpcproxy\0'
assert CAVE + len(code) <= WSNAME
d[fo(WSNAME):fo(WSNAME) + 13] = b'WindowServer\0'
d[fo(CAVE):fo(CAVE) + len(code)] = code
# label addresses: assemble prefixes up to each hook label
def label(l):
    return CAVE + len(asm(SRC.split(f'\n{l}:')[0], CAVE))
for fn, lab in [('_panic', 'phook'), ('_exit_with_reason', 'xhook')] + [(fn, f'ehook{i}') for i, (fn, _) in enumerate(EXECS)]:
    at = label(lab)
    struct.pack_into('<I', d, fo(names[fn]), b(names[fn], at))
    print(f'{fn} {names[fn]:#x} -> {lab} {at:#x}')
if a.pkill:
    W = ENTRY + 0x1800; WEND = ENTRY + 0x1b70
    WSN, F2, F3, F1 = ENTRY + 0x1780, ENTRY + 0x1790, ENTRY + 0x17b0, ENTRY + 0x17c8
    assert strs + len(blob) <= WSN, 'vars table runs into the strings'
    for at, txt in ((WSN, b'WindowServer\0'), (F2, b'PK f%lld lr=%llx\n\0'), (F3, b'PKC %llx %016llx\n\0'),
                    (F1, b'PK pc=%llx lr=%llx fp=%llx sp=%llx\n\0')):
        d[fo(at):fo(at) + len(txt)] = txt
    assert F1 + 37 <= W
    BEST_, COPYIN, PRINTF = names['_proc_best_name'], names['_copyin'], names['_printf']
    CURT, GUR, PK = names['_current_thread'], names['_get_user_regs'], names['___pthread_kill']
    assert word(PK) == 0xD503237F
    W_SRC = f'''
pkbody:
  stp x29, x30, [sp, #-16]!
  sub sp, sp, #0x80
  stp x0, x1, [sp]
  ldr w2, [x1, #8]
  cmp w2, #6
  b.ne pkret
  bl {BEST_:#x}
  mov x9, x0
  {mov64('x4', WSN)}
pl1:
  ldrb w5, [x4], #1
  ldrb w6, [x9], #1
  cmp w5, w6
  b.ne pkret
  cbnz w5, pl1
  bl {CURT:#x}
  bl {GUR:#x}
  cbz x0, pkret
  str x0, [sp, #0x10]
  ldr x1, [x0, #0x108]
  ldr x2, [x0, #0xf8]
  ldr x3, [x0, #0xf0]
  ldr x4, [x0, #0x100]
  sub sp, sp, #32
  stp x1, x2, [sp]
  stp x3, x4, [sp, #16]
  {mov64('x0', F1)}
  bl {PRINTF:#x}
  add sp, sp, #32
  ldr x0, [sp, #0x10]
  ldr x8, [x0, #0xf0]
  str x8, [sp, #0x18]
  str xzr, [sp, #0x20]
pkloop:
  ldr x0, [sp, #0x18]
  cbz x0, pkret
  add x1, sp, #0x30
  mov x2, #16
  bl {COPYIN:#x}
  cbnz w0, pkret
  ldr x8, [sp, #0x30]
  ldr x9, [sp, #0x38]
  and x9, x9, #0x7fffffffffff
  str x8, [sp, #0x18]
  str x9, [sp, #0x28]
  ldr x1, [sp, #0x20]
  sub sp, sp, #16
  stp x1, x9, [sp]
  {mov64('x0', F2)}
  bl {PRINTF:#x}
  add sp, sp, #16
  ldr x1, [sp, #0x20]
  cmp x1, #1
  b.lo pknext
  cmp x1, #3
  b.hi pknext
  ldr x9, [sp, #0x28]
  sub x9, x9, #0x200
  str x9, [sp, #0x40]
  mov x10, #0x44
  str x10, [sp, #0x48]
pkcode:
  ldr x0, [sp, #0x40]
  add x1, sp, #0x50
  mov x2, #8
  bl {COPYIN:#x}
  cbnz w0, pknext
  ldr x1, [sp, #0x40]
  ldr x2, [sp, #0x50]
  sub sp, sp, #16
  stp x1, x2, [sp]
  {mov64('x0', F3)}
  bl {PRINTF:#x}
  add sp, sp, #16
  ldr x9, [sp, #0x40]
  add x9, x9, #8
  str x9, [sp, #0x40]
  ldr x10, [sp, #0x48]
  subs x10, x10, #1
  str x10, [sp, #0x48]
  b.ne pkcode
pknext:
  ldr x1, [sp, #0x20]
  add x1, x1, #1
  str x1, [sp, #0x20]
  cmp x1, #6
  b.lo pkloop
pkret:
  add sp, sp, #0x80
  ldp x29, x30, [sp], #16
  ret
pkt:
  stp x29, x30, [sp, #-16]!
  sub sp, sp, #0xa0
  stp x0, x1, [sp, #0]
  stp x2, x3, [sp, #0x10]
  stp x4, x5, [sp, #0x20]
  stp x6, x7, [sp, #0x30]
  stp x8, x9, [sp, #0x40]
  stp x10, x11, [sp, #0x50]
  stp x12, x13, [sp, #0x60]
  stp x14, x15, [sp, #0x70]
  stp x16, x17, [sp, #0x80]
  bl pkbody
  ldp x0, x1, [sp, #0]
  ldp x2, x3, [sp, #0x10]
  ldp x4, x5, [sp, #0x20]
  ldp x6, x7, [sp, #0x30]
  ldp x8, x9, [sp, #0x40]
  ldp x10, x11, [sp, #0x50]
  ldp x12, x13, [sp, #0x60]
  ldp x14, x15, [sp, #0x70]
  ldp x16, x17, [sp, #0x80]
  add sp, sp, #0xa0
  ldp x29, x30, [sp], #16
  hint #27
  b {PK + 4:#x}
'''
    wcode = asm(W_SRC, W)
    assert W + len(wcode) <= WEND, hex(len(wcode))
    d[fo(W):fo(W) + len(wcode)] = wcode
    at = W + len(asm(W_SRC.split('\npkt:')[0], W))
    struct.pack_into('<I', d, fo(PK), b(PK, at))
    print(f'___pthread_kill {PK:#x} -> pkt {at:#x}; pkill code {len(wcode)} bytes')
if a.write_capture:
    W = ENTRY + 0x1800; WEND = ENTRY + 0x1b70
    WSN, RCN, FMT = ENTRY + 0x1780, ENTRY + 0x17a0, ENTRY + 0x17c0
    assert strs + len(blob) <= WSN, 'vars table runs into the write-capture strings'
    for at, txt in ((WSN, b'WindowServer\0'), (RCN, b'ReportCrash\0'), (FMT, b'<%s> %s\n\0')):
        d[fo(at):fo(at) + len(txt)] = txt
    BEST_, COPYIN, PRINTF = names['_proc_best_name'], names['_copyin'], names['_printf']
    TARGETS = ['_write', '_write_nocancel']
    for f in TARGETS: assert word(names[f]) == 0xD503237F, f
    W_SRC = f'''
wbody:
  stp x29, x30, [sp, #-16]!
  sub sp, sp, #0x1000
  sub sp, sp, #0x40
  stp x0, x1, [sp, #0]
  bl {BEST_:#x}
  str x0, [sp, #0x10]
  mov x9, x0
  {mov64('x4', WSN)}
wl1:
  ldrb w5, [x4], #1
  ldrb w6, [x9], #1
  cmp w5, w6
  b.ne wnotws
  cbnz w5, wl1
  ldr x1, [sp, #8]
  ldr w2, [x1]
  cmp w2, #2
  b.hi wret
  b wcap
wnotws:
  ldr x9, [sp, #0x10]
  {mov64('x4', RCN)}
wl2:
  ldrb w5, [x4], #1
  cbz w5, wcap
  ldrb w6, [x9], #1
  cmp w5, w6
  b.ne wret
  b wl2
wcap:
  str xzr, [sp, #0x20]
wloop:
  ldr x1, [sp, #8]
  ldr x2, [x1, #16]
  ldr x8, [sp, #0x20]
  subs x2, x2, x8
  b.ls wret
  mov x3, #0xfff
  cmp x2, x3
  csel x2, x2, x3, ls
  str x2, [sp, #0x18]
  ldr x0, [x1, #8]
  add x0, x0, x8
  add x1, sp, #0x40
  bl {COPYIN:#x}
  cbnz w0, wret
  ldr x2, [sp, #0x18]
  add x3, sp, #0x40
  strb wzr, [x3, x2]
  sub sp, sp, #16
  ldr x4, [sp, #0x20]
  str x4, [sp]
  str x3, [sp, #8]
  {mov64('x0', FMT)}
  bl {PRINTF:#x}
  add sp, sp, #16
  ldr x8, [sp, #0x20]
  ldr x2, [sp, #0x18]
  add x8, x8, x2
  str x8, [sp, #0x20]
  mov x3, #0x4000
  cmp x8, x3
  b.lo wloop
wret:
  add sp, sp, #0x1000
  add sp, sp, #0x40
  ldp x29, x30, [sp], #16
  ret
'''
    for k, f in enumerate(TARGETS):
        W_SRC += f'''
wt{k}:
  stp x29, x30, [sp, #-16]!
  sub sp, sp, #0xa0
  stp x0, x1, [sp, #0]
  stp x2, x3, [sp, #0x10]
  stp x4, x5, [sp, #0x20]
  stp x6, x7, [sp, #0x30]
  stp x8, x9, [sp, #0x40]
  stp x10, x11, [sp, #0x50]
  stp x12, x13, [sp, #0x60]
  stp x14, x15, [sp, #0x70]
  stp x16, x17, [sp, #0x80]
  bl wbody
  ldp x0, x1, [sp, #0]
  ldp x2, x3, [sp, #0x10]
  ldp x4, x5, [sp, #0x20]
  ldp x6, x7, [sp, #0x30]
  ldp x8, x9, [sp, #0x40]
  ldp x10, x11, [sp, #0x50]
  ldp x12, x13, [sp, #0x60]
  ldp x14, x15, [sp, #0x70]
  ldp x16, x17, [sp, #0x80]
  add sp, sp, #0xa0
  ldp x29, x30, [sp], #16
  hint #27
  b {names[f] + 4:#x}
'''
    wcode = asm(W_SRC, W)
    assert W + len(wcode) <= WEND, hex(len(wcode))
    d[fo(W):fo(W) + len(wcode)] = wcode
    for k, f in enumerate(TARGETS):
        at = W + len(asm(W_SRC.split(f'\nwt{k}:')[0], W))
        struct.pack_into('<I', d, fo(names[f]), b(names[f], at))
        print(f'{f} {names[f]:#x} -> wt{k} {at:#x}')
    print(f'write capture {len(wcode)} bytes at {W:#x}')
print(f'console code {len(code)} bytes at {CAVE:#x}, 3x font, cursor in fb row 0 tail')
open(a.dst, 'wb').write(d)
