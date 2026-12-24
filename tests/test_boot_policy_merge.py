#!/usr/bin/env python3
"""Compile merge_saved_overrides() from package/BootWatchdogPolicy.c on the host and check it.
CC picks the compiler (default cc; "python -m ziglang cc" works too)."""
import os, pathlib, plistlib, re, shlex, subprocess, tempfile, unittest

SRC = (pathlib.Path(__file__).parent.parent / 'package/BootWatchdogPolicy.c').read_text(encoding='utf-8')


def cut(start, end):
    i = SRC.index(start)
    return SRC[i:SRC.index(end, i)]


HARNESS = '''#include <stdio.h>
#include <string.h>
#include <stddef.h>
static size_t kcat(char *d, const char *s, size_t cap) { size_t n = strlen(d), m = strlen(s);
  if (n + m < cap) memcpy(d + n, s, m + 1); return n + m; }
#define strlcat kcat
%s
%s
%s
int main(int c, char **v) { static char in[16384], policy[8192]; size_t cap = c > 1 ? 700 : sizeof(policy);
  size_t n = fread(in, 1, sizeof(in), stdin); strlcat(policy, policy_head, cap); strlcat(policy, policy_watchdogd, cap);
  merge_saved_overrides(policy, cap, in, n); strlcat(policy, policy_tail, cap); fputs(policy, stdout); return 0; }
''' % (cut('static const char policy_head[]', '\nstatic void'),
       cut('static const char *\nboot_policy_find', 'static size_t\nboot_policy_read'),
       cut('/* BEGIN merge_saved', '/* END merge_saved'))


class Merge(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory()
        c = pathlib.Path(cls.dir.name, 't.c'); c.write_text(HARNESS)
        cls.exe = str(c.with_suffix('.exe'))
        subprocess.run(shlex.split(os.environ.get('CC', 'cc')) + ['-Wall', '-Werror', '-o', cls.exe, str(c)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.dir.cleanup()

    def merge(self, data, *args):
        return plistlib.loads(subprocess.run([self.exe, *args], input=data, capture_output=True, check=True).stdout)

    base = {'com.apple.watchdogd': True, 'com.apple.lskdd': True, 'com.apple.CSCSupportd': True,
            'com.apple.mdmclient.daemon.runatboot': True}

    def test_keeps_remote_login(self):
        saved = {'com.openssh.sshd': False, 'com.example.x': True, 'com.apple.CSCSupportd': True}
        self.assertEqual(self.merge(plistlib.dumps(saved)), {**self.base, 'com.openssh.sshd': False, 'com.example.x': True})

    def test_policy_wins(self):
        self.assertEqual(self.merge(plistlib.dumps({'com.apple.watchdogd': False})), self.base)

    def test_bad_input_is_ignored(self):
        for data in (b'', b'bplist00\xd1\x01\x02', b'<dict><key>a', b'<key></key><true/>', b'<key>a</key><string>x</string>',
                     b'<key>a&b</key><true/>', b'<key>' + b'a' * 200 + b'</key><true/>', b'<key>a</key><tru'):
            self.assertEqual(self.merge(data), self.base, data)

    def test_full_buffer_stays_valid(self):
        out = self.merge(plistlib.dumps({'com.example.service%03d' % i: True for i in range(300)}), 'small')
        self.assertGreater(len(out), len(self.base)); self.assertLess(len(out), 300)


if __name__ == '__main__':
    unittest.main()
