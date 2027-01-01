// SPDX-License-Identifier: BSD-2-Clause-Patent
// Differential encoder test and optional paired benchmark. See docs/TB710FU_RTVC.md.
#ifndef TB_ANNEXB_KERNEL
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <vector>
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
static int testClz(unsigned v) {
    unsigned long bit = 0;
    return _BitScanReverse(&bit, v) ? int(31 - bit) : 32;
}
#define __builtin_clz testClz
#endif

#endif

#include "VtEncodedSample.h"
// Compare against a simple byte-at-a-time scanner in the same encoder.
// Keep the reference local so the test works from a shallow checkout.
namespace vtenc_baseline {
using vtenc::Picture;
using vtenc::ParameterSets;
using vtenc::AtomOut;
static uint32_t scanByte(const uint8_t *src, uint32_t bytes, uint32_t pos) {
    while (bytes - pos >= 3 && (src[pos] || src[pos + 1] || src[pos + 2] != 1)) ++pos;
    return pos;
}
}

// Build the integer-only writer separately when testing with kernel flags.
// Only timing, input generation and assertions need the host C++ runtime.
namespace vtenc_baseline {
Picture run(AtomOut &, ParameterSets &, bool, bool, const uint8_t *, uint32_t);
}
namespace vtenc {
Picture run(AtomOut &, ParameterSets &, bool, bool, const uint8_t *, uint32_t);
}
#ifndef TB_ANNEXB_EXTERN
vtenc_baseline::Picture vtenc_baseline::run(AtomOut &out, ParameterSets &sets, bool hevc,
                                            bool key, const uint8_t *src, uint32_t bytes) {
    return vtenc::appendAccessUnit<scanByte>(out, sets, hevc, key, src, bytes);
}
vtenc::Picture vtenc::run(AtomOut &out, ParameterSets &sets, bool hevc,
                          bool key, const uint8_t *src, uint32_t bytes) {
    return appendAccessUnit(out, sets, hevc, key, src, bytes);
}
#endif

#ifndef TB_ANNEXB_KERNEL
using Bytes = std::vector<uint8_t>;

static void check(bool ok) {
    if (!ok) {
        std::fputs("Annex B differential check failed\n", stderr);
        std::abort();
    }
}

static uint32_t randomWord = 0x65ada1ef;
static uint32_t nextWord() {
    randomWord ^= randomWord << 13;
    randomWord ^= randomWord >> 17;
    randomWord ^= randomWord << 5;
    return randomWord;
}

static void compare(const uint8_t *src, uint32_t bytes, uint32_t capacity, bool hevc, bool key) {
    Bytes prior(capacity + 2, 0xa7), current(prior);
    vtenc_baseline::ParameterSets priorSets;
    vtenc::ParameterSets currentSets;
    priorSets.described = currentSets.described = true;
    vtenc_baseline::AtomOut priorOut(prior.data() + 1, capacity);
    vtenc::AtomOut currentOut(current.data() + 1, capacity);
    const auto a = vtenc_baseline::run(priorOut, priorSets, hevc, key, src, bytes);
    const auto b = vtenc::run(currentOut, currentSets, hevc, key, src, bytes);
    check(prior == current && current.front() == 0xa7 && current.back() == 0xa7);
    check(a.size == b.size && a.present == b.present && a.key == b.key);
    check(priorOut.ok() == currentOut.ok() && priorOut.size() == currentOut.size());
    check(priorSets.described == currentSets.described &&
          priorSets.vpsSize == currentSets.vpsSize && priorSets.spsSize == currentSets.spsSize &&
          priorSets.ppsSize == currentSets.ppsSize &&
          !memcmp(priorSets.vps, currentSets.vps, sizeof currentSets.vps) &&
          !memcmp(priorSets.sps, currentSets.sps, sizeof currentSets.sps) &&
          !memcmp(priorSets.pps, currentSets.pps, sizeof currentSets.pps));
}

static void verify() {
    // Every relative prefix offset across two words, each source alignment,
    // and a truncated buffer ending at every byte of the prefix or NAL.
    for (uint32_t alignment = 0; alignment < 8; ++alignment) {
        for (uint32_t offset = 0; offset < 20; ++offset) {
            for (uint32_t tail = 0; tail < 12; ++tail) {
                for (uint32_t skip : {0u, 1u}) {
                    Bytes src(alignment + offset + tail, 0x65);
                    const uint8_t annex[] = {0, 0, 0, 1, 0x26, 1, 0, 0, 3, 0, 1, 0};
                    if (tail) memcpy(src.data() + alignment + offset, annex + skip, tail);
                    const auto *start = src.empty() ? nullptr : src.data() + alignment;
                    compare(start, offset + tail, 96, false, false);
                    compare(start, offset + tail, 96, true, true);
                }
            }
        }
    }
    for (unsigned i = 0; i < 20000; ++i) {
        const uint32_t bytes = nextWord() % 1200;
        const uint32_t align = i % 8;
        Bytes src(align + bytes);
        for (auto &byte : src) byte = uint8_t(nextWord() >> (i % 2 ? 24 : 30));
        const auto *start = src.empty() ? nullptr : src.data() + align;
        compare(start, bytes, i % 3 ? bytes + 64 : nextWord() % (bytes + 1), i % 2, i % 5 == 0);
    }
    std::puts("TB710FU Annex B A/B matched 27,680 access units");
}

