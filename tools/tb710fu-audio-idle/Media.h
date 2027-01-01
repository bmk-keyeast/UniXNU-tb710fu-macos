// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <CoreAudio/CoreAudio.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/pwr_mgt/IOPMLib.h>
#include <sys/sysctl.h>
#include <cstring>

namespace tb_idle {
// All checks are advisory vetoes. Unknown is never equivalent to idle.
// Do not open a stream, select a device or read samples.
enum class Activity : int { Unknown = -1, Idle = 0, Busy = 1 };

inline int consoleLocked() {
    auto root = IORegistryGetRootEntry(kIOMainPortDefault);
    if (!root) return -1;
    auto flag = IORegistryEntryCreateCFProperty(root, CFSTR("IOConsoleLocked"), nullptr, 0);
    IOObjectRelease(root);
    const int locked = flag == kCFBooleanTrue ? 1 : flag == kCFBooleanFalse ? 0 : -1;
    if (flag) CFRelease(flag);
    return locked;
}

inline int screenOff() {
    // Only controllers used with a board that reports an actual dark LCD.
    char line[512]{};
    size_t bytes = sizeof(line);
    if (sysctlbyname("kern.tb710fu_standby_status", line, &bytes, nullptr, 0) ||
        !bytes || bytes > sizeof(line) || line[bytes - 1] || strncmp(line, "v=1 off=", 8) ||
        line[9] != ' ') return -1;
    return line[8] == '1' ? 1 : line[8] == '0' ? 0 : -1;
}

template<class Probe>
Activity deviceActivity(const AudioDeviceID *devices, size_t count, Probe probe) {
    if (!count) return Activity::Unknown;
    for (size_t i = 0; i < count; ++i) {
        if (!devices[i]) return Activity::Unknown;
        const auto state = probe(devices[i]);
        if (state != Activity::Idle) return state;
    }
    return Activity::Idle;
}

inline Activity mediaActivity() {
    AudioObjectPropertyAddress list{kAudioHardwarePropertyDevices,
                                    kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    AudioDeviceID devices[128]{};
    UInt32 bytes = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &list, 0, nullptr, &bytes) ||
        !bytes || bytes % sizeof(AudioDeviceID) || bytes > sizeof(devices)) return Activity::Unknown;
    const auto size = bytes;
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &list, 0, nullptr, &bytes, devices) ||
        bytes != size) return Activity::Unknown;
    return deviceActivity(devices, bytes / sizeof(AudioDeviceID), [](AudioDeviceID id) {
        AudioObjectPropertyAddress running{kAudioDevicePropertyDeviceIsRunningSomewhere,
                                           kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
        UInt32 value = 0, n = sizeof(value);
        if (AudioObjectGetPropertyData(id, &running, 0, nullptr, &n, &value) ||
            n != sizeof(value)) return Activity::Unknown;
        return value ? Activity::Busy : Activity::Idle;
    });
}

inline void checkAssertions(const void *, const void *value, void *context) {
    auto &state = *static_cast<Activity *>(context);
    if (state != Activity::Idle) return;
    auto list = static_cast<CFArrayRef>(value);
    if (!list || CFGetTypeID(list) != CFArrayGetTypeID()) { state = Activity::Unknown; return; }
    for (CFIndex i = 0; i < CFArrayGetCount(list); ++i) {
        auto a = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(list, i));
        if (!a || CFGetTypeID(a) != CFDictionaryGetTypeID()) { state = Activity::Unknown; return; }
        auto type = static_cast<CFStringRef>(CFDictionaryGetValue(a, kIOPMAssertionTypeKey));
        auto level = static_cast<CFNumberRef>(CFDictionaryGetValue(a, kIOPMAssertionLevelKey));
        int on = 0;
        if (!type || CFGetTypeID(type) != CFStringGetTypeID() || !level ||
            CFGetTypeID(level) != CFNumberGetTypeID() ||
            !CFNumberGetValue(level, kCFNumberIntType, &on)) { state = Activity::Unknown; return; }
        if (!on) continue;
        if (CFEqual(type, CFSTR("PreventSystemSleep"))) { state = Activity::Busy; return; }
        auto name = static_cast<CFStringRef>(CFDictionaryGetValue(a, kIOPMAssertionNameKey));
        if (!name || CFGetTypeID(name) != CFStringGetTypeID()) continue;
        auto contains = [&](CFStringRef word) {
            return CFStringFind(name, word, kCFCompareCaseInsensitive).location != kCFNotFound;
        };
        if (contains(CFSTR("audio")) || contains(CFSTR("playback")) || contains(CFSTR("recording"))) {
            state = Activity::Busy;
            return;
        }
    }
}

inline Activity assertionActivity() {
    CFDictionaryRef assertions = nullptr;
    if (IOPMCopyAssertionsByProcess(&assertions) != kIOReturnSuccess || !assertions)
        return Activity::Unknown;
    Activity state = Activity::Idle;
    CFDictionaryApplyFunction(assertions, checkAssertions, &state);
    CFRelease(assertions);
    return state;
}
} // namespace tb_idle
