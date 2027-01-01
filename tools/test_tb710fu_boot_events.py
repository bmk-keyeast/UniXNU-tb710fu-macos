# SPDX-License-Identifier: BSD-2-Clause-Patent
import io
import unittest

from tb710fu_boot_events import events


class Fragmented(io.BytesIO):
    def read1(self, _size):
        return self.read(7)


class BootEventsTests(unittest.TestCase):
    def parse(self, data):
        return [{k: v for k, v in row.items() if k != 'host_ms'}
                for row in events(Fragmented(data))]

    def test_split_init_failure_and_panic(self):
        data = (b'BSD root: disk7s1, major 1, minor 11\r\n'
                b'load_init_program: attempting to load /sbin/launchd\n'
                b'disallowing unsupported code signature page shift: 14\r'
                b'load_init_program: failed loading /sbin/launchd: errno 8\n'
                b'panic(cpu 1 caller 0xabcdef): Process 1 exec of /sbin/launchd failed, errno 8\n'
                b'TB710FU CDC: panic loop active (type edl/reboot)')
        self.assertEqual(self.parse(data), [
            {'event': 'root_device'}, {'event': 'init_exec_begin'},
            {'event': 'signature_page_rejected', 'value': 14},
            {'event': 'init_load_error', 'value': 8},
            {'event': 'init_exec_panic', 'value': 8},
            {'event': 'kernel_panic'}, {'event': 'panic_loop'}])

    def test_match_only_structured_messages(self):
        data = (b'launchd override tested\napfs mount failed during unrelated operation\n'
                b'TB710FU CDC: GopDisplay waiting for root-ready (max 2000 ms)\n'
                b'owner Data: apfs_boot_util shim stage 5, status 0\n'
                b'TB710FU Wifi: stage 4 READY! mac=redacted\n'
                b'TB710FU Wifi: stage 4 READY! mac=another\n'
                b'TB710FU CDC: GopDisplay woke on root-ready\0')
        self.assertEqual(self.parse(data), [
            {'event': 'apfs_boot_shim', 'value': 0},
            {'event': 'wifi_firmware_ready'}, {'event': 'root_notification_observed'}])

    def test_only_export_first_value_and_no_payload(self):
        data = (b'owner Data: apfs_boot_util shim stage 5, status -17\n'
                b'owner Data: apfs_boot_util shim stage 5, status 9\x00'
                b'Process 1 exec of /example failed, errno 123456\n'
                b'TB710FU Wifi: en0 registration delayed, retrying every 2000 ms')
        self.assertEqual(self.parse(data), [
            {'event': 'apfs_boot_shim', 'value': -17}, {'event': 'en0_delayed'}])

    def test_bounded_prefix_and_eof(self):
        self.assertEqual(self.parse(b'owner=' + b'x' * 8192 + b'\n'
                                    b'TB710FU boot-policy: open /System/Volumes/Preboot/id -> 2'),
                         [{'event': 'policy_preboot', 'value': 2}])


if __name__ == '__main__':
    unittest.main()
