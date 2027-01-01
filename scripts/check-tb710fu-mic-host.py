"""Compile the real microphone sequencer and HAL callback with simulated hardware.
Run from the device repo root with Python 3 and a sanitizer-capable C compiler. No hardware is accessed.
"""
from pathlib import Path
from tempfile import TemporaryDirectory
from subprocess import run
import os
inc=Path('package/Tb710fuAudio').resolve()
def test(name, code):
    with TemporaryDirectory() as tmp:
        src=Path(tmp)/(name+'.c')
        src.write_text(code)
        exe=src.with_suffix('')
        run([os.getenv('CC','cc'),'-std=c11','-Wall','-Wextra','-Werror','-O1',
             '-fsanitize=address,undefined','-I',str(inc),str(src),'-lm','-o',str(exe)],check=True)
        run([str(exe)],check=True)

hw=(inc/'Tb710fuMicHw.c').read_text()
begin=hw.index('static inline uint32_t mmio_rd(')
end=hw.index('static inline void mmio_rmw(')
mock=r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
enum {GPIO=1,LPI,VA,TX,BUS};
enum {OK,NO_FRAME,WRONG_SLAVE,WRONG_RSP,WRONG_VARIANT,STUCK_WRITE,NO_SWITCH,CMD_FAULT,INVALID_MMIO};
static unsigned fault,reply,bank,regfile[6][0x20000],swr[65536],writes,reset_count,reset_seq[4],initial;
static void wait_us(uint32_t u) { (void)u; }
static uint32_t mmio_rd(uintptr_t base,uint32_t off){
    assert(base<=BUS && off/4u<0x20000 && !(off%4));
    if(base==BUS) switch(off){
        case 0: return fault==INVALID_MMIO ? UINT32_MAX : 0x02000000;
        case 0x5064: return fault!=NO_FRAME;
        case 0x1090: return 4;
        case 0x538: return fault==WRONG_SLAVE ? 0x1234 : 0x01170220;
        case 0x53c: return 0xe;
        case 0x104c: return bank;
        case 0x5050: return (1u<<16) | ((writes && fault==STUCK_WRITE)?0x100:0);
        case 0x5040: return reply;
        case 0x5000: return fault==CMD_FAULT ? 0x80 : 0;
    }
    return regfile[base][off/4];
}
static void mmio_wr(uintptr_t base,uint32_t off,uint32_t v){
    assert(base<=BUS && off/4u<0x20000 && !(off%4));
    regfile[base][off/4]=v;
    if(base==TX && off==8) {assert(reset_count<4);reset_seq[reset_count++]=v&3;}
    if(base!=BUS) return;
    unsigned reg=v&65535, id=(v>>16)&15;
    if(off==0x5024) reply=(((fault==WRONG_RSP)?0:id)<<8) | swr[reg];
    if(off!=0x5020) return;
    writes++;
    if(((v>>20)&15)==15){
        assert(id==15 && (v>>24)==15);
        assert(reg==(initial?0x60u:0x70u));
        if(fault!=NO_SWITCH) bank=1-initial;
    } else swr[reg]=v>>24;
}
'''
tail=r'''
int main(void) {
    for(initial=0;initial<2;initial++) for(fault=0;fault<=INVALID_MMIO;fault++) {
        memset(regfile,0,sizeof regfile); memset(swr,0,sizeof swr);
        reset_count=writes=0; bank=initial;
        regfile[LPI][0xa000/4]=0x12345678;
        swr[0x34b0]=fault==WRONG_VARIANT?0:10;
        Tb710fuMicHwStatus st={0};
        int rc=tb710fu_mic_hw_init(GPIO,LPI,VA,TX,BUS,wait_us,&st);
        assert(regfile[LPI][0xa000/4]==0x12345678 && regfile[LPI][0xe000/4]==0x806);
        assert((regfile[VA][0x80/4]&2) && reset_count==3 && reset_seq[0]==2 && reset_seq[1]==3 && reset_seq[2]==1);
        if(fault){
            assert(rc<0 && st.stage<7);
            if(fault!=STUCK_WRITE && fault!=NO_SWITCH) assert(!writes);
        }else{
            assert(!rc && st.stage==7 && bank!=initial && st.variant==5);
            assert(swr[0x3410]==0x55 && swr[0x3127]==25);
            assert(regfile[BUS][(0x1228+0x40*bank)/4]==1);
            assert(swr[0x120+16*bank]==3 && swr[0x128+16*bank]==1);
        }
    }
    puts("PASS 18 SoundWire scenarios: both banks, missing frame, wrong device, stale responses, FIFO failure, bank timeout");
}
'''
test('soundwire',hw[:begin]+mock+hw[end:]+tail)
hal=Path('hal/Tb710fuAudioPlugIn.c').read_text()
cursor=hal[hal.index('typedef struct {',hal.index('static uint32_t gStagingFrames')):hal.index('/* Real-time microphone DSP')]
dsp=hal[hal.index('/* Real-time microphone DSP'):hal.index('/* What CoreAudio asked')]
callback=hal[hal.index('static int prepareCapture('):hal.index('static OSStatus EndIOOperation(')]
mock_hal=r'''
#include "Tb710fuAudioAbi.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
typedef int OSStatus, AudioServerPlugInDriverRef, AudioObjectID;
typedef struct { struct { double mSampleTime; uint32_t mFlags; } mInputTime, mOutputTime; } AudioServerPlugInIOCycleInfo;
typedef uint32_t UInt32;
typedef float Float32;
enum {kAudioHardwareNoError=0,kAudioServerPlugInIOOperationReadInput=1,kAudioServerPlugInIOOperationWriteMix=2};
#define kAudioTimeStampSampleTimeValid 1u
#define kChannels 2u
#define kChunkFrames TB710FU_AUDIO_PERIOD_FRAMES
#define kRingFrames (kChunkFrames * TB710FU_AUDIO_CHUNKS)
static uint32_t gStagingChunk,gStagingFrames,starts,stops,plays;
static int refuse,failStart,failStop;
static double gHostTicksPerFrame=1.0;
static uint64_t ticks;
static uint64_t mach_continuous_time(void) { return ticks; }
static Tb710fuAudioSharedHeader *gShared;
static uint8_t *gChunksBase;
static int callScalar1(unsigned op,unsigned arg){
    if(op==kTb710fuAudioStart){assert(arg==2);starts++;return !failStart;}
    if(op==kTb710fuAudioStop){
        assert(arg==2); stops++;
        if(failStop)return 0;
        gShared->fetched=gShared->captured;
        return 1;
    }
    if(op==kTb710fuAudioCommitPlayback){plays++; return 1;}
    assert(op==kTb710fuAudioFetchCapture && arg==gShared->fetched%4);
    if(refuse) return 0;
    gShared->fetched++; return 1;
}
#define IO(op,n) DoIOOperation(0,0,0,1,op,n,NULL,buf,NULL)
'''
test('hal_io',mock_hal+cursor+r'''
#define TB710FU_HAL_RAW_TEST 1
static void micDspReset(void){}
''' + callback + r'''
int main(void){
    float buf[4096]={1};
    int16_t data[TB710FU_AUDIO_SHARED_BYTES]={0};
    Tb710fuAudioSharedHeader header={0};
    IO(1,1);assert(!buf[0]);
    gShared=&header;gChunksBase=(uint8_t *)data;
    IO(2,480);assert(plays==1 && !starts);
    IO(1,0);assert(!starts);
    IO(1,10);assert(starts==1 && !buf[0]);
    int16_t *cap=data+TB710FU_AUDIO_SHARED_BYTES/2;
    for(unsigned i=0;i<960;i++)cap[i]=(i%2)?-16384:16384;
    header.captured=1;
    IO(1,128);assert(buf[0]==0.5 && buf[1]==-0.5 && gCap.frames==128 && !header.fetched);
    refuse=1;IO(1,400);assert(buf[703]==-0.5 && !buf[704] && gCap.frames==480 && !header.fetched);
    refuse=0;IO(1,100);assert(!buf[0] && !gCap.frames && header.fetched==1 && starts==1);
    header.captured=3; IO(1,960);assert(header.fetched==3 && !gCap.frames);

    /* Playback stays open while another input takes over. All four periods,
       including the partially consumed tail, predate the switch. */
    for(unsigned i=0;i<4*960;i++)cap[i]=16384;
    header.captured=7; IO(1,64); assert(gCap.frames==64 && buf[0]==0.5);
    ticks+=48000; IO(2,480);assert(plays==2 && !stops);
    failStop=1; IO(1,64); assert(!buf[0] && starts==1 && stops==1 && gCap.needsStop);
    failStop=0; failStart=1; IO(1,64);
    assert(!buf[0] && starts==2 && stops==3 && !gCap.active && header.fetched==7);
    failStart=0; IO(1,64); assert(!buf[0] && starts==3 && !gCap.frames);
    header.captured=8; cap[3*960]=8192; IO(1,64); assert(buf[0]==0.25);

    /* A valid input timestamp catches a short switch even if the host
       clock has not advanced by a ring. A normal callback never restarts. */
    AudioServerPlugInIOCycleInfo info={{1000,kAudioTimeStampSampleTimeValid},{0,0}};
#define READ(t) do { info.mInputTime.mSampleTime=(t); DoIOOperation(0,0,0,1,1,64,&info,buf,NULL); } while(0)
    READ(1000); READ(1064); assert(stops==3 && gCap.frames==192);
    READ(1192); assert(!buf[0] && stops==4 && starts==4 && header.fetched==8);
    READ(0); assert(stops==5 && starts==5);
    IO(1,2048); ticks+=2048; IO(1,2048); assert(stops==5);

    /* A partial period crosses UINT32_MAX, then a flush reuses the same
       modulo slot. Neither the old offset nor an obsolete ACK may survive. */
    header.fetched=UINT32_MAX; header.captured=1;
    IO(1,128); IO(1,480);
    assert(!header.fetched && gCap.frames==128 && !gCap.sequence);
    header.fetched=4; header.captured=5; cap[0]=4096;
    IO(1,128); assert(buf[0]==0.125 && gCap.frames==128 && gCap.sequence==4);
    refuse=1; IO(1,352); assert(gCap.frames==480);
    refuse=0; header.fetched=5; header.captured=6; cap[960]=8192;
    IO(1,32); assert(buf[0]==0.25 && gCap.frames==32 && header.fetched==5);
    header.captured=10; IO(1,32); assert(!buf[0] && gCap.needsStop);
    IO(1,32); assert(!buf[0] && header.fetched==10 && !gCap.needsStop);
    header.captured=14; refuse=1; IO(1,480); assert(gCap.frames==480);
    for(unsigned i=0;i<5;i++){
        ticks+=480; IO(1,480);
        assert(!buf[0] && header.fetched==10 && gCap.frames==480);
    }
    refuse=0; ticks+=480; IO(1,480);
    assert(!buf[0] && header.fetched==14 && !gCap.frames);
    /* Recording holds this device open. Keep contiguous playback intact,
       then switch output with a partial period staged. */
    const unsigned priorStarts=starts, priorStops=stops;
    const uint32_t savedTail=header.fetched;
    const uint32_t slot=gStagingChunk;
    int16_t *out=data+slot*kChunkFrames*kChannels;
#define PLAY(t,n,v) do { info.mOutputTime.mSampleTime=(t); \
    for(unsigned j=0;j<(n)*kChannels;++j) buf[j]=(v); \
    DoIOOperation(0,0,0,1,2,n,&info,buf,NULL); } while(0)
    info.mOutputTime.mFlags=kAudioTimeStampSampleTimeValid;
    PLAY(0,128,1.0f); PLAY(128,352,-1.0f);
    assert(plays==3 && !gStagingFrames && out[255]==32767 && out[256]==-32767);
    out=data+gStagingChunk*kChunkFrames*kChannels;
    PLAY(480,128,1.0f); PLAY(864,352,-1.0f);
    assert(plays==3 && gStagingFrames==352);
    PLAY(1216,128,-1.0f);
    assert(plays==4 && !gStagingFrames);
    for(unsigned j=0;j<960;++j) assert(out[j]==-32767);
    PLAY(1344,240,1.0f); PLAY(0,240,0.0f);
    assert(plays==4 && gStagingFrames==240);
    ticks+=48000; IO(2,240);
    assert(plays==4 && gStagingFrames==240);
    IO(2,240); assert(plays==5 && !gStagingFrames);
    assert(starts==priorStarts && stops==priorStops && header.fetched==savedTail);
    puts("PASS HAL: partial stereo, ACK retries, input/output switches, stale ring, clock gaps, wrap, invalid queue");
}
''')
test('hal_mic_filter',mock_hal+cursor+'static float gInVolumeScalar=0.85f;\n'+dsp+callback+r'''
int main(void){
    float buf[256]={0};
    int16_t data[TB710FU_AUDIO_SHARED_BYTES]={0};
    Tb710fuAudioSharedHeader header={0};
    gShared=&header; gChunksBase=(uint8_t *)data;
    micDspReset(); IO(1,128);
    data[TB710FU_AUDIO_SHARED_BYTES/2 + 254]=16384;
    header.captured=1; IO(1,128); assert(buf[254]>0.0f && gMicDsp.env_fast>0);
    ticks+=48000; IO(1,128);
    assert(stops==1 && starts==2 && header.fetched==1 && !gMicDsp.env_fast);
    header.captured=2; IO(1,128);
    for (unsigned i=0;i<256;++i) assert(buf[i]==0.0f);
    puts("PASS HAL: no filter tail from the previous input session");
}
''')
