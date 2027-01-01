#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Verify NativeMetal inputs in the ordinary host job without fetching the driver."""
import json
from pathlib import Path
import runpy
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[1]
SUBMODULE = "external/NativeMetal"


class NativeMetalInputs(unittest.TestCase):
    def test_build_matches_device_lock(self):
        pin = json.loads((ROOT / "upstream.lock.json").read_text(encoding="utf-8"))["native_metal"]
        config = runpy.run_path(str(ROOT / "scripts/build-tb710fu-native-metal-v2.py"))
        self.assertEqual(pin["submodule_path"], SUBMODULE)
        self.assertEqual(pin["repository"], "UniXNU/NativeMetal")
        self.assertRegex(pin["commit"], r"^[0-9a-f]{40}$")
        self.assertEqual(config["NATIVE_METAL_COMMIT"], pin["commit"])
        workflow = (ROOT / ".github/workflows/macos-gpu-addon.yml").read_text(encoding="utf-8")
        if "repository: UniXNU/NativeMetal" in workflow:
            checkout = workflow.split("repository: UniXNU/NativeMetal", 1)[1].split("\n      - ", 1)[0]
            self.assertIn("ref: " + pin["commit"], checkout)
            self.assertIn("path: " + SUBMODULE, checkout)
        else:
            self.assertIn("submodules: true", workflow)
        for key in ("DEVICE_NATIVE_METAL_PATCHES", "DEVICE_MESA_COMPILER_PATCHES"):
            patches = config[key]
            self.assertTrue(patches)
            self.assertEqual(len(patches), len(set(patches)))
            for name in patches:
                self.assertTrue((ROOT / name).is_file(), name)

    def test_cache_inputs_and_rust_flags(self):
        config = runpy.run_path(str(ROOT / "scripts/build-tb710fu-native-metal-v2.py"))
        cache_key = config["mesa_cache_key"]
        patches = {"one.patch": "a", "two.patch": "b"}
        key = cache_key(patches, "clang", "sdk")
        self.assertNotEqual(key, cache_key(dict(reversed(list(patches.items()))), "clang", "sdk"))
        self.assertNotEqual(key, cache_key({**patches, "one.patch": "c"}, "clang", "sdk"))
        self.assertNotEqual(key, cache_key(patches, "clang-next", "sdk"))
        self.assertNotEqual(key, cache_key(patches, "clang", "sdk-next"))
        for encoded in (False, True):
            flags = {"RUSTFLAGS": "-C opt-level=2", "CARGO_HOME": str(ROOT / "test cargo")}
            if encoded:
                flags["CARGO_ENCODED_RUSTFLAGS"] = "--cfg\x1ftest_a"
            config["map_rust_source_paths"](flags)
            args = flags["CARGO_ENCODED_RUSTFLAGS"].split("\x1f")
            self.assertEqual(args[:2], ["--cfg", "test_a"] if encoded else ["-C", "opt-level=2"])
            self.assertEqual(args[-1], f"--remap-path-prefix={ROOT / 'test cargo'}=cargo")

    @unittest.skipUnless((ROOT / ".git").exists(), "Git metadata unavailable in an exported source archive")
    def test_gitlink_matches_device_lock(self):
        def git(*args):
            return subprocess.check_output(["git", *args], cwd=ROOT, text=True).strip()

        pin = json.loads((ROOT / "upstream.lock.json").read_text(encoding="utf-8"))["native_metal"]
        self.assertEqual(git("ls-files", "--stage", "--", SUBMODULE),
                         f"160000 {pin['commit']} 0\t{SUBMODULE}")
        self.assertEqual(git("config", "-f", ".gitmodules", "--get", f"submodule.{SUBMODULE}.url"),
                         f"https://github.com/{pin['repository']}.git")
        if (ROOT / SUBMODULE / ".git").exists():
            self.assertEqual(git("-C", SUBMODULE, "rev-parse", "HEAD"), pin["commit"])


if __name__ == "__main__":
    unittest.main()
