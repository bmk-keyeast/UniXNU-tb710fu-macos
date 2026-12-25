# Shared settings for the locked-bootloader image tools; source it from bash 4+.
# Every path can be overridden from the environment. Defaults expect these folders side by side:
#   UniXNU-tb710fu-macos/  this repository          UniXNU-tb710fu/  signing + GPT retry tools
#   UniXNU/                framework at 0c1bac3     tb710fu-macos-private/  never published
if [ "${BASH_VERSINFO[0]}" -lt 4 ]; then echo "bash 4+ needed (macOS: brew install bash, then run with it)" >&2; exit 1; fi
FORK=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd); ROOT=$(dirname "$FORK")
if [ "$(uname)" = Darwin ]; then       # GNU stat, sha256sum, tar as the scripts expect
  for p in coreutils gnu-tar; do PATH="$(brew --prefix)/opt/$p/libexec/gnubin:$PATH"; done
fi
[ -d "$ROOT/tb710fu-venv/bin" ] && PATH="$ROOT/tb710fu-venv/bin:$PATH"
: "${PRIV:=$ROOT/tb710fu-macos-private}" "${SIGN_REPO:=$ROOT/UniXNU-tb710fu}" "${UNIXNU:=$ROOT/UniXNU}"
: "${TB710FU_REPO:=bmk-keyeast/UniXNU-tb710fu-macos}" "${DUMP:=$PRIV/dump-20261223}"
: "${ADB:=adb}" "${OPENSSL:=openssl}" "${PY:=python3}" "${WORK:=$ROOT/tb710fu-work}"
: "${CARRIER:=$PRIV/tools/carrier-bands/boot-carrier.img}" "${FW:=$UNIXNU/scripts}"
: "${AVBVERIFY:=$ROOT/tb710fu-tools/avbverify}"
DIAG=$FORK/tools/locked/diag
export TB710FU_REPO DUMP PATH PRIV SIGN_REPO UNIXNU ADB OPENSSL PY WORK CARRIER FW AVBVERIFY
