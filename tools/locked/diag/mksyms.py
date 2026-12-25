import sys,struct,pickle
d=open(sys.argv[1],'rb').read(); out=sys.argv[2]
def cmds(base):
    n=struct.unpack_from('<I',d,base+16)[0]; off=base+32
    for _ in range(n):
        c,L=struct.unpack_from('<II',d,off); yield c,off,L; off+=L
kb=None
for c,off,L in cmds(0):
    if c==0x80000035:
        va,fo,no=struct.unpack_from('<QQI',d,off+8)
        if d[off+no:off+L].split(b'\0')[0]==b'com.apple.kernel': kb=fo
sym=[struct.unpack_from('<IIII',d,off+8) for c,off,L in cmds(kb) if c==2][0]
symoff,nsyms,stroff,strsize=sym
syms={}
for i in range(nsyms):
    nx,typ,sect,desc,val=struct.unpack_from('<IBBHQ',d,symoff+16*i)
    if typ&0x0e==0x0e and val:
        syms[val]=d[stroff+nx:d.index(b'\0',stroff+nx)].decode('latin1')
pickle.dump(syms,open(out,'wb')); print('symbols',len(syms))
