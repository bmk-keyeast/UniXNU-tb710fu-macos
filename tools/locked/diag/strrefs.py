import sys,struct,capstone,pickle,bisect
d=open(sys.argv[1],'rb').read(); syms=pickle.load(open(sys.argv[1]+'.syms','rb'))
off=32; segs=[]
for _ in range(struct.unpack_from('<I',d,16)[0]):
    c,L=struct.unpack_from('<II',d,off)
    if c==0x19:
        va,vs,fo,fs=struct.unpack_from('<QQQQ',d,off+24)
        if fs: segs.append((va,fo,fs))
    off+=L
def fo(va):
    for s,f,z in segs:
        if s<=va<s+z: return f+va-s
def cstr(va):
    o=fo(va)
    if o is None: return None
    e=d.find(b'\0',o,o+120); s=d[o:e]
    return s.decode('latin1') if e>o and all(32<=c<127 for c in s) else None
names={v:k for k,v in syms.items()}; starts=sorted(syms)
md=capstone.Cs(capstone.CS_ARCH_ARM64,capstone.CS_MODE_ARM); 
def scan(fn, lo=0, hi=None):
    a=names[fn]; e=starts[bisect.bisect_right(starts,a)]
    regs={}
    for i in md.disasm(d[fo(a):fo(e)],a):
        r=i.address-a
        ops=[o.strip() for o in i.op_str.split(',')]
        if i.mnemonic=='adrp': regs[ops[0]]=int(ops[1].lstrip('#'),16)
        elif i.mnemonic=='add' and len(ops)==3 and ops[2].startswith('#'):
            src=ops[1]; dst=ops[0]
            if src in regs:
                v=regs[src]+int(ops[2].lstrip('#'),16); regs[dst]=v; s=cstr(v)
                if s and (hi is None or lo<=r<hi): print(f'  {fn}+{r:#05x} {dst} = "{s}"')
        elif i.mnemonic=='bl':
            t=int(i.op_str.lstrip('#'),16); n=syms.get(t,hex(t))
            if (hi is None or lo<=r<hi) and ('DT' in n or 'default' in n or 'boot_arg' in n or 'panic' in n): print(f'  {fn}+{r:#05x} -> {n}')
for spec in sys.argv[2:]:
    fn,*rng=spec.split(':'); print('==',spec)
    scan(fn,*(int(x,16) for x in rng)) if rng else scan(fn)
