// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "Policy.h"
#include <CoreFoundation/CoreFoundation.h>

namespace tb_idle {
inline bool lockFlag(CFTypeRef row) {
    return row && CFGetTypeID(row) == CFDictionaryGetTypeID() &&
        CFDictionaryGetValue(static_cast<CFDictionaryRef>(row),
                             CFSTR("CGSSessionScreenIsLocked")) == kCFBooleanTrue;
}

// Only a typed lock flag is an observation. Never take the login name or UID
// from a background session. Collect no user names, audit IDs or raw records.
inline ConsoleFacts readConsoleFacts(CFTypeRef entry, int owner, int ioLocked = -1) {
    ConsoleFacts result;
    result.owner = owner;
    result.ioLocked = ioLocked;
    if (!entry || CFGetTypeID(entry) != CFDictionaryGetTypeID()) return result;
    auto d = static_cast<CFDictionaryRef>(entry);
    auto name = static_cast<CFStringRef>(CFDictionaryGetValue(d, CFSTR("Name")));
    auto uid = static_cast<CFNumberRef>(CFDictionaryGetValue(d, CFSTR("UID")));
    result.named = name && CFGetTypeID(name) == CFStringGetTypeID() && CFStringGetLength(name) > 0;
    result.loginWindow = result.named && CFEqual(name, CFSTR("loginwindow"));
    if (!uid || CFGetTypeID(uid) != CFNumberGetTypeID() || CFNumberIsFloatType(uid) ||
        !CFNumberGetValue(uid, kCFNumberIntType, &result.uid)) result.uid = -1;
    result.topLock = result.lockSeen = lockFlag(d);
    const auto topFlag = CFDictionaryGetValue(d, CFSTR("CGSSessionScreenIsLocked"));
    if (topFlag && !result.topLock && topFlag != kCFBooleanFalse) result.malformed = true;
    auto rows = static_cast<CFArrayRef>(CFDictionaryGetValue(d, CFSTR("SessionInfo")));
    if (rows && CFGetTypeID(rows) == CFArrayGetTypeID()) {
        for (CFIndex i = 0; i < CFArrayGetCount(rows); ++i) {
            auto row = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(rows, i));
            if (!row || CFGetTypeID(row) != CFDictionaryGetTypeID()) {
                result.malformed = true;
                continue;
            }
            auto flag = [&](CFStringRef k, bool required = false) {
                auto v = CFDictionaryGetValue(row, k);
                if (v != kCFBooleanTrue && v != kCFBooleanFalse && (v || required))
                    result.malformed = true;
                return v == kCFBooleanTrue;
            };
            const bool locked = flag(CFSTR("CGSSessionScreenIsLocked"));
            result.lockSeen |= locked;
            if (!flag(CFSTR("kCGSessionLoginDoneKey"), true)) {
                ++result.otherRows;
                auto current = CFDictionaryGetValue(row, CFSTR("kCGSSessionOnConsoleKey"));
                if (current == kCFBooleanFalse && !locked) ++result.inactiveRows;
                if (current && current != kCFBooleanFalse && current != kCFBooleanTrue)
                    result.malformed = true;
                continue;
            }
            ++result.logged;
            if (locked) ++result.lockedUsers;
            if (topFlag == kCFBooleanTrue &&
                CFDictionaryGetValue(row, CFSTR("CGSSessionScreenIsLocked")) == kCFBooleanFalse)
                result.malformed = true;
            // The store uses CGS for OnConsole and CG for LoginDone on 26C5035r.
            result.userOnConsole |= flag(CFSTR("kCGSSessionOnConsoleKey"), true);
        }
    }
    if (topFlag == kCFBooleanFalse && result.lockedUsers) result.malformed = true;
    return result;
}
} // namespace tb_idle
