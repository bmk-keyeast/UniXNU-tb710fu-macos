// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPDUnlockMechanism.mm — Production macOS 27.3 AuthorizationPlugin for OPPO Pad Mini (OPD2515).
//
// Runs inside SecurityAgentHelper-arm64 (mechanism: OPDUnlockPlugin:pin, replacing loginwindow:login).
// Architecture empirically verified in Phase U1 on 26C5035r:
//   - Communicates with root LaunchDaemon opd-unlockd over /var/run/org.unixnu.opdunlock.sock
//   - Acquires direct touch mode via opd-unlockd (root kDevControl 0x27c6:0x9969) on Invoke,
//     and seamlessly restores trackpad mode on unlock/deactivate
//   - Renders fullscreen Liquid Glass NSWindow (canBecomeVisibleWithoutLogin=YES) supporting
//     4/6-digit PIN, 3x3 Pattern, and built-in Native Password + Touch QWERTY fallback
//   - Injects kAuthorizationEnvironmentUsername + kAuthorizationEnvironmentPassword into
//     AuthorizationContext and immediately wipes buffers with secureZero()
//   - Exposes OPDUnlockProvider callback abstraction for future Apple Watch BLE IRK proximity unlock

#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Security/AuthorizationPlugin.h>
#import <Security/AuthorizationTags.h>
#import <os/log.h>

#include <dlfcn.h>
#include <errno.h>
#include <math.h>
#include <memory>
#include <pwd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <string>

#include "OPDUnlockCore.h"
#include "OPDLoginRpc.h"
#include "OPDUnlockPresentation.h"
#include "../../TB710FUDisplay.h"
#include <sys/sysctl.h>
#include "OPDUnlockBridge.h"

using namespace opd_unlock;

namespace {

static constexpr const char *kDaemonSockPath = "/var/run/org.unixnu.opdunlock.sock";

void pluginLog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void pluginLog(const char *fmt, ...) {
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    os_log(OS_LOG_DEFAULT, "[OPDUnlockPlugin] %{public}s", msg);
}

bool daemonRpc(const std::string &request, std::string &reply) {
    return loginRpc(kDaemonSockPath, request, reply, RpcClock::now() + std::chrono::seconds(4));
}

bool devAutoLoginRequested() {
    char args[2048] = {};
    size_t len = sizeof(args) - 1;
    if (sysctlbyname("kern.bootargs", args, &len, nullptr, 0) != 0) return false;
    return bootArgsHasFlag(args, "autologin", "1");
}

std::string resolveFallbackUsername() {
    @autoreleasepool {
        NSDictionary *d = [NSDictionary dictionaryWithContentsOfFile:@"/Library/Preferences/com.apple.loginwindow.plist"];
        for (NSString *key in @[@"lastUserName", @"autoLoginUser"]) {
            NSString *u = d[key];
            if ([u isKindOfClass:[NSString class]] && u.length > 0) {
                const char *cs = [u UTF8String];
                if (cs && *cs && cs[0] != '_' && strcmp(cs, "root") != 0 && strcmp(cs, "Guest") != 0) {
                    return std::string(cs);
                }
            }
        }
    }
    setpwent();
    std::string found;
    while (struct passwd *pw = getpwent()) {
        if (!pw->pw_name || !pw->pw_dir) continue;
        if (pw->pw_uid < 501u || pw->pw_uid >= 65534u) continue;
        if (pw->pw_name[0] == '_') continue;
        if (strcmp(pw->pw_name, "Guest") == 0 || strcmp(pw->pw_name, "nobody") == 0) continue;
        if (strncmp(pw->pw_dir, "/Users/", 7) != 0) continue;
        found = pw->pw_name;
        break;
    }
    endpwent();
    return found;
}

typedef CGError (*SLSSetDisplayRotationFn)(CGDirectDisplayID display, uint32_t rotation);

CGError callSLSSetDisplayRotation(CGDirectDisplayID d, uint32_t deg) {
    static SLSSetDisplayRotationFn fn = nullptr;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        void *h = dlopen("/System/Library/PrivateFrameworks/SkyLight.framework/SkyLight", RTLD_LAZY);
        if (h) fn = reinterpret_cast<SLSSetDisplayRotationFn>(dlsym(h, "SLSSetDisplayRotation"));
    });
    if (!fn) return kCGErrorNotImplemented;
    return fn(d, deg);
}

