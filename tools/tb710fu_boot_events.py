#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Stream TB710FU kernel CDC bytes from stdin and emit allowlisted boot events.

No port is opened. Feed only the kernel CDC after checking its USB identity.
All times are host receive times. A backlog can arrive in a single read.
"""
import json
import re
import sys
import time


# A literal label and, where available, a bounded integer from a known format.
# No full lines, addresses, paths, device identifiers or boot arguments.
_RULES = (
    ('cdc_configured', r'CDC: configured=1 dtr=1'),
    ('cdc_yielded', r'CDC: woke after yield'),
    ('storage_start', r'SourceStorage: ufs-start-begin'),
    ('storage_done', r'SourceStorage: ufs-start-done'),
    ('storage_online', r'SourceStorage: started'),
    ('ufs_error', r'(?:NativeUfs|SourceStorage|UFS):.{0,96}?(?:timed out|failed|error [1-9])'),
    ('root_device', r'BSD root: disk\d+'),
    ('mountroot_called', r'apfs: mountroot called'),
    ('mountroot_auth', r'vfs_mountroot mounted; authentication pending'),
    ('root_auth_failure', r'rootvp not authenticated after mounting'),
    ('root_volume_ready', r'NativeUfs: OS volume .{1,64}? ready'),
    ('data_mount_error', r'offline scratch Data mount failed: (-?\d{1,5})\b'),
    ('system_mount_error', r'offline owner SystemOS mount failed: (-?\d{1,5})\b'),
    ('apfs_boot_shim', r'owner Data: apfs_boot_util shim stage -?\d+, status (-?\d{1,5})\b'),
    ('addon_release', r'owner Data: GPU addon memory release (-?\d{1,6})\b'),
    ('policy_preboot', r'TB710FU boot-policy: open /System/Volumes/Preboot/.{1,80}? -> (-?\d{1,5})\b'),
    ('policy_seed', r'TB710FU boot-policy: seed launchd overrides status=(-?\d{1,5})\b'),
    ('init_exec_begin', r'load_init_program: attempting to load /sbin/launchd\b'),
    ('signature_page_rejected', r'disallowing unsupported code signature page shift: (\d{1,3})\b'),
    ('signature_revalidation_failed', r'load_code_signature: revalidation failed: (-?\d{1,5})\b'),
    ('init_load_error', r'load_init_program: failed loading .{1,128}?: errno (\d{1,5})\b'),
    ('init_exec_panic', r'Process 1 exec of .{1,128}? failed, errno (\d{1,5})\b'),
    ('init_exit', r'(?:initproc exited|launchd\[\d+\] exited|launchd exited)'),
    ('dyld_cache', r'dyld cache mapped'),
    ('root_notification_observed', r'GopDisplay woke on root-ready'),
    ('display_wait_expired', r'GopDisplay proceeding on settle ceiling'),
    ('gpu_start', r'CDC: invoking A750 GPU bring-up'),
    ('gpu_return', r'CDC: A750 GPU bring-up returned'),
    ('display_return', r'CDC: GopDisplay start returned'),
    ('first_frame', r'GopDisplay: first transfer'),
    ('wifi_firmware_ready', r'TB710FU Wifi: stage 4 READY'),
    ('en0_delayed', r'TB710FU Wifi: en0 registration (?:timed out|delayed)'),
    ('window_server_exec', r'exec: pid \d+ WindowServer\b'),
    ('login_window_exec', r'exec: pid \d+ loginwindow\b'),
    ('kernel_panic', r'panic\(cpu |kernel panic|panicString:'),
    ('kernel_fault', r'Unresolved kernel trap|Kernel data abort|translation fault'),
    ('watchdog_timeout', r'watchdog timeout'),
    ('panic_header_unavailable', r'no embedded panic header'),
    ('panic_loop', r'CDC: panic loop active'),
)
RULES = tuple((label, re.compile(pattern, re.I | re.ASCII)) for label, pattern in _RULES)


def events(stream):
    """Yield the first occurrence of each decoded label. Retain no raw log."""
    tail = b''
    seen = set()
    start = time.monotonic_ns()
    while True:
        chunk = stream.read1(16384)
        rows = re.split(br'[\r\n\x00]+', tail + chunk)
        tail = rows.pop()[-2048:] if chunk else b''
        stamp = (time.monotonic_ns() - start) // 1_000_000
        for raw in rows:
            line = raw.decode('ascii', 'replace')
            for label, pattern in RULES:
                if label in seen:
                    continue
                hit = pattern.search(line)
                if hit:
                    seen.add(label)
                    item = dict(host_ms=stamp, event=label)
                    if hit.lastindex:
                        item['value'] = int(hit.group(1))
                    yield item
        if not chunk:
            break


if __name__ == '__main__':
    for result in events(sys.stdin.buffer):
        print(json.dumps(result, separators=(',', ':')), flush=True)
