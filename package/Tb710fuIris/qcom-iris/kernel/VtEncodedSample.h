// SPDX-License-Identifier: BSD-2-Clause-Patent
// Copyright (c) 2026, UniXNU contributors. All rights reserved.
// Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
// VideoToolbox encoder sample writer. Kept free of IOKit for wire tests.
// Protocol reference: OPD2515 f4ff6db (#181), see docs/TB710FU_RTVC.md.
#pragma once
#include "VtWire.h"

namespace vtenc {
using namespace vtwire;

// The transport synchronously enqueues a copy before returning. Keep the first
// message's header in front of sbuf, then place each shorter continuation header
// over bytes already enqueued. Never move or overwrite the unconsumed suffix.
constexpr uint32_t MessageLimit = 16384;
constexpr uint32_t FrameHeader = HeaderBytes + 24 + 20 + 20 + 32; // vtpv, frm, err, efl, uui
constexpr uint32_t Headroom = FrameHeader + 16; // plus the first sbf prefix
struct Piece {
    uint8_t *bytes = nullptr;
    uint32_t length = 0, payload = 0;
    bool last = false;
};

inline Piece framePiece(uint8_t *storage, uint32_t capacity, uint32_t size, uint32_t sent,
                        const uint8_t *session, uint64_t request, const uint8_t *uuid,
                        int64_t frame, int32_t error) {
    if (!storage || sent > size || (size && sent == size) || capacity < FrameHeader) return {};
    if (size && (capacity < Headroom || size > capacity - Headroom)) return {};
    const uint32_t headerSize = sent ? HeaderBytes : FrameHeader;
    const uint32_t prefix = size ? headerSize + 16 : headerSize;
    const uint32_t room = MessageLimit - prefix;
    const uint32_t payload = size - sent < room ? size - sent : room;
    const bool last = sent + payload == size;
    uint8_t *message = size ? storage + (Headroom - prefix) + sent : storage;
    Writer w(message,headerSize);
    w.header(cc("Eemt"),last ? uint32_t(FlagHostRequest) : 0x10u,session,last ? request : 0);
    if (!sent) {
        w.s64(cc(",frm"),frame);
        w.s32(cc(",err"),error);
        w.u32(cc(",efl"),error ? 3 : 1); // asynchronous, plus FrameDropped on error
        w.uuid(cc(",uui"),uuid);
    }
    if (!w.ok() || w.size() != headerSize) return {};
    if (payload) {
        put32(message + headerSize,16 + payload);
        put32(message + headerSize + 4,cc("para"));
        put32(message + headerSize + 8,cc(",sbf"));
        put32(message + headerSize + 12,cc("=sbf"));
    }
    return {message,prefix + payload,payload,last};
}

// An output start code is four bytes, so even a stream composed entirely of
// three-byte prefixes followed by one byte per NAL grows by at most 25%.
// The rest covers all atoms, including a full VPS/SPS/PPS configuration.
inline uint32_t sampleCapacity(uint32_t bytes) {
    const uint64_t total = uint64_t(bytes) + bytes / 4 + 4096 + Headroom;
    return total <= UINT32_MAX ? uint32_t(total) : 0;
}

// Check every row the worker will read before accepting a surface. Subtract
// first, so a large offset or row stride cannot wrap the last byte address.
inline bool planeFits(uint64_t size, uint64_t offset, uint64_t stride, uint64_t height,
                      uint32_t rowBytes, uint32_t rows) {
    return rows && rowBytes && rows <= height && stride >= rowBytes && offset <= size &&
           rowBytes <= size - offset && rows - 1 <= (size - offset - rowBytes) / stride;
}

// Atoms written as FigAtomWriter does: 32-bit big-endian size, type, body.
class AtomOut {
public:
    AtomOut(uint8_t *buffer, uint32_t capacity) : out(buffer), cap(buffer ? capacity : 0) {}
    uint32_t begin(uint32_t type) { const uint32_t at = len; uint8_t h[8] = {}; put32(h + 4, type); bytes(h, 8); return at; }
    void end(uint32_t at) { if (good) put32(out + at, len - at); }
    void leaf(uint32_t type, const void *data, uint32_t n) { const uint32_t at = begin(type); bytes(data, n); end(at); }
    void bytes(const void *data, uint32_t n) {
        if (!good || n > cap - len) { good = false; return; }
        if (n) memcpy(out + len, data, n);
        len += n;
    }
    void fail() { good = false; }
    bool ok() const { return good; }
    uint32_t size() const { return len; }
private:
    uint8_t *out;
    uint32_t cap, len = 0;
    bool good = true;
};

// One-object bplist. Stream straight into the bounded atom instead of using a
// 512-byte temporary: a legal hvcC with all three parameter sets may be larger.
inline void plistLeaf(AtomOut &a, uint32_t type, char kind, const void *data, uint32_t n) {
    if (n > 65535) { a.fail(); return; }
    const uint32_t start = a.begin(type);
    uint8_t prefix[12] = {'b','p','l','i','s','t','0','0'};
    uint32_t used = 8;
    if (kind == 'b') {
        prefix[used++] = n ? 0x09 : 0x08;
        n = 0;
    } else {
        const uint8_t high = kind == 's' ? 0x50 : 0x40;
        prefix[used++] = uint8_t(high | (n < 15 ? n : 15));
        if (n >= 15) {
            prefix[used++] = n < 256 ? 0x10 : 0x11;
            if (n >= 256) prefix[used++] = uint8_t(n >> 8);
            prefix[used++] = uint8_t(n);
        }
    }
    a.bytes(prefix,used);
    a.bytes(data,n);
    uint8_t tail[33] = {8}; // offset table, then the 32-byte trailer
    tail[7] = tail[8] = 1;
    put64(tail + 9,1);
    put64(tail + 25,used + n);
    a.bytes(tail,sizeof tail);
    a.end(start);
}
inline void stringKey(AtomOut &a, const char *key) { plistLeaf(a, cc("strk"), 's', key, uint32_t(strlen(key))); }

// A CMTime of a 'para' (value, timescale, flags, epoch; big endian) as CMTime's own memory (little endian).
inline void cmTimeLittle(const uint8_t *big, uint8_t *little) {
    const uint64_t value = be64(big), epoch = be64(big + 16);
    const uint32_t scale = be32(big + 8), flags = be32(big + 12);
    memcpy(little, &value, 8);
    memcpy(little + 8, &scale, 4);
    memcpy(little + 12, &flags, 4);
    memcpy(little + 16, &epoch, 8);
}

inline void beginSample(AtomOut &a, const uint8_t *pts, const uint8_t *duration) {
    a.begin(cc("sbuf"));
    uint8_t timing[72];
    cmTimeLittle(duration,timing);
    cmTimeLittle(pts,timing + 24);
    // IrisMedia sets QcomIrisCapBFrame to zero, including hierarchical P.
    // Preserve the complete CMTime (flags and epoch too) for both PTS and DTS.
    memcpy(timing + 48,timing + 24,24);
    a.leaf(cc("opts"),timing + 24,24);
    a.leaf(cc("stia"),timing,sizeof timing);
}

struct ParameterSets {
    uint8_t sps[256] = {}, pps[256] = {}, vps[256] = {};
    uint32_t spsSize = 0, ppsSize = 0, vpsSize = 0;
    bool described = false;
    void reset() { spsSize = ppsSize = vpsSize = 0; described = false; }
    void update(uint8_t (&set)[256], uint32_t &size, const uint8_t *nal, uint32_t length) {
        if (length > sizeof set) { size = 0; described = false; return; }
        if (length == size && !memcmp(set,nal,length)) return;
        memcpy(set,nal,length);
        size = length;
        described = false;
    }
};

// The avcC or hvcC of the session's parameter sets.
inline uint32_t configurationRecord(const ParameterSets &sets, bool hevc, uint8_t *out, uint32_t capacity) {
    if (!hevc) {
        if (sets.spsSize < 4 || !sets.ppsSize || 11 + sets.spsSize + sets.ppsSize > capacity) return 0;
        uint32_t at = 0;
        out[at++] = 1; out[at++] = sets.sps[1]; out[at++] = sets.sps[2]; out[at++] = sets.sps[3];
        out[at++] = 0xff;   // 4-byte NAL lengths
        out[at++] = 0xe1;   // one SPS
        out[at++] = uint8_t(sets.spsSize >> 8); out[at++] = uint8_t(sets.spsSize);
        memcpy(out + at, sets.sps, sets.spsSize); at += sets.spsSize;
        out[at++] = 1;
        out[at++] = uint8_t(sets.ppsSize >> 8); out[at++] = uint8_t(sets.ppsSize);
        memcpy(out + at, sets.pps, sets.ppsSize); at += sets.ppsSize;
        return at;
    }
    // The hvcC profile_tier_level uses RBSP bytes. Remove emulation-prevention
    // bytes only for these fields, leaving the original SPS in its NAL array.
    if (sets.spsSize < 15 || !sets.vpsSize || !sets.ppsSize || 23 + 15 + sets.vpsSize + sets.spsSize + sets.ppsSize > capacity) return 0;
    const unsigned layers = 1 + ((sets.sps[2] >> 1) & 7);
    if (layers > 7) return 0;
    uint32_t at = 0;
    out[at++] = 1;
    unsigned zeros = sets.sps[2] == 0 ? 1u : 0u;
    for (uint32_t i = 3; at < 13 && i < sets.spsSize; ++i) {
        const uint8_t byte = sets.sps[i];
        if (zeros == 2 && byte == 3) {
            if (i + 1 == sets.spsSize || sets.sps[i + 1] > 3) return 0;
            zeros = 0;
            continue;
        }
        out[at++] = byte;
        zeros = byte ? 0 : zeros + 1;
    }
    if (at != 13) return 0;
    out[at++] = 0xf0; out[at++] = 0x00;            // min_spatial_segmentation_idc 0
    out[at++] = 0xfc;                              // parallelismType 0
    out[at++] = 0xfd;                              // chroma_format_idc 1
    out[at++] = 0xf8;                              // bit_depth_luma 8
    out[at++] = 0xf8;                              // bit_depth_chroma 8
    out[at++] = 0; out[at++] = 0;                  // avgFrameRate 0
    out[at++] = uint8_t((layers << 3) | ((sets.sps[2] & 1) << 2) | 3); // temporal layers, nesting, 4-byte lengths
    out[at++] = 3;
    const struct { uint8_t type; const uint8_t *nal; uint32_t size; } arrays[3] = {
        {32, sets.vps, sets.vpsSize}, {33, sets.sps, sets.spsSize}, {34, sets.pps, sets.ppsSize}};
    for (const auto &a : arrays) {
        out[at++] = uint8_t(0x80 | a.type);
        out[at++] = 0; out[at++] = 1;
        out[at++] = uint8_t(a.size >> 8); out[at++] = uint8_t(a.size);
        memcpy(out + at, a.nal, a.size); at += a.size;
    }
    return at;
}

struct Picture {
    uint32_t size = 0;
    bool present = false, key = false;
};

inline uint32_t findAnnexBStart(const uint8_t *src, uint32_t bytes, uint32_t pos) {
    if (pos >= bytes) return bytes;
    constexpr uint64_t ones = 0x0101010101010101ULL;
    constexpr uint64_t highBits = 0x8080808080808080ULL;
    constexpr uint32_t starts = sizeof(uint64_t);
    // CAPTURE may be a DMA mapping. Only read full words at natural alignment.
    if (bytes - pos >= 3) {
        const uint32_t align = (starts - uint32_t(reinterpret_cast<uintptr_t>(src + pos))) & (starts - 1);
        const uint32_t candidates = bytes - pos - 2;
        const uint32_t lead = align + starts;
        const uint32_t stop = pos + (lead < candidates ? lead : candidates);
        while (pos < stop) {
            const uint8_t *p = src + pos;
            const uint8_t third = p[2];
            if (third > 1) {
                // Nonzero p[2] cannot be the first or second byte of a start code.
                pos += 3;
                continue;
            }
            if (third && !(p[0] | p[1])) return pos;
            pos += third ? 3 : 1;
        }
        pos = stop;
    }
    while (bytes - pos >= starts + 2) {
        const uint8_t *p = src + pos;
        uint64_t first;
        memcpy(&first, p, sizeof first);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
        const uint64_t second = (first << 8) | p[8];
        const uint64_t third = (second << 8) | p[9];
#else
        const uint64_t second = (first >> 8) | (uint64_t(p[8]) << 56);
        const uint64_t third = (second >> 8) | (uint64_t(p[9]) << 56);
#endif
        // Each combined byte is zero exactly where a 00 00 01 prefix starts.
        // Carry two single bytes to cover prefixes crossing the word end.
        const uint64_t combined = first | second | (third ^ ones);
        const uint64_t matches = (combined - ones) & ~combined & highBits;
        if (matches) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__ && (defined(__clang__) || defined(__GNUC__))
            // A borrow can mark a later 0x01 lane, but never a lane before the
            // least significant zero. On little endian that lane is first in memory.
            return pos + uint32_t(__builtin_ctzll(matches) / 8);
#else
            for (uint32_t i = 0; i < starts; ++i) {
                if (!p[i] && !p[i + 1] && p[i + 2] == 1) return pos + i;
            }
#endif
        }
        pos += starts;
    }
    while (bytes - pos >= 3 && (src[pos] || src[pos + 1] || src[pos + 2] != 1)) ++pos;
    return pos;
}

