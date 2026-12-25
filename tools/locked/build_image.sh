#!/usr/bin/env bash
# Prelinked kernel -> patched, sealed, packed and verified slot-b set.  Writes nothing to the tablet.
# usage: build_image.sh KERNEL TAG [BASE_PAYLOAD]
#   KERNEL        kernel.macho of a macos-kernel.yml prelink run, or RUN:<run id> to download it
#   TAG           output is $PRIV/slot-b-TAG (and $PRIV/payload-TAG)
#   BASE_PAYLOAD  payload.img whose other files are kept (default $PRIV/payload-6g-hw/payload.img)
#   EXTRA_ARGS    kernel arguments that do not fit the 1023-byte command line
set -euo pipefail
. "$(dirname "$0")/env.sh"
KERNEL=$1 TAG=$2 BASE=${3:-$PRIV/payload-6g-hw/payload.img}
EXTRA_ARGS=${EXTRA_ARGS:-wifi=5 bt=4 tb710fu-cdc=1 audio=4 tb710fu-als=1}
W=$WORK/$TAG; mkdir -p "$W"
case $KERNEL in RUN:*)
  run=${KERNEL#RUN:}; rm -rf "$W/art"
  gh run download "$run" -R bmk-keyeast/UniXNU-tb710fu-macos -n "tb710fu-prelink-$run" -D "$W/art"
  mv "$W/art/kernel/kernel.macho" "$W/kernel.raw"; rm -rf "$W/art";;
*) cp "$KERNEL" "$W/kernel.raw";; esac
cd "$W"
$PY -I "$DIAG/mksyms.py" kernel.raw kernel.syms
$PY -I "$DIAG/probe_fileset.py" kernel.raw kernel.s12 --no-reset | tail -1
$PY -I "$DIAG/probe_klog.py" kernel.s12 kernel.out --syms kernel.syms --extra-args "$EXTRA_ARGS" | tail -3
rm kernel.s12
(cd "$UNIXNU/scripts" && UNIXNU_XNU_ARCH=arm64e $PY seal-source-crypto-kernel.py "$W/kernel.out" --kernel-args "serial=3" >/dev/null)
$PY -I - kernel.out kernel.lz "$FORK/tools/ci_payload.py" <<'PY'
import sys, lzma, struct, importlib.util
k = open(sys.argv[1], 'rb').read(); CAP = 26178560
for pr in (4, 5, 6, 9 | lzma.PRESET_EXTREME):
    p = bytearray(lzma.compress(k, format=lzma.FORMAT_ALONE, preset=pr)); struct.pack_into('<Q', p, 5, len(k))
    if len(p) <= CAP: break
open(sys.argv[2], 'wb').write(p)
spec = importlib.util.spec_from_file_location('cp', sys.argv[3]); cp = importlib.util.module_from_spec(spec); spec.loader.exec_module(cp)
assert cp.unpack_kernel(bytes(p)) == k; print('lz', len(p), 'roundtrip OK')
PY
mkdir -p "$PRIV/payload-$TAG"
MSYS2_ARG_CONV_EXCL=/EFI $PY -I "$DIAG/fat_replace.py" "$BASE" "$PRIV/payload-$TAG/payload.img" /EFI/UniXNU/Payloads/kernel.macho kernel.lz
$PY -I "$DIAG/fat_check.py" "$PRIV/payload-$TAG/payload.img" | tail -1 | grep "FAT CHECK PASS"
PAYLOAD_IMG="$PRIV/payload-$TAG/payload.img" bash "$FORK/tools/locked/prep_slot_b.sh" local "$PRIV/slot-b-$TAG" > "$PRIV/prep-$TAG.log" 2>&1 ||
  { tail -20 "$PRIV/prep-$TAG.log" >&2; exit 1; }
grep "VERIFY PASS" "$PRIV/prep-$TAG.log"; grep "SLOT B READY" "$PRIV/prep-$TAG.log"
