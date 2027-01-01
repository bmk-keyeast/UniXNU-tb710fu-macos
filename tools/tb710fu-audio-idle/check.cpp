// SPDX-License-Identifier: BSD-2-Clause-Patent
// macOS-only test. Do not enumerate services or operate on any external PID.
#include "Backup.h"
#include "Console.h"
#include "Processes.h"
#include "Media.h"
#include <cassert>
#include <initializer_list>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/wait.h>

using namespace tb_idle;

static void consoleTest() {
    auto makeRow = [] {
        return CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks,
                                          &kCFTypeDictionaryValueCallBacks);
    };
    auto entry = makeRow(), user = makeRow(), other = makeRow();
    int root = 0, id = 503;
    auto zero = CFNumberCreate(nullptr, kCFNumberIntType, &root);
    auto current = CFNumberCreate(nullptr, kCFNumberIntType, &id);
    CFDictionarySetValue(entry, CFSTR("UID"), current);
    assert(readConsoleFacts(entry, id).state() == Console::Pending);
    CFDictionarySetValue(entry, CFSTR("Name"), CFSTR("desktop"));
    assert(readConsoleFacts(entry, id).state() == Console::Desktop);
    assert(readConsoleFacts(entry, 0).state() == Console::Pending);
    CFDictionarySetValue(user, CFSTR("kCGSessionLoginDoneKey"), kCFBooleanTrue);
    CFDictionarySetValue(other, CFSTR("kCGSessionLoginDoneKey"), kCFBooleanFalse);
    CFDictionarySetValue(other, CFSTR("Name"), CFSTR("loginwindow"));
    CFDictionarySetValue(other, CFSTR("UID"), zero);
    const void *values[] = {other, kCFBooleanTrue, user};
    auto rows = CFArrayCreate(nullptr, values, 3, &kCFTypeArrayCallBacks);
    CFDictionarySetValue(entry, CFSTR("SessionInfo"), rows);
    CFDictionarySetValue(user, CFSTR("CGSSessionScreenIsLocked"), CFSTR("TRUE"));
    assert(readConsoleFacts(entry, id).state() == Console::Desktop);
    CFDictionarySetValue(user, CFSTR("CGSSessionScreenIsLocked"), kCFBooleanTrue);
    assert(readConsoleFacts(entry, id).state() == Console::LockHint);
    assert(readConsoleFacts(entry, 0).state() == Console::LockHint);
    CFDictionarySetValue(entry, CFSTR("Name"), CFSTR("loginwindow"));
    CFDictionarySetValue(entry, CFSTR("UID"), kCFBooleanFalse);
    assert(readConsoleFacts(entry, 0).state() == Console::LockHint);
    CFDictionarySetValue(entry, CFSTR("UID"), zero);
    assert(readConsoleFacts(entry, id).state() == Console::LockHint);
    assert(readConsoleFacts(entry, 0, 1).state() == Console::LockHint); // malformed row
    const void *pair[] = {other, user};
    auto validRows = CFArrayCreate(nullptr, pair, 2, &kCFTypeArrayCallBacks);
    CFDictionarySetValue(entry, CFSTR("SessionInfo"), validRows);
    CFRelease(validRows);
    assert(readConsoleFacts(entry, 0).state() == Console::LockHint);
    assert(readConsoleFacts(entry, 0, 0).state() == Console::LockHint);
    assert(readConsoleFacts(entry, 0, 1).state() == Console::LockHint);
    CFDictionarySetValue(user, CFSTR("kCGSSessionOnConsoleKey"), kCFBooleanTrue);
    assert(readConsoleFacts(entry, 0, 1).state() == Console::LockHint);
    // Verified root login window, logged but locked user still on
    // console, exactly one inactive row. Missing or extra evidence vetoes.
    CFDictionarySetValue(other, CFSTR("kCGSSessionOnConsoleKey"), kCFBooleanFalse);
    assert(readConsoleFacts(entry, 0, 1).state() == Console::LockedLogin);
    assert(readConsoleFacts(entry, id, 1).state() == Console::LockHint);
    assert(readConsoleFacts(entry, 0, 0).state() == Console::LockHint);
    CFDictionarySetValue(other, CFSTR("kCGSSessionOnConsoleKey"), kCFBooleanTrue);
    assert(readConsoleFacts(entry, 0, 1).state() == Console::LockHint);
    CFDictionarySetValue(other, CFSTR("kCGSSessionOnConsoleKey"), kCFBooleanFalse);
    CFDictionarySetValue(user, CFSTR("CGSSessionScreenIsLocked"), kCFBooleanFalse);
    assert(readConsoleFacts(entry, 0, 1).state() == Console::Login);
    CFDictionarySetValue(other, CFSTR("CGSSessionScreenIsLocked"), kCFBooleanTrue);
    assert(readConsoleFacts(entry, 0, 1).state() == Console::LockHint);
    CFDictionaryRemoveValue(other, CFSTR("CGSSessionScreenIsLocked"));
    CFDictionarySetValue(user, CFSTR("CGSSessionScreenIsLocked"), kCFBooleanTrue);
    const void *extra[] = {user, other, other};
    auto extraRows = CFArrayCreate(nullptr, extra, 3, &kCFTypeArrayCallBacks);
    CFDictionarySetValue(entry, CFSTR("SessionInfo"), extraRows);
    CFRelease(extraRows);
    assert(readConsoleFacts(entry, 0, 1).state() == Console::LockHint);
    auto reversed = CFArrayCreate(nullptr, extra, 2, &kCFTypeArrayCallBacks);
    CFDictionarySetValue(entry, CFSTR("SessionInfo"), reversed);
    CFRelease(reversed);
    assert(readConsoleFacts(entry, 0, 1).state() == Console::LockedLogin);
    // Replay the two short cumulative CPU deltas at a range of wall times.
    // The field timestamps were only precise to a second. This establishes
    // detector behavior, not the preflight media state or any energy saving.
    for (uint64_t elapsed : {1000ull, 1250ull, 1500ull}) {
        Detector detector;
        Sample s{1, {{33, 9, 1}, 0, true}, {{77, 11, 6}, 0, true}};
        assert(!detector.observe(s));
        for (unsigned audio : {800u, 810u}) {
            s.nowNs += elapsed * 1000000;
            s.audio.cpuNs += audio * 1000000ull;
            s.config.cpuNs += 350000000;
            assert(detector.observe(s) == (audio == 810));
        }
    }
    puts("PASS TB710FU console replay: locked OnConsole user, inactive row, reverse order and vetoes");
    CFDictionarySetValue(user, CFSTR("kCGSSessionOnConsoleKey"), kCFBooleanFalse);
    assert(readConsoleFacts(entry, 0, 1).state() == Console::LockedLogin);
    CFDictionarySetValue(entry, CFSTR("CGSSessionScreenIsLocked"), kCFBooleanFalse);
    assert(readConsoleFacts(entry, 0, 1).state() == Console::LockHint);
    CFDictionarySetValue(entry, CFSTR("CGSSessionScreenIsLocked"), CFSTR("TRUE"));
    assert(readConsoleFacts(entry, 0, 1).state() == Console::LockHint);
    CFDictionaryRemoveValue(entry, CFSTR("CGSSessionScreenIsLocked"));
    CFDictionarySetValue(other, CFSTR("kCGSessionLoginDoneKey"), kCFBooleanTrue);
    assert(readConsoleFacts(entry, 0, 1).state() == Console::LockHint);
    CFDictionaryRemoveValue(entry, CFSTR("SessionInfo"));
    assert(readConsoleFacts(entry, 0).state() == Console::Login);
    CFRelease(entry); CFRelease(rows); CFRelease(user); CFRelease(other);
    CFRelease(zero); CFRelease(current);
}

