import sys,struct
d=open(sys.argv[1],'rb').read()
def node(o,path,out):
    np_,nc=struct.unpack_from('<II',d,o); o+=8; props={}
    for _ in range(np_):
        nm=d[o:o+32].split(b'\0')[0].decode('latin1'); L=struct.unpack_from('<I',d,o+32)[0]; o+=36
        n=L&0x7fffffff; props[nm]=d[o:o+n]; o+=(n+3)&~3
    name=props.get('name',b'?').rstrip(b'\0').decode('latin1')
    p='/' if path is None else (path.rstrip('/')+'/'+name)
    out[p]=props
    for _ in range(nc): o=node(o,p,out)
    return o
out={}; node(0,None,out)
def show(v):
    if len(v)<=64 and v.rstrip(b'\0') and all(32<=c<127 for c in v.rstrip(b'\0')): return repr(v.rstrip(b'\0').decode())
    if len(v) in (4,8): return hex(int.from_bytes(v,'little'))
    return f'<{len(v)}B> '+v[:48].hex()
for path in sys.argv[2:]:
    if path.endswith('/*'):
        for k in out:
            if k.startswith(path[:-1]) and k.count('/')==path.count('/') and k!=path[:-2]: print(k)
        continue
    pr=out.get(path); print('==',path, '(missing)' if pr is None else '')
    for k,v in (pr or {}).items(): print(f'  {k:32} {show(v)}')