// Convert directly into sdat in the final sample, including SEI, without an
// intermediate full-size AVCC buffer. A header-only CAPTURE still updates
// the parameter sets, even if there is no frame waiting for that timestamp.
template <uint32_t (*scan)(const uint8_t *, uint32_t, uint32_t) = findAnnexBStart>
inline Picture appendAccessUnit(AtomOut &a, ParameterSets &sets, bool hevc, bool key,
                                const uint8_t *src, uint32_t bytes) {
    Picture picture;
    picture.key = key;
    const uint32_t atom = a.begin(cc("sdat"));
    const uint32_t start = a.size();
    uint32_t pos = scan(src, bytes, 0);
    while (bytes - pos >= 3) {
        const uint32_t begin = pos + 3;
        pos = scan(src, bytes, begin);
        // A four-byte prefix contributes one leading zero before 00 00 01.
        const uint32_t end = bytes - pos < 3 ? bytes : pos - uint32_t(pos > begin && !src[pos - 1]);
        const uint32_t n = end - begin;
        if (!n) continue;
        const uint8_t *nal = src + begin;
        const unsigned type = hevc ? (nal[0] >> 1) & 0x3f : nal[0] & 0x1f;
        if (hevc && n < 2) a.fail();
        if (hevc && type == 32) { sets.update(sets.vps,sets.vpsSize,nal,n); continue; }
        if (hevc ? type == 33 : type == 7) { sets.update(sets.sps,sets.spsSize,nal,n); continue; }
        if (hevc ? type == 34 : type == 8) { sets.update(sets.pps,sets.ppsSize,nal,n); continue; }
        if (hevc ? type == 35 : type == 9) continue; // AUD
        if (hevc ? type < 32 : type >= 1 && type <= 5) {
            picture.present = true;
            if (hevc ? type >= 16 && type <= 21 : type == 5) picture.key = true;
        }
        uint8_t length[4];
        put32(length,n);
        a.bytes(length,4);
        a.bytes(nal,n);
    }
    a.end(atom);
    picture.size = a.size() - start;
    return picture;
}

