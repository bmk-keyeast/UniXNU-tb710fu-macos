#!/usr/bin/env bash
# Write a verified slot-b set from rooted Android (slot a), allow it ONE boot attempt, reboot into macOS.
# usage: flash_slot_b.sh $PRIV/slot-b-TAG/slot-b     (waits up to 15 minutes for Android over adb)
# Slot a is never written.  It reboots only when boot_b's attribute byte reads back as 0x0f
# (priority 3, active, one try, not successful), so a kernel that does not boot falls back to Android.
set -euo pipefail
. "$(dirname "$0")/env.sh"
SLOT=$1
[ -f "$SLOT/../PREP-PASS" ] || { echo "$SLOT has no PREP-PASS: build it with build_image.sh" >&2; exit 1; }
up() { [ "$("$ADB" get-state 2>/dev/null | tr -d '\r')" = device ] && [ "$("$ADB" shell getprop sys.boot_completed 2>/dev/null | tr -d '\r')" = 1 ]; }
for _ in $(seq 1 225); do up && break; sleep 4; done
up || { echo "Android not back"; exit 1; }
echo "Android $(date +%T) slot $("$ADB" shell getprop ro.boot.slot_suffix | tr -d '\r')"
bash "$FORK/tools/locked/write_slot_b.sh" "$ADB" "$SLOT" "$PRIV/dump-20261223" --write | tee "$SLOT/../write.log"
grep -q "SLOT B WRITTEN AND VERIFIED" "$SLOT/../write.log"
"$ADB" shell "su -c 'service call android.hardware.boot.IBootControl/default 9 i32 1 >/dev/null'"   # activate slot b
(cd "$PRIV" && "$PY" "$SIGN_REPO/scripts/slot-b-retry.py" --write 1)      # saves both GPT copies first
state=$(cd "$PRIV" && "$PY" "$SIGN_REPO/scripts/slot-b-retry.py" | tr -d '\r'); echo "$state"
want="boot_b: {'priority': 3, 'active': 1, 'retry': 1, 'successful': 0, 'unbootable': 0}"
case $state in *"$want"*) echo "reboot $(date +%T)"; "$ADB" reboot;; *) echo "unexpected slot state, NOT rebooting"; exit 1;; esac