uint32_t readLiveDisplayRotationDeg(CGDirectDisplayID d) {
    return normalizeDisplayRotationDeg(static_cast<int>(llround(CGDisplayRotation(d))));
}

uint32_t readLiveEffectiveScaleMilli(CGDirectDisplayID d) {
    CGDisplayModeRef cur = CGDisplayCopyDisplayMode(d);
    if (!cur) return 0u;
    size_t w = CGDisplayModeGetWidth(cur), h = CGDisplayModeGetHeight(cur);
    CGDisplayModeRelease(cur);
    size_t shortSide = (w < h) ? w : h;
    if (shortSide == 0u) return 0u;
    double eff = 2000.0 / static_cast<double>(shortSide);
    return clampDisplayScaleMilli(static_cast<uint32_t>(llround(eff * 1000.0)));
}

void applyHiDPIScaleForSession(CGDirectDisplayID d, uint32_t targetScaleMilli) {
    if (targetScaleMilli < 1000u) return;
    CGDisplayModeRef cur = CGDisplayCopyDisplayMode(d);
    if (!cur) return;
    size_t cw = CGDisplayModeGetWidth(cur), ch = CGDisplayModeGetHeight(cur);
    bool landscape = (cw > ch);
    double hz = CGDisplayModeGetRefreshRate(cur);
    CGDisplayModeRelease(cur);

    double targetEff = static_cast<double>(targetScaleMilli) / 1000.0;
    size_t shortTarget = static_cast<size_t>(llround(2000.0 / targetEff));
    size_t longTarget  = static_cast<size_t>(llround(3200.0 / targetEff));
    size_t tw = landscape ? longTarget : shortTarget;
    size_t th = landscape ? shortTarget : longTarget;
    if (cw == tw && ch == th) return;

    NSDictionary *opts = @{ (__bridge NSString *)kCGDisplayShowDuplicateLowResolutionModes: @YES };
    CFArrayRef modes = CGDisplayCopyAllDisplayModes(d, (__bridge CFDictionaryRef)opts);
    if (!modes) return;

    CGDisplayModeRef best = nullptr;
    for (CFIndex i = 0; i < CFArrayGetCount(modes); ++i) {
        CGDisplayModeRef m = reinterpret_cast<CGDisplayModeRef>(
            const_cast<void *>(CFArrayGetValueAtIndex(modes, i)));
        size_t w = CGDisplayModeGetWidth(m), h = CGDisplayModeGetHeight(m);
        size_t pw = CGDisplayModeGetPixelWidth(m);
        if (pw != w * 2u || CGDisplayModeGetPixelHeight(m) != h * 2u || w != tw || h != th) continue;
        if (fabs(CGDisplayModeGetRefreshRate(m) - hz) > 0.5) continue;
        best = m;
        break;
    }
    if (best) {
        CGDisplayConfigRef cfg = nullptr;
        if (CGBeginDisplayConfiguration(&cfg) == kCGErrorSuccess && cfg) {
            CGError err = CGConfigureDisplayWithDisplayMode(cfg, d, best, nullptr);
            if (err == kCGErrorSuccess) err = CGCompleteDisplayConfiguration(cfg, kCGConfigureForSession);
            else CGCancelDisplayConfiguration(cfg);
            pluginLog("Align HiDPI mode %zux%zu (target=%u/1000) -> err=%d",
                      CGDisplayModeGetWidth(best), CGDisplayModeGetHeight(best),
                      targetScaleMilli, static_cast<int>(err));
        }
    }
    CFRelease(modes);
}

NSScreen *loginScreen(CGDirectDisplayID panel) {
    // NSWindow uses global AppKit coordinates. CGDisplayBounds uses a
    // top-left origin and can point off-screen with vertically stacked panels.
    const CGDirectDisplayID mirror = panel ? CGDisplayMirrorsDisplay(panel) : kCGNullDirectDisplay;
    for (NSScreen *screen in [NSScreen screens]) {
        uint32_t sid = [screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue];
        if (sid && (sid == panel || sid == mirror)) return screen;
    }
    // Keep the login UI accessible during hot-plug without reconfiguring an
    // unidentified external display.
    return [NSScreen mainScreen] ?: [[NSScreen screens] firstObject];
}

} // namespace

