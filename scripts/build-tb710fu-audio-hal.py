#!/usr/bin/env python3
"""Build the TB710FU CoreAudio HAL on a Mac, or reuse a signed build for a macOS 27 addon.

The default command writes OUTDIR/Tb710fuAudio.driver and OUTDIR/trust.json.
Both addon commands consume those files without rebuilding or re-signing them.
"""
import argparse
import hashlib
import json
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BUNDLE = "Tb710fuAudio.driver"
PREFIX = f"Library/Audio/Plug-Ins/HAL/{BUNDLE}"
EXECUTABLE = "Contents/MacOS/Tb710fuAudio"
MODES = {"Contents/Info.plist": 0o644, EXECUTABLE: 0o755, "Contents/_CodeSignature/CodeResources": 0o644}


def signature(bundle):
    executable = bundle / EXECUTABLE
    subprocess.run(["codesign", "--verify", "--strict", str(bundle)], check=True)
    info = subprocess.check_output(["codesign", "--display", "--verbose=4", str(executable)],
                                   stderr=subprocess.STDOUT, text=True)
    m = re.search(r"^CDHash=([0-9a-fA-F]{40})$", info, re.MULTILINE)
    if not m:
        raise RuntimeError(f"Could not extract CDHash from codesign output:\n{info}")
    cdhash = m.group(1).lower()
    if not re.search(r"^Page size=4096$", info, re.MULTILINE):
        raise RuntimeError("Unexpected HAL signature page size")
    return cdhash


def bundle_files(bundle):
    paths = list(bundle.rglob("*"))
    if (bundle.is_symlink() or any(p.is_symlink() for p in paths) or
            {p.relative_to(bundle).as_posix() for p in paths if p.is_file()} != MODES.keys()):
        raise ValueError(f"Expected exactly three regular HAL files in {bundle}")
    return {name: (bundle / name).read_bytes() for name in MODES}


def digests(files):
    return {f"{BUNDLE}/{name}": hashlib.sha256(data).hexdigest() for name, data in files.items()}


def build(out, target):
    mac_sdk = subprocess.check_output(["xcrun", "--sdk", "macosx", "--show-sdk-path"], text=True).strip()
    bundle = out / BUNDLE
    shutil.rmtree(bundle, ignore_errors=True)
    contents = bundle / "Contents"
    macos_dir = contents / "MacOS"
    macos_dir.mkdir(parents=True)
    executable = macos_dir / "Tb710fuAudio"

    subprocess.run([
        "xcrun", "clang",
        "-target", target,
        "-isysroot", mac_sdk,
        "-I", str(ROOT / "package" / "Tb710fuAudio"),
        "-O2", "-g0", "-Wall", "-Wextra", "-Werror",
        "-bundle", "-fvisibility=hidden",
        "-framework", "CoreFoundation",
        "-framework", "IOKit",
        str(ROOT / "hal" / "Tb710fuAudioPlugIn.c"),
        "-o", str(executable),
    ], check=True)

    shutil.copyfile(ROOT / "hal" / "Info.plist", contents / "Info.plist")
    # Keep the same CodeDirectory granule as the arm64e display driver. The
    # installed firmware's offline verifier walks every 4 KiB executable page.
    subprocess.run(["codesign", "--force", "--sign", "-", "--pagesize", "4096", str(bundle)], check=True)
    cdhash = signature(bundle)
    (out / "trust.json").write_text(json.dumps({
        "cdhash": cdhash, "bundle": BUNDLE, "signature_page_size": 4096,
        "sha256": digests(bundle_files(bundle)),
    }, indent=2) + "\n", encoding="utf-8")
    print(f"Built {bundle} cdhash={cdhash}")


def load_build(out):
    receipt = json.loads((out / "trust.json").read_text(encoding="utf-8"))
    bundle = out / BUNDLE
    files = bundle_files(bundle)
    if (not isinstance(receipt, dict) or receipt.get("bundle") != BUNDLE or
            not isinstance(receipt.get("cdhash"), str) or not re.fullmatch(r"[0-9a-f]{40}", receipt["cdhash"])):
        raise ValueError("Invalid HAL build receipt")
    # Older receipts contain only the bundle name and CDHash. They require
    # a local codesign check even when inspecting a previously packed addon.
    legacy = set(receipt) == {"bundle", "cdhash"}
    if not legacy and (receipt.get("signature_page_size") != 4096 or receipt.get("sha256") != digests(files)):
        raise ValueError("HAL file hashes or signature page size differ from trust.json")
    if (legacy or sys.platform == "darwin") and signature(bundle) != receipt["cdhash"]:
        raise ValueError("HAL signature CDHash differs from trust.json")
    return files, receipt["cdhash"]


