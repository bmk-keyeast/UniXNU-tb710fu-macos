// SPDX-License-Identifier: BSD-2-Clause-Patent
// No IOKit, VideoToolbox, or device dependency. See docs/TB710FU_RTVC.md.
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
static int testClz(unsigned v) {
    unsigned long bit = 0;
    return _BitScanReverse(&bit,v) ? int(31 - bit) : 32;
}
#define __builtin_clz testClz
#endif
#include "VtEncoderOptions.h"
#include "VtEncodedSample.h"

using namespace vtwire;

static Property readProperty(const uint8_t *buf, uint32_t bytes) {
    Property p;
    assert(p.open(buf,bytes));
    return p;
}

static Property member(const Property &dict, const char *name) {
    assert(dict.kind == 13);
    for (unsigned i = 0; i < dict.count; ++i) {
        Property key, value;
        char text[96];
        assert(dict.child(i,key) && key.text(text,sizeof text));
        if (strcmp(text,name)) continue;
        assert(dict.child(i + dict.count,value));
        return value;
    }
    return {};
}

static uint64_t number(const Property &p) {
    uint64_t q = 0;
    assert(p.number(q));
    return q;
}

static int option(IrisEncodeOptions &o, bool hevc, const char *name, const Plist &p, int value) {
    uint8_t bytes[512];
    Plist k;
    Writer w(bytes,sizeof bytes);
    w.plist(cc(",key"),k,k.string(name));
    w.plist(cc(",val"),p,value);
    assert(w.ok());
    return vtenc::configure(o,hevc,false,bytes,w.size());
}

static void schema(bool hevc) {
    Plist p;
    uint8_t buf[4096];
    Writer w(buf,sizeof buf);
    Header header;
    w.header(cc("esup"),FlagReply,header.uuid,1);
    w.s32(cc(",err"),0);
    w.plist(cc(",sup"),p,vtenc::supported(p,true,hevc));
    Param paramOut;
    assert(w.ok() && param(buf,w.size(),cc(",sup"),paramOut));
    const Property support = readProperty(paramOut.value,paramOut.size);
    assert(support.count == unsigned(vtenc::Count) + (hevc ? 0u : 1u));
    assert((member(support,"H264EntropyMode").kind == 13) == !hevc);
    assert(!member(support,"EnableLowLatencyRateControl").base);
    assert(!member(support,"MaxEncoderPixelRate").base);
    for (unsigned i = 0; i < vtenc::Count; ++i) {
        if (i == vtenc::Entropy && hevc) continue;
        const auto &field = vtenc::fields[i];
        const auto spec = member(support,field.name);
        char type[32];
        assert(member(spec,"PropertyType").text(type,sizeof type) && !strcmp(type,field.type));
        assert(vtenc::lookup(field.name,hevc) == vtenc::Key(i));
    }

    const auto profiles = member(member(support,"ProfileLevel"),"SupportedValueList");
    assert(profiles.kind == 10 && profiles.count == (hevc ? 1u : 3u));
    IrisEncodeOptions o;
    if (hevc) o.profile = 0;
    for (unsigned i = 0; i < profiles.count; ++i) {
        Property profile;
        char name[64], readback[64];
        assert(profiles.child(i,profile) && profile.text(name,sizeof name));
        Plist request;
        assert(option(o,hevc,"ProfileLevel",request,request.string(name)) == 0);
        uint8_t value[256];
        Plist get;
        const uint32_t n = get.write(vtenc::get(get,o,vtenc::Profile,hevc),value,sizeof value);
        assert(readProperty(value,n).text(readback,sizeof readback) && !strcmp(name,readback));
    }
    Plist request;
    assert(option(o,hevc,"ProfileLevel",request,request.string(hevc ? "H264_High_AutoLevel" : "HEVC_Main_AutoLevel")) == -12902);
    assert(option(o,hevc,"FieldCount",request,request.integer(1)) == 0);
    assert(option(o,hevc,"OutputBitDepth",request,request.integer(8)) == 0);
    assert(option(o,hevc,"FieldCount",request,request.integer(2)) == -12902);
    assert(option(o,hevc,"OutputBitDepth",request,request.integer(10)) == -12902);
    assert(option(o,hevc,"EnableLowLatencyRateControl",request,request.boolean(true)) == -12900);

    // Validate a real emul transaction, including a nonintegral frame rate and
    // duration. The saved peak rate must take precedence over the target.
    Plist batch;
    const int keys[] = {batch.string("AverageBitRate"),batch.string("DataRateLimits"),batch.string("ExpectedFrameRate"),
                        batch.string("MaxKeyFrameInterval"),batch.string("MaxKeyFrameIntervalDuration"),batch.string("RealTime"),
                        batch.string("MaxFrameDelayCount"),batch.string("AllowFrameReordering")};
    constexpr uint32_t fps = 29u * 65536 + 63570, duration = 98304;
    const int limit[] = {batch.integer(500000),batch.integer(1)};
    const int values[] = {batch.integer(9000000),batch.array(limit,2),batch.fixed(fps),batch.integer(50),batch.fixed(duration),
                          batch.boolean(true),batch.integer(0),batch.boolean(false)};
    Writer emul(buf,sizeof buf);
    emul.plist(cc(",pro"),batch,batch.dict(keys,values,8));
    assert(emul.ok() && vtenc::configure(o,hevc,true,buf,emul.size()) == 0);
    assert(o.bitrate == 9000000 && o.peak == 4000000 && o.realtime && !o.delay && !o.allowReorder);
    Plist invalid;
    const int badNames[] = {invalid.string("AverageBitRate"),invalid.string("OutputBitDepth")};
    const int badValues[] = {invalid.integer(2000000),invalid.integer(10)};
    Writer bad(buf,sizeof buf);
    bad.plist(cc(",pro"),invalid,invalid.dict(badNames,badValues,2));
    assert(bad.ok() && vtenc::configure(o,hevc,true,buf,bad.size()) == -12902);
    assert(o.bitrate == 9000000);

    Plist saved;
    Writer esav(buf,512);
    esav.header(cc("esav"),FlagReply,header.uuid,2);
    esav.s32(cc(",err"),0);
    esav.plist(cc(",pro"),saved,vtenc::available(saved,o,hevc));
    assert(esav.ok() && param(buf,esav.size(),cc(",pro"),paramOut));
    const auto info = readProperty(paramOut.value,paramOut.size);
    assert(info.count == 4);
    assert(number(member(info,"AverageBitRate")) == (4000000ull << 16));
    assert(number(member(info,"ExpectedFrameRate")) == fps);
    assert(number(member(info,"MaxKeyFrameInterval")) == (50ull << 16));
    assert(number(member(info,"MaxKeyFrameIntervalDuration")) == duration);
}

