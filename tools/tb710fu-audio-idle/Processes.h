// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "Policy.h"
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <libproc.h>
#include <mach/mach_time.h>
#include <sys/file.h>
#include <sys/proc.h>
#include <sys/stat.h>
#include <unistd.h>

namespace tb_idle {
constexpr char kAudio[] = "/usr/libexec/audiomxd";
constexpr char kConfig[] = "/usr/libexec/configd";

// The standalone and bundled controllers share one advisory lock. The
// recovery child inherits the open description and keeps it until recovery
// finishes. Never truncate, write a PID or unlink a live lock inode.
inline int controllerLock(const char *path) {
    const int fd = open(path, O_CREAT | O_RDWR | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600);
    if (fd < 0) return -1;
    struct stat st{};
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == geteuid() &&
        st.st_nlink == 1 && !(st.st_mode & 0022) && !flock(fd, LOCK_EX | LOCK_NB)) return fd;
    close(fd);
    return -1;
}

inline uint64_t nanos(uint64_t ticks) {
    static const auto tb = []{
        mach_timebase_info_data_t info{};
        mach_timebase_info(&info);
        return info;
    }();
    return static_cast<uint64_t>(static_cast<__uint128_t>(ticks) * tb.numer / tb.denom);
}

// PROC_PIDTASKALLINFO gives the start time, state and counters in one snapshot.
// On this XNU both task totals and mach_continuous_time are absolute-time ticks.
enum class Lookup { Missing, Denied, Short, Path, Identity, OK };
inline const char *lookupLabel(Lookup s) {
    switch (s) {
    case Lookup::Denied: return "denied";
    case Lookup::Short: return "snapshot";
    case Lookup::Path: return "path";
    case Lookup::Identity: return "identity";
    case Lookup::OK: return "ok";
    default: return "missing";
    }
}
inline Reading inspect(int pid, const char *path, Lookup *lookup = nullptr) {
    auto mark = [&](Lookup status) { if (lookup) *lookup = status; };
    mark(Lookup::Missing);
    if (pid <= 1) return {};
    proc_taskallinfo info{};
    char actual[PROC_PIDPATHINFO_MAXSIZE]{};
    errno = 0;
    if (proc_pidinfo(pid, PROC_PIDTASKALLINFO, 0, &info, sizeof(info)) != sizeof(info)) {
        mark(errno == EPERM || errno == EACCES ? Lookup::Denied : Lookup::Short);
        return {};
    }
    errno = 0;
    if (proc_pidpath(pid, actual, sizeof(actual)) <= 0 || strcmp(actual, path)) {
        mark(errno == EPERM || errno == EACCES ? Lookup::Denied : Lookup::Path);
        return {};
    }
    if (info.pbsd.pbi_pid != static_cast<unsigned>(pid) ||
        strncmp(info.pbsd.pbi_comm, strrchr(path, '/') + 1, sizeof(info.pbsd.pbi_comm))) {
        mark(Lookup::Identity);
        return {};
    }
    mark(Lookup::OK);
    auto &p = info.pbsd;
    return {{pid, p.pbi_start_tvsec, p.pbi_start_tvusec},
            nanos(info.ptinfo.pti_total_user + info.ptinfo.pti_total_system),
            p.pbi_status == SRUN || p.pbi_status == SSLEEP, p.pbi_status == SSTOP};
}

inline Sample readPair() {
    static int audio, config;
    auto a = inspect(audio, kAudio);
    auto c = inspect(config, kConfig);
    if (!a.id.valid() || !c.id.valid()) {
        int pids[4096];
        const int n = proc_listallpids(pids, sizeof(pids));
        if (n <= 0 || n >= 4096) return {};
        for (int i = 0; i < n && (!a.id.valid() || !c.id.valid()); ++i) {
            proc_bsdshortinfo p{};
            if (pids[i] <= 1 || proc_pidinfo(pids[i], PROC_PIDT_SHORTBSDINFO, 0,
                                            &p, sizeof(p)) != sizeof(p)) continue;
            if (!strcmp(p.pbsi_comm, "audiomxd")) a = inspect(pids[i], kAudio);
            if (!strcmp(p.pbsi_comm, "configd")) c = inspect(pids[i], kConfig);
        }
        audio = a.id.pid;
        config = c.id.pid;
    }
    return {nanos(mach_continuous_time()), a, c};
}

