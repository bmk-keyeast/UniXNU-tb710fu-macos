"""Assemble the VROOTB01 RootPolicies bundle from the committed signed headers exactly as
scripts/build-tb710fu-source-storage.py does (OS, SystemOS, App), and check it against the
kernel's compiled owner anchor. usage: mkvroot.py POLICY_DIR KERNEL OUT"""
import sys, struct, hashlib
from pathlib import Path
pol, kern, out = Path(sys.argv[1]), sys.argv[2], sys.argv[3]
names = ('OS', 'SystemOS', 'App')
key = (pol / 'OS/trusted-key.bin').read_bytes()
assert len(key) == 395 and key[:8] == b'VROOTKEY'
assert open(kern, 'rb').read().count(key) == 1, 'kernel owner anchor differs from the policy key'
man = []
for n in names:
    h = (pol / n / 'manifest.header.bin').read_bytes()
    assert len(h) == 544 and h[:8] == b'VROOT01\0' and h[120:152] == hashlib.sha256(key).digest()
    assert (pol / n / 'trusted-key.bin').read_bytes() == key
    man.append(h)
cur = 32 + 16 * len(man); table = b''
for h in man: table += struct.pack('<QQ', cur, len(h)); cur += len(h)
b = struct.pack('<8sQQQ', b'VROOTB01', 1, len(man), cur) + table + b''.join(man)
assert len(b) == 1712
open(out, 'wb').write(b); print('bundle', len(b), hashlib.sha256(b).hexdigest())