static Atom child(const Atom &parent, uint32_t type) {
    Atom result;
    assert(find(parent.body,parent.size,type,result));
    return result;
}

static void sample(bool hevc) {
    vtenc::ParameterSets sets;
    const uint8_t avcHeader[] = {0,0,0,1,0x67,0x64,0,0x28,0,0,1,0x68,1};
    const uint8_t hevcHeader[] = {0,0,1,0x40,1,7,0,0,0,1,0x42,1,2,3,4,5,6,7,8,9,10,11,12,13,14,0,0,1,0x44,1};
    const uint8_t *head = hevc ? hevcHeader : avcHeader;
    const uint32_t headLen = hevc ? uint32_t(sizeof hevcHeader) : uint32_t(sizeof avcHeader);
    vtenc::AtomOut headerOnly(nullptr,0);
    assert(!vtenc::appendAccessUnit(headerOnly,sets,hevc,false,head,headLen).present);
    assert(sets.spsSize && sets.ppsSize && bool(sets.vpsSize) == hevc);
    sets.described = true;
    assert(!vtenc::appendAccessUnit(headerOnly,sets,hevc,false,head,headLen).present && sets.described);
    const uint8_t newPps[] = {0,0,1,uint8_t(hevc ? 0x44 : 0x68),1,42};
    vtenc::appendAccessUnit(headerOnly,sets,hevc,false,newPps,sizeof newPps);
    assert(!sets.described && sets.ppsSize == 3);
    uint8_t record[1024];
    uint32_t configSize = vtenc::configurationRecord(sets,hevc,record,sizeof record);
    assert(configSize && !vtenc::configurationRecord(sets,hevc,record,configSize - 1));
    const uint8_t avc[] = {0,0,1,9,2,0,0,0,1,6,3,0,0,1,0x65,4};
    const uint8_t h265[] = {0,0,1,0x46,1,0,0,0,1,0x4e,1,0,0,1,0x26,4};
    uint8_t pts[24] = {}, duration[24] = {};
    put64(pts,0x100000002ull); put32(pts+8,60000); put32(pts+12,3); put64(pts+16,4);
    put64(duration,1001); put32(duration+8,60000); put32(duration+12,1);
    uint8_t out[4096];
    vtenc::AtomOut a(out,sizeof out);
    vtenc::beginSample(a,pts,duration);
    const auto picture = vtenc::appendAccessUnit(a,sets,hevc,false,hevc ? h265 : avc,sizeof avc);
    assert(picture.present && picture.key && picture.size == 12);
    vtenc::endSample(a,picture,hevc ? cc("hvc1") : cc("avc1"),1280,720,hevc,record,configSize);
    assert(a.ok());
    Atom sbuf;
    assert(find(out,a.size(),cc("sbuf"),sbuf) && sbuf.size + 8 == a.size());
    const Atom timing = child(sbuf,cc("stia")), opts = child(sbuf,cc("opts")), data = child(sbuf,cc("sdat"));
    assert(timing.size == 72 && opts.size == 24);
    assert(!memcmp(timing.body + 24,opts.body,24) && !memcmp(timing.body + 48,opts.body,24));
    assert(timing.body[0] == 0xe9 && timing.body[1] == 3 && opts.body[0] == 2 && opts.body[4] == 1);
    assert(opts.body[8] == 0x60 && opts.body[9] == 0xea && opts.body[12] == 3 && opts.body[16] == 4);
    assert(data.size == 12 && be32(data.body) == 2 && be32(data.body + 6) == 2);
    assert(data.body[4] == (hevc ? 0x4e : 6) && data.body[10] == (hevc ? 0x26 : 0x65));
    assert(child(sbuf,cc("ssiz")).body[0] == data.size);
    const auto attachments = child(child(child(sbuf,cc("sary")),cc("aray")),cc("dict"));
    const auto entry = child(attachments,cc("keyv"));
    assert(entry.size + 8 == attachments.size);
    const auto key = child(entry,cc("strk")), dep = child(entry,cc("bulv"));
    char name[32];
    assert(readProperty(key.body,key.size).text(name,sizeof name) && !strcmp(name,"DependsOnOthers"));
    assert(!readProperty(dep.body,dep.size).count);
    sets.reset();
    assert(!vtenc::configurationRecord(sets,hevc,record,sizeof record));
}

