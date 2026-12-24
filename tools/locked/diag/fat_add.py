#!/usr/bin/env python3
"""Add one new file to a directory of a FAT32 image (LFN + 8.3 entry, fresh cluster chain, all FATs, FSInfo).
usage: fat_add.py IMG_IN IMG_OUT /EFI/UniXNU/Payloads kernel.macho.vroot NEWFILE
Nothing else changes: other files' clusters and entries are untouched; the result is read back.
"""
import sys, struct
src, dst, dirpath, fname, newp = sys.argv[1:]
img = bytearray(open(src, 'rb').read()); new = open(newp, 'rb').read()
bps, spc, rsv, nf = struct.unpack_from('<HBHB', img, 11); fsz = struct.unpack_from('<I', img, 36)[0]
root = struct.unpack_from('<I', img, 44)[0]; fsinfo = struct.unpack_from('<H', img, 48)[0]
fat = rsv * bps; data = (rsv + nf * fsz) * bps; cs = spc * bps
nclus = (len(img) - data) // cs + 2
get = lambda c: struct.unpack_from('<I', img, fat + 4 * c)[0] & 0x0FFFFFFF
def put(c, v):
    for k in range(nf): struct.pack_into('<I', img, fat + k * fsz * bps + 4 * c, v)
def chain(c):
    out = []
    while c < 0x0FFFFFF8: out.append(c); c = get(c)
    return out
def slots(c):
    for cl in chain(c):
        base = data + (cl - 2) * cs
        for i in range(0, cs, 32): yield base + i
def entries(c):
    lfn = ''
    for off in slots(c):
        e = img[off:off + 32]
        if e[0] == 0: return
        if e[0] == 0xE5: lfn = ''; continue
        if e[11] == 0x0F:
            lfn = (e[1:11] + e[14:26] + e[28:32]).decode('utf-16le', 'ignore').split('\0')[0].rstrip('\uffff') + lfn; continue
        yield lfn or (e[:8].decode().strip() + ('.' + e[8:11].decode().strip() if e[8:11].strip() else '')), off, e
        lfn = ''
c = root
for part in [p for p in dirpath.split('/') if p]:
    hit = [e for n, off, e in entries(c) if n == part]
    assert len(hit) == 1 and hit[0][11] & 0x10, f'{part}: not one directory'
    c = struct.unpack_from('<H', hit[0], 20)[0] << 16 | struct.unpack_from('<H', hit[0], 26)[0]
dirc = c
existing = list(entries(dirc))
assert fname.lower() not in [n.lower() for n, _, _ in existing], f'{fname} already present'
shorts = {bytes(e[:11]) for _, _, e in existing}
stem, ext = fname.upper().split('.')[0][:6], fname.upper().rsplit('.', 1)[1][:3]
for k in range(1, 10):
    sfn = (f'{stem}~{k}'.ljust(8) + ext.ljust(3)).encode()
    if sfn not in shorts: break
else: raise SystemExit('no free short name')
csum = 0
for b in sfn: csum = (((csum & 1) << 7) + (csum >> 1) + b) & 0xFF
u = fname.encode('utf-16le') + b'\0\0'
u += b'\xff' * ((-len(u) // 2) % 13 * 2)
nl = len(u) // 26
lfns = []
for i in range(nl):
    p = u[i * 26:(i + 1) * 26]; seq = (i + 1) | (0x40 if i == nl - 1 else 0)
    lfns.append(bytes([seq]) + p[:10] + bytes([0x0F, 0, csum]) + p[10:22] + b'\0\0' + p[22:26])
need = nl + 1
free = [o for o in slots(dirc)]
run = None
for i in range(len(free) - need + 1):
    if all(img[free[i + j]] in (0, 0xE5) for j in range(need)) and all(free[i + j] + 32 == free[i + j + 1] or j == need - 1 for j in range(need)):
        run = free[i:i + need]; break
assert run, 'no room in the directory (would need to grow it)'
ends_here = img[run[0]] == 0
n = max(1, (len(new) + cs - 1) // cs)
cl = [x for x in range(2, nclus) if get(x) == 0][:n]
assert len(cl) == n, 'volume full'
for a, b in zip(cl, cl[1:]): put(a, b)
put(cl[-1], 0x0FFFFFFF)
buf = new + b'\0' * (n * cs - len(new))
for i, x in enumerate(cl): img[data + (x - 2) * cs:data + (x - 1) * cs] = buf[i * cs:(i + 1) * cs]
sent = sfn + bytes([0x20, 0, 0]) + b'\0' * 6 + struct.pack('<H', cl[0] >> 16) + b'\0' * 4 + struct.pack('<HI', cl[0] & 0xFFFF, len(new))
assert len(sent) == 32
for off, e in zip(run, list(reversed(lfns)) + [sent]): img[off:off + 32] = e
if ends_here:
    nxt = run[-1] + 32
    assert all(img[o] == 0 for o in free if o > run[-1]), 'end marker moved over live entries'
fi = fsinfo * bps
if img[fi:fi + 4] == b'RRaA':
    fc = struct.unpack_from('<I', img, fi + 488)[0]
    if fc != 0xFFFFFFFF: struct.pack_into('<I', img, fi + 488, fc - n)
    struct.pack_into('<I', img, fi + 492, cl[-1] + 1)
open(dst, 'wb').write(img)
got = [(nm, e) for nm, off, e in entries(dirc) if nm == fname]
assert len(got) == 1
s = struct.unpack_from('<H', got[0][1], 20)[0] << 16 | struct.unpack_from('<H', got[0][1], 26)[0]
assert b''.join(bytes(img[data + (x - 2) * cs:data + (x - 1) * cs]) for x in chain(s))[:len(new)] == new
assert all(nm in [m for m, _, _ in entries(dirc)] for nm, _, _ in existing)
print(f'{dirpath}/{fname}: {len(new)} bytes in cluster {cl[0]}{"" if n == 1 else f"+{n-1}"} ({sfn.decode()}), readback OK')
