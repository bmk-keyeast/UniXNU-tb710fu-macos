import sys,capstone,pickle,struct,bisect
d=open(sys.argv[1],'rb').read(); syms=pickle.load(open(sys.argv[1]+'.syms','rb'))
names={v:k for k,v in syms.items()}; starts=sorted(syms)
segs=[]; off=32
for _ in range(struct.unpack_from('<I',d,16)[0]):
    c,L=struct.unpack_from('<II',d,off)
    if c==0x19:
        va,vs,f,fs=struct.unpack_from('<QQQQ',d,off+24)
        if fs: segs.append((va,f,fs))
    off+=L
def fo(va):
    for s,f,z in segs:
        if s<=va<s+z: return f+va-s
def cs(va):
    o=fo(va)
    if o is None: return None
    e=d.find(b'\0',o,o+200); s=d[o:e]; return s.decode('latin1') if e>o and len(s)>1 and all(32<=c<127 or c in(9,10) for c in s) else None
md=capstone.Cs(capstone.CS_ARCH_ARM64,capstone.CS_MODE_ARM)
for fn in sys.argv[2:]:
    if fn not in names: print('??',fn); continue
    a=names[fn]; e=starts[bisect.bisect_right(starts,a)]; regs={}; out=[]
    for i in md.disasm(d[fo(a):fo(e)],a):
        ops=[x.strip() for x in i.op_str.split(',')]
        if i.mnemonic=='adrp': regs[ops[0]]=int(ops[1].lstrip('#'),16)
        elif i.mnemonic=='add' and len(ops)==3 and ops[2].startswith('#') and ops[1] in regs:
            s=cs(regs[ops[1]]+int(ops[2].lstrip('#'),16))
            if s: out.append(f'"{s[:90]}"')
        elif i.mnemonic in('bl','b') and ops[0].startswith('#'):
            t=int(ops[0].lstrip('#'),16)
            if not (a<=t<e): out.append(syms.get(t,hex(t)))
        elif i.mnemonic in('msr','mrs') and ('s3_' in i.op_str or 'cnt' in i.op_str): out.append(i.mnemonic+' '+i.op_str)
    print(f'== {fn} ({e-a:#x})'); print('   '+' | '.join(out))
