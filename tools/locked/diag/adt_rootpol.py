"""Add the empty RootPolicies placeholder (16 zero bytes) to /chosen/memory-map of an ADT, as
UniXNU devicetree.py does when [payload] root_policies is set; everything else byte-identical."""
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
chosen = [k for k in root[1] if name(k) == 'chosen'][0]
mm = [k for k in chosen[1] if name(k) == 'memory-map'][0]
assert not any(p[0].rstrip(b'\0') == b'RootPolicies' for p in mm[0])
mm[0].append([b'RootPolicies'.ljust(32, b'\0'), 16, bytes(16), b''])
out = ser(root) + d[end:]; open(sys.argv[2], 'wb').write(out)
print('memory-map:', [p[0].rstrip(b'\0').decode() for p in mm[0]], len(d), '->', len(out))