static void accessoryTest() {
    for (int test = 0; test < 6; ++test) {
        auto list = [&](int *pids, size_t) {
            pids[0] = 1;
            pids[1] = 77;
            return test == 0 ? 4096 : test == 1 ? 0 : 2;
        };
        auto info = [&](int pid, int, int, proc_bsdshortinfo *p, size_t n) -> int {
            assert(pid == 77);
            if (test < 4) { errno = test == 2 ? EPERM : ESRCH; return 0; }
            strlcpy(p->pbsi_comm, test == 4 ? "audioaccessoryd" : "audiomxd", sizeof(p->pbsi_comm));
            return static_cast<int>(n);
        };
        assert(inventory(list, info).status() == (test < 3 ? Accessory::Unknown :
                           test == 4 ? Accessory::Present : Accessory::Absent));
    }
    for (int total : {2, 3}) {
        auto list = [=](int *pids, size_t) {
            for (int i = 0; i < total; ++i) pids[i] = 10 + i;
            return total;
        };
        auto info = [](int pid, int, int, proc_bsdshortinfo *p, size_t n) {
            strlcpy(p->pbsi_comm, pid == 11 ? "configd" : "audiomxd", sizeof(p->pbsi_comm));
            return static_cast<int>(n);
        };
        const auto inv = inventory(list, info);
        Sample s{1, {{10, 1, 1}, 0, true}, {{11, 1, 1}, 0, true}};
        assert(inv.singlePair(s) == (total == 2));
        ++s.config.id.pid;
        assert(!inv.singlePair(s));
    }
}

