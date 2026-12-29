#!/bin/bash
# Kernel build on the tablet itself (or any Apple silicon Mac): the prelink stage of .github/workflows/macos-kernel.yml, without its caches.
# Needs Xcode with its license accepted and: brew install llvm lld mtools dtc unifdef python@3.13 cmake ninja
# usage: tools/locked/tablet_build.sh   Result: .work/artifacts/kernel/kernel.macho, for tools/locked/build_image.sh
set -eo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."
B=/opt/homebrew
export PATH=$B/opt/python@3.13/libexec/bin:$B/opt/unifdef/bin:$B/bin:/usr/bin:/bin:/usr/sbin:/sbin
export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer HOMEBREW_NO_AUTO_UPDATE=1 JOBS=${JOBS:-4} PYTHONUNBUFFERED=1
step() { echo "$(date +%T) STEP $*"; }
trap 'echo "$(date +%T) FAILED rc=$? line $LINENO"' ERR
step tools; while pgrep -f brew.rb >/dev/null; do sleep 5; done
$B/opt/llvm/bin/clang --version | head -1; $B/opt/lld/bin/ld.lld --version; mcopy --version | head -1; dtc --version; command -v unifdef; python3 --version; xcodebuild -version
get() { [ "$(git -C "$3" rev-parse HEAD 2>/dev/null)" = "$2" ] && return; rm -rf "$3"; git init -q "$3"; git -C "$3" remote add origin https://github.com/$1.git; git -C "$3" fetch -q --depth 1 origin "$2"; git -C "$3" checkout -q FETCH_HEAD; }
step checkouts; mkdir -p .work
get UniXNU/UniXNU 0c1bac3d51a3009dca1708b15a5198f4b43d057a .work/UniXNU
get UniXNU/Adreno740 9bf9160945029173f2c64a688f8caed8d74927c5 .work/Adreno740
get UniXNU/ArmSmmu4K caa70b01196ddc4c19f464076478aece48e1e389 .work/ArmSmmu4K
# Xcode's extra components are not installed here: take upstream's own no-xcodebuild branch for the one-file firehose library
perl -pi -e 's/^if \[ "\$\(uname -s\)" = Linux \]; then/if true; then/' .work/UniXNU/scripts/build-firehose.sh; grep -q '^if true; then' .work/UniXNU/scripts/build-firehose.sh
grep -q idirafter .work/UniXNU/scripts/build-firehose.sh || perl -pi -e 's|-mkernel -nostdinc|-mkernel -nostdinc -idirafter "\$(xcrun --sdk iphoneos --show-sdk-path)/usr/include"|' .work/UniXNU/scripts/build-firehose.sh
step configure; python3 tools/ci_kernel.py configure
step host checks
for c in protocol hardware transport; do python3 scripts/check_usb_cdc_$c.py; done
python3 scripts/check_boot_mark_names.py; python3 scripts/check-tb710fu-power-host.py
clang++ -std=c++17 -Wall -Wextra -Werror tests/tb710fu_ucsi_test.cpp -o /tmp/ucsi-test && /tmp/ucsi-test
step submodules
git -C .work/UniXNU submodule update --init --depth 1 -- kits/XnuPrelink kits/VerifiedRoot drivers/VirtioMmioBlock drivers/RamBlock drivers/AppleKeyStoreState drivers/SoftwareAES drivers/GopFramebuffer drivers/Adreno740 drivers/AdrenoMetal kits/ArmSmmu4K kits/AdrenoFirmware kits/AdrenoPM4
rev=$(python3 -c 'import json; print(json.load(open("upstream.lock.json"))["xnu_prelink"]["commit"])')
P=.work/UniXNU/kits/XnuPrelink
[ -f "$(git -C $P rev-parse --git-dir)/shallow" ] && git -C $P fetch -q --unshallow origin main
git -C $P checkout -q "$rev"; git -C .work/UniXNU update-index --cacheinfo "160000,$rev,kits/XnuPrelink"
# Short paths here leave __TEXT small enough for a hole that no kernel booted on this tablet has used: always split it, as the server build does
python3 - <<'PYS'
import pathlib
f=pathlib.Path('.work/UniXNU/kits/XnuPrelink/fileset_layout.py'); t=f.read_text(); at="        needed = align(used, page_size)\n"; force="        return self.place_text_split()  # TB710FU tablet build\n"
assert t.count(at)==1
if force not in t: f.write_text(t.replace(at,at+force))
PYS
step native; python3 tools/ci_kernel.py native
step prelink; python3 tools/ci_kernel.py prelink
step extras
[ -f scripts/build-tb710fu-audio-hal.py ] && python3 scripts/build-tb710fu-audio-hal.py .work/artifacts/audio-hal arm64e-apple-macos15.0
python3 scripts/build-tb710fu-auth-compat.py .work/artifacts/auth-compat
step verify; work=$(cat .work/resolved-work.txt)
python3 .work/UniXNU/drivers/DarwinBoot/Test/test-kernel-parser.py "$work/kernel/kernel.macho" 2>&1 | tee .work/artifacts/loader-parser.log
python3 tools/verify/verify_kernel_l2.py --kernel "$work/kernel/kernel.macho" --archive "$work/tree/build/tb710fu-a750/libTb710fuA750.a" --report .work/artifacts/l2-gpu-verify.json
python3 tools/ci_kernel.py collect
shasum -a 256 .work/artifacts/kernel/kernel.macho
step DONE
