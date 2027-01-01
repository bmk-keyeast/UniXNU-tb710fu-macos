#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Check the patched NativeMetal build on macOS, including the real AIR compiler."""
import argparse
import json
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CONFIG = runpy.run_path(str(ROOT / "scripts/build-tb710fu-native-metal-v2.py"))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--work", type=Path, default=Path(".work/native-metal-v2-work"))
    ap.add_argument("--out", type=Path, default=Path("build/tb710fu-native-metal-v2"))
    ap.add_argument("--framework", type=Path, default=Path(".work/UniXNU"))
    ap.add_argument("--mesa-src", type=Path, default=Path(".work/mesa-src"))
    ap.add_argument("--cffdump", type=Path, help="Mesa cffdump for the ten PM4 packet comparisons")
    args = ap.parse_args()
    if args.cffdump is not None:
        args.cffdump = args.cffdump.resolve()
        if not args.cffdump.is_file() or not os.access(args.cffdump, os.X_OK):
            ap.error("--cffdump must point to an executable file")
    if sys.platform != "darwin":
        ap.error("The Objective-C runtime, CoreImage and Metal compiler require macOS")
    work = args.work.resolve()
    source = work / "PadNativeMetal"
    mesa = args.mesa_src.resolve()
    receipt = json.loads((args.out / "report.json").read_text())
    digest = CONFIG["sha256_file"]
    patches = CONFIG["mesa_patch_files"](args.framework.resolve())
    if (receipt.get("mesa_compiler_patches") != {name: digest(patch) for name, patch in patches.items()} or
        receipt["driver_rev"] != CONFIG["NATIVE_METAL_COMMIT"] or
        receipt["driver_patches"] != {p: digest(ROOT / p) for p in CONFIG["DEVICE_NATIVE_METAL_PATCHES"]} or
        receipt["addon_sha256"] != digest(args.out / "gpuaddon.bin")):
        ap.error("Build the current patch series first. The output or its receipt is stale.")
    head = subprocess.check_output(["git", "-C", mesa, "rev-parse", "HEAD"], text=True).strip()
    if head != CONFIG["EXPECTED_MESA_COMMIT"] or head != receipt["mesa_compiler_commit"]:
        ap.error("Use the patched Mesa checkout from the arm64e build")

    env = os.environ.copy()
    for key in ("NM_MESA_SRC", "NM_MESA_BUILD"):
        env.pop(key, None)
    env["SDKROOT"] = subprocess.check_output(
        ["xcrun", "--sdk", "macosx", "--show-sdk-path"], text=True).strip()
    for key, tool in (("CC", "clang"), ("CXX", "clang++"), ("OBJC", "clang")):
        env[key] = subprocess.check_output(["xcrun", "-f", tool], text=True).strip()

    def run(*command, cwd=source):
        print("+", *command, flush=True)
        subprocess.run(command, cwd=cwd, check=True, env=env)

    # The device libraries are arm64e. Rebuild the same compiler-only subset
    # for the host architecture without reconfiguring the production tree.
    with tempfile.TemporaryDirectory(dir=work, prefix="host-") as tmp:
        env["CARGO_TARGET_DIR"] = str(Path(tmp) / "cargo")
        run("cargo", "test", "--locked", "--workspace", "--features", "native-metal-v2-ffi/host-mock")
        cpp = runpy.run_path(str(source / "tools/run_cpp_tests.py"))
        decoder = args.cffdump or cpp["GOLDEN_CFFDUMP"]
        if decoder.is_file():
            # Keep test fixtures outside the production source and its receipt.
            cases = Path(tmp) / "packets"
            for folder in ("cpp/pm4-a740", "cpp/compiler-shim", "schema"):
                shutil.copytree(source / folder, cases / folder)
            (cases / "tools").mkdir()
            shutil.copy2(source / "tools/run_cpp_tests.py", cases / "tools")
            subprocess.run(["git", "apply", "--no-index", ROOT / "tests/tb710fu-metal-pm4-fixtures.patch"],
                           cwd=cases, env={**env, "GIT_CEILING_DIRECTORIES": tmp}, check=True)
            run(sys.executable, "tools/run_cpp_tests.py", "--cffdump", decoder, cwd=cases)
        else:
            pm4 = Path("cpp/pm4-a740")
            binary = Path(tmp) / "pm4_a740_test"
            run(env["CXX"], "-std=c++20", "-Wall", "-Wextra", "-Werror",
                "-Wno-missing-field-initializers", "-fsanitize=address,undefined",
                "-fno-omit-frame-pointer", "-Ischema/include", f"-I{pm4}/include",
                f"-I{pm4}/third_party/mesa-registers/generated",
                *sorted((source / pm4 / "src").glob("*.cpp")),
                pm4 / "tests/pm4_a740_test.cpp", "-o", binary)
            run(binary, *(Path(tmp) / f"case-{i}.rd" for i in range(10)))
            cpp["run_compiler_shim_tests"](source)
            print("SKIP external cffdump packet comparison (decoder unavailable)", flush=True)
        run(sys.executable, "tools/run_objc_tests.py")
        # Compare the generated code, not just two successful compiles. The
        # old set iteration order could change the final driver CDHash.
        header = Path(tmp) / "encode.h"
        hashes = set()
        for seed in ("1", "137", "417"):
            subprocess.run([sys.executable, mesa / "src/compiler/isaspec/encode.py",
                            "--xml", mesa / "src/freedreno/isa/ir3.xml", "--out-h", header],
                           check=True, env={**env, "PYTHONHASHSEED": seed})
            hashes.add(digest(header))
        if len(hashes) != 1:
            ap.error("IR3 encoder output changed with Python hash seed")
        print("PASS IR3 encoder header under three Python hash seeds", flush=True)
        build = Path(tmp) / "mesa"
        run("meson", "setup", build, mesa, "--wrap-mode=nodownload", *CONFIG["MESA_COMPILER_OPTIONS"])
        run("ninja", "-C", build, "-j4", *CONFIG["MESA_COMPILER_ARCHIVES"])
        run(sys.executable, "tools/run_objc_tests.py", "--mesa-src", mesa, "--mesa-build", build)
    print("PASS NativeMetal Rust, C++, ObjC++ host-mock and ObjC++ with AIR")


if __name__ == "__main__":
    main()
