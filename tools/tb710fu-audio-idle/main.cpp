// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "Backup.h"
#include "Console.h"
#include "Processes.h"
#include "Media.h"
#include "Session.h"
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOMessage.h>
#include <IOKit/pwr_mgt/IOPMLib.h>
#include <SystemConfiguration/SystemConfiguration.h>
#include <dispatch/dispatch.h>
#include <notify.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <cstdio>
#include <cstdlib>

using namespace tb_idle;

namespace {
int channel = -1;
pid_t child = -1;
SCDynamicStoreRef store;
CFStringRef key;
dispatch_source_t timer;
io_connect_t rootPower;
io_object_t powerNotifier;
IONotificationPortRef powerPort;
constexpr char kOpdRelease[] = "org.unixnu.opd-audio-idle.release";
int releaseToken = NOTIFY_TOKEN_INVALID;
int checkToken = NOTIFY_TOKEN_INVALID;

// Catch a release sent while the serial queue is running the preflight.
// The second subscription delivers an immediate resume during a hold.
bool mayContinue() {
    int changed = 1;
    return checkToken != NOTIFY_TOKEN_INVALID &&
           notify_check(checkToken, &changed) == NOTIFY_STATUS_OK && !changed;
}

int consoleOwner() {
    struct stat s{};
    return stat("/dev/console", &s) == 0 && s.st_uid <= INT32_MAX ? static_cast<int>(s.st_uid) : -1;
}

struct Darwin {
    bool announced = false;
    Console last = Console::Pending;
    Sample previous{};
    unsigned pauses = 0, releases = 0, cooledTrials = 0;
    int audioPct = -1, configPct = -1;
    const char *veto = nullptr;

    ConsoleFacts facts() {
        auto entry = SCDynamicStoreCopyValue(store, key);
        const auto view = readConsoleFacts(entry, consoleOwner(), consoleLocked());
        if (entry) CFRelease(entry);
        return view;
    }

    Console console() {
        const auto f = facts();
        const auto now = f.state();
        if (!announced || last != now) {
            announced = true;
            last = now;
            previous = {};
            veto = nullptr;
            fprintf(stderr, "audio-idle console=%s io_locked=%d users=%u locked_users=%u "
                    "user_on_console=%d other_rows=%u inactive_rows=%u malformed=%d\n",
                    consoleLabel(now), f.ioLocked, f.logged, f.lockedUsers,
                    f.userOnConsole, f.otherRows, f.inactiveRows, f.malformed);
        }
        return now;
    }

    Sample sample() {
        const auto now = readPair();
        auto percent = [&](Reading a, Reading b) {
            if (!previous.valid() || !now.valid() || !(a.id == b.id) || b.cpuNs < a.cpuNs ||
                now.nowNs <= previous.nowNs) return -1;
            return static_cast<int>(100.0 * (b.cpuNs - a.cpuNs) / (now.nowNs - previous.nowNs));
        };
        audioPct = percent(previous.audio, now.audio);
        configPct = percent(previous.config, now.config);
        previous = now;
        return now;
    }

    void unavailable(bool missing) {
        fprintf(stderr, "audio-idle pair=%s\n", missing ? "unavailable" : "readable");
    }

    void report(bool hot) {
        fprintf(stderr, "audio-idle pair=%s mode=%s audio_pct=%d config_pct=%d\n",
                hot ? "hot" : "cool", channel < 0 ? "observe" : "guard", audioPct, configPct);
    }

    void response(bool cooled) {
        if (cooled) ++cooledTrials;
        if (!cooled || cooledTrials == 1)
            fprintf(stderr, "audio-idle response=%s config_pct=%d\n",
                    cooled ? "cooled" : "independent", configPct);
    }

    bool idle(const Sample &s) {
        auto skip = [&](const char *reason) {
            if (!veto || strcmp(reason, veto)) fprintf(stderr, "audio-idle skipped=%s\n", reason);
            veto = reason;
            return false;
        };
        if (screenOff() != 1) return skip("panel_lit_or_unknown");
        const auto scan = inventory(proc_listallpids, proc_pidinfo, getpid(), child);
        if (scan.otherGuard) return skip("another_guard");
        if (!scan.singlePair(s)) return skip("service_snapshot");
        if (scan.status() != Accessory::Absent) return skip("accessory");
        if (assertionActivity() != Activity::Idle) return skip("assertion_or_unknown");
        if (mediaActivity() != Activity::Idle) return skip("media_or_unknown");
        veto = nullptr;
        if (channel < 0) fprintf(stderr, "audio-idle mode=observe idle_eligible=1 signals=0\n");
        return true;
    }

