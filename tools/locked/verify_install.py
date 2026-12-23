#!/usr/bin/env python3
"""Offline libavb gate for a locked-bootloader slot-b install.

usage: verify_install.py DUMP_DIR SLOT_DIR HARNESS PUBKEY AVBINFO_DIR
  DUMP_DIR   current slot-a dumps (vbmeta_a, boot_a, dtbo_a, vendor_boot_a, init_boot_a,
             vbmeta_system_a, recovery_a, pvmfw_a)
  SLOT_DIR   signed boot_b.img, vendor_boot_b.img, vbmeta_b.img
  HARNESS    avbverify.exe (real libavb, locked, testkey only)
The rollback floors are not guessed: each location's floor is the index the current
slot-a chain carries (the device stored at least that much when it booted it).
Exits non-zero unless the stock control and the slot-b candidate both give RESULT OK
with every requested partition loaded and verified.
"""
import os
import shutil
import subprocess
import sys
import tempfile

dump, slotdir, harness, pub, avbdir = sys.argv[1:6]
sys.path.insert(0, avbdir)
import avbinfo  # noqa: E402

PARTS = ["boot", "dtbo", "vendor_boot", "init_boot", "vbmeta", "vbmeta_system", "recovery", "pvmfw"]


def info(path):
    return avbinfo.parse(avbinfo.vbmeta_blob(open(path, "rb").read())[0])


top = info(os.path.join(dump, "vbmeta_a.img"))
floors = {0: top["rollback_index"]}
for d in top["descriptors"]:
    if d["type"] == "chain":
        floors[d["rollback_location"]] = info(os.path.join(dump, f"{d['partition']}_a.img"))["rollback_index"]
floor_args = [str(floors.get(i, 0)) for i in range(max(floors) + 1)]
print("rollback floors from slot a:", floor_args)


def run(label, directory, suffix):
    r = subprocess.run([harness, directory, suffix, pub, *floor_args], capture_output=True, text=True)
    out = r.stdout.splitlines()
    res = next((l for l in out if l.startswith("RESULT")), "no RESULT")
    requested = next((l.split(":", 1)[1].split() for l in out if l.startswith("requested:")), [])
    loaded = [l.split()[1] for l in out if l.strip().startswith("loaded ")]
    abl_ok = any(l.startswith("ABL os_version check") and l.rstrip().endswith("OK") for l in out)
    full = bool(requested) and sorted(requested) == sorted(loaded)
    print(f"{label:28} {res}  loaded {len(loaded)}/{len(requested)}  ABL props {'OK' if abl_ok else 'MISSING'}")
    for line in out:
        if line.strip().startswith(("ABL", "loaded", "requested", "vbmeta", "rollback")):
            print("    " + line.strip())
    if not (full and abl_ok):
        res = "RESULT incomplete"
    return res, out


fails = 0
res, _ = run("stock slot a (control)", dump, "_a")
fails += not res.startswith("RESULT OK")
with tempfile.TemporaryDirectory() as tmp:
    for p in PARTS:
        own = os.path.join(slotdir, f"{p}_b.img")
        src = own if p in ("boot", "vendor_boot", "vbmeta") else os.path.join(dump, f"{p}_a.img")
        shutil.copyfile(src, os.path.join(tmp, f"{p}_b.img"))
    res, out = run("slot b candidate", tmp, "_b")
    fails += not res.startswith("RESULT OK")
print("VERIFY", "PASS" if not fails else "FAIL")
sys.exit(1 if fails else 0)
