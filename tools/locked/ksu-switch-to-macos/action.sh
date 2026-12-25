#!/system/bin/sh
# KernelSU/Magisk Action: boot macOS (slot b) ONCE.  If macOS does not come up, or on the next restart from
# macOS, the bootloader returns to Android.  NOREBOOT=1 does everything except the reboot.
# IBootControl transaction codes: 1 getActiveBootSlot, 9 setActiveBootSlot(int).
S=android.hardware.boot.IBootControl/default
HERE=${0%/*}
[ "$(getprop ro.boot.slot_suffix)" = _a ] || { echo "Android is not running from slot a - nothing changed"; exit 1; }
active() { service call $S 1 | grep -o "00000000 0000000[01]" | tail -c 2; }
[ -n "$(active)" ] || { echo "boot control HAL not reachable - nothing changed"; exit 1; }
part=$(readlink -f /dev/block/by-name/boot_b)
num=${part##*[!0-9]}; disk=${part%"$num"}
ss=$(cat "/sys/block/${disk##*/}/queue/logical_block_size")
[ -n "$num" ] && [ -b "$disk" ] && [ -n "$ss" ] || { echo "cannot find boot_b's disk - nothing changed"; exit 1; }
echo "activating slot b (macOS), one attempt"
service call $S 9 i32 1 >/dev/null
if [ "$(active)" = 1 ] && sh "$HERE/gpt-retry.sh" "$disk" $((num - 1)) "$ss" /data/adb/tb710fu_gpt; then
	[ -n "$NOREBOOT" ] && { echo "ready (not rebooting)"; exit 0; }
	echo "rebooting"; sleep 1; reboot; exit 0
fi
service call $S 9 i32 0 >/dev/null
echo "failed: Android stays the active slot ($(active)), not rebooting"
exit 1
