#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Render the board's SwiftUI root without system integration.
set -euo pipefail
[[ $# -eq 1 && -n "$1" && "$1" != -* && ! -e "$1" ]] || { echo "Pass a fresh output directory" >&2; exit 2; }
tests="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$tests/.." && pwd)"
mkdir "$1"
out="$(cd "$1" && pwd)"
if [[ -z "${DEVELOPER_DIR:-}" && -d /Applications/Xcode.app/Contents/Developer ]]; then
    export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
fi
swift=(xcrun swiftc -parse-as-library -D TB_OPD_RENDER -O -target arm64-apple-macosx26.0 -warnings-as-errors
       -sdk "$(xcrun --sdk macosx --show-sdk-path)")
"${swift[@]}" "$root/OPDLockLayout.swift" "$root/OPDLockFace.swift" \
    "$root/OPDPinSurface.swift" "$root/OPDPatternGeometry.swift" \
    "$root/OPDUnlock/Plugin/OPDPatternGridView.swift" \
    "$root/OPDUnlock/Plugin/OPDPinPadView.swift" "$tests/render_opd_root.swift" -o "$out/render-opd-root"
cp "$root/LICENSE.OPPO" "$out/"
"$out/render-opd-root" "$out"
