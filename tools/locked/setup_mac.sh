#!/usr/bin/env bash
# One-time setup on a Mac (Apple silicon or Intel) with Homebrew: tools, companion repositories, the
# offline AVB verifier.  Safe to run again.  usage: setup_mac.sh   (works with macOS's own bash 3.2)
set -euo pipefail
xcode-select -p >/dev/null 2>&1 || { echo "Xcode command line tools are missing: run  xcode-select --install  first" >&2; exit 1; }
command -v brew >/dev/null || eval "$(/opt/homebrew/bin/brew shellenv)"      # not on PATH in a fresh shell
FORK=$(cd "$(dirname "$0")/../.." && pwd); ROOT=$(dirname "$FORK"); T=$ROOT/tb710fu-tools; mkdir -p "$T"
for p in bash coreutils gnu-tar gh cmake; do brew list --formula "$p" >/dev/null 2>&1 || brew install -q "$p"; done
command -v adb >/dev/null || brew install -q --cask android-platform-tools
[ -d "$ROOT/UniXNU-tb710fu" ] || git clone -q https://github.com/bmk-keyeast/UniXNU-tb710fu.git "$ROOT/UniXNU-tb710fu"
[ -d "$ROOT/UniXNU" ] || git clone -q --filter=blob:none https://github.com/UniXNU/UniXNU.git "$ROOT/UniXNU"
git -C "$ROOT/UniXNU" checkout -q 0c1bac3d51a3009dca1708b15a5198f4b43d057a
[ -d "$ROOT/tb710fu-venv" ] || python3 -m venv "$ROOT/tb710fu-venv"
"$ROOT/tb710fu-venv/bin/pip" install -q -r "$FORK/tools/locked/requirements.txt"
if [ ! -x "$T/avbverify" ]; then       # same source as .github/workflows/locked-avbverify.yml
  mkdir -p "$T/avb/libavb"
  curl -fsSL "https://android.googlesource.com/platform/external/avb/+archive/refs/tags/android-15.0.0_r1/libavb.tar.gz" | tar -xz -C "$T/avb/libavb"
  (cd "$T" && cc -O2 -w -DAVB_COMPILATION -Iavb -Iavb/libavb -Iavb/libavb/sha -o avbverify "$FORK/tools/locked/avbverify.c" avb/libavb/*.c avb/libavb/sha/*.c)
fi
"$(brew --prefix)/bin/bash" "$FORK/tools/locked/doctor.sh"
