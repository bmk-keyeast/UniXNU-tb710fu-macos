import sys,struct
pay=sys.argv[1]
T=open(pay+'/kernel.macho.adt','rb').read(); N=len(T)
u32=lambda b,o:struct.unpack_from('<I',b,o)[0]; u64=lambda b,o:struct.unpack_from('<Q',b,o)[0]
st=dict(ram=None,tc=None,addon=None,pol=None,ws=0,floor=0,keep=False,exc=None,inp=None)
problems=[]
def node(off,depth,parent,path_s):
    if depth>64 or N-off<8: raise Exception(f'truncated node at {off}')
    P,C=u32(T,off),u32(T,off+4); off+=8
    name=None; cand={}
    for i in range(P):
        if N-off<36: raise Exception('truncated prop')
        pn=T[off:off+32]
        if 0 not in pn: raise Exception(f'{path_s}: property name not NUL-terminated within 32B: {pn!r}')
        pname=pn.split(b'\0')[0].decode(); L=u32(T,off+32); off+=36
        if L>N-off: raise Exception(f'{path_s}/{pname}: length {L:#x} overflows tree (top bit flags?)')
        v=T[off:off+L]
        if pname=='name':
            if name is not None: raise Exception(f'{path_s}: duplicate name'); 
            name=v
        def one(k,need=None,cond=None):
            if k in cand: raise Exception(f'{path_s}: duplicate {pname}')
            if need is not None and L!=need: raise Exception(f'{path_s}/{pname}: length {L} != {need}')
            if cond is not None and not cond: raise Exception(f'{path_s}/{pname}: bad contents')
            cand[k]=(off,v,L)
        if pname in('RAMDisk','PackedRAMDisk'):
            if pname=='PackedRAMDisk':
                if st['keep']: raise Exception('dup packed')
                st['keep']=True
            one('ram',16)
        if pname=='TrustCache': one('tc',16)
        if pname=='GpuAddon': one('addon',16)
        if pname=='RootPolicies': one('pol',16)
        if pname=='darwinboot-memory-size': one('ws',8)
        if pname=='darwinboot-memory-floor': one('floor',8)
        if pname=='darwinboot-memory-excluded': one('exc',None, L>=16 and L%16==0 and not any(v))
        if pname=='darwinboot-loader-inputs': one('inp',64, not any(v))
        off+=L; off=(off+3)&~3
        if off>N: raise Exception('align past end')
    nm=(name or b'').split(b'\0')[0]; nl=len(name or b'')
    path=3
    if depth==0: path=0
    if depth==1 and parent==0 and nl==7 and name[:7]==b'chosen\0': path=1
    if depth==2 and parent==1 and nl==11 and name[:11]==b'memory-map\0': path=2
    label=path_s+'/'+nm.decode('latin1')
    for k in('ram','tc','addon'):
        if k in cand:
            if path!=2: problems.append(f'{label}: {k} placeholder outside /chosen/memory-map (ignored by DarwinBoot)')
            else:
                if st[k] is not None: raise Exception(f'dup {k}')
                st[k]=cand[k][0]
    if 'pol' in cand:
        if path!=2: raise Exception(f'{label}: RootPolicies outside memory-map')
        st['pol']=cand['pol'][0]
    if 'ws' in cand:
        if path!=1: raise Exception(f'{label}: darwinboot-memory-size outside /chosen')
        ws=u64(T,cand['ws'][0]); st['ws']=ws
        if not(0x10000000<=ws<=0x400000000 and ws&0x1fffff==0): raise Exception(f'bad window size {ws:#x}')
    if 'floor' in cand:
        if path!=1: raise Exception(f'{label}: floor outside /chosen')
        st['floor']=u64(T,cand['floor'][0])
    if 'exc' in cand:
        if path!=1: raise Exception(f'{label}: excluded outside /chosen')
        st['exc']=cand['exc'][0]
    if 'inp' in cand:
        if path!=1: raise Exception(f'{label}: loader-inputs outside /chosen')
        st['inp']=cand['inp'][0]
    if C>(N-off)//8: raise Exception('children overflow')
    for i in range(C): off=node(off,depth+1,path,label)
    return off
try:
    end=node(0,0,3,'')
    print('AdtNode parse OK; end',end,'size',N, 'OK' if end==N else 'TRAILING BYTES -> COMPROMISED')
except Exception as e:
    print('AdtNode FAIL -> COMPROMISED:',e); sys.exit()
print({k:(hex(v) if isinstance(v,int) else v) for k,v in st.items()})
if st['floor'] and st['exc'] is None: print('FAIL: floor set without excluded table -> COMPROMISED')
z=lambda o: o is not None and u64(T,o)==0 and u64(T,o+8)==0
print('ramdisk placeholder (needed only if a ramdisk is passed):', st['ram'] is not None)
tc=open(pay+'/kernel.macho.trustcache','rb').read()
def vtc(d):
    n=len(d)
    if n<8: return 'short'
    c=u32(d,0)
    if c==0 or c>128 or c>(n-4)//4: return f'count {c}'
    for i in range(c):
        s=u32(d,4+i*4); e=u32(d,8+i*4) if i+1<c else n
        if s<4+c*4 or s&3 or e>n or e<s or e-s<24 or u32(d,s)!=2: return f'cache {i} header (start {s:#x} end {e:#x} ver {u32(d,s) if s+4<=n else None})'
        ent=u32(d,s+20)
        if e-s!=24+ent*24: return f'cache {i} size {e-s} != 24+{ent}*24'
        for j in range(ent):
            h=d[s+24+j*24:s+48+j*24]
            if not 1<=h[20]<=4: return f'cache {i} entry {j} hashtype {h[20]}'
            if j and d[s+j*24:s+j*24+20]>=h[:20]: return f'cache {i} entry {j} not sorted'
    return 'OK'
print('trustcache placeholder in memory-map:', z(st['tc']), ' trustcache file:', vtc(tc))
a=open(pay+'/kernel.macho.gpuaddon','rb').read()
print('gpuaddon placeholder:', z(st['addon']), ' magic', a[:8], ' size field', u64(a,16), 'file', len(a))
rd=open(pay+'/scratch-data.img','rb').read()
packed = rd[:8]==b'DBRDISK1'
logical=struct.unpack_from('<Q',rd,16)[0] if packed else len(rd)
if st['keep'] and not packed: print('FAIL: PackedRAMDisk but initrd not packed -> COMPROMISED')
rb = len(rd) if st['keep'] else logical
print(f"initrd packed={packed} logical={logical/2**30:.1f} GiB; DarwinBoot copies {rb/2**20:.1f} MiB into the window")
