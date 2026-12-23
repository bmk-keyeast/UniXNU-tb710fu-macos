#!/usr/bin/env python3
"""Repack the framework payload FAT with an LZMA kernel at the board's size.

`unixnu build payload` copies the 137 MiB prelinked kernel as-is, which does not fit
the 86 MiB FAT that vendor_boot carries.  The LZMA-capable DarwinBoot expands
`Payloads/kernel.macho` from an LZMA "alone" stream (the same encoding the
tb710fu-build-flash prepare.py writes), so this step:

  1. runs on a payload built with a temporarily larger size_mib,
  2. extracts every file, replaces kernel.macho with its LZMA form,
  3. writes the volume again at board.toml [payload] size_mib with the framework's
     own write_volume (same label, serial and timestamps), and
  4. proves the result: mountable FAT geometry, the same file set, every other file
     byte-identical, and the kernel decompressing to the original.

Usage: ci_payload.py SOURCE_PAYLOAD_IMG OUTPUT_IMG --framework .work/UniXNU/scripts
"""
import argparse
import hashlib
import json
import lzma
import os
import subprocess
import sys
import tempfile
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from check_payload_fat import geometry  # noqa: E402

KERNEL = "EFI/UniXNU/Payloads/kernel.macho"
CONFIG = "EFI/UniXNU/unixnu.toml"
# Safety for the locked-bootloader install (WORK.md section 3): the slot-b UEFI menu
# shows for MENU_TIMEOUT seconds and then returns to Android (limingerf
# unixnu-tb710uefi action "android" = make slot a active and reset), so a macOS
# panic-reboot never loops before the ADSP (and with it USB-C power) is back.
MENU_TIMEOUT = 10
MENU_EXTRA = (
    '[[entry]]\nid = "android"\ntitle = "Android (slot A)"\ntype = "action"\naction = "android"\n'
    '[[entry]]\nid = "edl"\ntitle = "EDL 9008"\ntype = "action"\naction = "edl"\n'
)


def android_default(text):
    head = '[boot]\ntimeout = '
    start = text.index(head)
    line_end = text.index("\n", start + len(head))
    text = text[:start] + head + str(MENU_TIMEOUT) + text[line_end:]
    if 'default = "xnu"\n' not in text or 'action = "android"' in text:
        raise SystemExit("unexpected framework unixnu.toml")
    text = text.replace('default = "xnu"\n', 'default = "android"\n', 1)
    restart = '[[entry]]\nid = "reset"'
    if restart not in text:
        raise SystemExit("framework unixnu.toml has no Restart entry")
    return text.replace(restart, MENU_EXTRA + restart, 1)
EPOCH = 315532800
ENV = dict(os.environ, MTOOLS_SKIP_CHECK="1", TZ="UTC")


def sha(data):
    return hashlib.sha256(data).hexdigest()


def tree_hashes(stage):
    return {p.relative_to(stage).as_posix(): sha(p.read_bytes())
            for p in sorted(stage.rglob("*")) if p.is_file()}


def extract(image, stage):
    listing = subprocess.check_output(["mdir", "-/", "-b", "-i", str(image), "::/"], env=ENV, text=True)
    tops = sorted({line.strip()[3:].split("/")[0] for line in listing.splitlines()
                   if line.strip().startswith("::/") and len(line.strip()) > 3})
    if not tops:
        raise SystemExit("empty payload FAT")
    for top in tops:
        subprocess.run(["mcopy", "-s", "-n", "-m", "-i", str(image), f"::/{top}", str(stage)],
                       env=ENV, check=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("source", type=Path)
    ap.add_argument("output", type=Path)
    ap.add_argument("--framework", type=Path, required=True, help="UniXNU scripts/ directory")
    args = ap.parse_args()
    sys.path.insert(0, str(args.framework.resolve()))
    from unixnu.payload import write_volume

    size_mib = int(tomllib.loads((ROOT / "board.toml").read_text())["payload"]["size_mib"])
    src_bytes = args.source.read_bytes()
    label = geometry(src_bytes)["label"] or "UNIXNU"

    with tempfile.TemporaryDirectory() as tmp:
        stage = Path(tmp) / "stage"
        stage.mkdir()
        extract(args.source, stage)
        before = tree_hashes(stage)
        if KERNEL not in before:
            raise SystemExit(f"{KERNEL} missing from the framework payload")
        kpath = stage / KERNEL
        kernel = kpath.read_bytes()
        if kernel[:4] != b"\xcf\xfa\xed\xfe":
            raise SystemExit("payload kernel is not a 64-bit Mach-O")
        packed = lzma.compress(kernel, format=lzma.FORMAT_ALONE, preset=4)
        if lzma.decompress(packed, format=lzma.FORMAT_ALONE) != kernel:
            raise SystemExit("LZMA round trip failed")
        kpath.write_bytes(packed)
        cpath = stage / CONFIG
        config = android_default(cpath.read_text())
        cpath.write_text(config)
        for p in [stage, *stage.rglob("*")]:
            os.utime(p, (EPOCH, EPOCH))
        content = sum(p.stat().st_size for p in stage.rglob("*") if p.is_file())
        if content > size_mib * 1024 * 1024 * 0.95:
            raise SystemExit(f"payload files take {content >> 20} MiB; over 95% of {size_mib} MiB")
        args.output.parent.mkdir(parents=True, exist_ok=True)
        write_volume(stage, args.output.resolve(), label[:11], size_mib)

        check = Path(tmp) / "check"
        check.mkdir()
        extract(args.output, check)
        after = tree_hashes(check)
        expected = dict(before, **{KERNEL: sha(packed), CONFIG: sha(config.encode())})
        if after != expected:
            raise SystemExit("repacked FAT file set or contents differ")
        if lzma.decompress((check / KERNEL).read_bytes(), format=lzma.FORMAT_ALONE) != kernel:
            raise SystemExit("kernel readback failed")

    out_bytes = args.output.read_bytes()
    geo = geometry(out_bytes)
    if not geo.get("mountable") or len(out_bytes) != size_mib << 20:
        raise SystemExit(f"bad FAT geometry: {geo}")
    report = {"size_mib": size_mib, "label": label, "payload_sha256": sha(out_bytes),
              "kernel_sha256": sha(kernel), "kernel_lzma_sha256": sha(packed),
              "kernel_lzma_bytes": len(packed), "content_bytes": content,
              "files": expected, "geometry": geo, "unixnu_toml": config}
    args.output.with_suffix(".json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps({k: report[k] for k in ("payload_sha256", "kernel_lzma_bytes", "content_bytes")}))


if __name__ == "__main__":
    main()
