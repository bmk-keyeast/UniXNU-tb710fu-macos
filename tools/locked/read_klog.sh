#!/usr/bin/env bash
# Save the kernel log the last macOS boot left in the unixnu partition (needs log=1 and probe_klog.py).
# usage: read_klog.sh OUTDIR     with the tablet in Android
set -euo pipefail
. "$(dirname "$0")/env.sh"
OUT=$1; mkdir -p "$OUT"
sh_su() { "$ADB" shell "su -c '$1'" | tr -d '\r'; }
# The log kept in RAM up to the last instruction before a reset, panics included (CdcKernelTap.c). Only the first Android boot after macOS has it.
"$ADB" exec-out "su -c 'cat /sys/fs/pstore/console-ramoops* 2>/dev/null'" > "$OUT/last-reset.txt"; echo "saved $OUT/last-reset.txt $(wc -c < "$OUT/last-reset.txt") bytes"
DEV=$(sh_su 'readlink -f /dev/block/by-name/unixnu'); FIRST=$(( $(sh_su "blockdev --getsize64 $DEV") / 4096 - 8192 ))
"$ADB" exec-out "su -c 'dd if=$DEV bs=4096 skip=$FIRST count=33 2>/dev/null'" > "$OUT/all.bin"
$PY -I - "$OUT" <<'PY'
import re, struct, sys
o = sys.argv[1]; d = open(o + '/all.bin', 'rb').read(); h, raw = d[:4096], d[4096:]
i = h.find(struct.pack('<i', 0x63061))
if i < 0 or len(raw) < 4096: sys.exit('no log in the window (header missing)')
_, size, x, r, c = struct.unpack_from('<iiiiQ', h, i)
t = (raw[x:] + raw[:x]).replace(b'\0', b'').decode('utf-8', 'replace')
open(o + '/klog.txt', 'w', encoding='utf-8', newline='\n').write(t)
last = re.findall(r'\[\s*(\d+\.\d+)\]', t); print('saved', o + '/klog.txt', len(t), 'chars, last timestamp', last[-1] if last else '?')
PY