    bool pause(Sample &s) {
        if (channel < 0 || consoleOwner() != 0 || screenOff() != 1) return false;
        const auto c = inspect(s.config.id.pid, kConfig);
        const auto a = inspect(s.audio.id.pid, kAudio);
        if (!c.running || !(c.id == s.config.id) || !a.running || !(a.id == s.audio.id))
            return false;
        const auto start = nanos(mach_continuous_time());
        if (start < s.nowNs || start - s.nowNs >= 100000000) return false;
        const auto outcome = beginHold(channel, a.id, [&] {
            const auto latest = inspect(a.id.pid, kAudio);
            const auto now = nanos(mach_continuous_time());
            return latest.running && latest.id == a.id && now >= s.nowNs &&
                   now - s.nowNs < 100000000 && consoleOwner() == 0 &&
                   screenOff() == 1 && mayContinue() && !kill(a.id.pid, SIGSTOP);
        });
        if (outcome == Handoff::Failed) _exit(3);
        if (outcome != Handoff::Paused) return false;
        // Exclude all preflight work from the response measurement.
        s = previous = {start, a, c};
        ++pauses;
        return true;
    }

    bool resume(Identity id) {
        if (!resumeOwned(id) || !record(channel, {})) return false;
        ++releases;
        return true;
    }
};

Session<Darwin> *guardSession;
Darwin host;

[[noreturn]] void finish(int result) {
    if (!guardSession->reset()) result = 3;
    if (releaseToken != NOTIFY_TOKEN_INVALID) notify_cancel(releaseToken);
    if (checkToken != NOTIFY_TOKEN_INVALID) notify_cancel(checkToken);
    if (powerNotifier) IODeregisterForSystemPower(&powerNotifier);
    if (rootPower) IOServiceClose(rootPower);
    if (powerPort) IONotificationPortDestroy(powerPort);
    if (channel >= 0) {
        close(channel);
        int status = 0;
        if (waitpid(child, &status, 0) != child ||
            !WIFEXITED(status) || WEXITSTATUS(status) != 0) result = 3;
    }
    fprintf(stderr, "audio-idle pauses=%u releases=%u cooled_trials=%u\n",
            host.pauses, host.releases, host.cooledTrials);
    exit(result);
}

void schedule(int ms) {
    if (ms < 0) finish(3);
    auto next = ms ? dispatch_time(DISPATCH_TIME_NOW, ms * NSEC_PER_MSEC)
                   : DISPATCH_TIME_FOREVER;
    const uint64_t tolerance = ms >= kObserveMs ? 100 : 10;
    dispatch_source_set_timer(timer, next, DISPATCH_TIME_FOREVER, tolerance * NSEC_PER_MSEC);
}
void consoleChange(SCDynamicStoreRef, CFArrayRef, void *) {
    if (!guardSession->reset()) finish(3);
    if (guardSession->sleeping()) { schedule(0); return; }
    const auto state = host.console();
    schedule(state == Console::Desktop ? 0 : 1);
}

void powerChange(void *, io_service_t, natural_t message, void *argument) {
    // Only --guard registers. Release our own outstanding hold before
    // acknowledging. No configd request, process scan or sleep veto here.
    if (message == kIOMessageCanSystemSleep || message == kIOMessageSystemWillSleep) {
        const bool ok = guardSession->power(message == kIOMessageSystemWillSleep ?
                                             PowerNotice::Sleep : PowerNotice::Query);
        IOReturn rc = IOAllowPowerChange(rootPower, reinterpret_cast<intptr_t>(argument));
        if (!ok || rc != kIOReturnSuccess) finish(3);
        schedule(0);
    } else if (message == kIOMessageSystemWillNotSleep || message == kIOMessageSystemHasPoweredOn) {
        if (!guardSession->power(PowerNotice::Awake)) finish(3);
        schedule(kObserveMs);
    }
}

void watch(int sig) {
    auto source = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, sig, 0,
                                         dispatch_get_main_queue());
    if (!source) finish(2);
    dispatch_set_context(source, reinterpret_cast<void *>(static_cast<intptr_t>(sig)));
    dispatch_source_set_event_handler_f(source, [](void *which) {
        finish(reinterpret_cast<intptr_t>(which) == SIGCHLD ? 3 : 0);
    });
    dispatch_resume(source);
}
} // namespace