static void hevcDescription() {
    vtenc::ParameterSets sets;
    const uint8_t vps[] = {0x40,1}, pps[] = {0x44,1};
    // Three temporal layers, nested. The PTL contains two escaped zero runs.
    const uint8_t sps[] = {0x42,1,5,1,0x60,0,0,3,0,0x90,0,0,3,0,0,4,0x78};
    const uint8_t ptl[] = {1,0x60,0,0,0,0x90,0,0,0,0,4,0x78};
    sets.update(sets.vps,sets.vpsSize,vps,sizeof vps);
    sets.update(sets.pps,sets.ppsSize,pps,sizeof pps);
    sets.update(sets.sps,sets.spsSize,sps,sizeof sps);
    uint8_t record[1024];
    assert(vtenc::configurationRecord(sets,true,record,sizeof record) == 38 + sizeof vps + sizeof pps + sizeof sps);
    assert(!memcmp(record+1,ptl,sizeof ptl));
    assert(record[21] == 0x1f && record[22] == 3);
    assert(!memcmp(record+23+5+sizeof vps+5,sps,sizeof sps));
    --sets.spsSize;
    assert(!vtenc::configurationRecord(sets,true,record,sizeof record));
}

static void bounds() {
    assert(vtenc::planeFits(1024,256,128,6,128,6));
    assert(!vtenc::planeFits(1023,256,128,6,128,6));
    assert(!vtenc::planeFits(1024,256,128,5,128,6));
    assert(!vtenc::planeFits(1024,256,127,6,128,6));
    assert(!vtenc::planeFits(1024,UINT64_MAX,128,6,128,6));
    assert(!vtenc::planeFits(1024,256,UINT64_MAX,6,128,6));
    assert(!vtenc::sampleCapacity(UINT32_MAX));

    // More than 64 three-byte prefixes used to exhaust the fixed AVCC slack.
    // Exercise the exact worst-case bound and a short destination with canaries.
    constexpr unsigned count = 256;
    uint8_t slices[count * 4] = {};
    for (unsigned i = 0; i < count; ++i) {
        slices[4*i+2] = 1;
        slices[4*i+3] = 0x41;
    }
    constexpr uint32_t exact = 8 + count * 5;
    assert(vtenc::sampleCapacity(sizeof slices) >= exact);
    vtenc::ParameterSets sets;
    uint8_t buf[exact + 1];
    memset(buf,0xab,sizeof buf);
    vtenc::AtomOut shortOut(buf,exact - 1);
    vtenc::appendAccessUnit(shortOut,sets,false,false,slices,sizeof slices);
    assert(!shortOut.ok() && buf[exact - 1] == 0xab);
    vtenc::AtomOut out(buf,exact);
    const auto picture = vtenc::appendAccessUnit(out,sets,false,false,slices,sizeof slices);
    assert(out.ok() && out.size() == exact && buf[exact] == 0xab && picture.present && !picture.key);
    for (unsigned i = 0; i < count; ++i)
        assert(be32(buf+8+i*5) == 1 && buf[12+i*5] == 0x41);

    uint8_t config[806];
    memset(config,0x21,sizeof config);
    vtenc::AtomOut leaf(buf,sizeof buf);
    vtenc::plistLeaf(leaf,cc("datv"),'d',config,sizeof config);
    Atom blob;
    assert(leaf.ok() && find(buf,leaf.size(),cc("datv"),blob));
    assert(blob.size == sizeof config + 45 && blob.body[8] == 0x4f && blob.body[9] == 0x11);
    assert(!memcmp(blob.body+12,config,sizeof config) && be64(blob.body+blob.size-8) == 12 + sizeof config);
    const uint8_t bad[] = {0,0,1,0x26};
    vtenc::AtomOut truncated(buf,sizeof buf);
    assert(vtenc::appendAccessUnit(truncated,sets,true,false,bad,sizeof bad).present);
    assert(!truncated.ok());
}

