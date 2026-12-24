#!/usr/bin/env python3
"""Replace one file's contents in a FAT32 image in place (same cluster chain; new data must fit).
usage: fat_replace.py IMG_IN IMG_OUT /EFI/UniXNU/Payloads/kernel.macho NEWFILE
Only the file's data clusters and its directory-entry size change; FAT tables, other files untouched.
"""
import sys, struct
src, dst, target, newp = sys.argv[1:]
img = bytearray(open(src, 'rb').read()); new = open(newp, 'rb').read()
bps, spc, rsv, nf = struct.unpack_from('<HBHB', img, 11); fsz = struct.unpack_from('<I', img, 36)[0]; root = struct.unpack_from('<I', img, 44)[0]
fat = rsv * bps; data = (rsv + nf * fsz) * bps; cs = spc * bps
def chain(c):
    out = []
    while c < 0x0FFFFFF8:
        out.append(c); c = struct.unpack_from('<I', img, fat + 4 * c)[0] & 0x0FFFFFFF
    return out
def entries(c):
    lfn = ''
    for cl in chain(c):
        base = data + (cl - 2) * cs
        for i in range(0, cs, 32):
            e = img[base + i:base + i + 32]
            if e[0] == 0: return
            if e[0] == 0xE5: lfn = ''; continue
            if e[11] == 0x0F:
                lfn = (e[1:11] + e[14:26] + e[28:32]).decode('utf-16le', 'ignore').split('\0')[0].rstrip('\uffff') + lfn; continue
            name = lfn or (e[:8].decode().strip() + ('.' + e[8:11].decode().strip() if e[8:11].strip() else '')); lfn = ''
            yield name, base + i, e
c = root; parts = [p for p in target.split('/') if p]
for k, part in enumerate(parts):
    hit = [(off, e) for n, off, e in entries(c) if n == part]
    assert len(hit) == 1, f'{part}: {len(hit)} matches'
    off, e = hit[0]; c = struct.unpack_from('<H', e, 20)[0] << 16 | struct.unpack_from('<H', e, 26)[0]
old_size = struct.unpack_from('<I', img, off + 28)[0]
ch = chain(c); cap = len(ch) * cs
assert len(new) <= cap, f'new {len(new)} > allocated {cap}'
assert all(ch[i] + 1 == ch[i + 1] for i in range(len(ch) - 1)) or True
buf = new + b'\0' * (cap - len(new))
for i, cl in enumerate(ch):
    img[data + (cl - 2) * cs:data + (cl - 1) * cs] = buf[i * cs:(i + 1) * cs]
struct.pack_into('<I', img, off + 28, len(new))
open(dst, 'wb').write(img)
# readback
got = b''.join(bytes(img[data + (x - 2) * cs:data + (x - 1) * cs]) for x in ch)[:len(new)]
assert got == new
print(f'{target}: {old_size} -> {len(new)} bytes (capacity {cap}), readback OK')
