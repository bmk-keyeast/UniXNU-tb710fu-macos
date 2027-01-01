#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
out="$PWD/out"
app="$out/WiFiRegion.app"
mkdir -p "$out/tmp" "$out/cache" "$app/Contents/MacOS" "$app/Contents/Resources"
export TMPDIR="$out/tmp/" CLANG_MODULE_CACHE_PATH="$out/cache" SWIFT_MODULECACHE_PATH="$out/cache" COPYFILE_DISABLE=1
flags=(-O -target arm64-apple-macos14.0 -parse-as-library -warnings-as-errors
       -sdk "$(xcrun --sdk macosx --show-sdk-path)" -module-cache-path "$out/cache")
plugins="$(xcrun --sdk macosx --show-sdk-platform-path)/Developer/usr/lib/swift/host/plugins"
if [[ -f "$plugins/libSwiftUIMacros.dylib" ]]; then flags+=(-plugin-path "$plugins"); fi
xcrun swiftc "${flags[@]}" Radio.swift Tests.swift -o "$out/check"
"$out/check"
plutil -lint Info.plist
cp Info.plist "$app/Contents/"
xcrun swiftc "${flags[@]}" Radio.swift RegionApp.swift -o "$app/Contents/MacOS/WiFiRegion"
xcrun swiftc "${flags[@]}" Icon.swift -o "$out/draw"
"$out/draw" "$out/WiFiRegion.iconset"
iconutil -c icns "$out/WiFiRegion.iconset" -o "$app/Contents/Resources/WiFiRegion.icns"
codesign -f -s - --timestamp=none --options runtime "$app"
codesign --verify --strict --verbose=2 "$app"
ditto -c -k --keepParent --norsrc --noextattr --noqtn "$app" "$out/WiFiRegion.zip"
shasum -a 256 "$out/WiFiRegion.zip" "$app/Contents/MacOS/WiFiRegion"
if [[ ${1:-} == --render ]]; then
    xcrun swiftc "${flags[@]}" -D REGION_RENDER Radio.swift RegionApp.swift Render.swift -o "$out/render"
    "$out/render"
fi
