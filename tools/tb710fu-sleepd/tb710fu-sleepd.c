/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* TB710FU Android-Doze-style screen-off process freezer and battery auto-sleep daemon.
 * Zero kernel __PRELINK_TEXT footprint.
 *
 * Behavior:
 *  - Polls kern.tb710fu_screen_off every 1 s.
 *  - After freezeDelayS (default 8 s) of dark screen (unless audio playback is active),
 *    sends SIGSTOP to known heavy background/renderer processes (WebKit, Chromium/Electron
 *    helpers, Spotlight indexers, media/photo analysis daemons) while preserving core OS,
 *    SSH, proxy backends, audio, and touch daemons.
 *  - Instantly sends SIGCONT to all frozen PIDs on screen-on or daemon exit.
 *  - When on battery power (unplugged), kern.tb710fu_no_sleep == 0, no non-display
 *    prevent-sleep assertions exist, and screen has been off for sleepDelayS (default 25 s),
 *    triggers IOPMSleepSystem() for deep standby.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/pwr_mgt/IOPMLib.h>
#include <IOKit/ps/IOPowerSources.h>
#include <IOKit/ps/IOPSKeys.h>
#include <libproc.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <time.h>
#include <unistd.h>

#define MAX_FROZEN 256
#define STATUS_PATH "/var/run/tb710fu-sleepd.status"

static volatile sig_atomic_t gRunning = 1;
static volatile sig_atomic_t gForceThaw = 0;
static pid_t gFrozen[MAX_FROZEN];
static int gFrozenCount = 0;

static void on_signal(int sig) {
    if (sig == SIGUSR1) {
        gForceThaw = 1;
    } else {
        gRunning = 0;
    }
}

static int read_sysctl_int(const char *name, int fallback) {
    int val = fallback;
    size_t sz = sizeof(val);
    if (sysctlbyname(name, &val, &sz, NULL, 0) != 0) return fallback;
    return val;
}

static bool is_on_battery(void) {
    CFTypeRef info = IOPSCopyPowerSourcesInfo();
    if (!info) return false;
    CFStringRef src = IOPSGetProvidingPowerSourceType(info);
    bool batt = (src && CFStringCompare(src, CFSTR(kIOPSBatteryPowerValue), 0) == kCFCompareEqualTo);
    CFRelease(info);
    return batt;
}

static bool has_blocking_assertion(bool *outAudioActive) {
    if (outAudioActive) *outAudioActive = false;
    CFDictionaryRef byProc = NULL;
    if (IOPMCopyAssertionsByProcess(&byProc) != kIOReturnSuccess || !byProc) return false;

    bool blocked = false;
    CFIndex count = CFDictionaryGetCount(byProc);
    if (count > 0) {
        const void **vals = calloc((size_t)count, sizeof(void *));
        if (vals) {
            CFDictionaryGetKeysAndValues(byProc, NULL, vals);
            for (CFIndex i = 0; i < count; ++i) {
                CFArrayRef arr = (CFArrayRef)vals[i];
                if (!arr || CFGetTypeID(arr) != CFArrayGetTypeID()) continue;
                CFIndex n = CFArrayGetCount(arr);
                for (CFIndex j = 0; j < n; ++j) {
                    CFDictionaryRef a = (CFDictionaryRef)CFArrayGetValueAtIndex(arr, j);
                    if (!a || CFGetTypeID(a) != CFDictionaryGetTypeID()) continue;
                    CFStringRef type = CFDictionaryGetValue(a, kIOPMAssertionTypeKey);
                    CFStringRef name = CFDictionaryGetValue(a, kIOPMAssertionNameKey);
                    if (!type) continue;
                    char tbuf[128] = {0}, nbuf[128] = {0};
                    CFStringGetCString(type, tbuf, sizeof(tbuf), kCFStringEncodingUTF8);
                    if (name) CFStringGetCString(name, nbuf, sizeof(nbuf), kCFStringEncodingUTF8);
                    if (strstr(tbuf, "PreventUserIdleSystemSleep") ||
                        strstr(tbuf, "NoIdleSleepAssertion") ||
                        strstr(tbuf, "PreventSystemSleep")) {
                        /* Ignore display-only/powerd internal assertions; honor audio & user caffeinate */
                        if (strstr(nbuf, "audio") || strstr(nbuf, "Audio") ||
                            strstr(nbuf, "coreaudiod") || strstr(nbuf, "Playing")) {
                            if (outAudioActive) *outAudioActive = true;
                            blocked = true;
                        } else if (strstr(nbuf, "caffeinate") || strstr(nbuf, "ssh") ||
                                   strstr(nbuf, "Download") || strstr(nbuf, "backup")) {
                            blocked = true;
                        }
                    }
                }
            }
            free(vals);
        }
    }
    CFRelease(byProc);
    return blocked;
}

static bool is_frozen(pid_t pid) {
    for (int i = 0; i < gFrozenCount; ++i) {
        if (gFrozen[i] == pid) return true;
    }
    return false;
}

