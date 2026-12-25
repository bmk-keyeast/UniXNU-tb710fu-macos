import sys, struct, pickle, capstone
from unicorn import *
from unicorn.arm64_const import *
d = open(sys.argv[1], 'rb').read(); syms = pickle.load(open(sys.argv[2], 'rb')); n = {v: k for k, v in syms.items()}
E = 0xfffffff00bb9e488; fo = lambda va: 0x4b9a488 + (va - E)
mu = Uc(UC_ARCH_ARM64, UC_MODE_ARM); pg = lambda a: a & ~0xfff
def mapk(va, size, data=True):
    base = pg(va); end = (va + size + 0xfff) & ~0xfff
    try: mu.mem_map(base, end - base)
    except UcError: pass
    if data: mu.mem_write(base, d[fo(base):fo(base) + end - base])
mapk(E, 0x1000)
HOOKS = ['_exit_with_reason', '_reboot', '_reboot_kernel']
for f in HOOKS: mapk(n[f], 0x10)
W, H, RB = 960, 640, 960 * 4 + 64
FB = 0x80000000; mu.mem_map(FB, (RB * H + 0xfff) & ~0xfff)
VI = n['_vinfo']; mapk(VI, 0x20, False); mu.mem_write(VI, struct.pack('<IIIIQ', H, W, 0, RB, FB))
LOGS = {n['_native_ufs_log_open']: 'open', n['_native_ufs_log_write']: 'write', n['_native_ufs_log_sync']: 'sync'}
for a in LOGS: mapk(a, 4, False); mu.mem_write(a, b'\x1f\x20\x03\xd5')
MB = n['_msgbuf']; mapk(MB, 0x20, False); mapk(n['_msgbufp'], 8, False)
MBUF = 0x60000000; mu.mem_map(MBUF, 0x20000)
mu.mem_write(MB, struct.pack('<iiiiQ', 0x63061, 0x20000, 44, 0, MBUF)); mu.mem_write(n['_msgbufp'], struct.pack('<Q', MB))
md = capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM)
MRS = [i.address for i in md.disasm(d[fo(E + 0x200):fo(E + 0xB70)], E + 0x200) if i.mnemonic == 'mrs']
assert len(MRS) == 1; NOW = [0]
calls = []
def stubs(uc, addr, size, ud):
    if addr == MRS[0] + 4: uc.reg_write(UC_ARM64_REG_X4, NOW[0])
    if addr in LOGS:
        calls.append(LOGS[addr]); uc.reg_write(UC_ARM64_REG_X0, 1); uc.reg_write(UC_ARM64_REG_PC, uc.reg_read(UC_ARM64_REG_X30))
mu.hook_add(UC_HOOK_CODE, stubs)
STK = 0x90000000; mu.mem_map(STK, 0x10000)
X = [getattr(sys.modules['unicorn.arm64_const'], f'UC_ARM64_REG_X{i}') for i in range(29)]
def call(fn, regs):
    calls.clear(); sp = STK + 0x8000
    for i in range(18): mu.reg_write(X[i], regs.get(i, 0x1111 * (i + 1)))
    mu.reg_write(UC_ARM64_REG_X30, 0x4242); mu.reg_write(UC_ARM64_REG_SP, sp)
    mu.emu_start(n[fn], n[fn] + 4, count=100000)
    assert mu.reg_read(UC_ARM64_REG_PC) == n[fn] + 4
    for i in range(18): assert mu.reg_read(X[i]) == regs.get(i, 0x1111 * (i + 1)), (fn, i)
    assert mu.reg_read(UC_ARM64_REG_SP) == sp and mu.reg_read(UC_ARM64_REG_X30) == 0x4242
    return list(calls)
T = 19200000
cases = [('_exit_with_reason', {1: 0}, 100 * T, []),
         ('_exit_with_reason', {1: 6}, 100 * T, ['open', 'write', 'write', 'sync']),
         ('_exit_with_reason', {1: 6}, 105 * T, []),
         ('_exit_with_reason', {1: 0x100}, 111 * T, ['open', 'write', 'write', 'sync']),
         ('_reboot', {}, 112 * T, ['open', 'write', 'write', 'sync']),
         ('_reboot_kernel', {}, 112 * T, ['open', 'write', 'write', 'sync'])]
for fn, regs, now, want in cases:
    NOW[0] = now; got = call(fn, regs)
    assert got == want, (fn, regs, now // T, got)
    print(f'{fn} reason={regs.get(1, "-")} t={now // T}s -> {got or "no dump"} (registers, sp, lr preserved)')
print('stamp', hex(struct.unpack('<Q', mu.mem_read(FB + RB - 8, 8))[0]))