// Window subclass that accepts key/touch focus cleanly on the pre-login console
@interface OPDUnlockWindow : NSWindow
@end
@implementation OPDUnlockWindow
- (BOOL)canBecomeKeyWindow { return YES; }
- (BOOL)canBecomeMainWindow { return YES; }
@end

// Future-proof unlock provider protocol (PIN / Pattern / Native / Apple Watch BLE IRK)
@protocol OPDUnlockProvider <NSObject>
@property (nonatomic, readonly) NSString *providerName;
- (void)startWithUnlockHandler:(void (^)(NSString *username, NSString *password))handler;
- (void)stop;
@end

struct OPDUnlockPluginCtx {
    const AuthorizationCallbacks *callbacks;
};

struct OPDUnlockMechCtx {
    OPDUnlockPluginCtx *plugin;
    AuthorizationEngineRef engine;
    char mechId[64];
    OPDUnlockWindow * __strong window;
    NSView * __strong preparedHost;
    id __strong screenObserver;
    UnlockPresentation presentation;
    long long prepareMs = 0;
    bool completed;
    DisplayAlignState targetDisplayState;
    uint32_t realignRetries;
    std::vector<id<OPDUnlockProvider>> extraProviders;
};

using OPDMechanism = std::shared_ptr<OPDUnlockMechCtx>;

static long long elapsedMs(RpcClock::time_point begin, RpcClock::time_point end) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(end - begin).count();
}

static void releaseTouchAsync(const OPDMechanism &m) {
    if (!m->presentation.takeTouchRelease()) return;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        std::string resp;
        daemonRpc("{\"cmd\":\"touch_release\"}", resp);
    });
}

static void teardownUnlockWindow(const OPDMechanism &m) {
    // Always on the main thread, even if authd destroys us from another queue.
    OPDUnlockWindow *win = m->window;
    id obs = m->screenObserver;
    m->preparedHost = nil;
    m->window = nil;
    m->screenObserver = nil;
    if (obs) [[NSNotificationCenter defaultCenter] removeObserver:obs];
    [win orderOut:nil];
    [win close];
}

static void completeUnlock(const OPDMechanism &m,
                           const std::string &username,
                           std::string &password,
                           const char *providerTag) {
    if (!m || !m->presentation.active() || m->completed) {
        secureZeroString(password);
        return;
    }
    m->completed = true;

    for (auto &prov : m->extraProviders) {
        [prov stop];
    }
    m->extraProviders.clear();

    // Release touch mode asynchronously so main-thread SetResult(Allow) never blocks on daemon mutex.
    releaseTouchAsync(m);

    // Keep the fullscreen frosted-wallpaper window visible showing the "已解锁，正在进入桌面..."
    // state during the ~0.5s authd handoff; opdMechDestroy/opdMechDeactivate immediately orderOut+close it.

    AuthorizationValue uv = { username.size() + 1, const_cast<char *>(username.c_str()) };
    AuthorizationValue pv = { password.size() + 1, const_cast<char *>(password.c_str()) };
    OSStatus rcU = m->plugin->callbacks->SetContextValue(
        m->engine, kAuthorizationEnvironmentUsername, kAuthorizationContextFlagExtractable, &uv);
    OSStatus rcP = m->plugin->callbacks->SetContextValue(
        m->engine, kAuthorizationEnvironmentPassword, kAuthorizationContextFlagExtractable, &pv);

    // Immediately erase decrypted password from heap before returning to authd
    secureZeroString(password);

    pluginLog("Unlock completed via provider=%s setUserRc=%d setPassRc=%d",
              providerTag, (int)rcU, (int)rcP);
    m->plugin->callbacks->SetResult(m->engine, kAuthorizationResultAllow);
}

static void prepareUnlockUI(OPDMechanism m, RpcClock::time_point invoked,
                            RpcClock::time_point deadline, bool devBoot);

