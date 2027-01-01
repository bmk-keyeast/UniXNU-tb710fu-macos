#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Offline checks for macOS HAL packaging, using a synthetic NGPUADD2."""
import hashlib
import json
from pathlib import Path
import runpy
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch
import zlib


SCRIPT = Path(__file__).resolve().parents[1] / "scripts/build-tb710fu-audio-hal.py"
HAL = runpy.run_path(str(SCRIPT))
DRIVER = "Tb710fuAudio.driver"
PREFIX = f"Library/Audio/Plug-Ins/HAL/{DRIVER}"
FILES = [("Contents/Info.plist", 0o644, b"info"), ("Contents/MacOS/Tb710fuAudio", 0o755, b"code"),
         ("Contents/_CodeSignature/CodeResources", 0o644, b"seal")]
ENTRIES = [(f"{PREFIX}/{name}", mode, data) for name, mode, data in FILES]


def addon(entries):
    body = bytearray()
    for name, mode, data in entries:
        key = name.encode() + b"\0"
        packed = zlib.compress(data)
        body += struct.pack("<IIQQ", len(key), mode, len(data), len(packed))
        for part in (key, packed):
            body += part + bytes(-len(part) % 8)
    return struct.pack("<8sIIQ", b"NGPUADD2", len(entries), 0, 24 + len(body)) + body


class AudioAddon(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.root = Path(work.name)
        self.files = {name: data for name, _, data in FILES}
        for name, data in self.files.items():
            path = self.root / DRIVER / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
        self.receipt = self.root / "trust.json"
        self.meta = {"bundle": DRIVER, "cdhash": "a" * 40}
        self.receipt.write_text(json.dumps(dict(self.meta, signature_page_size=4096,
                                                sha256=HAL["digests"](self.files))))
        self.output = self.root / "out.bin"
        signer = patch.dict(HAL["main"].__globals__, signature=lambda bundle: self.meta["cdhash"])
        signer.start()
        self.addCleanup(signer.stop)

    def test_build_command_keeps_original_receipt(self):
        out = self.root / "built"
        target = "arm64e-apple-macos15.1"

        def build_command(command, check):
            self.assertTrue(check)
            if command[0] == "xcrun":
                self.assertEqual(command[command.index("-target") + 1], target)
                Path(command[-1]).write_bytes(b"code")
            else:
                self.assertEqual(command[0], "codesign")
                self.assertIn("4096", command)
                seal = Path(command[-1]) / FILES[2][0]
                seal.parent.mkdir()
                seal.write_bytes(b"seal")

        with patch.object(sys, "argv", [str(SCRIPT), str(out), target]), \
                patch("subprocess.check_output", return_value="sdk"), patch("subprocess.run", side_effect=build_command):
            HAL["main"]()
        receipt = json.loads((out / "trust.json").read_text())
        self.assertEqual(receipt["bundle"], DRIVER)
        self.assertEqual(receipt["signature_page_size"], 4096)
        self.assertEqual(set(receipt["sha256"]), {f"{DRIVER}/{name}" for name in self.files})
        self.assertEqual(HAL["load_build"](out)[1], receipt["cdhash"])

    def test_add_existing_build_and_check_result(self):
        base = self.root / "base.bin"
        other = [("GPUBundles/NativeAdrenoMetal.publish", 0o644, b"1\n")]
        base.write_bytes(addon(other))

        def append(command, check):
            _, tool, source, dest, prefix, staged = command
            self.assertTrue(check)
            self.assertEqual(Path(tool).name, "addon-add-dir.py")
            self.assertEqual(source, base)
            self.assertEqual(prefix, PREFIX)
            self.assertEqual(HAL["bundle_files"](staged), self.files)
            dest.write_bytes(addon(other + ENTRIES))

        args = [str(SCRIPT), str(self.root), "--macos-addon", str(base), str(self.output)]
        with patch.object(sys, "argv", args), patch("subprocess.run", side_effect=append):
            HAL["main"]()
        self.assertEqual(base.read_bytes(), addon(other))
        self.assertEqual(self.output.read_bytes(), addon(other + ENTRIES))
        self.assertEqual(HAL["verify_addon"](self.output, self.files),
                         hashlib.sha256(self.output.read_bytes()).hexdigest())

    def test_reject_legacy_prefix_duplicates_and_drift(self):
        exe, mode, data = ENTRIES[1]
        for entries in (ENTRIES[:-1], ENTRIES + [ENTRIES[0]],
                        ENTRIES + [(f"audio/{DRIVER}/{FILES[1][0]}", mode, data)],
                        [ENTRIES[0], (exe, 0o644, data), ENTRIES[2]],
                        [ENTRIES[0], (exe, mode, b"edit"), ENTRIES[2]]):
            with self.subTest(entries=entries), self.assertRaises(ValueError):
                self.output.write_bytes(addon(entries))
                HAL["verify_addon"](self.output, self.files)

    def test_receipt_and_legacy_cdhash(self):
        original = self.receipt.read_bytes()
        self.receipt.write_text(json.dumps(self.meta))
        self.assertEqual(HAL["load_build"](self.root)[0], self.files)
        self.receipt.write_text(json.dumps(dict(self.meta, cdhash="b" * 40)))
        with self.assertRaisesRegex(ValueError, "CDHash"):
            HAL["load_build"](self.root)
        self.receipt.write_bytes(original)
        (self.root / DRIVER / "Contents/Info.plist").write_bytes(b"edit")
        with self.assertRaisesRegex(ValueError, "hashes"):
            HAL["load_build"](self.root)


if __name__ == "__main__":
    unittest.main()
