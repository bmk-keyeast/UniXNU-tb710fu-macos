import sys, struct, pickle, capstone, bisect
from unicorn import *
from unicorn.arm64_const import *
d = open(sys.argv[1], 'rb').read(); syms = pickle.load(open(sys.argv[2], 'rb')); n = {v: k for k, v in syms.items()}; st = sorted(syms)
E = 0xfffffff00bb9e488; fo = lambda va: 0x4b9a488 + (va - E)
mu = Uc(UC_ARCH_ARM64, UC_MODE_ARM); pg = lambda a: a & ~0xfff
mu.ctl_set_cpu_model(UC_CPU_ARM64_MAX)
mapped = set()
def mapk(va, size):
    for p in range(pg(va), va + size, 0x1000):
        if p in mapped: continue
        mu.mem_map(p, 0x1000); mu.mem_write(p, d[fo(p):fo(p) + 0x1000]); mapped.add(p)
mapk(E, 0x2000)
md = capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM)
def fn_size(a): return st[bisect.bisect_right(st, a)] - a
seen = set()
def map_fn(name):
    a = n[name]
    if a in seen: return
    seen.add(a); mapk(a, fn_size(a))
    for i in md.disasm(d[fo(a):fo(a) + fn_size(a)], a):
        if i.mnemonic in ('bl', 'b') and i.op_str.startswith('#'):
            t = int(i.op_str[1:], 16)
            if t in syms and not (a <= t < a + fn_size(a)): map_fn(syms[t])
for f in ['_PE_parse_boot_argn', '_PE_parse_boot_arg_str', '_PE_parse_boot_argn_internal']: map_fn(f)
print('mapped functions:', sorted(syms[x] for x in seen))
CMD = 0x50000000; mu.mem_map(CMD, 0x2000)
cmdline = b'serial=3 wifi=7 -v log=1 vmm-hide=adid,WindowServer\0'
mu.mem_write(CMD, cmdline)
BA = n['_PE_boot_args']
def hook(uc, addr, size, ud):
    if addr == BA:
        uc.reg_write(UC_ARM64_REG_X0, CMD); uc.reg_write(UC_ARM64_REG_PC, uc.reg_read(UC_ARM64_REG_X30))
mu.hook_add(UC_HOOK_CODE, hook)
STK = 0x90000000; mu.mem_map(STK, 0x10000); BUF = 0x70000000; mu.mem_map(BUF, 0x1000)
def parse(fn, name, ln=4):
    mu.mem_write(BUF, b'\xee' * 0x100); mu.mem_write(BUF + 0x200, name.encode() + b'\0')
    mu.reg_write(UC_ARM64_REG_X0, BUF + 0x200); mu.reg_write(UC_ARM64_REG_X1, BUF); mu.reg_write(UC_ARM64_REG_X2, ln)
    mu.reg_write(UC_ARM64_REG_X30, 0x4242); mu.reg_write(UC_ARM64_REG_SP, STK + 0x8000)
    try: mu.emu_start(n[fn], 0x4242, count=2_000_000)
    except UcError as e:
        pc = mu.reg_read(UC_ARM64_REG_PC); i = next(md.disasm(bytes(mu.mem_read(pc, 4)), pc))
        b = max(x for x in st if x <= pc); raise SystemExit(f'{name}: {e} at {syms[b]}+{pc - b:#x} {i.mnemonic} {i.op_str}')
    assert mu.reg_read(UC_ARM64_REG_SP) == STK + 0x8000
    return mu.reg_read(UC_ARM64_REG_X0) & 0xffffffff, bytes(mu.mem_read(BUF, ln))
num = lambda r: (r[0], struct.unpack('<I', r[1][:4])[0])
checks = [
    ('_PE_parse_boot_argn', 'wifi', num, (1, 7)),          # command line wins over extra wifi=5
    ('_PE_parse_boot_argn', 'bt', num, (1, 4)),            # only in extra
    ('_PE_parse_boot_argn', 'xa-test', num, (1, 1234)),
    ('_PE_parse_boot_argn', 'serial', num, (1, 3)),
    ('_PE_parse_boot_argn', 'nothere', lambda r: r[0], 0),
    ('_PE_parse_boot_argn', '-v', lambda r: r[0], 1),
    ('_PE_parse_boot_argn', '-xaflag', lambda r: r[0], 1),
]
for fn, name, conv, want in checks:
    got = conv(parse(fn, name)); print(f'{fn}({name}) -> {got}'); assert got == want, (name, got, want)
r = parse('_PE_parse_boot_arg_str', 'xa-str', 32); print('str xa-str ->', r[0], r[1].split(b'\0')[0]); assert r[0] == 1 and r[1].startswith(b'hello\0')
r = parse('_PE_parse_boot_arg_str', 'vmm-hide', 64); print('str vmm-hide ->', r[0], r[1].split(b'\0')[0]); assert r[1].startswith(b'adid,WindowServer\0')
print('extra boot args OK')
