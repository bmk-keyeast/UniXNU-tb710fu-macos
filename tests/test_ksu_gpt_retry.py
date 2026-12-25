#!/usr/bin/env python3
"""Run ksu-switch-to-macos/gpt-retry.sh on small fake disks and compare with slot-b-retry.py's edit.
usage: test_ksu_gpt_retry.py            local sh
       test_ksu_gpt_retry.py --adb ADB  the tablet's own sh, files under /data/local/tmp only"""
import os, pathlib, struct, subprocess, sys, tempfile, zlib
ROOT = pathlib.Path(__file__).resolve().parent.parent
SCRIPT = ROOT / 'tools/locked/ksu-switch-to-macos/gpt-retry.sh'
SS, SECTORS, IDX, COUNT, ES = 4096, 64, 40, 64, 128


def header(lba, alt, ents_lba, ents):
    h = bytearray(SS); h[:8] = b'EFI PART'
    struct.pack_into('<IIIIQQ', h, 8, 0x10000, 92, 0, 0, lba, alt)
    struct.pack_into('<QIII', h, 72, ents_lba, COUNT, ES, zlib.crc32(ents))
    struct.pack_into('<I', h, 16, zlib.crc32(h[:92])); return bytes(h)


def disk(attr, name='boot_b', spoil=None):
    e = bytearray(os.urandom(COUNT * ES)); p = IDX * ES
    e[p + 56:p + 128] = name.encode('utf-16-le').ljust(72, b'\0'); e[p + 54] = attr; e = bytes(e)
    d = bytearray(os.urandom(SS * SECTORS)); last = SECTORS - 1
    d[SS:2 * SS] = header(1, last, 2, e); d[2 * SS:2 * SS + len(e)] = e
    d[last * SS:] = header(last, 1, last - 2, e); d[(last - 2) * SS:(last - 2) * SS + len(e)] = e
    if spoil is not None: d[spoil] ^= 1
    return bytes(d)


def expected(d):
    out = bytearray(d); last = SECTORS - 1
    for hl, el in ((1, 2), (last, last - 2)):
        at = el * SS + IDX * ES + 54; out[at] = out[at] & ~0x38 | 8
        struct.pack_into('<I', out, hl * SS + 88, zlib.crc32(out[el * SS:el * SS + COUNT * ES]))
        struct.pack_into('<I', out, hl * SS + 16, 0)
        struct.pack_into('<I', out, hl * SS + 16, zlib.crc32(out[hl * SS:hl * SS + 92]))
    return bytes(out)


def run(d, adb):
    with tempfile.TemporaryDirectory() as t:
        img = pathlib.Path(t, 'disk'); img.write_bytes(d)
        if adb:
            w = '/data/local/tmp/gptt'
            subprocess.run([adb, 'shell', f'rm -rf {w}; mkdir {w}'], check=True)
            for s, n in ((img, 'disk'), (SCRIPT, 's.sh')): subprocess.run([adb, 'push', str(s), f'{w}/{n}'], check=True, capture_output=True)
            r = subprocess.run([adb, 'shell', f'cd {w}; sh s.sh disk {IDX} {SS} b; echo rc=$?'], capture_output=True, text=True)
            data = subprocess.run([adb, 'exec-out', f'cat {w}/disk'], capture_output=True, check=True).stdout
            subprocess.run([adb, 'shell', f'rm -rf {w}']); return 'rc=0' in r.stdout, data, r.stdout
        r = subprocess.run(['sh', SCRIPT.as_posix(), 'disk', str(IDX), str(SS), 'b'], cwd=t, capture_output=True, text=True)
        return r.returncode == 0, img.read_bytes(), r.stdout + r.stderr


adb = sys.argv[2] if sys.argv[1:2] == ['--adb'] else None
last = SECTORS - 1
cases = [('active, 7 tries', disk(0x3F), True), ('active, 1 try', disk(0x0F), True), ('active, 0 tries', disk(0x07), True),
         ('not active', disk(0x3B), False), ('marked successful', disk(0x7F), False), ('other partition', disk(0x3F, 'boot_a'), False),
         ('longer name', disk(0x3F, 'boot_bx'), False), ('bad primary header', disk(0x3F, spoil=SS + 40), False),
         ('bad primary entries', disk(0x3F, spoil=2 * SS + 5), False), ('bad backup header', disk(0x3F, spoil=last * SS + 40), False),
         ('bad backup entries', disk(0x3F, spoil=(last - 2) * SS + 5), False)]
fails = 0
for label, d, good in cases:
    ok, got, log = run(d, adb); right = ok == good and got == (expected(d) if good else d); fails += not right
    print('ok  ' if right else 'FAIL', label, '-', log.strip().replace('\n', ' | ')[:110])
sys.exit(1 if fails else 0)
