#!/usr/bin/env bash
# Write a verified locked-BL macOS slot b from rooted Android over adb, then read it back.
# usage: write_slot_b.sh ADB SLOT_DIR DUMP_DIR [--write]
#   SLOT_DIR: boot_b.img vendor_boot_b.img vbmeta_b.img (signed, verify_install.py PASS)
#   DUMP_DIR: slot-a dumps; dtbo/init_boot/pvmfw/vbmeta_system/recovery are copied from them
# Only *_b partitions are touched. No slot attribute is changed and nothing reboots.
set -euo pipefail
# Git Bash rewrites a leading-slash argument (the device path given to adb push) into a Windows path.
export MSYS_NO_PATHCONV=1
ADB=$1 SLOT=$2 DUMP=$3 MODE=${4:-check}
declare -A SRC=(
  [boot_b]="$SLOT/boot_b.img" [vendor_boot_b]="$SLOT/vendor_boot_b.img" [vbmeta_b]="$SLOT/vbmeta_b.img"
  [dtbo_b]="$DUMP/dtbo_a.img" [init_boot_b]="$DUMP/init_boot_a.img" [pvmfw_b]="$DUMP/pvmfw_a.img"
  [vbmeta_system_b]="$DUMP/vbmeta_system_a.img" [recovery_b]="$DUMP/recovery_a.img"
)
ORDER="dtbo_b init_boot_b pvmfw_b vbmeta_system_b recovery_b boot_b vendor_boot_b vbmeta_b"
sh_su() { "$ADB" shell "su -c '$1'" | tr -d '\r'; }
[ "$(sh_su 'getprop ro.boot.slot_suffix')" = "_a" ] || { echo "Android is not running from slot a" >&2; exit 1; }
for p in $ORDER; do
  f=${SRC[$p]}; [ -f "$f" ] || { echo "missing $f" >&2; exit 1; }
  size=$(stat -c %s "$f"); part=$(sh_su "blockdev --getsize64 /dev/block/by-name/$p")
  [ "$size" = "$part" ] || { echo "$p: image $size != partition $part" >&2; exit 1; }
  echo "ok   $p $size $(sha256sum "$f" | cut -c1-16)"
done
[ "$MODE" = --write ] || { echo "check only (pass --write to write)"; exit 0; }
"$ADB" shell "mkdir -p /data/local/tmp/slotb"
for p in $ORDER; do
  f=${SRC[$p]}; want=$(sha256sum "$f" | cut -c1-64)
  "$ADB" push "$f" "/data/local/tmp/slotb/$p.img" >/dev/null
  [ "$(sh_su "sha256sum /data/local/tmp/slotb/$p.img" | cut -c1-64)" = "$want" ] || { echo "$p: push corrupted" >&2; exit 1; }
  sh_su "dd if=/data/local/tmp/slotb/$p.img of=/dev/block/by-name/$p bs=1048576 conv=fsync 2>/dev/null; sync"
  got=$(sh_su "sha256sum /dev/block/by-name/$p" | cut -c1-64)
  [ "$got" = "$want" ] || { echo "$p: READBACK MISMATCH" >&2; exit 1; }
  sh_su "rm /data/local/tmp/slotb/$p.img"
  echo "wrote $p, readback $got"
done
"$ADB" shell "rmdir /data/local/tmp/slotb" || true
echo "SLOT B WRITTEN AND VERIFIED (slot attributes unchanged, no reboot)"
