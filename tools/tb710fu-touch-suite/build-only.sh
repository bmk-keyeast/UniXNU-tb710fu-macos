#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Build and test on Apple Silicon. Never forward deployment options.
set -euo pipefail

usage() {
    echo "Usage: bash $0 OUT_DIR [--with-rime] [--render]" >&2
    exit 2
}
[ "$#" -gt 0 ] && [ -n "$1" ] && [[ "$1" != -* ]] || usage
root="$(cd "$(dirname "$0")" && pwd)"
out="$1"
shift
rime=0
render=0
for flag in "$@"; do
    case "$flag" in
        --with-rime) rime=1 ;;
        --render) render=1 ;;
        *) usage ;;
    esac
done
if [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ]; then
    echo "Build requires macOS on Apple Silicon" >&2
    exit 1
fi
unset SDKROOT
if [ -d /Applications/Xcode.app/Contents/Developer ]; then
    export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
fi
export OPD_CODESIGN_ID="${OPD_CODESIGN_ID:--}"
if [ "$rime" -eq 1 ]; then
    export RIME_PREFIX="${RIME_PREFIX:-$(brew --prefix librime 2>/dev/null || echo /opt/homebrew/opt/librime)}"
    test -s "$RIME_PREFIX/include/rime_api.h" || { echo "Check RIME_PREFIX" >&2; exit 1; }
fi
mkdir -p "$out"
out="$(cd "$out" && pwd)"
tests="$out/tests"
mkdir -p "$tests"
cp "$root/LICENSE.OPPO" "$out/"
ui="$root/OPDTouchControl"
repo="$(cd "$root/../.." && pwd)"
xcrun clang++ -std=c++17 -Wall -Wextra -Werror "$repo/tests/tb710fu_motion_test.cpp" -o "$tests/motion"
"$tests/motion"
xcrun clang++ -std=c++17 -Wall -Wextra -Werror "$root/tests/tap_contact.cpp" -o "$tests/tap-contact"
"$tests/tap-contact"
xcrun clang++ -std=c++17 -Wall -Wextra -Werror "$root/tests/pen_tip.cpp" -o "$tests/pen-tip"
"$tests/pen-tip"
xcrun clang++ -std=c++17 -Wall -Wextra -Werror -I"$root/OPDUnlock" \
    "$root/tests/unlock_core_test.cpp" -o "$tests/unlock-core"
"$tests/unlock-core"
xcrun clang++ -std=c++17 -Wall -Wextra -Werror "$root/tests/unlock_presentation.cpp" -o "$tests/unlock-presentation"
"$tests/unlock-presentation"
xcrun clang++ -arch arm64 -mmacosx-version-min=26.0 -std=c++17 -fobjc-arc -Wall -Wextra -Werror -O2 \
    -I"$repo/package/Tb710fuInput" -I"$root/OPDUnlock" "$root/tests/hid_control_host.mm" \
    -framework Cocoa -framework IOKit -framework Carbon -framework ApplicationServices \
    -o "$tests/hid-control"
"$tests/hid-control"
xcrun clang++ -arch arm64 -mmacosx-version-min=26.0 -std=c++17 -fobjc-arc -Wall -Wextra -Werror -O2 \
    -I"$repo/package/Tb710fuInput" -I"$root/OPDUnlock" "$root/tests/preferences_host.mm" \
    -framework Cocoa -framework IOKit -framework Carbon -framework ApplicationServices \
    -o "$tests/preferences-host"
"$tests/preferences-host"
kbd="$ui/Keyboard"
swift=(xcrun swiftc -target arm64-apple-macos26.0 -parse-as-library -O)
"${swift[@]}" -warnings-as-errors "$root/OPDPatternGeometry.swift" "$root/tests/pattern_geometry.swift" \
    -o "$tests/pattern-geometry"
"$tests/pattern-geometry"
"${swift[@]}" -warnings-as-errors "$root/OPDLockLayout.swift" "$root/tests/lock_layout.swift" \
    -o "$tests/lock-layout"
