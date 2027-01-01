// SPDX-License-Identifier: BSD-2-Clause-Patent
// Measure our own Mach name before running the asynchronous polling tests.
#import "../OPDTouchControl/OPDTelemetryBridge.h"
#import <AppKit/AppKit.h>
#include <dispatch/dispatch.h>
#include <mach/mach.h>
#include <cassert>
#include <cmath>
#include <cstdio>

@interface OPDTelemetryBridge (SamplerTest)
- (NSArray<NSNumber *> *)sampleCpuUsageWithTotal:(double *)outTotal;
- (void)onSleepOrResign:(NSNotification *)note;
- (void)onWakeOrActive:(NSNotification *)note;
- (OPDCoreTelemetrySample *)collectSample:(BOOL)includeSubsystems
                               subsystems:(NSArray<OPDSubsysEntry *> *__autoreleasing *)entries
                                 forceIps:(BOOL)forceIps;
- (NSString *)writeReportForSample:(OPDCoreTelemetrySample *)sample
                        subsystems:(NSArray<OPDSubsysEntry *> *)entries error:(NSError **)error;
@end

// Block the first device read until the main thread has changed polling modes.
// No files, device calls, notifications to other processes or desktop reports.
@interface SlowSampler : OPDTelemetryBridge
@property (nonatomic, strong) dispatch_semaphore_t entered;
@property (nonatomic, strong) dispatch_semaphore_t resume;
@property (nonatomic) NSUInteger reads;
@end

@implementation SlowSampler
- (OPDCoreTelemetrySample *)collectSample:(BOOL)includeSubsystems
                               subsystems:(NSArray<OPDSubsysEntry *> *__autoreleasing *)entries
                                 forceIps:(BOOL)forceIps {
    assert(![NSThread isMainThread]);
    const NSUInteger read = ++_reads;
    if (read == 1) {
        dispatch_semaphore_signal(_entered);
        assert(dispatch_semaphore_wait(_resume, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)) == 0);
    }
    OPDCoreTelemetrySample *sample = [OPDCoreTelemetrySample new];
    sample.uptimeMs = read;
    sample.newIpsCount = forceIps ? 1 : 0;
    if (includeSubsystems) *entries = @[[OPDSubsysEntry new]];
    return sample;
}

- (NSString *)writeReportForSample:(OPDCoreTelemetrySample *)sample
                        subsystems:(NSArray<OPDSubsysEntry *> *)entries error:(NSError **)error {
    (void)error;
    assert(![NSThread isMainThread] && entries.count == 1 && sample.newIpsCount == 1);
    return @"synthetic-report";
}
@end

static void waitFor(BOOL (^ready)(void)) {
    NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:5.0];
    while (!ready() && deadline.timeIntervalSinceNow > 0) {
        [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode
                                beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
    }
    assert(ready());
}

static void testAsyncPolling() {
    SlowSampler *s = [SlowSampler new];
    s.entered = dispatch_semaphore_create(0);
    s.resume = dispatch_semaphore_create(0);
    __block unsigned publications = 0;
    s.onSampleUpdated = ^(OPDCoreTelemetrySample *sample, NSArray<OPDSubsysEntry *> *entries) {
        assert([NSThread isMainThread]);
        assert(sample.uptimeMs == publications + 2 && entries.count == 1);
        ++publications;
    };
    [s startPollingWithInterval:60 includeSubsystems:NO];
    assert(dispatch_semaphore_wait(s.entered, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)) == 0);
    [s stopPolling];
    assert(!s.isPolling && !s.latestSample);
    [s onSleepOrResign:[NSNotification notificationWithName:NSWorkspaceScreensDidSleepNotification object:nil]];
    [s onSleepOrResign:[NSNotification notificationWithName:NSWorkspaceSessionDidResignActiveNotification object:nil]];
    [s startPollingWithInterval:60 includeSubsystems:NO];
    [s onWakeOrActive:[NSNotification notificationWithName:NSWorkspaceScreensDidWakeNotification object:nil]];
    assert(!s.isPolling);
    [s onWakeOrActive:[NSNotification notificationWithName:NSWorkspaceSessionDidBecomeActiveNotification object:nil]];
    assert(s.isPolling);
    for (unsigned i = 0; i < 128; ++i) [s sampleNowIncludeSubsystems:(i & 1) != 0];
    dispatch_semaphore_signal(s.resume);
    waitFor(^BOOL { return publications == 1; });
    assert(s.reads == 2 && s.latestSample.uptimeMs == 2 && [s historyForWindowSeconds:60].count == 1);

    __block BOOL reported = NO;
    [s exportSanitizedReportWithCompletion:^(NSString *path, NSError *error) {
        assert([NSThread isMainThread] && !error && [path isEqual:@"synthetic-report"]);
        reported = YES;
    }];
    assert(!reported);
    waitFor(^BOOL { return reported; });
    assert(publications == 2 && s.reads == 3);
    [s stopPolling];
    puts("PASS async telemetry: coalesced refresh, session/sleep cancellation, main-thread delivery and report");
}

static mach_port_urefs_t refs(host_t host) {
    mach_port_urefs_t count = 0;
    assert(mach_port_get_refs(mach_task_self(), host, MACH_PORT_RIGHT_SEND, &count) == KERN_SUCCESS);
    return count;
}

static void sample(OPDTelemetryBridge *bridge) {
    @autoreleasepool {
        double total = -1;
        NSArray<NSNumber *> *usage = [bridge sampleCpuUsageWithTotal:&total];
        assert(usage.count && std::isfinite(total) && total >= 0 && total <= 1);
        for (NSNumber *x in usage)
            assert(std::isfinite(x.doubleValue) && x.doubleValue >= 0 && x.doubleValue <= 1);
    }
}

int main() {
    @autoreleasepool {
        host_t host = mach_host_self();
        assert(MACH_PORT_VALID(host));
        @autoreleasepool { sample([OPDTelemetryBridge new]); } // warm AppKit
        const auto baseline = refs(host);
        for (int pass = 0; pass < 3; ++pass) {
            @autoreleasepool {
                OPDTelemetryBridge *bridge = [OPDTelemetryBridge new];
                for (int j = 0; j < 512; ++j) sample(bridge);
                assert(refs(host) == baseline + 1);
                [bridge stopPolling];
                [bridge stopPolling];
                assert(refs(host) == baseline);
                sample(bridge);
                [bridge onSleepOrResign:[NSNotification notificationWithName:@"sleep" object:nil]];
                assert(refs(host) == baseline);
                sample(bridge); // dealloc releases the last remaining right
            }
            assert(refs(host) == baseline);
        }
        assert(mach_port_deallocate(mach_task_self(), host) == KERN_SUCCESS);
        puts("PASS CPU sampler: one host reference during polling, none after stop, sleep or teardown");
        testAsyncPolling();
    }
}