static void guards() {
#ifdef _WIN32
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    const size_t page = info.dwPageSize;
    auto *region = static_cast<uint8_t *>(VirtualAlloc(nullptr, 3 * page, MEM_RESERVE, PAGE_NOACCESS));
    check(region && VirtualAlloc(region + page, page, MEM_COMMIT, PAGE_READWRITE) == region + page);
#else
    const long pageSize = sysconf(_SC_PAGESIZE);
    check(pageSize > 0);
    const size_t page = size_t(pageSize);
    auto *region = static_cast<uint8_t *>(mmap(nullptr, 3 * page, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0));
    check(region != MAP_FAILED && mprotect(region + page, page, PROT_READ | PROT_WRITE) == 0);
#endif
    uint8_t *const data = region + page;
    for (uint32_t size = 0; size <= 48; ++size) {
        for (uint8_t *src : {data, data + page - size}) {
            memset(src, 0x26, size);
            if (size >= 4) {
                src[size - 4] = src[size - 3] = 0;
                src[size - 2] = 1;
            }
            compare(src, size, 96, true, false);
        }
    }
#ifdef _WIN32
    check(VirtualFree(region, 0, MEM_RELEASE) != 0);
#else
    check(munmap(region, 3 * page) == 0);
#endif
    std::puts("TB710FU Annex B protected-page boundaries matched 98 access units");
}

template<typename Writer, typename Sets, typename Convert>
static double measure(const Bytes &src, Bytes &dst, unsigned count, Convert convert) {
    using Clock = std::chrono::steady_clock;
    volatile uint32_t checksum = 0;
    const auto begin = Clock::now();
    for (unsigned i = 0; i < count; ++i) {
        Writer out(dst.data(), uint32_t(dst.size()));
        Sets sets;
        const auto pic = convert(out, sets, true, false, src.data(), uint32_t(src.size()));
        checksum += pic.size + dst[i % dst.size()];
    }
    const auto end = Clock::now();
    check(checksum != 0);
    return std::chrono::duration<double, std::micro>(end - begin).count() / count;
}

static void benchmark(uint32_t bytes, bool dense, uint32_t nalInterval = 8191) {
    Bytes src(bytes);
    for (auto &byte : src) byte = uint8_t(1 + nextWord() % 255);
    if (dense) {
        // Repeated escaped zeros stress the no-skip path without introducing a NAL.
        for (size_t at = 6; at + 3 < src.size(); at += 4) {
            src[at] = src[at + 1] = 0;
            src[at + 2] = 3;
        }
    } else {
        for (size_t at = 51; at + 3 < src.size(); at += 257) {
            src[at] = src[at + 1] = 0;
            src[at + 2] = 3;
        }
    }
    for (size_t at = 0; at + 4 < src.size(); at += nalInterval) {
        src[at] = src[at + 1] = 0;
        src[at + 2] = 1;
        src[at + 3] = 0x26;
        src[at + 4] = 1;
    }
    Bytes dst(src.size() + src.size() / nalInterval + 64);
    compare(src.data(), bytes, uint32_t(dst.size()), true, false);
    const unsigned count = std::max(100u, 8u * 1024u * 1024u / bytes);
    const auto prior = [&] { return measure<vtenc_baseline::AtomOut, vtenc_baseline::ParameterSets>(
        src, dst, count, vtenc_baseline::run); };
    const auto current = [&] { return measure<vtenc::AtomOut, vtenc::ParameterSets>(
        src, dst, count, vtenc::run); };
    double change[16] = {}, a[16] = {}, b[16] = {};
    prior();
    current();
    for (unsigned i = 0; i < 16; ++i) {
        if (i % 2 == 0) {
            a[i] = prior();
            b[i] = current();
            b[i] += current();
            a[i] += prior();
        } else {
            b[i] = current();
            a[i] = prior();
            a[i] += prior();
            b[i] += current();
        }
        change[i] = 100 * (1 - b[i] / a[i]);
        a[i] *= 0.5;
        b[i] *= 0.5;
    }
    const auto faster = std::count_if(change, change + 16, [](double value) { return value > 0; });
    std::sort(a, a + 16);
    std::sort(b, b + 16);
    std::sort(change, change + 16);
    std::printf("%7u bytes zeros=%s nal_interval=%u old=%8.3f us new=%8.3f us paired=%7.2f%% faster=%td/16\n",
                bytes, dense ? "dense" : "sparse", nalInterval, (a[7] + a[8]) * 0.5, (b[7] + b[8]) * 0.5,
                (change[7] + change[8]) * 0.5, faster);
}

int main(int argc, char **argv) {
    verify();
    guards();
    if (argc == 2 && !strcmp(argv[1], "--bench")) {
        for (const uint32_t size : {64u, 4096u, 32768u, 262144u}) {
            benchmark(size, false);
            benchmark(size, true);
        }
        for (uint32_t step : {12u, 48u, 256u}) benchmark(4096, false, step);
    }
}
#endif
