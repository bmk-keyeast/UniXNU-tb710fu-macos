"""Replay the upstream locationd exec hook without starting any macOS services."""

from hashlib import sha256
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
PLATFORM = ROOT / "patches/xnu/platform"
PATCH = PLATFORM / "0047-tb710fu-locationd-state-deadlock.patch"


HARNESS = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#define XNU_TARGET_OS_OSX 1
#define EXECUTABLE_KEY "executable_path="
#undef CAST_USER_ADDR_T
#define CAST_USER_ADDR_T(s) (s)
#define UIO_SYSSPACE 1
#define TRUE 1
struct image_params {
    char ip_strings[128], env[256], *ip_endargv, *ip_strendp;
    int ip_envc;
    size_t ip_argspace;
};
static int option = -1, reads, fail;
static void PE_parse_boot_argn(const char *key, int *v, size_t n) {
    assert(!strcmp(key, "locationd-state-fix") && n == sizeof(*v));
    ++reads;
    if (option >= 0) *v = option;
}
static int exec_add_user_string(struct image_params *p, const char *s, int space, int count) {
    assert(space == UIO_SYSSPACE && count == TRUE);
    size_t n = strlen(s) + 1;
    if (fail || n > p->ip_argspace) return E2BIG;
    memcpy(p->ip_strendp, s, n);
    p->ip_strendp += n;
    p->ip_argspace -= n;
    return 0;
}
static int run(struct image_params *imgp) {
    int error = 0;
    const size_t new_ptr_size = 8;
    @HOOK@
bad:
    return error;
}
static struct image_params p;
static void setup(const char *path, const char *last) {
    memset(&p, 0, sizeof(p));
    snprintf(p.ip_strings, sizeof(p.ip_strings), EXECUTABLE_KEY "%s", path);
    p.ip_endargv = p.env;
    strcpy(p.env, "HOME=/");
    strcpy(p.env + sizeof("HOME=/"), last);
    p.ip_strendp = p.env + sizeof("HOME=/") + strlen(last) + 1;
    p.ip_envc = 2;
    p.ip_argspace = 100;
}
int main(int argc, char **argv) {
    if (argc == 2) option = argv[1][0] - '0';
    const char *loc = "/usr/libexec/locationd";
    const char *others[] = {"/usr/libexec/locationd-helper", "/tmp/locationd",
                            "/usr/libexec/airportd", "/Applications/Weather.app/Contents/MacOS/Weather"};
    for (unsigned i = 0; i < sizeof(others)/sizeof(*others); ++i) {
        setup(others[i], "A=B");
        assert(!run(&p) && p.ip_envc == 2 && p.ip_argspace == 100 && !reads);
    }
    setup(loc, "OS_ACTIVITY_MODE_EXTRA=value");
    char *old = p.ip_strendp;
    assert(!run(&p) && reads == 1);
    if (!option) {
        assert(p.ip_envc == 2 && p.ip_strendp == old && p.ip_argspace == 100);
        return 0;
    }
    assert(p.ip_envc == 3 && !strcmp(old, "OS_ACTIVITY_MODE=off"));
    assert(p.ip_argspace == 100 - sizeof("OS_ACTIVITY_MODE=off") - 8);
    const char *existing[] = {"OS_ACTIVITY_MODE=", "OS_ACTIVITY_MODE=debug", "OS_ACTIVITY_MODE=off"};
    for (unsigned i = 0; i < sizeof(existing)/sizeof(*existing); ++i) {
        setup(loc, existing[i]);
        assert(!run(&p) && p.ip_envc == 2 && p.ip_argspace == 100);
        assert(!strcmp(p.env + sizeof("HOME=/"), existing[i]));
    }
    setup(loc, "A=B"); fail = 1;
    assert(run(&p) == E2BIG && p.ip_envc == 2);
    setup(loc, "A=B"); fail = 0; p.ip_argspace = sizeof("OS_ACTIVITY_MODE=off") + 7;
    assert(run(&p) == E2BIG && p.ip_envc == 2 && reads == 1);
}
"""


class LocationdHook(unittest.TestCase):
    def test_upstream_and_series(self):
        series = (PLATFORM / "series").read_text().splitlines()
        self.assertEqual(series.count(PATCH.name), 1)
        self.assertIn('device:patches/xnu/platform/series', (ROOT / "board.toml").read_text())
        # Only the surrounding context differs from the upstream OS profile.
        added = b"\n".join(line for line in PATCH.read_bytes().splitlines()
                           if line.startswith(b"+") and not line.startswith(b"+++"))
        self.assertEqual(sha256(added).hexdigest(),
                         "1a4fe35555287bfaadacc9400da8d0a6c53eb00de23fb77f85fd2a1124fc91cd")

    def test_exec_environment(self):
        hook = "\n".join(line[1:] for line in PATCH.read_text().splitlines()
                         if line.startswith("+") and not line.startswith("+++"))
        # The host linker has no Mach-O constant section.
        hook = hook.replace('__attribute__((section("__DATA_CONST,__const")))', '')
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "locationd.c"
            src.write_text(HARNESS.replace("@HOOK@", hook))
            exe = src.with_suffix(".exe")
            cc = shlex.split(os.environ.get("CC", "cc"))
            subprocess.run([*cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                            str(src), "-o", str(exe)], check=True)
            for options in ([], ["0"], ["1"]):
                subprocess.run([str(exe), *options], check=True)