inline void endSample(AtomOut &a, const Picture &picture, uint32_t codec, uint32_t width, uint32_t height,
                      bool hevc, const uint8_t *record, uint32_t recordSize) {
    if (!picture.present || !recordSize) { a.fail(); return; }
    const uint32_t one = 1;
    a.leaf(cc("nsmp"), &one, 4);
    a.leaf(cc("ssiz"), &picture.size, 4);
    const uint32_t fdsc = a.begin(cc("fdsc"));
    const uint32_t media = cc("vide");
    const int32_t dimensions[2] = {int32_t(width), int32_t(height)};
    a.leaf(cc("mdia"), &media, 4);   // little endian, as CoreMedia keeps a FourCC
    a.leaf(cc("vdim"), dimensions, 8);
    a.leaf(cc("codc"), &codec, 4);
    const uint32_t extn = a.begin(cc("extn"));
    const uint32_t dict = a.begin(cc("dict"));
    const uint32_t entry = a.begin(cc("keyv"));
    stringKey(a, "SampleDescriptionExtensionAtoms");
    const uint32_t atoms = a.begin(cc("dict"));
    const uint32_t atomEntry = a.begin(cc("keyv"));
    stringKey(a, hevc ? "hvcC" : "avcC");
    plistLeaf(a, cc("datv"), 'd', record, recordSize);
    a.end(atomEntry);
    a.end(atoms);
    a.end(entry);
    a.end(dict);
    a.end(extn);
    a.end(fdsc);
    const uint32_t sary = a.begin(cc("sary"));
    const uint32_t array = a.begin(cc("aray"));
    // A sync sample has no NotSync at all (WebRTC and others test for the key, not its value).
    const uint32_t attachments = a.begin(cc("dict"));
    if (!picture.key) {
        const uint32_t notSync = a.begin(cc("keyv"));
        stringKey(a, "NotSync");
        plistLeaf(a, cc("bulv"), 'b', nullptr, 1);
        a.end(notSync);
    }
    const uint32_t depends = a.begin(cc("keyv"));
    stringKey(a, "DependsOnOthers");
    plistLeaf(a, cc("bulv"), 'b', nullptr, picture.key ? 0 : 1);
    a.end(depends);
    a.end(attachments);
    a.end(array);
    a.end(sary);
    a.end(0);
}
} // namespace vtenc
