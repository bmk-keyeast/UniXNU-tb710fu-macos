// SPDX-License-Identifier: BSD-2-Clause-Patent
// Companion to tb710fu-submit-burst.m. Per submit, print the actual start
// offset, encode, commit and wait durations in ms. These are CPU-visible
// intervals. Use the unchanged burst binary for historical comparisons.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <mach/mach_time.h>
#include <unistd.h>

int main(int argc, char **argv) { @autoreleasepool {
    if (argc != 2) return 1;
    char *end = NULL;
    long runs = strtol(argv[1], &end, 10);
    if (!end || *end || runs < 6 || runs > 300 || runs % 6) return 1;
    id<MTLDevice> gpu = MTLCreateSystemDefaultDevice();
    id<MTLCommandQueue> queue = [gpu newCommandQueue];
    id<MTLBuffer> buffer = [gpu newBufferWithLength:1024 * 1024 options:MTLResourceStorageModeShared];
    if (!queue || !buffer) return 2;
    fprintf(stderr, "GPU %s\n", gpu.name.UTF8String);
    mach_timebase_info_data_t tb;
    if (mach_timebase_info(&tb) != KERN_SUCCESS || !tb.numer || !tb.denom) return 2;
    const double ms = 1000000.0 * tb.denom / tb.numer;
    const unsigned offsets[6][3] = {{0,100,112}, {0,56,112}, {0,12,112},
                                    {0,125,137}, {0,160,172}, {0,230,242}};
    for (int i = -1; i < runs; ++i) { @autoreleasepool {
        usleep(650000);
        const int pattern = i < 0 ? 0 : i % 6;
        uint64_t marks[3][4];
        const uint64_t start = mach_absolute_time();
        for (int j = 0; j < 3; ++j) {
            if (mach_wait_until(start + (uint64_t)(offsets[pattern][j] * ms)) != KERN_SUCCESS) return 3;
            marks[j][0] = mach_absolute_time();
            id<MTLCommandBuffer> cb = [queue commandBuffer];
            id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
            const uint8_t value = (uint8_t)(3 * i + j);
            [blit fillBuffer:buffer range:NSMakeRange(0,buffer.length) value:value];
            [blit endEncoding];
            marks[j][1] = mach_absolute_time();
            [cb commit];
            marks[j][2] = mach_absolute_time();
            [cb waitUntilCompleted];
            marks[j][3] = mach_absolute_time();
            if (!blit || cb.status != MTLCommandBufferStatusCompleted ||
                ((const uint8_t *)buffer.contents)[0] != value) return 4;
        }
        printf("%d %d", i, pattern);
        for (unsigned j = 0; j < 3; ++j) {
            printf(" %.6f", (marks[j][0] - start) / ms);
            for (unsigned k = 1; k < 4; ++k)
                printf(" %.6f", (marks[j][k] - marks[j][k-1]) / ms);
        }
        puts(""); fflush(stdout);
    }}
    return 0;
}}
