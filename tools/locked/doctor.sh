#!/usr/bin/env bash
# Report what the image tools still need.  Exit 1 when a tool is missing; missing private files and an
# absent tablet are only reported.
. "$(dirname "$0")/env.sh"
bad=0; ok() { echo "ok      $1"; }; no() { echo "MISSING $1"; bad=1; }
for c in "$ADB" "$OPENSSL" "$PY" gh sha256sum; do command -v "$c" >/dev/null && ok "$c" || no "$c"; done
[ "$(stat -c %s "$FORK/tools/locked/env.sh" 2>/dev/null)" -gt 0 ] 2>/dev/null && ok "GNU stat" || no "GNU stat (coreutils)"
[ -x "$AVBVERIFY" ] && ok "avbverify" || no "avbverify: $AVBVERIFY"
[ -f "$UNIXNU/scripts/seal-source-crypto-kernel.py" ] && ok "UniXNU framework" || no "UniXNU framework: $UNIXNU"
$PY "$SIGN_REPO/scripts/slot-b-retry.py" --selftest >/dev/null 2>&1 && ok "GPT retry tool selftest" || no "GPT retry tool: $SIGN_REPO"
$PY -I - <<'PY' && ok "python modules" || no "python modules: pip install -r tools/locked/requirements.txt"
import keystone, capstone
code, _ = keystone.Ks(keystone.KS_ARCH_ARM64, keystone.KS_MODE_LITTLE_ENDIAN).asm('nop; b #0x1000', 0)
assert bytes(code) == bytes.fromhex('1f2003d5ff030014'), bytes(code).hex()
PY
for f in dump-20261223/vbmeta_a.img payload-6g-hw/payload.img tools/carrier-bands/boot-carrier.img slot-b-6g-gpu-auto/slot-b/boot_b.img; do
  [ -f "$PRIV/$f" ] && ok "private $f" || echo "absent  private $f (see HANDOFF.md)"; done
"$ADB" get-state >/dev/null 2>&1 && ok "tablet over adb" || echo "absent  tablet over adb"
exit $bad
