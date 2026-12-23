"""Assemble slot-b candidates from dumps + signed images and run the real libavb harness on each.
usage: python cases.py STOCK_DUMP SIGNED_DIR AVBSIGN_DIR HARNESS PUBKEY
"""
import hashlib, os, shutil, struct, subprocess, sys

dump, signed, avbdir, harness, pub = sys.argv[1:6]
sys.path.insert(0, avbdir)
import avbsign  # noqa: E402

FLOORS = ["0", "1", "1780617600", "1736035200"]
PARTS = ["boot", "dtbo", "vendor_boot", "init_boot", "vbmeta", "vbmeta_system", "recovery", "pvmfw"]
work = os.path.join(os.path.dirname(os.path.abspath(__file__)), "cases")
shutil.rmtree(work, ignore_errors=True)


def slot(name, over):
    d = os.path.join(work, name)
    os.makedirs(d)
    for p in PARTS:
        src = over.get(p, os.path.join(dump, f"{p}_a.img"))
        if src:
            shutil.copyfile(src, os.path.join(d, f"{p}_b.img"))
    r = subprocess.run([harness, d, "_b", pub, *FLOORS], capture_output=True, text=True)
    out = r.stdout.strip().splitlines()
    res = next((l for l in out if l.startswith("RESULT")), "no RESULT")
    print(f"{name:44} {res}")
    for l in out:
        if l.startswith(("ABL", "  vbmeta", "  rollback", "  loaded", "requested")):
            print("    " + l.strip())
    shutil.rmtree(d)


def strip_footer(path):
    d = open(path, "rb").read()
    if d[-64:-60] == b"AVBf":
        return d[:struct.unpack(">Q", d[-52:-44])[0]] if False else d[:struct.unpack_from(">Q", d, len(d) - 64 + 12)[0]]
    return d


S = lambda f: os.path.join(signed, f)
key = avbsign.load_key(os.path.join(avbdir, "testkey_rsa4096.pem"))

# control
print("== control")
r = subprocess.run([harness, dump, "_a", pub, *FLOORS], capture_output=True, text=True)
print(f"{'stock slot a':44} {[l for l in r.stdout.splitlines() if l.startswith('RESULT')][0]}")

print("== locked scheme (sign-images.sh: vbmeta_a chain + testkey)")
slot("limingerf-format slot b, re-signed", {"boot": S("boot_b.img"), "vendor_boot": S("vendor_boot_b.img"), "vbmeta": S("vbmeta_b.img")})
slot("  same, without pvmfw from slot a", {"boot": S("boot_b.img"), "vendor_boot": S("vendor_boot_b.img"), "vbmeta": S("vbmeta_b.img"), "pvmfw": None})

# limingerf's own vbmeta profile: only boot + vendor_boot hash descriptors, Flags 2, rollback 0.
# Their key is private, so sign with the testkey: this isolates the profile from the key.
print("== limingerf profile (boot+vendor_boot hash descriptors only, signed with the testkey)")
tmp = os.path.join(work, "_mk")
os.makedirs(tmp)
def hashdesc(name, data):
    salt = bytes(range(16))
    hd = struct.pack(">Q32sIIII", len(data), b"sha256", len(name), len(salt), 32, 0) + bytes(60)
    return avbsign.descriptor(2, hd + name.encode() + salt + hashlib.sha256(salt + data).digest())
boot_raw = strip_footer(S("boot_b.img"))
vb_raw = strip_footer(S("vendor_boot_b.img"))
open(os.path.join(tmp, "boot.img"), "wb").write(boot_raw.ljust(len(open(S("boot_b.img"), "rb").read()), b"\0"))
descs = hashdesc("boot", boot_raw) + hashdesc("vendor_boot", vb_raw)
for flags in (2, 0):
    vbm = os.path.join(tmp, f"vbmeta-f{flags}.img")
    open(vbm, "wb").write(avbsign.make_vbmeta(descs, key, flags=flags).ljust(65536, b"\0"))
    slot(f"limingerf profile, Flags {flags}", {"boot": os.path.join(tmp, "boot.img"), "vendor_boot": S("vendor_boot_b.img"), "vbmeta": vbm})