static void controllerTest() {
    const auto tmp = getenv("TMPDIR");
    assert(tmp && *tmp);
    std::string directory = std::string(tmp) + "/opd-guard.XXXXXX";
    assert(mkdtemp(directory.data()));
    const auto lock = directory + "/control";
    const auto link = directory + "/alias";
    int fd = controllerLock(lock.c_str());
    assert(fd >= 0 && controllerLock(lock.c_str()) < 0);
    assert(!symlink(lock.c_str(), link.c_str()) && controllerLock(link.c_str()) < 0);
    int fds[2];
    assert(!pipe(fds));
    const pid_t pid = fork();
    assert(pid >= 0);
    if (!pid) {
        close(fds[1]);
        char c;
        _exit(read(fds[0], &c, 1) == 0 ? 0 : 1);
    }
    close(fds[0]);
    close(fd); // the recovery child is now the sole owner
    assert(controllerLock(lock.c_str()) < 0);
    close(fds[1]);
    int status;
    assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
    fd = controllerLock(lock.c_str());
    assert(fd >= 0); close(fd);
    assert(!unlink(link.c_str()) && !unlink(lock.c_str()) && !rmdir(directory.c_str()));

    auto list = [](int *pids, size_t) { pids[0]=11; pids[1]=12; return 2; };
    auto info = [](int, int, int, proc_bsdshortinfo *p, size_t n) {
        strlcpy(p->pbsi_comm, "tb710fu-audiomxd-guard", sizeof(p->pbsi_comm));
        return static_cast<int>(n);
    };
    assert(!inventory(list, info, 11, 12).otherGuard);
    assert(inventory(list, info, 11, 13).otherGuard);
}

static void recoveryTest() {
    const Identity id{42, 91, 8};
    for (int mode = 0; mode < 7; ++mode) {
        int probes = 0, delays = 0, signals = 0;
        auto read = [&](int pid) -> Reading {
            assert(pid == id.pid);
            ++probes;
            if (mode == 1 && probes <= 20) return {id, 0, true, false};
            if (mode == 2) return {{pid, 91, 9}, 0, false, true};
            if (mode == 3) return {id, 0, true, false};
            if (mode >= 4 || probes <= 12) return {};
            return {id, 0, false, true};
        };
        auto signal = [&](int pid, int sig) {
            assert(pid == id.pid);
            if (!sig && mode == 5) { errno = ESRCH; return -1; }
            if (sig) { assert(sig == SIGCONT); ++signals; }
            return 0;
        };
        const bool ok = resumeChecked(id, mode != 6, read, signal, [&] { ++delays; });
        assert(ok == (mode != 4 && mode != 6));
        assert(signals == (mode < 2 ? 1 : 0));
        const int expected[] = {12,20,0,100,100,0,4};
        assert(delays == expected[mode]);
    }
}

static void mediaTest() {
    AudioDeviceID outputs[] = {1, 2, 3};
    for (auto last : {Activity::Unknown, Activity::Busy, Activity::Idle}) {
        auto probe = [=](AudioDeviceID id) { return id == 3 ? last : Activity::Idle; };
        assert(deviceActivity(outputs, 3, probe) == last);
        assert(deviceActivity(outputs, 0, probe) == Activity::Unknown);
    }
    int level = 1;
    auto number = CFNumberCreate(nullptr, kCFNumberIntType, &level);
    auto a = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks,
                                      &kCFTypeDictionaryValueCallBacks);
    const void *items[] = {a};
    auto list = CFArrayCreate(nullptr, items, 1, &kCFTypeArrayCallBacks);
    auto state = [&] {
        auto current = Activity::Idle;
        checkAssertions(nullptr, list, &current);
        return current;
    };
    assert(state() == Activity::Unknown);
    CFDictionarySetValue(a, kIOPMAssertionLevelKey, number);
    CFDictionarySetValue(a, kIOPMAssertionTypeKey, CFSTR("PreventUserIdleSystemSleep"));
    CFDictionarySetValue(a, kIOPMAssertionNameKey, CFSTR("Display is on"));
    assert(state() == Activity::Idle);
    CFDictionarySetValue(a, kIOPMAssertionNameKey, CFSTR("CoreAudio device"));
    assert(state() == Activity::Busy);
    CFDictionarySetValue(a, kIOPMAssertionNameKey, CFSTR("work"));
    CFDictionarySetValue(a, kIOPMAssertionTypeKey, CFSTR("PreventSystemSleep"));
    assert(state() == Activity::Busy);
    CFRelease(list); CFRelease(a); CFRelease(number);
}

