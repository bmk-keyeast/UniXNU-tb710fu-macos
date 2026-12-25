"""Walk every file of a FAT32 image: FAT copies identical, no cross-linked or out-of-range clusters, each chain
exactly as long as its file, every chain ends with EOC. usage: fat_check.py IMG"""
import sys,struct
img=open(sys.argv[1],'rb').read()
bps,spc,rsv,nf=struct.unpack_from('<HBHB',img,11); fsz=struct.unpack_from('<I',img,36)[0]; root=struct.unpack_from('<I',img,44)[0]
fat=rsv*bps; data=(rsv+nf*fsz)*bps; cs=spc*bps; nclus=(len(img)-data)//cs+2
assert all(img[fat:fat+fsz*bps]==img[fat+k*fsz*bps:fat+(k+1)*fsz*bps] for k in range(nf)), 'FAT copies differ'
get=lambda c: struct.unpack_from('<I',img,fat+4*c)[0]&0x0FFFFFFF
used={}
def chain(c,owner):
    o=[]
    while True:
        assert 2<=c<nclus, f'{owner}: bad cluster {c:#x}'
        assert c not in used, f'{owner}: cluster {c} also in {used[c]}'
        used[c]=owner; o.append(c); n=get(c)
        if n>=0x0FFFFFF8: return o
        assert n not in (0,1), f'{owner}: free/reserved link after {c}'
        c=n
files=[]
def walk(c,path):
    cl=chain(c,path or '/'); lfn=''
    for x in cl:
        for i in range(0,cs,32):
            e=img[data+(x-2)*cs+i:data+(x-2)*cs+i+32]
            if e[0]==0: return
            if e[0]==0xE5: lfn=''; continue
            if e[11]==0x0F: lfn=(e[1:11]+e[14:26]+e[28:32]).decode('utf-16le','ignore').split('\0')[0].rstrip('\uffff')+lfn; continue
            n=lfn or e[:11].decode('latin1').strip(); lfn=''
            if e[0]==0x2e or e[11]&8: continue
            s=struct.unpack_from('<H',e,20)[0]<<16|struct.unpack_from('<H',e,26)[0]; sz=struct.unpack_from('<I',e,28)[0]
            if e[11]&0x10: walk(s,path+'/'+n)
            elif sz:
                ch=chain(s,path+'/'+n); assert len(ch)==(sz+cs-1)//cs, f'{n}: chain {len(ch)} for {sz} B'
                files.append((path+'/'+n,sz))
walk(root,'')
for f,sz in files: print(f'  {f} {sz}')
print('FAT CHECK PASS', len(files), 'files')
