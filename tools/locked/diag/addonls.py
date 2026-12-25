import sys,struct,zlib,hashlib
def read(path):
    data=open(path,'rb').read(); assert data[:8]==b'NGPUADD2'
    count=struct.unpack_from('<I',data,8)[0]; at,files=24,[]
    for _ in range(count):
        plen,mode,size,packed=struct.unpack_from('<IIQQ',data,at); at+=24
        name=data[at:at+plen-1].decode(); at+=(plen+7)&~7
        body=zlib.decompress(data[at:at+packed]); assert len(body)==size; at+=(packed+7)&~7
        files.append((name,mode,body))
    return files,data[:24]
if __name__=='__main__':
    for f in sys.argv[1:]:
        files,hdr=read(f); print('==',f,'hdr',hdr.hex())
        for name,mode,body in files: print(f'  {oct(mode)} {len(body):>10} {hashlib.sha256(body).hexdigest()[:12]} {name}')