def verify_addon(path, files):
    """Check only the HAL payload. Leave unrelated compressed entries untouched."""
    data = path.read_bytes()
    magic, count, reserved, size = struct.unpack_from("<8sIIQ", data)
    if magic != b"NGPUADD2" or reserved or size != len(data) or size > (64 << 20) or count > 4096:
        raise ValueError("Invalid NGPUADD2 header")
    pending = {f"{PREFIX}/{name}": name for name in MODES}
    at = 24
    for _ in range(count):
        length, mode, raw_size, packed = struct.unpack_from("<IIQQ", data, at)
        at += 24
        name = data[at:at + length]
        start = at + ((length + 7) & ~7)
        at = start + ((packed + 7) & ~7)
        if not 2 <= length <= 160 or at > size or not name.endswith(b"\0") or b"\0" in name[:-1]:
            raise ValueError("Invalid NGPUADD2 entry")
        name = name[:-1].decode("utf-8")
        if BUNDLE.casefold() not in name.casefold().split("/"):
            continue
        relative = pending.pop(name, None)
        if not relative:
            raise ValueError(f"Duplicate or misplaced HAL file {name}. Start from a clean base addon")
        expected = files[relative]
        if mode != MODES[relative] or raw_size != len(expected):
            raise ValueError(f"Wrong HAL mode or size for {name}")
        stream = zlib.decompressobj()
        actual = stream.decompress(data[start:start + packed], len(expected) + 1)
        if actual != expected or not stream.eof or stream.unused_data:
            raise ValueError(f"HAL content mismatch for {name}")
    if at != size or pending:
        raise ValueError(f"Expected three HAL files under {PREFIX} and no trailing data")
    return hashlib.sha256(data).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("outdir", type=Path)
    parser.add_argument("target", nargs="?", help="compiler target (build only)")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--macos-addon", nargs=2, type=Path, metavar=("BASE", "OUTPUT"),
                      help="add the existing HAL to a clean NGPUADD2 base using UniXNU")
    mode.add_argument("--verify-addon", type=Path, help="check HAL paths, modes and content in this addon")
    parser.add_argument("--framework", type=Path, help="UniXNU checkout for --macos-addon (default .work/UniXNU)")
    args = parser.parse_args()
    out = args.outdir.resolve()
    if args.framework and not args.macos_addon:
        parser.error("--framework requires --macos-addon")
    if not args.macos_addon and not args.verify_addon:
        build(out, args.target or "arm64e-apple-macos15.0")
        return
    if args.target:
        parser.error("TARGET applies only when building the HAL")
    files, cdhash = load_build(out)
    if args.macos_addon:
        base, output = args.macos_addon
        if output.exists() or output.is_symlink() or (out / BUNDLE) in output.resolve().parents:
            parser.error("Choose a new output path to preserve the source addon and build artifacts")
        helper = (args.framework or ROOT / ".work/UniXNU") / "scripts/addon-add-dir.py"
        output.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=output.parent) as work:
            packed = Path(work) / "addon.bin"
            # addon-add-dir derives the mode from execute permission. Stage
            # the verified bytes even when a transfer lost the original modes.
            staged = Path(work) / BUNDLE
            for name, data in files.items():
                path = staged / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(data)
                path.chmod(MODES[name])
            subprocess.run([sys.executable, helper, base, packed, PREFIX, staged], check=True)
            digest = verify_addon(packed, files)
            packed.rename(output)
    else:
        output = args.verify_addon
        digest = verify_addon(output, files)
    print(f"Verified {output} sha256={digest} HAL={PREFIX} cdhash={cdhash}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, RuntimeError, struct.error, zlib.error, subprocess.CalledProcessError) as exc:
        sys.exit(str(exc))
