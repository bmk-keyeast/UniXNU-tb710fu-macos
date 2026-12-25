"""Add properties to an ADT node; everything else byte-identical.
usage: adt_props.py IN OUT NODEPATH NAME=u32:VALUE NAME=hex:BYTES ...   (refuses a property that already exists)"""
import sys, struct
d = open(sys.argv[1], 'rb').read()
def parse(o):
    np_, nc = struct.unpack_from('<II', d, o); o += 8; props = []
    for _ in range(np_):
        nm = d[o:o + 32]; L = struct.unpack_from('<I', d, o + 32)[0]; o += 36; n = L & 0x7fffffff
        props.append([nm, L, d[o:o + n], d[o + n:o + ((n + 3) & ~3)]]); o += (n + 3) & ~3
    kids = []
    for _ in range(nc): k, o = parse(o); kids.append(k)
    return [props, kids], o
def ser(nd):
    props, kids = nd; b = struct.pack('<II', len(props), len(kids))
    for nm, L, v, pad in props: b += nm + struct.pack('<I', L) + v + pad
    return b + b''.join(ser(k) for k in kids)
root, end = parse(0); assert ser(root) + d[end:] == d, 'round trip'
name = lambda nd: [p[2] for p in nd[0] if p[0].rstrip(b'\0') == b'name'][0].rstrip(b'\0').decode()
node = root
for part in [p for p in sys.argv[3].split('/') if p]:
    node = [k for k in node[1] if name(k) == part][0]
for spec in sys.argv[4:]:
    key, val = spec.split('=', 1); kind, raw = val.split(':', 1)
    assert not any(p[0].rstrip(b'\0') == key.encode() for p in node[0]), f'{key} exists'
    v = struct.pack('<I', int(raw, 0)) if kind == 'u32' else bytes.fromhex(raw)
    node[0].append([key.encode().ljust(32, b'\0'), len(v), v, b'\0' * ((-len(v)) % 4)])
    print(f'{sys.argv[3]}/{key} = {v.hex()} ({len(v)} B)')
out = ser(root) + d[end:]; open(sys.argv[2], 'wb').write(out); print(len(d), '->', len(out))
