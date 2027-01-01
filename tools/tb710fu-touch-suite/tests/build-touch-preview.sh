#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Build only. No installation, launch agent, special privileges or services.
set -euo pipefail
if [[ $# -lt 1 || $# -gt 2 || -z "$1" || "$1" == -* || ( $# -eq 2 && "$2" != --render ) ]]; then
    echo "Usage: bash $0 OUT_DIR [--render]" >&2
    exit 2
fi
root="$(cd "$(dirname "$0")/.." && pwd)"
mkdir -p "$1"
out="$(cd "$1" && pwd)"
if [[ -z "${DEVELOPER_DIR:-}" && -d /Applications/Xcode.app/Contents/Developer ]]; then
    export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
fi
sources=("$root/OPDLockLayout.swift" "$root/OPDLockFace.swift" "$root/OPDPinSurface.swift" \
    "$root/OPDPatternGeometry.swift" "$root/OPDUnlock/Plugin/OPDPatternGridView.swift" \
    "$root/OPDLockTrial.swift" "$root/tests/OPDTouchPreview.swift")
swift=(xcrun swiftc -parse-as-library -O -target arm64-apple-macosx26.0 \
    -sdk "$(xcrun --sdk macosx --show-sdk-path)" -warnings-as-errors)
"${swift[@]}" "${sources[@]}" -o "$out/OPDTouchPreview"
if [[ ${2:-} == --render ]]; then
    "${swift[@]}" -D TB_LOCK_RENDER "${sources[@]}" "$root/tests/render_lock.swift" -o "$out/render-lock"
    "$out/render-lock" "$out"
fi
cp "$root/LICENSE.OPPO" "$out/"
echo "Built $out/OPDTouchPreview"
