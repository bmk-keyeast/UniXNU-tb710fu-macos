#!/bin/bash
set -euo pipefail
out=${1:?provide an output directory}
mkdir -p "$out"
src=$(cd "$(dirname "$0")" && pwd)
flags=(-std=c++17 -fblocks -Wall -Wextra -Werror -O2 -arch arm64)
xcrun clang++ "${flags[@]}" "$src/main.cpp" -framework SystemConfiguration \
    -framework CoreFoundation -framework IOKit -framework CoreAudio -o "$out/tb710fu-audiomxd-guard"
if [[ ${2:-} == --test ]]; then
    xcrun clang++ "${flags[@]}" "$src/check.cpp" -framework CoreFoundation -framework IOKit \
        -framework CoreAudio -o "$out/idle-check"
    "$out/idle-check"
fi