int main(int argc, char **argv) {
    const bool check = argc == 2 && !strcmp(argv[1], "--check");
    if (argc > 2 || (argc == 2 && !check && strcmp(argv[1], "--observe") && strcmp(argv[1], "--guard"))) {
        fprintf(stderr, "usage: tb710fu-audiomxd-guard [--check | --observe | --guard]\n");
        return 2;
    }
    const bool control = argc == 2 && !strcmp(argv[1], "--guard");
    if (geteuid() && !check) {
        fprintf(stderr, "reading both system tasks needs root, use --check for availability\n");
        return 2;
    }
    if (check) {
        store = SCDynamicStoreCreate(nullptr, CFSTR("tb710fu-audio-check"), nullptr, nullptr);
        key = SCDynamicStoreKeyCreateConsoleUser(nullptr);
        if (!store || !key) return 2;
        const auto view = host.facts();
        const auto scan = inventory(proc_listallpids, proc_pidinfo, getpid());
        Lookup ar, cr;
        const auto a = inspect(scan.audio, kAudio, &ar);
        const auto c = inspect(scan.config, kConfig, &cr);
        const Sample s{nanos(mach_continuous_time()), a, c};
        const bool pair = scan.singlePair(s);
        const auto media = mediaActivity();
        const auto power = assertionActivity();
        const int off = screenOff();
        const bool eligible = pair && !scan.otherGuard && view.state() == Console::LockedLogin && off == 1 &&
            scan.status() == Accessory::Absent && media == Activity::Idle && power == Activity::Idle;
        printf("console=%s named=%d login_name=%d uid_known=%d uid_zero=%d owner_known=%d "
               "root_console=%d lock_seen=%d io_locked=%d users=%u locked_users=%u user_on_console=%d "
               "other_rows=%u inactive_rows=%u "
               "malformed=%d panel_off=%d audio_count=%u config_count=%u list_complete=%d "
               "audio_lookup=%s config_lookup=%s pair_ready=%d accessory=%s "
               "media=%d assertions=%d other_guard=%d idle_eligible=%d\n",
               consoleLabel(view.state()), view.named, view.loginWindow, view.uid >= 0, view.uid == 0,
               view.owner >= 0, view.owner == 0, view.lockSeen, view.ioLocked, view.logged,
               view.lockedUsers, view.userOnConsole, view.otherRows, view.inactiveRows,
               view.malformed, off, scan.audioCount,
               scan.configCount, scan.complete, lookupLabel(ar), lookupLabel(cr), pair,
               scan.status() == Accessory::Absent ? "absent" :
               (scan.status() == Accessory::Present ? "present" : "unknown"),
               static_cast<int>(media), static_cast<int>(power), scan.otherGuard, eligible);
        CFRelease(store);
        CFRelease(key);
        return pair ? 0 : 1;
    }
    signal(SIGINT, SIG_IGN);
    signal(SIGTERM, SIG_IGN);
    signal(SIGHUP, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);
    if (control) {
        if (controllerLock("/var/run/org.unixnu.opd-audio-idle.lock") < 0) {
            fprintf(stderr, "audio-idle another controller active or lock unavailable\n");
            return 2;
        }
        int pipefd[2];
        if (pipe(pipefd) < 0 || (child = fork()) < 0) return 2;
        if (!child) {
            close(pipefd[1]);
            _exit(backup(pipefd[0], [](Identity id) { return resumeOwned(id, true); }));
        }
        close(pipefd[0]);
        channel = pipefd[1];
    }
    static Session<Darwin> monitor(host, control);
    guardSession = &monitor;
    watch(SIGINT);
    watch(SIGTERM);
    watch(SIGHUP);
    if (control) watch(SIGCHLD);
    timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
    if (!timer) finish(2);
    dispatch_source_set_event_handler_f(timer, [](void *) { schedule(guardSession->tick()); });
    schedule(0);
    dispatch_resume(timer);
    if (control) {
        int initial;
        if (notify_register_check(kOpdRelease, &checkToken) != NOTIFY_STATUS_OK ||
            notify_check(checkToken, &initial) != NOTIFY_STATUS_OK ||
            notify_register_dispatch(kOpdRelease, &releaseToken, dispatch_get_main_queue(), ^(int) {
                // No PID or privilege crosses this boundary. No timer rearm.
                if (!guardSession->releaseForInteraction()) finish(3);
                int changed;
                if (notify_check(checkToken, &changed) != NOTIFY_STATUS_OK) finish(3);
            }) != NOTIFY_STATUS_OK) finish(2);
        rootPower = IORegisterForSystemPower(nullptr, &powerPort, powerChange, &powerNotifier);
        if (!rootPower || !powerPort || !powerNotifier) finish(2);
        IONotificationPortSetDispatchQueue(powerPort, dispatch_get_main_queue());
    }
    store = SCDynamicStoreCreate(nullptr, CFSTR("tb710fu-audio-idle"), consoleChange, nullptr);
    key = SCDynamicStoreKeyCreateConsoleUser(nullptr);
    if (!store || !key) finish(2);
    const void *values[] = {key};
    auto keys = CFArrayCreate(nullptr, values, 1, &kCFTypeArrayCallBacks);
    if (!keys || !SCDynamicStoreSetNotificationKeys(store, keys, nullptr) ||
        !SCDynamicStoreSetDispatchQueue(store, dispatch_get_main_queue())) finish(2);
    CFRelease(keys);
    consoleChange(nullptr, nullptr, nullptr);
    dispatch_main();
}
