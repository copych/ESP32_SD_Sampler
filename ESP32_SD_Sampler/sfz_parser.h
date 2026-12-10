#pragma once
// Loader-only SFZ subset. No allocation, retained filenames or render-side work.
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <errno.h>

namespace sfz {
constexpr uint32_t maxTextBytes = 512 * 1024;
constexpr uint32_t maxRegions = 4096;
constexpr unsigned pathCapacity = 128;
enum Loop : int8_t { automatic = -1, noLoop, continuous, sustain, oneShot };
struct Error {
    uint32_t line = 1;
    const char* message = nullptr;
    char token[64] = {};
    bool set(uint32_t at, const char* why, const char* what = "") {
        if (!message) {
            line = at; message = why;
            unsigned n = 0;
            while (what[n] && n + 1 < sizeof(token)) { token[n] = what[n]; ++n; }
            token[n] = 0;
        }
        return false;
    }
};
struct Parameters {
    float attack = 0.0f, decay = 0.0f, sustainLevel = 1.0f, release = 0.001f;
    float velocityTrack = 100.0f;
    uint32_t offset = 0;
    uint32_t end = UINT32_MAX; // inclusive; sentinel means complete source
    float amplitude = 1.0f, pan = 0.0f;
    bool oneShot = false;
    float velocityCC99 = 0.0f, releaseCC72 = 0.0f, amplitudeCC7 = 100.0f, panCC10 = 100.0f;
    float offTime = 0.006f;
    uint8_t controllers = 0; // 1=amplitude, 2=pan, 4=velocity, 8=release
    bool notePolyphonyOne = false;
    uint8_t amplitudeCurve = 0, panCurve = 0;
    bool operator==(const Parameters& p) const {
        return attack == p.attack && decay == p.decay && sustainLevel == p.sustainLevel &&
            release == p.release && velocityTrack == p.velocityTrack && offset == p.offset && end==p.end &&
            amplitude==p.amplitude && pan==p.pan && oneShot == p.oneShot &&
            velocityCC99==p.velocityCC99 && releaseCC72==p.releaseCC72 && amplitudeCC7==p.amplitudeCC7 &&
            panCC10==p.panCC10 && offTime==p.offTime && controllers==p.controllers && notePolyphonyOne==p.notePolyphonyOne &&
            amplitudeCurve==p.amplitudeCurve && panCurve==p.panCurve;
    }
};
struct Region {
    bool excluded = false; // explicit core profile: optional release/noise/resonance region
    bool optionalOnly = false; // optional opcode may precede its exclusion gate
    bool coreAttenuation = false; // deferred piano CC24 depth, not a general CC gate
    char sample[pathCapacity] = {};
    uint8_t lowKey = 0, highKey = 127, root = 60, lowVelocity = 0, highVelocity = 127;
    int transpose = 0;
    int pitchKeytrack = 100;
    float tune = 0.0f, volume = 0.0f;
    int64_t loopStart = -1, loopEnd = -1; // SFZ inclusive endpoint, -1 means absent
    Loop loop = automatic;
    Parameters params;
    struct Selection {
        float lowRandom = 0.0f, highRandom = 1.0f;
        uint16_t group = 0, offBy = 0;
        uint8_t lowCC64 = 0, highCC64 = 127, length = 1, position = 1;
        uint8_t lowVelocity = 0, highVelocity = 127, key = 0, step = 0;
        bool normalOff = false;
        struct CC { uint8_t number=255,low=0,high=127; } cc[4];
        struct CCFade { uint8_t number=255,inLow=0,inHigh=0,outLow=127,outHigh=127,flags=0; } ccFade[2];
        uint8_t inKeyLow=0,inKeyHigh=0,outKeyLow=127,outKeyHigh=127;
        uint8_t inVelLow=0,inVelHigh=0,outVelLow=127,outVelHigh=127;
        uint8_t fades=0, power=7; // fade-enable bits: key in/out, velocity in/out; default equal power
        uint8_t swLow=255,swHigh=255,swLast=255,swDown=255,swUp=255,swDefault=255,swRange=255;
        bool conditional() const {
            return lowRandom != 0.0f || highRandom != 1.0f || group || offBy ||
                lowCC64 || highCC64 != 127 || length != 1 || position != 1 || normalOff ||
                cc[0].number!=255 || ccFade[0].number!=255 || fades || swLast!=255 || swDown!=255 || swUp!=255;
        }
    } selection;
};

// Core1 only. Bounded CC/keyswitch state; no controller strings or custom curves
// survive import. Strict parsing is retained when no Document is supplied.
struct Document {
    bool coreProfile = false, reduced = false;
    uint32_t omittedRegions = 0;
    uint8_t cc7=127, cc10=64, cc72=0, cc99=0, owned=0;
    uint8_t values[128]{}, ccOwned[16]{}, held[16]{}, switchMask[16]{};
    struct SwitchRange { uint8_t low=0,high=0,last=255,initial=255; } switches[16];
    uint8_t switchCount=0;
    uint8_t get(unsigned n) const { return n==7?cc7:n==10?cc10:n==72?cc72:n==99?cc99:values[n]; }
    void set(unsigned n,uint8_t v) {
        if(n==7) cc7=v; else if(n==10) cc10=v; else if(n==72) cc72=v; else if(n==99) cc99=v;
        values[n]=v;
    }
    void own(unsigned n) { ccOwned[n>>3]|=uint8_t(1u<<(n&7)); }
    bool owns(unsigned n) const { return (ccOwned[n>>3]>>(n&7))&1u; }
    bool down(unsigned n) const { return (held[n>>3]>>(n&7))&1u; }
    bool keyEvent(uint8_t n,bool pressed) {
        const uint8_t bit=uint8_t(1u<<(n&7));
        if(pressed) held[n>>3]|=bit; else held[n>>3]&=uint8_t(~bit);
        if(pressed) for(unsigned i=0;i<switchCount;++i)
            if(n>=switches[i].low && n<=switches[i].high) switches[i].last=n;
        return (switchMask[n>>3]&bit)!=0;
    }
    void resetKeys() {
        memset(held,0,sizeof(held));
        for(unsigned i=0;i<switchCount;++i) switches[i].last=switches[i].initial;
    }
};
inline float unit(uint8_t cc) { return float(cc)*(1.0f/127.0f); }
inline float releaseTime(const Parameters& p,const Document& c) {
    return fminf(100.0f,p.release+p.releaseCC72*unit(c.cc72));
}
inline void stereoGain(const Parameters& p,const Document& c,float& left,float& right) {
    const float x=unit(c.cc7);
    const float amplitude=p.amplitude*((p.controllers&1) ? p.amplitudeCC7*0.01f*(p.amplitudeCurve==4?x*x:x) : 1.0f);
    const float position=unit(c.cc10);
    const float pan=fminf(1.0f,fmaxf(-1.0f,p.pan+((p.controllers&2) ? p.panCC10*0.01f*(p.panCurve==1?2.0f*position-1.0f:position) : 0.0f)));
    left=amplitude*(pan>0.0f ? 1.0f-pan : 1.0f);
    right=amplitude*(pan<0.0f ? 1.0f+pan : 1.0f);
}

inline bool integer(const char* s, int64_t low, int64_t high, int64_t& value) {
    if (!*s) return false;
    errno = 0; char* end;
    const long long n = strtoll(s, &end, 10);
    if (errno || *end || n < low || n > high) return false;
    value = n; return true;
}
inline bool number(const char* s, float low, float high, float& value) {
    if (!*s) return false;
    errno = 0; char* end;
    const float n = strtof(s, &end);
    if (errno || *end || !isfinite(n) || n < low || n > high) return false;
    value = n; return true;
}
// Loader-only compatibility rules. Consume the entire token; never accept an
// arbitrary numeric prefix or silently clamp values. Plain 1 remains unity.
inline bool compatibleNumber(const char* s, float low, float high, float& value,
                             bool unitInterval, bool& adjusted) {
    adjusted=false;
    if (!*s) return false;
    errno=0; char* end;
    float n=strtof(s,&end);
    if (end==s || errno || !isfinite(n)) return false;
    while (*end==' ' || *end=='\t') ++end;
    const bool seconds=(*end=='s' || *end=='S') && !end[1];
    const bool percent=unitInterval && *end=='%' && !end[1];
    if (*end && !seconds && !percent) return false;
    adjusted=seconds || percent;
    if (unitInterval && (percent || n>1.0f)) {
        if (n<0.0f || n>100.0f) return false;
        n /= 100.0f;
        adjusted=true;
    }
    if (n<low || n>high) return false;
    value=n; return true;
}
struct IgnoreAdjustment {
    void operator()(uint32_t,const char*,const char*,float) const {}
};
inline bool ccOpcode(const char* opcode,const char* prefix,uint8_t& cc) {
    const size_t n=strlen(prefix); int64_t value=0;
    if(strncmp(opcode,prefix,n) || !integer(opcode+n,0,127,value)) return false;
    cc=uint8_t(value); return true;
}
template<class T,unsigned N> T* controllerSlot(T (&slots)[N],uint8_t number) {
    for(auto& slot:slots) if(slot.number==number) return &slot;
    for(auto& slot:slots) if(slot.number==255) { slot.number=number;return &slot; }
    return nullptr;
}
inline const char* canonicalOpcode(const char* op) {
    if(!strcmp(op,"loopmode")) return "loop_mode";
    if(!strcmp(op,"loopstart")) return "loop_start";
    if(!strcmp(op,"loopend")) return "loop_end";
    if(!strcmp(op,"amplitude_cc7")) return "amplitude_oncc7";
    if(!strcmp(op,"pan_cc10")) return "pan_oncc10";
    if(!strcmp(op,"ampeg_releasecc72") || !strcmp(op,"ampeg_release_cc72")) return "ampeg_release_oncc72";
    return op;
}
inline bool validateSelection(Region::Selection& s,Document* document,Error& error,uint32_t line) {
    for(const auto& cc:s.cc) if(cc.number!=255) {
        if(cc.low>cc.high) return error.set(line,"Invalid CC condition range");
        if(document) document->own(cc.number);
    }
    if(((s.fades&1) && s.inKeyLow>s.inKeyHigh) || ((s.fades&2) && s.outKeyLow>s.outKeyHigh) ||
       ((s.fades&4) && s.inVelLow>s.inVelHigh) || ((s.fades&8) && s.outVelLow>s.outVelHigh))
        return error.set(line,"Invalid key/velocity crossfade range");
    for(const auto& f:s.ccFade) if(f.number!=255) {
        if(((f.flags&1) && f.inLow>f.inHigh) || ((f.flags&2) && f.outLow>f.outHigh))
            return error.set(line,"Invalid CC crossfade range");
        if(document) document->own(f.number);
    }
    if(s.swLow==255 && s.swHigh==255 && s.swLast==255 && s.swDefault==255) return true;
    if(!document || s.swLow==255 || s.swHigh==255 || s.swLow>s.swHigh)
        return error.set(line,"Keyswitch requires a valid sw_lokey/sw_hikey range");
    const uint8_t switchNotes[]={s.swLast,s.swDown,s.swUp,s.swDefault};
    for(uint8_t n:switchNotes)
        if(n!=255 && (n<s.swLow || n>s.swHigh)) return error.set(line,"Keyswitch outside switch range");
    unsigned id=0;
    for(;id<document->switchCount;++id)
        if(document->switches[id].low==s.swLow && document->switches[id].high==s.swHigh) break;
    if(id==document->switchCount) {
        if(id==16) return error.set(line,"Too many keyswitch ranges");
        ++document->switchCount; document->switches[id].low=s.swLow;document->switches[id].high=s.swHigh;
    }
    auto& range=document->switches[id];
    if(s.swDefault!=255) {
        if(range.initial!=255 && range.initial!=s.swDefault) return error.set(line,"Conflicting keyswitch defaults");
        range.initial=range.last=s.swDefault;
    }
    s.swRange=uint8_t(id);
    for(unsigned n=s.swLow;n<=s.swHigh;++n) document->switchMask[n>>3]|=uint8_t(1u<<(n&7));
    return true;
}
inline bool note(const char* s, uint8_t& value) {
    int64_t n;
    if (integer(s, 0, 127, n)) { value = uint8_t(n); return true; }
    const char c = *s >= 'A' && *s <= 'G' ? char(*s + 'a' - 'A') : *s;
    int pitch;
    switch (c) { case 'c': pitch=0; break; case 'd': pitch=2; break; case 'e': pitch=4; break;
        case 'f': pitch=5; break; case 'g': pitch=7; break; case 'a': pitch=9; break;
        case 'b': pitch=11; break; default: return false; }
    ++s;
    if (*s == '#') { ++pitch; ++s; } else if (*s == 'b') { --pitch; ++s; }
    if (!integer(s, -1, 9, n)) return false;
    n = (n + 1) * 12 + pitch;
    if (n < 0 || n > 127) return false;
    value = uint8_t(n); return true;
}

// Resolve relative paths into one bounded SD-root-relative path. No filesystem I/O.
inline bool path(const char* directory, const char* prefix, const char* sample, char* out) {
    out[0] = 0;
    // Prefix/sample are concatenated per SFZ default_path semantics.
    char joined[pathCapacity];
    const size_t a = strlen(prefix), b = strlen(sample);
    if (!b || a + b >= sizeof(joined)) return false;
    memcpy(joined, prefix, a); memcpy(joined + a, sample, b + 1);
    if (joined[0] == '/' || joined[0] == '\\' || strchr(joined, ':') || joined[0] == '*') return false;
    unsigned length = 0;
    auto append = [&](const char* text) -> bool {
        while (*text) {
            while (*text == '/' || *text == '\\') ++text;
            const char* start = text;
            while (*text && *text != '/' && *text != '\\') ++text;
            const size_t n = size_t(text - start);
            if (!n || (n == 1 && start[0] == '.')) continue;
            if (n == 2 && start[0] == '.' && start[1] == '.') {
                if (!length) return false;
                while (length && out[length - 1] != '/') --length;
                if (length) --length;
                out[length] = 0; continue;
            }
            if (length + (length ? 1 : 0) + n >= pathCapacity) return false;
            if (length) out[length++] = '/';
            memcpy(out + length, start, n); length += unsigned(n); out[length] = 0;
        }
        return true;
    };
    return append(directory) && append(joined) && length;
}

// read(offset) returns a byte, -1 for EOF, -2 for I/O error. emit(region,
// defaultPath,line) returns false on sink failure. Both run only while loading.
template<class Read, class Emit, class Adjustment = IgnoreAdjustment>
bool parse(Read read, Emit emit, Error& error, Adjustment adjustment = {}, Document* document = nullptr) {
    uint32_t pos = 0, line = 1, regions = 0, regionLine = 1;
    Region global, master, group, region;
    char defaultPath[pathCapacity] = {};
    enum Scope { none, control, globals, masters, groups, regionsScope, curves } scope = none;
    auto peek = [&](uint32_t ahead = 0) -> int {
        if (ahead > maxTextBytes || pos > maxTextBytes - ahead) {
            error.set(line, "SFZ exceeds byte limit"); return -2;
        }
        const int c = read(pos + ahead);
        if (c == -2) error.set(line, "SFZ read failed");
        return c;
    };
    auto take = [&]() -> int { const int c = peek(); if (c >= 0) { ++pos; if (c == '\n') ++line; } return c; };
    auto space = [](int c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    auto ident = [](int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '_'; };
    auto flush = [&]() -> bool {
        if (scope != regionsScope) return true;
        if (++regions > maxRegions) return error.set(regionLine, "Too many SFZ regions");
        if (region.excluded) { ++document->omittedRegions; document->reduced=true; return true; }
        if (region.optionalOnly) return error.set(regionLine,"Optional-sound opcode in a core note region");
        if (!region.sample[0] || region.lowKey > region.highKey || region.lowVelocity > region.highVelocity)
            return error.set(regionLine, "Missing sample or invalid region range");
        if (region.selection.lowRandom >= region.selection.highRandom ||
            region.selection.lowCC64 > region.selection.highCC64 ||
            region.selection.position > region.selection.length)
            return error.set(regionLine, "Invalid random/CC64/sequence range");
        if(!validateSelection(region.selection,document,error,regionLine)) return false;
        region.params.oneShot = region.loop == oneShot;
        return emit(region, defaultPath, regionLine);
    };
    while (!error.message) {
        int c = peek();
        if (c == -1) return flush() && !error.message;
        if (c < 0) return false;
        if (pos == 0 && c == 0xef && peek(1) == 0xbb && peek(2) == 0xbf) {
            take(); take(); take(); continue; // optional UTF-8 BOM
        }
        if (space(c)) { take(); continue; }
        if (c == '/' && peek(1) == '/') { while ((c = peek()) >= 0 && c != '\n') take(); continue; }
        if (c == '/' && peek(1) == '*') {
            take(); take();
            while (peek() >= 0 && !(peek() == '*' && peek(1) == '/')) take();
            if (peek() < 0) return error.set(line, "Unterminated comment");
            take(); take(); continue;
        }
        if (c == '<') {
            if (!flush()) return false;
            take(); char header[24]; unsigned n = 0;
            while ((c = peek()) >= 0 && c != '>') {
                if (!ident(c) || n + 1 >= sizeof(header)) return error.set(line, "Invalid header");
                header[n++] = char(take());
            }
            if (c != '>') return error.set(line, "Unterminated header");
            take(); header[n] = 0;
            if (!strcmp(header,"control")) scope = control;
            else if (!strcmp(header,"curve") && document && document->coreProfile) { scope=curves; document->reduced=true; }
            else if (!strcmp(header,"global")) { global = Region{}; master = group = global; scope = globals; }
            else if (!strcmp(header,"master")) { master = global; group = master; scope = masters; }
            else if (!strcmp(header,"group")) { group = master; scope = groups; }
            else if (!strcmp(header,"region")) { region = group; scope = regionsScope; regionLine = line; }
            else return error.set(line, "Unsupported SFZ header", header);
            continue;
        }
        if (c == '#') return error.set(line, "SFZ preprocessing is unsupported");
        const uint32_t opcodeLine = line;
        char opcode[64]; unsigned n = 0;
        while (ident(peek())) {
            if (n + 1 >= sizeof(opcode)) return error.set(line, "Opcode too long");
            opcode[n++] = char(take());
        }
        opcode[n] = 0;
        while (peek() == ' ' || peek() == '\t') take();
        if (!n || take() != '=') return error.set(opcodeLine, "Expected opcode=value", opcode);
        while (peek() == ' ' || peek() == '\t') take();
        char value[pathCapacity]; n = 0;
        const bool quoted = peek() == '"';
        bool closed = !quoted;
        if (quoted) take();
        while ((c = peek()) >= 0) {
            if (quoted) { if (c == '"') { take(); closed = true; break; } }
            else {
                if (c == '\n' || c == '\r' || c == '<' ||
                    (c == '/' && (peek(1) == '/' || peek(1) == '*'))) break;
                if (space(c)) {
                    uint32_t ahead = 0;
                    while (peek(ahead) == ' ' || peek(ahead) == '\t') ++ahead;
                    if (peek(ahead) == '<') break;
                    while (ident(peek(ahead))) ++ahead;
                    while (peek(ahead) == ' ' || peek(ahead) == '\t') ++ahead;
                    if (peek(ahead) == '=') break;
                }
            }
            if (n + 1 >= sizeof(value)) return error.set(opcodeLine, "Value/path too long", opcode);
            value[n++] = char(take());
        }
        if (!closed) return error.set(opcodeLine, "Unterminated string", opcode);
        while (n && space(value[n - 1])) --n;
        value[n] = 0;
        const char* canonical=canonicalOpcode(opcode);
        if(canonical!=opcode) strcpy(opcode,canonical);
        if (scope == control) {
            if (!strcmp(opcode,"default_path")) { memcpy(defaultPath,value,n + 1); continue; }
            int64_t cc=0, v=0;
            if (document && (!strncmp(opcode,"label_cc",8) || !strncmp(opcode,"set_cc",6))) {
                const bool label=!strncmp(opcode,"label_cc",8);
                if (!integer(opcode+(label?8:6),0,127,cc)) return error.set(opcodeLine,"Invalid controller",opcode);
                if (label) continue;
                if (!integer(value,0,127,v)) return error.set(opcodeLine,"Invalid controller default",opcode);
                document->set(unsigned(cc),uint8_t(v));
                continue;
            }
            return error.set(opcodeLine, "Unsupported control opcode", opcode);
        }
        if (scope == none) return error.set(opcodeLine, "Opcode outside header", opcode);
        if (scope==curves) {
            int64_t index=0; float point=0.0f;
            if (!strcmp(opcode,"curve_index") ? integer(value,0,255,index) :
                (opcode[0]=='v' && strlen(opcode)==4 && integer(opcode+1,0,127,index) && number(value,0.0f,1.0f,point))) continue;
            return error.set(opcodeLine,"Invalid core-profile curve",opcode);
        }
        Region& r = scope == globals ? global : scope == masters ? master : scope == groups ? group : region;
        int64_t i = 0; bool valid = true, adjusted=false; uint8_t controller=0;
        float normalized=0.0f;
        if (!strcmp(opcode,"sample")) { memcpy(r.sample,value,n + 1); }
        else if (!strcmp(opcode,"key")) {
            if (document && document->coreProfile && !strcmp(value,"-1")) r.optionalOnly=true;
            else { valid=note(value,r.root); r.lowKey=r.highKey=r.root; }
        }
        else if (!strcmp(opcode,"lokey") || !strcmp(opcode,"hikey")) {
            if(document && document->coreProfile && !strcmp(value,"-1")) r.optionalOnly=true;
            else valid=note(value,!strcmp(opcode,"lokey")?r.lowKey:r.highKey);
        }
        else if (!strcmp(opcode,"pitch_keycenter")) valid=note(value,r.root);
        else if (!strcmp(opcode,"lovel")) { valid=integer(value,0,127,i); r.lowVelocity=uint8_t(i); }
        else if (!strcmp(opcode,"hivel")) { valid=integer(value,0,127,i); r.highVelocity=uint8_t(i); }
        else if (!strcmp(opcode,"lorand")) {
            valid=compatibleNumber(value,0.0f,1.0f,r.selection.lowRandom,true,adjusted);
            normalized=r.selection.lowRandom;
        }
        else if (!strcmp(opcode,"hirand")) {
            valid=compatibleNumber(value,0.0f,1.0f,r.selection.highRandom,true,adjusted);
            normalized=r.selection.highRandom;
        }
        else if (!strcmp(opcode,"locc64")) { valid=integer(value,0,127,i); r.selection.lowCC64=uint8_t(i); }
        else if (!strcmp(opcode,"hicc64")) { valid=integer(value,0,127,i); r.selection.highCC64=uint8_t(i); }
        else if(ccOpcode(opcode,"locc",controller) || ccOpcode(opcode,"hicc",controller)) {
            valid=integer(value,0,127,i);
            if(!(r.coreAttenuation && controller==24 && opcode[0]=='h' && i==126)) {
                auto* slot=controllerSlot(r.selection.cc,controller); valid=valid && slot;
                if(slot) { if(opcode[0]=='l') slot->low=uint8_t(i);else slot->high=uint8_t(i); }
            }
        }
        else if(!strcmp(opcode,"sw_lokey")) valid=note(value,r.selection.swLow);
        else if(!strcmp(opcode,"sw_hikey")) valid=note(value,r.selection.swHigh);
        else if(!strcmp(opcode,"sw_last")) valid=note(value,r.selection.swLast);
        else if(!strcmp(opcode,"sw_down")) valid=note(value,r.selection.swDown);
        else if(!strcmp(opcode,"sw_up")) valid=note(value,r.selection.swUp);
        else if(!strcmp(opcode,"sw_default")) valid=note(value,r.selection.swDefault);
        else if(!strncmp(opcode,"xfin_lo",7) || !strncmp(opcode,"xfin_hi",7) ||
                !strncmp(opcode,"xfout_lo",8) || !strncmp(opcode,"xfout_hi",8)) {
            const bool out=opcode[2]=='o'; const unsigned prefix=out?8:7;
            const bool high=opcode[prefix-2]=='h'; const char* suffix=opcode+prefix;
            if(!strcmp(suffix,"key") || !strcmp(suffix,"vel")) {
                const bool key=!strcmp(suffix,"key"); uint8_t v=0;
                valid=key?note(value,v):integer(value,0,127,i); if(!key) v=uint8_t(i);
                r.selection.fades|=uint8_t(key?(out?2:1):(out?8:4));
                uint8_t& target=key?(out?(high?r.selection.outKeyHigh:r.selection.outKeyLow):(high?r.selection.inKeyHigh:r.selection.inKeyLow)):
                    (out?(high?r.selection.outVelHigh:r.selection.outVelLow):(high?r.selection.inVelHigh:r.selection.inVelLow));
                target=v;
            } else if(ccOpcode(suffix,"cc",controller)) {
                auto* f=controllerSlot(r.selection.ccFade,controller); valid=f && integer(value,0,127,i);
                if(f) {f->flags|=out?2:1; (out?(high?f->outHigh:f->outLow):(high?f->inHigh:f->inLow))=uint8_t(i);}
            } else valid=false;
        }
        else if(!strcmp(opcode,"xf_keycurve") || !strcmp(opcode,"xf_velcurve") || !strcmp(opcode,"xf_cccurve")) {
            const uint8_t bit=!strcmp(opcode,"xf_keycurve")?1:!strcmp(opcode,"xf_velcurve")?2:4;
            valid=!strcmp(value,"gain") || !strcmp(value,"power");
            if(!strcmp(value,"gain")) r.selection.power&=uint8_t(~bit); else r.selection.power|=bit;
        }
        else if (!strcmp(opcode,"seq_length")) { valid=integer(value,1,100,i); r.selection.length=uint8_t(i); }
        else if (!strcmp(opcode,"seq_position")) { valid=integer(value,1,100,i); r.selection.position=uint8_t(i); }
        else if (!strcmp(opcode,"group")) { valid=integer(value,0,65535,i); r.selection.group=uint16_t(i); }
        else if (!strcmp(opcode,"off_by")) { valid=integer(value,0,65535,i); r.selection.offBy=uint16_t(i); }
        else if (!strcmp(opcode,"off_mode")) {
            if (!strcmp(value,"normal")) r.selection.normalOff=true;
            else if (!strcmp(value,"fast")) r.selection.normalOff=false;
            else valid=false;
        }
        else if (!strcmp(opcode,"transpose")) { valid=integer(value,-127,127,i); r.transpose=int(i); }
        else if (!strcmp(opcode,"tune")) valid=number(value,-1200.0f,1200.0f,r.tune);
        else if (!strcmp(opcode,"volume")) valid=number(value,-144.0f,24.0f,r.volume);
        else if (!strcmp(opcode,"amplitude")) { valid=number(value,0.0f,100.0f,r.params.amplitude); r.params.amplitude*=0.01f; }
        else if (!strcmp(opcode,"pan")) { valid=number(value,-100.0f,100.0f,r.params.pan); r.params.pan*=0.01f; }
        else if (!strcmp(opcode,"pitch_keytrack")) { valid=integer(value,-1200,1200,i);r.pitchKeytrack=int(i); }
        else if (!strcmp(opcode,"amp_veltrack")) valid=number(value,0.0f,100.0f,r.params.velocityTrack);
        else if (document && !strcmp(opcode,"amp_veltrack_oncc99")) {
            valid=number(value,-100.0f,100.0f,r.params.velocityCC99); r.params.controllers|=4; document->owned|=4;
        }
        else if (document && !strcmp(opcode,"ampeg_release_oncc72")) {
            valid=number(value,0.0f,100.0f,r.params.releaseCC72); r.params.controllers|=8; document->owned|=8;
        }
        else if (document && !strcmp(opcode,"amplitude_oncc7")) {
            valid=number(value,0.0f,100.0f,r.params.amplitudeCC7); r.params.controllers|=1; document->owned|=1;
        }
        else if (document && !strcmp(opcode,"pan_oncc10")) {
            valid=number(value,0.0f,100.0f,r.params.panCC10); r.params.controllers|=2; document->owned|=2;
        }
        else if (document && (!strcmp(opcode,"amp_veltrack_curvecc99") || !strcmp(opcode,"amplitude_curvecc7") || !strcmp(opcode,"pan_curvecc10"))) {
            valid=integer(value,0,4,i);
            if(!strcmp(opcode,"amplitude_curvecc7")) { valid=valid && (i==0 || i==4); r.params.amplitudeCurve=uint8_t(i); }
            else if(!strcmp(opcode,"pan_curvecc10")) { valid=valid && (i==0 || i==1); r.params.panCurve=uint8_t(i); }
            else valid=valid && i==0;
        }
        else if (document && !strcmp(opcode,"off_time")) valid=number(value,0.0f,100.0f,r.params.offTime);
        else if (document && !strcmp(opcode,"note_polyphony")) { valid=integer(value,1,1,i); r.params.notePolyphonyOne=true; }
        // Deliberately reduced import. Optional layers are excluded before WAV
        // discovery, and all omissions are reported by the caller. Unknown
        // opcodes still fail, including inside an excluded region.
        else if (document && document->coreProfile && !strcmp(opcode,"trigger")) {
            valid=!strcmp(value,"attack") || !strcmp(value,"release") || !strcmp(value,"release_key");
            if(strcmp(value,"attack")) {r.excluded=true; document->reduced=true;}
        }
        else if(!strcmp(opcode,"trigger")) valid=!strcmp(value,"attack");
        else if (document && document->coreProfile &&
            (!strcmp(opcode,"volume_oncc24") || !strcmp(opcode,"volume_curvecc24") ||
             !strcmp(opcode,"sustain_cc") || !strcmp(opcode,"ampeg_dynamic") ||
             !strcmp(opcode,"ampeg_releasecc64") || !strcmp(opcode,"ampeg_release_curvecc64"))) {
            // These exact core-profile compatibility cases keep ordinary CC64.
            const int expected=!strcmp(opcode,"hicc24")?126:!strcmp(opcode,"volume_oncc24")?-48:
                !strcmp(opcode,"volume_curvecc24")?0:!strcmp(opcode,"sustain_cc")?90:
                !strcmp(opcode,"ampeg_dynamic")?1:!strcmp(opcode,"ampeg_releasecc64")?100:-1;
            valid=integer(value,-144,127,i) && (expected==-1 ? (i==11 || i==12) : i==expected);
            if(!strcmp(opcode,"volume_oncc24") || !strcmp(opcode,"volume_curvecc24")) {
                r.coreAttenuation=true;
                for(unsigned j=0;j<4;++j) if(r.selection.cc[j].number==24 && r.selection.cc[j].low==0 && r.selection.cc[j].high==126) {
                    for(unsigned k=j;k+1<4;++k) r.selection.cc[k]=r.selection.cc[k+1];
                    r.selection.cc[3]=Region::Selection::CC{};break;
                }
            }
            document->reduced=true;
        }
        else if (document && document->coreProfile &&
            (!strcmp(opcode,"group_volume") || !strcmp(opcode,"volume_oncc20") || !strcmp(opcode,"volume_oncc21") ||
             !strcmp(opcode,"volume_oncc22") || !strcmp(opcode,"volume_oncc23") ||
             !strcmp(opcode,"volume_curvecc20") || !strcmp(opcode,"volume_curvecc21") ||
             !strcmp(opcode,"volume_curvecc22") || !strcmp(opcode,"volume_curvecc23") ||
             !strcmp(opcode,"rt_decay") || !strcmp(opcode,"pitch_keytrack") || !strcmp(opcode,"polyphony") ||
             !strcmp(opcode,"on_locc64") || !strcmp(opcode,"on_hicc64"))) {
            valid=number(value,-144.0f,127.0f,normalized); r.optionalOnly=true;
            if(!strncmp(opcode,"volume_oncc",11) || !strncmp(opcode,"volume_curvecc",14)) r.excluded=true;
        }
        else if (!strcmp(opcode,"ampeg_attack")) {
            valid=compatibleNumber(value,0.0f,100.0f,r.params.attack,false,adjusted);
            normalized=r.params.attack;
        }
        else if (!strcmp(opcode,"ampeg_decay")) {
            valid=compatibleNumber(value,0.0f,100.0f,r.params.decay,false,adjusted);
            normalized=r.params.decay;
        }
        else if (!strcmp(opcode,"ampeg_release")) {
            valid=compatibleNumber(value,0.0f,100.0f,r.params.release,false,adjusted);
            normalized=r.params.release;
        }
        else if (!strcmp(opcode,"ampeg_sustain")) { valid=number(value,0.0f,100.0f,r.params.sustainLevel); r.params.sustainLevel *= 0.01f; }
        else if (!strcmp(opcode,"offset")) { valid=integer(value,0,UINT32_MAX,i); r.params.offset=uint32_t(i); }
        else if (!strcmp(opcode,"end")) { valid=integer(value,0,UINT32_MAX-1u,i);r.params.end=uint32_t(i); }
        else if (!strcmp(opcode,"loop_start")) { valid=integer(value,0,UINT32_MAX,i); r.loopStart=i; }
        else if (!strcmp(opcode,"loop_end")) { valid=integer(value,0,UINT32_MAX,i); r.loopEnd=i; }
        else if (!strcmp(opcode,"loop_mode")) {
            if (!strcmp(value,"no_loop")) r.loop=noLoop;
            else if (!strcmp(value,"one_shot")) r.loop=oneShot;
            else if (!strcmp(value,"loop_continuous")) r.loop=continuous;
            else if (!strcmp(value,"loop_sustain")) r.loop=sustain;
            else valid=false;
        } else return error.set(opcodeLine, "Unsupported SFZ opcode", opcode);
        if (!valid) return error.set(opcodeLine, "Invalid SFZ value", opcode);
        if (adjusted) adjustment(opcodeLine,opcode,value,normalized);
        // Defaults are propagated only before lower scopes start.
        if (scope == globals) master = group = global;
        else if (scope == masters) group = master;
    }
    return false;
}
} // namespace sfz