static bool should_freeze_proc(pid_t pid, const char *name, const char *path) {
    if (pid <= 100 || pid == getpid()) return false;
    /* Never freeze proxy backends, SSH, audio, or touch/system services */
    if (strstr(name, "mihomo") || strstr(name, "clash-meta") || strstr(name, "sing-box") ||
        strstr(name, "oink-backend") || strstr(name, "sshd") || strstr(name, "coreaudiod") ||
        strstr(name, "audiomxd") || strstr(name, "WindowServer") || strstr(name, "OPDTouchControl")) {
        return false;
    }
    static const char *const kFreezeSubstr[] = {
        "com.apple.WebKit.WebContent",
        "com.apple.WebKit.GPU",
        "Google Chrome Helper",
        "Microsoft Edge Helper",
        "Brave Browser Helper",
        "Arc Helper",
        "Electron Helper",
        "plugin-container",
        "mdworker",
        "mds_stores",
        "photoanalysisd",
        "mediaanalysisd",
        "parsecd",
        "suggestd",
        "triald",
        "amsengagementd",
        "Activity Monitor",
    };
    for (size_t i = 0; i < sizeof(kFreezeSubstr) / sizeof(kFreezeSubstr[0]); ++i) {
        if (strstr(name, kFreezeSubstr[i]) || (path && strstr(path, kFreezeSubstr[i]))) {
            return true;
        }
    }
    /* Also freeze heavyweight GUI renderer helpers inside /Applications/ */
    if (path && strncmp(path, "/Applications/", 14) == 0 &&
        (strstr(name, "Renderer") || strstr(name, "Helper (GPU)") || strstr(name, "Helper (Renderer)"))) {
        return true;
    }
    return false;
}

static void freeze_background(void) {
    int nBytes = proc_listallpids(NULL, 0);
    if (nBytes <= 0) return;
    int cap = nBytes / (int)sizeof(pid_t) + 64;
    pid_t *pids = calloc((size_t)cap, sizeof(pid_t));
    if (!pids) return;
    int got = proc_listallpids(pids, cap * (int)sizeof(pid_t));
    int count = got > 0 ? got / (int)sizeof(pid_t) : 0;
    for (int i = 0; i < count && gFrozenCount < MAX_FROZEN; ++i) {
        pid_t pid = pids[i];
        if (pid <= 100 || is_frozen(pid)) continue;
        char name[256] = {0};
        char path[PROC_PIDPATHINFO_MAXSIZE] = {0};
        proc_name(pid, name, sizeof(name));
        proc_pidpath(pid, path, sizeof(path));
        if (name[0] == '\0') continue;
        if (should_freeze_proc(pid, name, path)) {
            if (kill(pid, SIGSTOP) == 0) {
                gFrozen[gFrozenCount++] = pid;
            }
        }
    }
    free(pids);
}

static void thaw_all(void) {
    for (int i = 0; i < gFrozenCount; ++i) {
        (void)kill(gFrozen[i], SIGCONT);
    }
    gFrozenCount = 0;
}

static void trigger_system_sleep(void) {
    io_connect_t port = IOPMFindPowerManagement(MACH_PORT_NULL);
    if (!port) return;
    (void)IOPMSleepSystem(port);
    IOServiceClose(port);
}

static void write_status(int screenOff, int darkSec, bool onBatt, bool audio, bool blocked, int sleepTrips) {
    FILE *f = fopen(STATUS_PATH, "w");
    if (!f) return;
    fprintf(f, "screen_off=%d dark_s=%d frozen=%d on_batt=%d audio=%d blocked=%d sleep_trips=%d\n",
            screenOff, darkSec, gFrozenCount, onBatt ? 1 : 0, audio ? 1 : 0, blocked ? 1 : 0, sleepTrips);
    fclose(f);
}

int main(void) {
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    signal(SIGUSR1, on_signal);

    const char *envFreeze = getenv("TB710FU_FREEZE_DELAY");
    const char *envSleep = getenv("TB710FU_SLEEP_DELAY");
    const int freezeDelayS = (envFreeze && atoi(envFreeze) >= 2) ? atoi(envFreeze) : 8;
    const int sleepDelayS = (envSleep && atoi(envSleep) >= 10) ? atoi(envSleep) : 25;

    int darkSec = 0;
    bool frozenActive = false;
    bool sleptThisDark = false;
    int sleepTrips = 0;
    int lastWrittenScreen = -1;

    while (gRunning) {
        if (gForceThaw) {
            gForceThaw = 0;
            thaw_all();
            frozenActive = false;
            lastWrittenScreen = -1;
        }
        int screenOff = read_sysctl_int("kern.tb710fu_screen_off", 0);
        if (screenOff == 0) {
            if (frozenActive || gFrozenCount > 0) {
                thaw_all();
                frozenActive = false;
                lastWrittenScreen = -1;
            }
            darkSec = 0;
            sleptThisDark = false;
            if (lastWrittenScreen != 0) {
                write_status(0, 0, is_on_battery(), false, false, sleepTrips);
                lastWrittenScreen = 0;
            }
            sleep(2);
            continue;
        }

        darkSec++;
        bool audio = false;
        bool blocked = has_blocking_assertion(&audio);
        bool onBatt = is_on_battery();

        if (!audio && darkSec >= freezeDelayS) {
            if (!frozenActive || (darkSec % 10 == 0)) {
                freeze_background();
                frozenActive = true;
            }
        }
        if (onBatt && !blocked && !sleptThisDark && darkSec >= sleepDelayS &&
            read_sysctl_int("kern.tb710fu_no_sleep", 0) == 0) {
            sleptThisDark = true;
            sleepTrips++;
            write_status(1, darkSec, onBatt, audio, blocked, sleepTrips);
            lastWrittenScreen = 1;
            trigger_system_sleep();
            /* After wake, wait briefly for backlight to turn on before next check */
            sleep(2);
            continue;
        }
        if (lastWrittenScreen != 1 || darkSec == freezeDelayS || (darkSec % 5 == 0)) {
            write_status(1, darkSec, onBatt, audio, blocked, sleepTrips);
            lastWrittenScreen = 1;
        }
        sleep(1);
    }

    thaw_all();
    unlink(STATUS_PATH);
    return 0;
}