enum class Accessory { Unknown, Absent, Present };
struct Inventory {
    int audio = 0, config = 0;
    unsigned audioCount = 0, configCount = 0;
    bool complete = false, accessory = false, otherGuard = false;
    Accessory status() const {
        return accessory ? Accessory::Present : (complete ? Accessory::Absent : Accessory::Unknown);
    }
    bool singlePair(const Sample &s) const {
        return complete && audioCount == 1 && configCount == 1 && s.valid() &&
               audio == s.audio.id.pid && config == s.config.id.pid;
    }
};

// Short names can veto an action, never authorize one. Every opt-in pulse
// needs a complete list, one candidate each and exact path + identity checks.
template<class List, class Info>
inline Inventory inventory(List list, Info info, int self = -1, int backupPid = -1) {
    Inventory found;
    int pids[4096];
    const int n = list(pids, sizeof(pids));
    if (n <= 0 || n >= 4096) return found;
    found.complete = true;
    for (int i = 0; i < n; ++i) {
        proc_bsdshortinfo p{};
        if (pids[i] <= 1) continue;
        errno = 0;
        if (info(pids[i], PROC_PIDT_SHORTBSDINFO, 0, &p, sizeof(p)) != sizeof(p)) {
            if (errno == ESRCH) continue;
            found.complete = false;
            continue;
        }
        if (!strncmp(p.pbsi_comm, "audioaccessoryd", sizeof(p.pbsi_comm))) found.accessory = true;
        // Earlier foreground helpers do not take the lock. A matching short
        // name can veto control only. Do not inspect arguments or signal them.
        if (pids[i] != self && pids[i] != backupPid &&
            !strncmp(p.pbsi_comm, "tb710fu-audiomxd-guard", sizeof(p.pbsi_comm)-1))
            found.otherGuard = true;
        if (!strncmp(p.pbsi_comm, "audiomxd", sizeof(p.pbsi_comm))) {
            ++found.audioCount;
            found.audio = pids[i];
        }
        if (!strncmp(p.pbsi_comm, "configd", sizeof(p.pbsi_comm))) {
            ++found.configCount;
            found.config = pids[i];
        }
    }
    return found;
}

// A changed identity no longer belongs to us. On a transient lookup failure,
// leave the backup armed instead of silently discarding a successful stop.
template<class Read, class Signal, class Delay>
inline bool resumeChecked(Identity id, bool backupOnly, Read read, Signal signal, Delay delay) {
    if (!id.valid()) return true;
    // The PM callback retains its short deadline. Only a controller loss or
    // timeout can spend up to one second retrying in the recovery child.
    const int attempts = backupOnly ? 101 : 5;
    for (int n = 0; n < attempts; ++n) {
        auto current = read(id.pid);
        if (current.id.valid()) {
            if (!(current.id == id)) return true;
            // The backup record precedes STOP. Allow delivery to settle on
            // early EOF and never signal a running target from the backup.
            if (!backupOnly || current.stopped) {
                if (!signal(id.pid, SIGCONT) || errno == ESRCH) return true;
            } else if (n + 1 == attempts && current.running) {
                return true;
            }
        } else if (signal(id.pid, 0) < 0 && errno == ESRCH) {
            return true;
        }
        if (n + 1 < attempts) delay();
    }
    return false;
}
inline bool resumeOwned(Identity id, bool backupOnly = false) {
    return resumeChecked(id, backupOnly, [](int pid) { return inspect(pid, kAudio); },
                         [](int pid, int sig) { return kill(pid, sig); }, [] { usleep(10000); });
}
} // namespace tb_idle
