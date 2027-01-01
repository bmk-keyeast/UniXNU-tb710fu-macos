#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Emergency 1-second AuthorizationDB recovery script for TB710FU OPDUnlock.
#
# Usage (on tablet as root):
#   sudo bash restore_authdb.sh [--no-restart] [--keep-plugin] [--enable-autologin <user>]

set -euo pipefail

BACKUP_DIR="/Library/Application Support/org.unixnu.OPDUnlock/backup"
PLUGIN_DIR="/Library/Security/SecurityAgentPlugins"

NO_RESTART=0
KEEP_PLUGIN=0
AUTOLOGIN_USER=""

while [ "$#" -gt 0 ]; do
  case "$1" in
    --no-restart) NO_RESTART=1 ;;
    --keep-plugin) KEEP_PLUGIN=1 ;;
    --enable-autologin)
      shift
      if [ "$#" -eq 0 ] || [ -z "$1" ]; then
        echo "FAIL: --enable-autologin requires a username" >&2
        exit 2
      fi
      AUTOLOGIN_USER="$1"
      ;;
    -h|--help)
      sed -n '2,6p' "$0"
      exit 0
      ;;
    *)
      echo "Unknown option: $1" >&2
      exit 2
      ;;
  esac
  shift
done

if [ "$(id -u)" -ne 0 ]; then
  echo "FAIL: restore_authdb.sh must run as root (use sudo)" >&2
  exit 1
fi

START_MS=$(perl -MTime::HiRes=time -e 'printf "%.0f\n", time()*1000')

CONSOLE_BAK="$BACKUP_DIR/system.login.console.plist"
SCREENSAVER_BAK="$BACKUP_DIR/system.login.screensaver.plist"

if [ ! -f "$CONSOLE_BAK" ] || [ ! -f "$SCREENSAVER_BAK" ]; then
  echo "FAIL: missing AuthorizationDB backup files in $BACKUP_DIR" >&2
  exit 1
fi

normalize_plist_sha256() {
  local src="$1"
  local tmp
  tmp="$(mktemp /tmp/opd_authdb_norm.XXXXXX)"
  cp "$src" "$tmp"
  /usr/libexec/PlistBuddy -c "Delete :created" "$tmp" >/dev/null 2>&1 || true
  /usr/libexec/PlistBuddy -c "Delete :modified" "$tmp" >/dev/null 2>&1 || true
  /usr/bin/plutil -convert xml1 "$tmp"
  local sha
  sha="$(/usr/bin/shasum -a 256 "$tmp" | awk '{print $1}')"
  rm -f "$tmp"
  printf "%s" "$sha"
}

restore_one() {
  local right="$1"
  local bak="$2"
  local cur_tmp
  cur_tmp="$(mktemp /tmp/opd_authdb_cur.XXXXXX)"

  /usr/bin/security authorizationdb write "$right" < "$bak" >/dev/null 2>&1
  /usr/bin/security authorizationdb read "$right" > "$cur_tmp" 2>/dev/null

  local exp_sha got_sha
  exp_sha="$(normalize_plist_sha256 "$bak")"
  got_sha="$(normalize_plist_sha256 "$cur_tmp")"
  rm -f "$cur_tmp"

  if [ "$exp_sha" != "$got_sha" ]; then
    echo "FAIL: restored $right normalized SHA256 mismatch! expected=$exp_sha got=$got_sha" >&2
    exit 1
  fi
  echo "OK: restored $right (normalized SHA256=$got_sha)"
}

restore_one "system.login.console" "$CONSOLE_BAK"
restore_one "system.login.screensaver" "$SCREENSAVER_BAK"

if [ "$KEEP_PLUGIN" -eq 0 ]; then
  rm -rf "$PLUGIN_DIR/OPDUnlockPlugin.bundle" "$PLUGIN_DIR/OPDUnlockProbe.bundle"
  echo "OK: removed OPDUnlock*.bundle from $PLUGIN_DIR"
fi

if [ -n "$AUTOLOGIN_USER" ]; then
  /usr/bin/defaults write /Library/Preferences/com.apple.loginwindow autoLoginUser -string "$AUTOLOGIN_USER"
  echo "OK: re-enabled autoLoginUser=$AUTOLOGIN_USER"
fi

if [ "$NO_RESTART" -eq 0 ]; then
  /usr/bin/killall -9 SecurityAgent authorizationhosthelper 2>/dev/null || true
  /usr/bin/killall -HUP loginwindow 2>/dev/null || /usr/bin/killall -9 loginwindow 2>/dev/null || true
  echo "OK: signaled SecurityAgent & loginwindow restart"
fi

END_MS=$(perl -MTime::HiRes=time -e 'printf "%.0f\n", time()*1000')
ELAPSED_MS=$((END_MS - START_MS))
echo "PASS: restore_authdb.sh completed in ${ELAPSED_MS} ms"