"$tests/lock-layout"
"${swift[@]}" -warnings-as-errors -framework AppKit -framework QuartzCore \
    "$ui/TBRotationTransition.swift" "$root/tests/rotation_transition.swift" -o "$tests/rotation-transition"
"$tests/rotation-transition"
xcrun clang -Wall -Wextra -Werror -std=c11 "$root/tests/display_policy.c" -o "$tests/display_policy"
"$tests/display_policy"
xcrun clang++ -std=c++17 -fobjc-arc -O2 -Wall -Wextra -Werror -framework Foundation "$root/tests/tb710fu_telemetry.mm" -o "$tests/tb710fu_telemetry"
"$tests/tb710fu_telemetry"
xcrun clang++ -std=c++17 -fobjc-arc -O2 -Wall -Wextra -Werror -I"$repo/package/Tb710fuInput" \
    -framework IOKit -framework Cocoa -framework QuartzCore "$root/tests/telemetry_sampler.mm" \
    "$ui/OPDTelemetryBridge.mm" -o "$tests/sampler"
"$tests/sampler"
"${swift[@]}" "$ui/OPDInteractionCore.swift" "$root/tests/interaction_core_swift_test.swift" -o "$tests/interaction"
"$tests/interaction"
"${swift[@]}" "$kbd/OPDKeyboardEngine.swift" "$root/tests/kbd_engine_swift_test.swift" -o "$tests/keyboard"
"$tests/keyboard"

# Append the host fixtures so the test can exercise private queue state.
# The stand-in output nodes are scoped to this executable.
cat "$kbd/OPDQuickTypeEngine.swift" "$root/tests/key_audio_idle.swift" > "$tests/key-audio.swift"
"${swift[@]}" -framework AppKit -framework AVFoundation "$tests/key-audio.swift" -o "$tests/key-audio"
"$tests/key-audio"

"${swift[@]}" -warnings-as-errors -framework ServiceManagement -framework Combine \
    "$ui/OPDAudioIdleService.swift" "$root/tests/audio_idle_service.swift" -o "$tests/audio-idle-service"
"$tests/audio-idle-service"
xcrun clang++ -std=c++17 -Wall -Wextra -Werror "$repo/tests/tb710fu_audio_session.cpp" -o "$tests/idle-session"
"$tests/idle-session"
bash "$repo/tools/tb710fu-audio-idle/build.sh" "$tests/idle" --test

"${swift[@]}" -warnings-as-errors -framework CoreAudio "$ui/TB710FUAudio.swift" \
    "$root/tests/audio_settings.swift" -o "$tests/audio-settings"
"$tests/audio-settings"
"${swift[@]}" -framework CoreBluetooth -framework Combine "$ui/TBPenBattery.swift" \
    "$root/tests/pen_battery.swift" -o "$tests/pen-battery"
"$tests/pen-battery"

xcrun clang++ -std=c++17 -fobjc-arc -Wall -Wextra -Werror -O2 \
    "$root/tests/pen_session.mm" -framework ApplicationServices -framework AppKit \
    -framework CoreGraphics -framework IOKit -framework Foundation -o "$tests/pen-session"
"$tests/pen-session"

for tool in opd-display-scale opd-display-rotate; do
    xcrun clang -arch arm64 -mmacosx-version-min=26.0 -fobjc-arc -O2 \
        -framework Cocoa -framework CoreGraphics "$root/$tool.m" -o "$out/$tool"
    codesign --force --sign "$OPD_CODESIGN_ID" "$out/$tool"
    codesign --verify --strict "$out/$tool"