static void monitorTest(int mode, const char *path) {
    int fds[2];
    assert(pipe(fds) == 0);
    const auto pid = fork();
    assert(pid >= 0);
    if (!pid) {
        close(fds[0]);
        close(fds[1]);
        raise(SIGSTOP);
        _exit(0);
    }
    int status = 0;
    assert(waitpid(pid, &status, WUNTRACED) == pid && WIFSTOPPED(status));
    auto id = inspect(pid, path);
    assert(!id.running && id.id.valid());
    assert(beginHold(fds[1], id.id, [] { return true; }) == Handoff::Paused);
    if (mode == 0) assert(record(fds[1], {}));
    if (mode != 2) close(fds[1]);
    unsigned resumes = 0;
    int rc = backup(fds[0], [&](Identity token) {
        assert(token.pid == pid && token == inspect(pid, path).id);
        ++resumes;
        return resumeChecked(token, true, [&](int target) { return inspect(target, path); },
            [&](int target, int sig) { assert(target == pid); return kill(target, sig); },
            [] { usleep(10000); });
    });
    assert(rc == (mode != 0) && resumes == static_cast<unsigned>(mode != 0));
    if (mode == 0) assert(kill(pid, SIGCONT) == 0);
    if (mode == 2) close(fds[1]);
    close(fds[0]);
    assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

static void beforeStop(const char *path) {
    int fds[2];
    assert(pipe(fds) == 0);
    bool called = false;
    const auto id = inspect(getpid(), path).id;
    assert(beginHold(-1, id, [&] { called = true; return true; }) == Handoff::Failed);
    assert(!called);
    assert(beginHold(fds[1], id, [] { return false; }) == Handoff::Rejected);
    close(fds[1]);
    assert(!backup(fds[0], [](Identity) { assert(false); return false; }));
    close(fds[0]);
    assert(pipe(fds) == 0);
    assert(record(fds[1], id));
    close(fds[1]); // controller died between registration and signal
    assert(backup(fds[0], [&](Identity token) {
        auto current = inspect(getpid(), path);
        assert(token == current.id && current.running && !current.stopped);
        return true;
    }) == 1);
    close(fds[0]);
}

int main() {
    alarm(15);
    char path[PROC_PIDPATHINFO_MAXSIZE]{};
    assert(proc_pidpath(getpid(), path, sizeof(path)) > 0);
    assert(!inspect(getpid(), kAudio).id.valid());
    assert(!inspect(getpid(), kConfig).id.valid());
    const auto t = nanos(mach_continuous_time());
    const auto a = inspect(getpid(), path);
    while (nanos(mach_continuous_time()) - t < 120000000) {}
    const auto b = inspect(getpid(), path);
    const auto dt = nanos(mach_continuous_time()) - t;
    assert(a.running && b.running && a.id == b.id && b.cpuNs > a.cpuNs);
    const auto percent = 100 * (b.cpuNs - a.cpuNs) / dt;
    printf("self CPU=%llu%%\n", static_cast<unsigned long long>(percent));
    assert(percent > 30 && percent < 120);
    beforeStop(path);
    controllerTest();
    recoveryTest();
    puts("PASS single controller through backup exit, delayed STOP, transient lookup and PID reuse");
    monitorTest(0, path);
    monitorTest(1, path);
    monitorTest(2, path);
    consoleTest();
    accessoryTest();
    mediaTest();
    puts("PASS multi-user, duplicate processes, all-device activity and sleep assertion vetoes");
    puts("PASS typed console, mixed login flags and accessory presence, visibility and truncation");
    puts("PASS own children only: failed handoff, pre-stop EOF, disarm, owner EOF, delayed controller");
}
