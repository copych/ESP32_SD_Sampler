#pragma once
#include <atomic>
#include <stdint.h>
#include <string.h>
#include <math.h>

namespace patch_level {
// Xtensa's general trait includes RMW operations and is false. This mailbox
// uses loads/stores only: inspected S3 emission is l32i/s32i/l8ui/s8i + memw,
// with no atomic-library calls. Do not introduce fetch_add/exchange/CAS here.
#if !defined(__XTENSA__)
static_assert(std::atomic<uint32_t>::is_always_lock_free && std::atomic<float>::is_always_lock_free &&
              std::atomic<bool>::is_always_lock_free,"Patch audio mailboxes must be lock free");
#endif
constexpr int minSteps=-48, maxSteps=48; // half dB, -24..+24 dB
constexpr unsigned recordSize=148;
constexpr unsigned calibrationNotes=15;
inline int clampSteps(int v) { return v<minSteps?minSteps:(v>maxSteps?maxSteps:v); }
inline float gain(int steps) { return powf(10.0f,float(clampSteps(steps))*0.025f); } // Core1 only
inline bool normalize(float peak,int& steps) {
    if(!isfinite(peak) || peak<0.00001f) return false;
    // Round down: quantization must not exceed the -6 dBFS reference target.
    steps=clampSteps(int(floorf(40.0f*log10f(0.5011872f/peak))));
    return true;
}
struct Identity {
    char path[128]{}, key[16]{};
    uint64_t hash=14695981039346656037ULL;
    bool set(const char* source) {
        memset(path,0,sizeof(path));memset(key,0,sizeof(key));hash=14695981039346656037ULL;
        unsigned n=0;
        if(!source || !*source) return false;
        for(;*source;++source) {
            char c=*source=='\\'?'/':*source;
            if(c>='A'&&c<='Z') c+=32;
            if(n>=127) return false;
            path[n++]=c; hash=(hash^uint8_t(c))*1099511628211ULL;
        }
        path[n]=0; key[0]='p';
        const char hex[]="0123456789abcdef";
        for(unsigned i=0;i<14;++i) key[i+1]=hex[(hash>>((13-i)*4))&15];
        key[15]=0; return true;
    }
};
inline uint32_t checksum(const uint8_t* bytes,unsigned n) {
    uint32_t h=2166136261u; for(unsigned i=0;i<n;++i) h=(h^bytes[i])*16777619u; return h;
}
inline void encode(const Identity& id,int steps,uint8_t (&out)[recordSize]) {
    memset(out,0,sizeof(out));
    for(unsigned i=0;i<8;++i) out[i]=uint8_t(id.hash>>(8*i));
    out[8]='P';out[9]='L';out[10]='V';out[11]='L';out[12]=1;
    const uint16_t s=uint16_t(int16_t(clampSteps(steps)));
    out[13]=uint8_t(s);out[14]=uint8_t(s>>8);out[15]=uint8_t(strlen(id.path));
    memcpy(out+16,id.path,out[15]);
    const uint32_t c=checksum(out,144); for(unsigned i=0;i<4;++i) out[144+i]=uint8_t(c>>(8*i));
}
inline bool decode(const Identity& id,const uint8_t (&in)[recordSize],int& steps) {
    uint8_t expected[recordSize]; encode(id,0,expected);
    uint32_t c=0; for(unsigned i=0;i<4;++i) c|=uint32_t(in[144+i])<<(8*i);
    if(checksum(in,144)!=c || memcmp(in,expected,13) || in[15]!=expected[15] ||
       memcmp(in+16,expected+16,128)) return false;
    const int value=int16_t(uint16_t(in[13])|(uint16_t(in[14])<<8));
    if(value<minSteps||value>maxSteps) return false;
    steps=value; return true;
}

// Small, internal-RAM Core1 -> Core0 mailbox. No atomics in the sample loop.
enum Mode : uint32_t { Normal, Fade, Hold, Measure };
class Audio {
public:
    std::atomic<float> target{1.0f};
    std::atomic<uint32_t> command{0},ack{0},peakBits{0},frames{0};
    std::atomic<bool> running{false},invalid{false};
    uint32_t request(Mode mode) { const uint32_t c=((command.load()+4)&~3u)|mode; command.store(c,std::memory_order_release); return c; }
    // Core0 only from here to endBlock.
    uint32_t current=0; Mode mode=Normal;
    float trim=1.0f,gate=1.0f,peak=0.0f,trimTarget=1.0f;
    uint32_t measuredFrames=0;
    bool initialized=false;
    void beginBlock() {
        const uint32_t c=command.load(std::memory_order_acquire);
        if(c!=current) {
            current=c;mode=Mode(c&3);
            if(mode==Measure) { peak=0;measuredFrames=0;invalid.store(false); }
        }
        trimTarget=target.load(std::memory_order_relaxed);
        if(!initialized) { trim=trimTarget;initialized=true; }
        if(mode==Hold || mode==Measure) { gate=0;trim=trimTarget; }
        running.store(true,std::memory_order_release);
    }
    bool renders() const { return mode==Normal || mode==Measure || (mode==Fade && gate>0); }
    float nextTrim() { trim+=0.005f*(trimTarget-trim); return trim; }
    float nextGate() {
        if(mode==Normal) { gate+=0.002f; if(gate>1) gate=1; }
        else { gate-=0.002f; if(gate<0) gate=0; }
        return gate;
    }
    void observe(float l,float r) {
        // IEEE bits avoid library calls, including fabsf/isfinite, in renderer.
        uint32_t a,b;memcpy(&a,&l,4);memcpy(&b,&r,4);a&=0x7fffffffu;b&=0x7fffffffu;
        if(a>=0x7f800000u || b>=0x7f800000u) { invalid.store(true); return; }
        float al,ar;memcpy(&al,&a,4);memcpy(&ar,&b,4);
        if(al>peak) peak=al;
        if(ar>peak) peak=ar;
    }
    void endBlock(unsigned count) {
        if(mode==Measure) {
            measuredFrames+=count;uint32_t bits;memcpy(&bits,&peak,4);
            peakBits.store(bits,std::memory_order_relaxed);frames.store(measuredFrames,std::memory_order_release);
        }
        if(mode==Normal || gate==0) ack.store(current,std::memory_order_release);
    }
    float measuredPeak() const { uint32_t bits=peakBits.load();float value;memcpy(&value,&bits,4);return value; }
};
} // namespace patch_level

extern patch_level::Audio PatchAudio;
bool patchLevelBusy();
bool patchLevelCanRefill();
unsigned patchLevelNoteCount();
bool patchLevelBeforeLoad();
void patchLevelLoaded(const char* path);
void patchLevelPoll();
void patchLevelAdjust(int direction);
int patchLevelSteps();
const char* patchLevelStatus();
unsigned patchLevelProgress();
uint32_t patchLevelRevision();
bool patchLevelStart();
void patchLevelCancel(bool panic=false);
