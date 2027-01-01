#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Install OPDUnlockPlugin.bundle, opd-unlockd, opd-unlock-ctl and restore_authdb.sh
# on TB710FU macOS. Preserves stock AuthorizationDB until the user configures a PIN
# or pattern in OPDTouchControl ("电源与系统 → 触控锁屏") or via opd-unlock-ctl.
#
# Usage (on tablet as root):
#   sudo bash install.sh [built_opd_unlock_dir] [--allow-without-no-lc]

set -euo pipefail

SRC_DIR=""
ALLOW_NO_LC=0
for arg in "$@"; do
  case "$arg" in
    --allow-without-no-lc) ALLOW_NO_LC=1 ;;
    -h|--help)
      sed -n '2,9p' "$0"
      exit 0
      ;;
    *)
      if [ -z "$SRC_DIR" ]; then
        SRC_DIR="$arg"
      else
        echo "FAIL: unexpected argument: $arg" >&2
        exit 2
      fi
      ;;
  esac
done

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
[ -z "$SRC_DIR" ] && SRC_DIR="$SCRIPT_DIR"
SRC_DIR="$(cd "$SRC_DIR" && pwd)"

if [ "$(id -u)" -ne 0 ]; then
  echo "FAIL: install.sh must run as root (use sudo)" >&2
  exit 1
fi

BUNDLE_SRC="$SRC_DIR/OPDUnlockPlugin.bundle"
DAEMON_SRC="$SRC_DIR/opd-unlockd"
CTL_SRC="$SRC_DIR/opd-unlock-ctl"
PLIST_SRC="$SRC_DIR/org.unixnu.opd-unlockd.plist"
RESTORE_SRC="$SRC_DIR/restore_authdb.sh"

for req in "$BUNDLE_SRC" "$DAEMON_SRC" "$CTL_SRC" "$PLIST_SRC" "$RESTORE_SRC"; do
  if [ ! -e "$req" ]; then
    echo "FAIL: missing required artifact: $req" >&2
    exit 1
  fi
done

echo "==> [1/5] Verifying signatures and plists..."
plutil -lint "$BUNDLE_SRC/Contents/Info.plist" >/dev/null
plutil -lint "$PLIST_SRC" >/dev/null
codesign --verify --deep --strict "$BUNDLE_SRC"
codesign --verify --strict "$DAEMON_SRC"
codesign --verify --strict "$CTL_SRC"

# Ad-hoc signed SecurityAgentPlugins require the board's no-lc=1 boot-arg
# (0021-tb710fu-adhoc-library-validation.patch) so SecurityAgentHelper-arm64 can load them.
if codesign -dv "$BUNDLE_SRC" 2>&1 | grep -q 'Signature=adhoc'; then
  bootargs="$(sysctl -n kern.bootargs 2>/dev/null || true)"
  if ! printf ' %s ' "$bootargs" | grep -q ' no-lc=1 '; then
    if [ "$ALLOW_NO_LC" -eq 0 ]; then
      echo "FAIL: OPDUnlockPlugin.bundle is ad-hoc signed but kern.bootargs lacks no-lc=1" >&2
      echo "      Refusing to install a plugin that SecurityAgentHelper cannot load." >&2
      exit 1
    fi
    echo "WARN: proceeding without no-lc=1 (--allow-without-no-lc)" >&2
  fi
fi

BASE_DIR="/Library/Application Support/org.unixnu.OPDUnlock"
PLUGIN_DST="/Library/Security/SecurityAgentPlugins/OPDUnlockPlugin.bundle"
CTL_DST="/usr/local/bin/opd-unlock-ctl"
PLIST_DST="/Library/LaunchDaemons/org.unixnu.opd-unlockd.plist"

echo "==> [2/5] Installing binaries and plugin bundle..."
mkdir -p "$BASE_DIR" /usr/local/bin /Library/Security/SecurityAgentPlugins
chmod 0700 "$BASE_DIR"
chown root:wheel "$BASE_DIR"

rm -rf "${PLUGIN_DST}.new"
ditto "$BUNDLE_SRC" "${PLUGIN_DST}.new"
chown -R root:wheel "${PLUGIN_DST}.new"
chmod -R 755 "${PLUGIN_DST}.new"
codesign --verify --deep --strict "${PLUGIN_DST}.new"
rm -rf "$PLUGIN_DST"
mv "${PLUGIN_DST}.new" "$PLUGIN_DST"

install -o root -g wheel -m 0755 "$CTL_SRC" "${CTL_DST}.new"
mv -f "${CTL_DST}.new" "$CTL_DST"

install -o root -g wheel -m 0700 "$RESTORE_SRC" "$BASE_DIR/restore_authdb.sh.new"
mv -f "$BASE_DIR/restore_authdb.sh.new" "$BASE_DIR/restore_authdb.sh"

install -o root -g wheel -m 0700 "$DAEMON_SRC" "$BASE_DIR/opd-unlockd.new"
mv -f "$BASE_DIR/opd-unlockd.new" "$BASE_DIR/opd-unlockd"

install -o root -g wheel -m 0644 "$PLIST_SRC" "$PLIST_DST"

echo "==> [3/5] Ensuring stock AuthorizationDB backup..."
"$CTL_DST" backup-authdb

echo "==> [4/5] Starting LaunchDaemon org.unixnu.opd-unlockd..."
launchctl enable system/org.unixnu.opd-unlockd 2>/dev/null || true
if launchctl print system/org.unixnu.opd-unlockd >/dev/null 2>&1; then
  launchctl kickstart -k system/org.unixnu.opd-unlockd
else
  launchctl bootstrap system "$PLIST_DST"
fi

ready=0
for _ in $(seq 1 25); do
  if pgrep -x opd-unlockd >/dev/null 2>&1 && [ -S /var/run/org.unixnu.opdunlock.sock ]; then
    ready=1
    break
  fi
  sleep 0.2
done
if [ "$ready" -ne 1 ]; then
  echo "FAIL: opd-unlockd did not become ready on /var/run/org.unixnu.opdunlock.sock" >&2
  exit 1
fi

echo "==> [5/5] Verifying installed service status..."
"$CTL_DST" status
echo "PASS: OPDUnlock installed (stock login preserved until PIN/Pattern is enabled)"
echo "      Recovery: sudo bash \"$BASE_DIR/restore_authdb.sh\""
