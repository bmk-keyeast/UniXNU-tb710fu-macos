#!/bin/bash
# The six TB710FU controls are now part of OPDTouchControl.
set -euo pipefail
suite="$(cd "$(dirname "$0")/../tb710fu-touch-suite/OPDTouchControl" && pwd)"
if [[ $# == 0 ]]; then
    out="$(mktemp -d "$HOME/Library/Caches/tb710fu-ui.XXXXXXXX")"
    # Remove only the cache created for this invocation. A caller-supplied
    # build directory below is never owned by this wrapper.
    cleanup() {
        [[ "$out" == "$HOME"/Library/Caches/tb710fu-ui.???????? && ! -L "$out" ]] || exit 1
        rm -rf "$out"
    }
    trap cleanup EXIT
    trap 'exit 1' HUP INT TERM
    bash "$suite/build_and_install.sh" "$out"
    bash "$suite/install.sh" "$out/OPDTouchControl.app"
    exit 0
else
    out="$1"
fi
exec bash "$suite/install.sh" "$out/OPDTouchControl.app"