static OSStatus opdMechInvoke(AuthorizationMechanismRef inMechanism) {
    const auto invoked = RpcClock::now();
    OPDMechanism m = *static_cast<OPDMechanism *>(inMechanism);
    pluginLog("INVOKE mech=%s", m->mechId);

    // 0. Dev cold-boot auto-login fast path: active ONLY when boot-arg autologin=1 AND
    //    macOS native autoLoginUser + /etc/kcpassword are enabled, and strictly once per cold boot.
    //    Subsequent power-button locks (SACSwitchToLoginWindow) / logouts still show PIN/Pattern UI.
    const bool devBoot = devAutoLoginRequested();
    // Budget includes daemon startup, touch acquisition and initial status. Retry only
    // while launchd has not bound the socket. Do not replay a submitted request.
    const auto deadline = RpcClock::now() + std::chrono::seconds(devBoot ? 4 : 2);
    if (devBoot) {
        std::string autoResp;
        bool rpcOk = loginRpc(kDaemonSockPath, "{\"cmd\":\"try_boot_autologin\"}",
                              autoResp, deadline, true);
        if (rpcOk) {
            bool ok = false;
            std::string user, pass;
            (void)json_detail::findJsonBool(autoResp, "ok", ok);
            (void)json_detail::findJsonString(autoResp, "username", user);
            (void)json_detail::findJsonString(autoResp, "password", pass);
            secureZeroString(autoResp);
            if (ok && !user.empty() && !pass.empty()) {
                completeUnlock(m, user, pass, "boot_autologin");
                return noErr;
            }
            secureZeroString(pass);
        }
    }

    // Warm only an empty, unattached host while the daemon prepares the current
    // session. Never reuse a previous status or offer a speculative input page.
    dispatch_async(dispatch_get_main_queue(), ^{
        if (!m->presentation.active()) return;
        const auto start = RpcClock::now();
        NSView *host = OPDPrepareUnlockHost();
        if (!m->presentation.active()) return;
        m->preparedHost = host;
        m->prepareMs = elapsedMs(start, RpcClock::now());
    });
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        @autoreleasepool { prepareUnlockUI(m, invoked, deadline, devBoot); }
    });
    return errAuthorizationSuccess;
}

