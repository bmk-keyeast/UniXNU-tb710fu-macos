# addonmerge.py BASE NEW OUT : replace BASE entries with same-named NEW entries (order kept), reuse untouched records byte for byte
import sys,struct
def records(path):
    d=open(path,'rb').read(); assert d[:8]==b'NGPUADD2'
    n,z,tot=struct.unpack_from('<IIQ',d,8); assert z==0 and tot==len(d)
    at=24; out=[]
    for _ in range(n):
        s=at; plen,mode,size,packed=struct.unpack_from('<IIQQ',d,at); at+=24
        name=d[at:at+plen-1].decode(); at+=(plen+7)&~7; at+=(packed+7)&~7
        out.append((name,d[s:at]))
    assert at==len(d); return out
base=records(sys.argv[1]); new=dict(records(sys.argv[2]))
names=[n for n,_ in base]; recs=[]
for n,r in base: recs.append(new.pop(n) if n in new else r)
for n,r in new.items(): recs.append(r); names.append(n)
body=b''.join(recs); blob=b'NGPUADD2'+struct.pack('<IIQ',len(recs),0,24+len(body))+body
open(sys.argv[3],'wb').write(blob); print(sys.argv[3],len(recs),'files',len(blob),'bytes; added',list(new))