done
verify_bundle() {
    plutil -lint "$1/Contents/Info.plist"
    codesign --verify --strict "$1"
}
bash "$ui/build_and_install.sh" "$out/OPDTouchControl"
app="$out/OPDTouchControl/OPDTouchControl.app"
verify_bundle "$app/Contents/PlugIns/OPDTouchControlWidget.appex"
codesign --verify --strict "$app/Contents/MacOS/tb710fu-audiomxd-guard"
verify_bundle "$app"
(cd "$tests" && bash "$root/tests/control_install_test.sh" "$app")
plutil -extract NSBluetoothAlwaysUsageDescription raw "$app/Contents/Info.plist" >/dev/null
bash "$root/OPDUnlock/build_and_install.sh" "$out/OPDUnlock"
verify_bundle "$out/OPDUnlock/OPDUnlockPlugin.bundle"
codesign --verify --strict "$out/OPDUnlock/opd-unlock-ctl"
codesign --verify --strict "$out/OPDUnlock/opd-unlockd"

if [ "$rime" -eq 1 ]; then
    bash "$root/OPDInputMethod/build_and_install.sh" "$out/OPDInputMethod"
    im="$out/OPDInputMethod/OPDInputMethod.app"
    verify_bundle "$im"
    bash "$root/OPDInputMethod/build-user-tools.sh" "$out/OPDInputMethod"
    (cd "$tests" && bash "$root/tests/ime_user_test.sh")
    test -s "$im/Contents/SharedSupport/rime_ice.schema.yaml"
    # Resolve the packaged dylibs exactly as the signed app would, without
    # adding the host tester to the bundle or writing to the user's Rime data.
    mkdir -p "$tests/rime/MacOS"
    ln -sfn "$im/Contents/Frameworks" "$tests/rime/Frameworks"
    libs=("$im/Contents/Frameworks"/librime.*dylib)
    [ -f "${libs[0]}" ] || { echo "No bundled librime" >&2; exit 1; }
    min_ver=$(plutil -extract LSMinimumSystemVersion raw "$im/Contents/Info.plist")
    xcrun clang++ -std=c++17 -fobjc-arc -O2 -mmacosx-version-min="$min_ver" \
        -I"$RIME_PREFIX/include" "$root/tests/kbd_rime_host_test.mm" \
        "$out/OPDInputMethod/OPDRimeBridge.o" -framework Foundation \
        "${libs[0]}" -o "$tests/rime/MacOS/kbd_rime_host_test"
    scratch="$(mktemp -d "$tests/rime/user.XXXXXXXX")"
    trap 'rm -rf "$scratch"' EXIT
    "$tests/rime/MacOS/kbd_rime_host_test" "$im/Contents/SharedSupport" "$scratch"
fi
if [ "$render" -eq 1 ]; then
    mkdir -p "$tests/render"
    "${swift[@]}" -warnings-as-errors -framework AppKit -framework SwiftUI \
        "$ui/OPDInteractionCore.swift" "$ui/TBPenHUD.swift" "$root/tests/pen_hud.swift" -o "$tests/pen-hud"
    pen_png="$app/Contents/Resources/TabPenPro.png"
    cmp "$ui/Resources/TabPenPro.png" "$pen_png"
    "$tests/pen-hud" "$tests/render" "$pen_png"
    "${swift[@]}" -warnings-as-errors -framework AppKit -framework SwiftUI -framework CoreAudio \
        -framework ServiceManagement "$ui/OPDAudioIdleService.swift" \
        "$ui/TB710FUAudio.swift" "$ui/TB710FUAudioView.swift" "$root/tests/audio_view.swift" -o "$tests/audio-view"
    "$tests/audio-view" "$tests/render"
    "${swift[@]}" -D OPD_KEYBOARD_RENDER_TEST \
        -framework AppKit -framework QuartzCore -framework AVFoundation -framework CoreText \
        "$kbd"/OPD{KeyboardEngine,KeyboardIPC,KeyboardLayout,QuickTypeEngine,TopBarView,MultiTouchKeyView}.swift \
        "$root/tests/kbd_ui_render_test.swift" -o "$tests/render_keyboard"
    "$tests/render_keyboard" "$tests/render"
fi
echo "PASS: TB710FU build and selected tests in $out"