static void prepareUnlockUI(OPDMechanism m, RpcClock::time_point invoked,
                            RpcClock::time_point deadline, bool devBoot) {
    if (!m->presentation.active()) return;
    const auto started = RpcClock::now();
    // 1. Acquire direct touch mode (switches trackpad -> touch inside root opd-unlockd)
    std::string acqResp;
    if (loginRpc(kDaemonSockPath, "{\"cmd\":\"touch_acquire\"}", acqResp, deadline, !devBoot)) {
        m->presentation.acquiredTouch();
        pluginLog("touch_acquire reply");
    } else {
        pluginLog("touch_acquire skipped (daemon unreachable)");
    }

    if (!m->presentation.active()) {
        releaseTouchAsync(m);
        return;
    }
    const auto touchDone = RpcClock::now();
    // 2. Fetch initial status JSON (fallback to safe native password JSON if daemon unreachable)
    std::string statusResp;
    if (!loginRpc(kDaemonSockPath, "{\"cmd\":\"status\"}", statusResp, deadline)) {
        std::string fallbackUser = resolveFallbackUsername();
        statusResp = "{\"ok\":false,\"vaultPresent\":false,\"vaultCorrupt\":true,\"username\":\"" +
                     json_detail::escape(fallbackUser) +
                     "\",\"pinEnabled\":false,\"pinLength\":4,\"patternEnabled\":false,\"defaultMode\":\"pin\",\"handedness\":\"center\",\"hidePattern\":false,\"failCount\":0,\"cooldownRemaining\":0,\"triesUntilNextLock\":0,\"forceNativePassword\":true}";
        pluginLog("daemon status unreachable -> forcing native password fallback");
    }

    // Decode the whole reply. Invalid UTF-8 or an embedded NUL must not let
    // a truncated message look like a valid unlock or display status.
    NSString *initialJson = [[NSString alloc] initWithBytes:statusResp.data()
                                                    length:statusResp.size()
                                                  encoding:NSUTF8StringEncoding] ?: @"";
    // Parse persisted desktop display alignment state (strictly aligns lockscreen to last desktop orientation)
    DisplayAlignState savedDisplay;
    {
        bool statusOk = false, hasDisp = false;
        uint64_t rot = 0, sc = 2500;
        bool autoRot = true, locked = false, dynVol = true;
        if (initialJson.length && statusResp.find('\0') == std::string::npos &&
            json_detail::findJsonBool(statusResp, "ok", statusOk) && statusOk &&
            json_detail::findJsonBool(statusResp, "displayStatePresent", hasDisp) && hasDisp) {
            (void)json_detail::findJsonU64(statusResp, "displayRotationDeg", rot);
            (void)json_detail::findJsonU64(statusResp, "displayScaleMilli", sc);
            (void)json_detail::findJsonBool(statusResp, "autoRotateEnable", autoRot);
            (void)json_detail::findJsonBool(statusResp, "rotationLocked", locked);
            (void)json_detail::findJsonBool(statusResp, "dynamicVolumeKeys", dynVol);
            savedDisplay.hasSaved          = true;
            savedDisplay.rotationDeg       = normalizeDisplayRotationDeg(static_cast<int>(rot));
            savedDisplay.scaleMilli        = clampDisplayScaleMilli(static_cast<uint32_t>(sc));
            savedDisplay.autoRotateEnable  = autoRot;
            savedDisplay.rotationLocked    = locked;
            savedDisplay.dynamicVolumeKeys = dynVol;
        }
    }
    const auto statusDone = RpcClock::now();

    dispatch_async(dispatch_get_main_queue(), ^{
        if (!m->presentation.active()) return;
        m->targetDisplayState = savedDisplay;
        m->realignRetries = 0u;
        const auto uiStart = RpcClock::now();
        // 3. Strictly align loginwindow display rotation & HiDPI scale to the pre-shutdown/pre-lock
        //    desktop orientation BEFORE creating OPDUnlockWindow so the very first frame is aligned.
        CGDirectDisplayID panel = tb710fuBuiltinDisplayID();
        CGDirectDisplayID mainDisp = panel ?: CGMainDisplayID();
        uint32_t liveDeg = readLiveDisplayRotationDeg(mainDisp);
        uint32_t liveScaleMilli = readLiveEffectiveScaleMilli(mainDisp);
        uint32_t targetDeg = computeLockscreenTargetRotation(savedDisplay, static_cast<int>(liveDeg));
        uint32_t targetScaleMilli = computeLockscreenTargetScaleMilli(savedDisplay, liveScaleMilli);

        if (panel && savedDisplay.hasSaved) {
            if (targetDeg != liveDeg) {
                CGError rotErr = callSLSSetDisplayRotation(mainDisp, targetDeg);
                uint32_t afterDeg = readLiveDisplayRotationDeg(mainDisp);
                pluginLog("Align display rotation: %u -> %u deg (err=%d after=%u)",
                          liveDeg, targetDeg, static_cast<int>(rotErr), afterDeg);
                if (rotErr == 1014) {
                    // WindowServer blocks SLSSetDisplayRotation on loginwindow sessions;
                    // pre-login alignment is driven by system DisplaySets synced by opd-unlockd.
                    m->realignRetries = 2u;
                }
                liveDeg = afterDeg;
                liveScaleMilli = readLiveEffectiveScaleMilli(mainDisp);
            }
            int32_t scaleDiff = static_cast<int32_t>(liveScaleMilli) - static_cast<int32_t>(targetScaleMilli);
            if (targetScaleMilli >= 1000u && (scaleDiff > 25 || scaleDiff < -25)) {
                applyHiDPIScaleForSession(mainDisp, targetScaleMilli);
                liveScaleMilli = readLiveEffectiveScaleMilli(mainDisp);
            }
            // Keep kernel Opd2515DisplayRotation + dynamic volume keys aligned during lockscreen
            uint32_t kernelRot = liveDeg;
            dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
                std::string resp;
                daemonRpc("{\"cmd\":\"apply_kernel_rot\",\"rotationDeg\":" +
                          std::to_string(kernelRot) + "}", resp);
            });
        }

        NSScreen *scr = loginScreen(panel);
        NSRect scrFrame = scr ? scr.frame : NSMakeRect(0, 0, 1024, 640);
        const auto aligned = RpcClock::now();
        if (!m->presentation.active()) return;

        OPDUnlockWindow *win = [[OPDUnlockWindow alloc]
            initWithContentRect:scrFrame
                      styleMask:NSWindowStyleMaskBorderless
                        backing:NSBackingStoreBuffered
                          defer:NO];
        win.backgroundColor = [NSColor blackColor];
        win.opaque = YES;
        win.hasShadow = NO;
        win.releasedWhenClosed = NO;
        win.level = NSScreenSaverWindowLevel + 10;
        win.canBecomeVisibleWithoutLogin = YES;
        win.hidesOnDeactivate = NO;
        win.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces |
                                 NSWindowCollectionBehaviorStationary |
                                 NSWindowCollectionBehaviorFullScreenAuxiliary;

        auto makeVerifyBlock = ^(const char *rpcCmd, const char *providerTag) {
            return ^(NSString *secret, OPDUnlockVerifyCallback done) {
                std::string secStr = secret ? [secret UTF8String] : "";
                dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
                    std::string req = std::string("{\"cmd\":\"") + rpcCmd +
                                      "\",\"secret\":\"" + json_detail::escape(secStr) + "\"}";
                    std::string sCopy = secStr;
                    secureZeroString(sCopy);

                    std::string resp;
                    bool rpcOk = daemonRpc(req, resp);
                    secureZeroString(req);

                    bool ok = false;
                    std::string errCode = "daemon_unreachable";
                    std::string user;
                    std::string pass;
                    uint64_t failCnt = 0, cdRem = 0, triesLeft = 0;
                    bool forceNative = !rpcOk;

                    if (rpcOk) {
                        (void)json_detail::findJsonBool(resp, "ok", ok);
                        (void)json_detail::findJsonString(resp, "error", errCode);
                        (void)json_detail::findJsonString(resp, "username", user);
                        (void)json_detail::findJsonString(resp, "password", pass);
                        (void)json_detail::findJsonU64(resp, "failCount", failCnt);
                        (void)json_detail::findJsonU64(resp, "cooldownRemaining", cdRem);
                        (void)json_detail::findJsonU64(resp, "triesUntilNextLock", triesLeft);
                        (void)json_detail::findJsonBool(resp, "forceNativePassword", forceNative);
                    }
                    secureZeroString(resp);

                    if (ok && !user.empty() && !pass.empty()) {
                        std::string passMove = std::move(pass);
                        dispatch_async(dispatch_get_main_queue(), ^{
                            if (done) done(YES, nil, 0, 0, 5, NO);
                            std::string pLocal = passMove;
                            completeUnlock(m, user, pLocal, providerTag);
                        });
                        secureZeroString(passMove);
                    } else {
                        secureZeroString(pass);
                        NSString *nsErr = [NSString stringWithUTF8String:errCode.c_str()];
                        dispatch_async(dispatch_get_main_queue(), ^{
                            if (done) {
                                done(NO, nsErr,
                                     static_cast<uint32_t>(failCnt),
                                     static_cast<uint32_t>(cdRem),
                                     static_cast<uint32_t>(triesLeft),
                                     forceNative ? YES : NO);
                            }
                        });
                    }
                });
            };
        };

        auto onVerifyPin = makeVerifyBlock("verify_pin", "pin");
        auto onVerifyPattern = makeVerifyBlock("verify_pattern", "pattern");

        auto onVerifyNative = ^(NSString *username, NSString *password, OPDUnlockVerifyCallback done) {
            std::string uStr = (username && username.length > 0) ? [username UTF8String] : resolveFallbackUsername();
            std::string pStr = password ? [password UTF8String] : "";
            if (uStr.empty() || pStr.empty()) {
                secureZeroString(pStr);
                dispatch_async(dispatch_get_main_queue(), ^{
                    if (done) done(NO, @"missing_credentials", 0, 0, 0, YES);
                });
                return;
            }
            dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
                std::string req = "{\"cmd\":\"verify_native\",\"username\":\"" +
                                  json_detail::escape(uStr) + "\",\"password\":\"" +
                                  json_detail::escape(pStr) + "\"}";
                std::string resp;
                bool rpcOk = daemonRpc(req, resp);
                secureZeroString(req);

                bool ok = false;
                if (rpcOk) {
                    (void)json_detail::findJsonBool(resp, "ok", ok);
                }
                secureZeroString(resp);

                // Even if opd-unlockd is dead, allow direct credential handoff to builtin:authenticate
                // so a crashed daemon can NEVER lock the user out!
                if (ok || !rpcOk) {
                    std::string pLocal = pStr;
                    dispatch_async(dispatch_get_main_queue(), ^{
                        if (done) done(YES, nil, 0, 0, 5, NO);
                        std::string pPass = pLocal;
                        completeUnlock(m, uStr, pPass, rpcOk ? "native_password" : "native_direct_fallback");
                    });
                    secureZeroString(pLocal);
                } else {
                    dispatch_async(dispatch_get_main_queue(), ^{
                        if (done) done(NO, @"wrong_password", 0, 0, 0, YES);
                    });
                }
            });
        };

        auto onUpdatePrefs = ^(NSString *defaultMode, NSString *handedness, BOOL hidePattern) {
            std::string dm = defaultMode ? [defaultMode UTF8String] : "pin";
            std::string hd = handedness ? [handedness UTF8String] : "center";
            bool hp = hidePattern ? true : false;
            dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
                std::string req = "{\"cmd\":\"set_prefs\",\"defaultMode\":\"" +
                                  json_detail::escape(dm) + "\",\"handedness\":\"" +
                                  json_detail::escape(hd) + "\",\"hidePattern\":" +
                                  (hp ? "true" : "false") + "}";
                std::string resp;
                daemonRpc(req, resp);
            });
        };

        auto onFetchStatus = ^(OPDUnlockStatusCallback done) {
            dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
                std::string resp;
                if (!daemonRpc("{\"cmd\":\"status\"}", resp)) resp = "{}";
                NSString *ns = [NSString stringWithUTF8String:resp.c_str()] ?: @"{}";
                dispatch_async(dispatch_get_main_queue(), ^{
                    if (done) done(ns);
                });
            });
        };

        NSView *rootView = OPDCreateUnlockRootView(
            m->preparedHost, initialJson, onVerifyPin, onVerifyPattern, onVerifyNative, onUpdatePrefs, onFetchStatus);
        m->preparedHost = nil;
        rootView.frame = NSMakeRect(0, 0, scrFrame.size.width, scrFrame.size.height);
        rootView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        win.contentView = rootView;
        m->window = win;

        // Track display scale & rotation parameter updates (and guard against late loginwindow reset)
        __weak OPDUnlockWindow *weakWin = win;
        m->screenObserver = [[NSNotificationCenter defaultCenter]
            addObserverForName:NSApplicationDidChangeScreenParametersNotification
                        object:nil
                         queue:[NSOperationQueue mainQueue]
                    usingBlock:^(NSNotification * _Nonnull note) {
            (void)note;
            OPDUnlockWindow *w = weakWin;
            if (!w || !m->presentation.active() || m->completed) return;
            CGDirectDisplayID d = tb710fuBuiltinDisplayID();
            if (!d) {
                NSScreen *fallback = loginScreen(d);
                if (fallback && !NSEqualRects(w.frame, fallback.frame)) [w setFrame:fallback.frame display:YES];
                return;
            }
            uint32_t curDeg = readLiveDisplayRotationDeg(d);
            if (m->targetDisplayState.hasSaved && m->realignRetries < 2u) {
                uint32_t wantDeg = normalizeDisplayRotationDeg(static_cast<int>(m->targetDisplayState.rotationDeg));
                if (curDeg != wantDeg) {
                    m->realignRetries++;
                    CGError err = callSLSSetDisplayRotation(d, wantDeg);
                    pluginLog("Re-aligned display after screen-param drift: %u -> %u deg (err=%d try=%u)",
                              curDeg, wantDeg, static_cast<int>(err), m->realignRetries);
                    if (err == 1014) {
                        m->realignRetries = 2u;
                    } else if (m->targetDisplayState.scaleMilli >= 1000u) {
                        applyHiDPIScaleForSession(d, m->targetDisplayState.scaleMilli);
                    }
                    curDeg = readLiveDisplayRotationDeg(d);
                }
            }
            NSScreen *current = loginScreen(d);
            if (!current) return;
            NSRect f = current.frame;
            if (!NSEqualRects(w.frame, f)) [w setFrame:f display:YES];
            dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
                std::string resp;
                daemonRpc("{\"cmd\":\"apply_kernel_rot\",\"rotationDeg\":" +
                          std::to_string(curDeg) + "}", resp);
            });
        }];

        if (!m->presentation.markReady()) {
            teardownUnlockWindow(m);
            return;
        }
        [NSApp activateIgnoringOtherApps:YES];
        if (!m->presentation.active()) return;
        [win makeKeyAndOrderFront:nil];
        if (!m->presentation.active()) return;
        [win orderFrontRegardless];

        // Window ordering is measurable here. Physical presentation and the
        // earlier fast user switch are outside this interval. Host prep overlaps I/O.
        const auto ordered = RpcClock::now();
        pluginLog("UI ORDERED rot=%u effScale=%u start_ms=%lld touch_ms=%lld status_ms=%lld "
                  "host_prep_ms=%lld queue_ms=%lld align_ms=%lld window_ms=%lld total_ms=%lld",
                  liveDeg, liveScaleMilli, elapsedMs(invoked, started), elapsedMs(started, touchDone),
                  elapsedMs(touchDone, statusDone), m->prepareMs, elapsedMs(statusDone, uiStart),
                  elapsedMs(uiStart, aligned), elapsedMs(aligned, ordered), elapsedMs(invoked, ordered));
    });
}