// Reconstruct the guest's view after each synchronous enqueue. A subsequent
// fragment may only use bytes consumed by previous calls for its own header.
static void fragments() {
    constexpr uint32_t first = vtenc::MessageLimit - vtenc::Headroom;
    constexpr uint32_t next = vtenc::MessageLimit - HeaderBytes - 16;
    constexpr uint32_t lengths[] = {1,first - 1,first,first + 1,first + next,first + next + 1,first + 3 * next + 100};
    static uint8_t storage[vtenc::Headroom + first + 3 * next + 101];
    const uint8_t session[16] = {43}, uuid[16] = {5};
    for (uint32_t size : lengths) {
        const uint32_t capacity = vtenc::Headroom + size;
        for (uint32_t i = 0; i < size; ++i) storage[vtenc::Headroom + i] = uint8_t(i * 17 + 9);
        storage[capacity] = 0xa7;
        assert(!vtenc::framePiece(storage,capacity - 1,size,0,session,84,uuid,7,0).bytes);
        uint32_t sent = 0;
        while (sent < size) {
            const auto piece = vtenc::framePiece(storage,capacity,size,sent,session,84,uuid,7,0);
            assert(piece.bytes && piece.payload && piece.length <= vtenc::MessageLimit);
            assert(piece.last == (piece.payload == size - sent));
            assert(piece.last || piece.length == vtenc::MessageLimit);
            Header h;
            assert(header(piece.bytes,piece.length,h) && h.type == cc("Eemt") && !memcmp(h.uuid,session,16));
            assert(h.flags == (piece.last ? uint32_t(FlagHostRequest) : 0x10u));
            assert(h.request == (piece.last ? 84u : 0u));
            int64_t frame = -1;
            const bool hasFrame = paramS64(piece.bytes,piece.length,cc(",frm"),frame);
            assert(sent ? !hasFrame : hasFrame && frame == 7);
            Param field;
            assert(param(piece.bytes,piece.length,cc(",sbf"),field) && field.type == cc("=sbf"));
            assert(field.size == piece.payload && field.value == storage + vtenc::Headroom + sent);
            for (uint32_t i = 0; i < field.size; ++i) assert(field.value[i] == uint8_t((sent + i) * 17 + 9));
            sent += piece.payload;
        }
        assert(sent == size && storage[capacity] == 0xa7);
    }
    uint8_t dropped[vtenc::FrameHeader];
    const auto drop = vtenc::framePiece(dropped,sizeof dropped,0,0,session,86,uuid,8,-12911);
    assert(drop.last && drop.bytes == dropped && drop.length == sizeof dropped && !drop.payload);
    int32_t v = 0;
    Param data;
    assert(paramS32(drop.bytes,drop.length,cc(",efl"),v) && v == 3);
    assert(paramS32(drop.bytes,drop.length,cc(",err"),v) && v == -12911);
    assert(!param(drop.bytes,drop.length,cc(",sbf"),data));
}

int main() {
    schema(false);
    schema(true);
    sample(false);
    sample(true);
    hevcDescription();
    bounds();
    fragments();
    puts("TB710FU VideoToolbox encoder wire tests passed");
    return 0;
}
