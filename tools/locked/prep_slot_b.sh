#!/bin/bash
# Offline: CI payload -> vendor_boot_b -> testkey-signed slot-b set -> libavb gate.
# usage: prep_slot_b.sh PAYLOAD_RUN OUT_DIR   (PAYLOAD_IMG=path: use that payload.img, no download)
# Needs: PRIV (private dir with artifact.key, dump-20261223), CARRIER (boot.img), FW (framework
# scripts dir), OPENSSL, AVBVERIFY, a python3 on PATH. Writes OUT_DIR/slot-b and PREP-PASS.
set -euo pipefail
RUN=$1; OUT=$2
HERE="$(cd "$(dirname "$0")" && pwd)"; FORK="$(cd "$HERE/../.." && pwd)"; U="${SIGN_REPO:-$FORK/../UniXNU-tb710fu}"; REPO=${TB710FU_REPO:-bmk-keyeast/UniXNU-tb710fu-macos}
DUMP="${DUMP:-$PRIV/dump-20261223}"
rm -rf "$OUT"; mkdir -p "$OUT/dl" "$OUT/img"
if [ -n "${PAYLOAD_IMG:-}" ]; then
  mkdir -p "$OUT/payload" && cp "$PAYLOAD_IMG" "$OUT/payload/payload.img"
else
NAME=$(gh api repos/$REPO/actions/runs/$RUN/artifacts --jq '[.artifacts[]|select(.name|startswith("tb710fu-payload-"))][0].name')
gh run download "$RUN" -R "$REPO" -n "$NAME" -D "$OUT/dl"
"$OPENSSL" enc -d -aes-256-ctr -pbkdf2 -iter 200000 -pass "file:$PRIV/artifact.key" \
  -in "$OUT/dl/payload.tar.enc" -out "$OUT/dl/payload.tar"
mkdir -p "$OUT/payload" && tar --force-local -xf "$OUT/dl/payload.tar" -C "$OUT/payload"
rm -f "$OUT/dl/payload.tar"
fi
P=$(find "$OUT/payload" -name payload.img | head -1); test -f "$P"
echo "payload.img $(stat -c %s "$P") $(sha256sum "$P" | cut -c1-16)"
python - "$FW" "$DUMP/vendor_boot_a.img" "$P" "$OUT/img/vendor_boot.img" <<'PY'
import sys; sys.path.insert(0, sys.argv[1])
from pathlib import Path
from unixnu import vendor_boot as vb
vb.build(Path(sys.argv[2]), Path(sys.argv[3]), Path(sys.argv[4]), None, True)
PY
cp "$CARRIER" "$OUT/img/boot.img"
(cd "$U" && bash scripts/sign-images.sh "$DUMP" "$OUT/img")
mv "$OUT/img/slot-b" "$OUT/slot-b"
python "$HERE/verify_install.py" "$DUMP" "$OUT/slot-b" "$AVBVERIFY" "$HERE/testkey_rsa4096.avbpubkey" "$U/scripts/avb" | tee "$OUT/verify.txt"
grep -q 'VERIFY PASS' "$OUT/verify.txt"
(cd "$OUT/slot-b" && sha256sum -c SHA256SUMS)
rm -f "$OUT/dl/payload.tar"
date -u +%FT%TZ > "$OUT/PREP-PASS"; echo "SLOT B READY: $OUT/slot-b"