static OSStatus opdMechDeactivate(AuthorizationMechanismRef inMechanism) {
    OPDMechanism m = *static_cast<OPDMechanism *>(inMechanism);
    pluginLog("DEACTIVATE mech=%s", m->mechId);
    if (!m->presentation.deactivate()) return errAuthorizationSuccess;
    releaseTouchAsync(m);
    dispatch_async(dispatch_get_main_queue(), ^{
        teardownUnlockWindow(m);
        if (m->presentation.deactivated()) m->plugin->callbacks->DidDeactivate(m->engine);
    });
    return errAuthorizationSuccess;
}

static OSStatus opdMechDestroy(AuthorizationMechanismRef inMechanism) {
    auto handle = static_cast<OPDMechanism *>(inMechanism);
    OPDMechanism m = *handle;
    pluginLog("DESTROY mech=%s", m->mechId);
    m->presentation.destroy();
    releaseTouchAsync(m);
    // Critical: on Allow, authd invokes Destroy directly without Deactivate.
    // Explicitly orderOut + close the window so AppKit/WindowServer do not keep
    // the NSScreenSaverWindowLevel+10 window covering the desktop until SecurityAgent exits (~11s).
    if ([NSThread isMainThread]) teardownUnlockWindow(m);
    else dispatch_async(dispatch_get_main_queue(), ^{ teardownUnlockWindow(m); });
    delete handle;
    return errAuthorizationSuccess;
}

