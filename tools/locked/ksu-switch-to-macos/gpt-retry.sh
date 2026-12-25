#!/system/bin/sh
# Give slot b exactly ONE boot attempt: set the retry count of boot_b's GPT entry to 1 in both GPT copies.
# The boot HAL always sets 7 when it activates a slot.  Same edit as UniXNU-tb710fu/scripts/slot-b-retry.py.
# usage: gpt-retry.sh DISK ENTRY_INDEX(0-based) SECTOR_SIZE BACKUP_DIR
# Both copies are checked and saved first; each write is read back, and a failed one is undone.
# Exit 0: both copies now say 1.  Any other exit: nothing changed (or the saved copies were put back).
D=$1; I=$2; SS=$3; B=$4
die() { echo "gpt-retry: $*"; exit 1; }
u4() { od -An -v -tu4 -j "$2" -N 4 "$1" | tr -d ' \n'; }
u8() { od -An -v -tu8 -j "$2" -N 8 "$1" | tr -d ' \n'; }
hex() { od -An -v -tx1 -j "$2" -N "$3" "$1" | tr -d ' \n'; }
crc() { head -c "$2" "$1" | gzip -c | tail -c 8 | head -c 4 > "$3"; }     # gzip's trailer is the CRC-32, little-endian
put() { dd if="$2" of="$1" bs=1 seek="$3" conv=notrunc 2>/dev/null; }
rd() { dd if="$D" of="$3" bs="$SS" skip="$1" count="$2" 2>/dev/null; }
wr() { dd if="$1" of="$D" bs="$SS" seek="$2" conv=notrunc 2>/dev/null && sync; }

mkdir -p "$B" && rm -f "$B"/* || die "no backup folder"
prepare() {   # NAME LBA: read, check and patch one copy into $B
  h=$B/$1.header e=$B/$1.entries; rd "$2" 1 "$h"
  [ "$(hex "$h" 0 8)" = 4546492050415254 ] || die "$1: no GPT signature"
  size=$(u4 "$h" 12); [ "$size" -ge 92 ] && [ "$size" -le "$SS" ] || die "$1: header size $size"
  cp "$h" "$B/t"; head -c 4 /dev/zero > "$B/z"; put "$B/t" "$B/z" 16; crc "$B/t" "$size" "$B/c"
  [ "$(hex "$B/c" 0 4)" = "$(hex "$h" 16 4)" ] || die "$1: header CRC mismatch"
  [ "$(u8 "$h" 24)" = "$2" ] || die "$1: header is not for LBA $2"
  lba=$(u8 "$h" 72); n=$(u4 "$h" 80); es=$(u4 "$h" 84); len=$((n * es))
  [ "$len" -gt 0 ] && [ "$len" -le 1048576 ] && [ "$I" -lt "$n" ] || die "$1: odd entry table"
  rd "$lba" $(((len + SS - 1) / SS)) "$e"; crc "$e" "$len" "$B/c"
  [ "$(hex "$B/c" 0 4)" = "$(hex "$h" 88 4)" ] || die "$1: entry table CRC mismatch"
  # "boot_b" in UTF-16LE plus its terminator
  [ "$(hex "$e" $((I * es + 56)) 14)" = 62006f006f0074005f0062000000 ] || die "$1: entry $I is not boot_b"
  a=$(od -An -v -tu1 -j $((I * es + 54)) -N 1 "$e" | tr -d ' \n')
  [ $((a & 4)) = 4 ] || die "$1: boot_b is not the active slot"
  [ $((a & 192)) = 0 ] || die "$1: boot_b is marked successful or unbootable ($a)"
  cp "$e" "$e.new"; cp "$h" "$h.new"
  printf "\\$(printf %03o $(((a & ~56) | 8)))" > "$B/b"; put "$e.new" "$B/b" $((I * es + 54))
  crc "$e.new" "$len" "$B/c"; put "$h.new" "$B/c" 88
  put "$h.new" "$B/z" 16; crc "$h.new" "$size" "$B/c"; put "$h.new" "$B/c" 16
  eval "$1_lba=$2 $1_ents=$lba $1_n=$(((len + SS - 1) / SS))"
}
same() { rd "$1" "$2" "$B/v"; cmp -s "$B/v" "$3"; }
commit() {    # NAME HEADER_LBA ENTRIES_LBA ENTRY_SECTORS
  wr "$B/$1.entries.new" "$3"; wr "$B/$1.header.new" "$2"
  same "$3" "$4" "$B/$1.entries.new" && same "$2" 1 "$B/$1.header.new" && return 0
  wr "$B/$1.entries" "$3"; wr "$B/$1.header" "$2"
  same "$3" "$4" "$B/$1.entries" && same "$2" 1 "$B/$1.header" || echo "gpt-retry: RESTORE FAILED, saved copies are in $B"
  return 1
}
prepare primary 1
alt=$(u8 "$B/primary.header" 32)
prepare backup "$alt"
commit primary "$primary_lba" "$primary_ents" "$primary_n" || die "primary copy did not verify"
commit backup "$backup_lba" "$backup_ents" "$backup_n" || die "backup copy did not verify"
echo "boot_b: 1 attempt"