static OSStatus opdMechCreate(AuthorizationPluginRef inPlugin,
                              AuthorizationEngineRef inEngine,
                              AuthorizationMechanismId mechanismId,
                              AuthorizationMechanismRef *outMechanism) {
    auto m = std::make_shared<OPDUnlockMechCtx>();
    m->plugin = static_cast<OPDUnlockPluginCtx *>(inPlugin);
    m->engine = inEngine;
    m->completed = false;
    strlcpy(m->mechId, mechanismId ? mechanismId : "", sizeof(m->mechId));
    *outMechanism = new OPDMechanism(m);
    return errAuthorizationSuccess;
}

static OSStatus opdPluginDestroy(AuthorizationPluginRef inPlugin) {
    delete static_cast<OPDUnlockPluginCtx *>(inPlugin);
    return errAuthorizationSuccess;
}

static AuthorizationPluginInterface gOpdPluginInterface = {
    kAuthorizationPluginInterfaceVersion,
    opdPluginDestroy,
    opdMechCreate,
    opdMechInvoke,
    opdMechDeactivate,
    opdMechDestroy,
};

extern "C" OSStatus AuthorizationPluginCreate(
    const AuthorizationCallbacks *callbacks,
    AuthorizationPluginRef *outPlugin,
    const AuthorizationPluginInterface **outPluginInterface)
{
    OPDUnlockPluginCtx *p = new OPDUnlockPluginCtx();
    p->callbacks = callbacks;
    *outPlugin = p;
    *outPluginInterface = &gOpdPluginInterface;
    pluginLog("AuthorizationPluginCreate OK callbacksVer=%u", (unsigned)callbacks->version);
    return errAuthorizationSuccess;
}
