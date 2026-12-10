#pragma once
#include "sfz_parser.h"
#include "sfz_mapping.h"

namespace sfz {
constexpr unsigned maxCandidates = 8192, maxCandidatesPerKey = 192, maxLayers = 8;
template<class Cell> struct Candidate {
    Cell mapping;
    Region::Selection selection;
};
template<class Source, class Cell>
bool compileFixed(const Region& r, const Source& source, uint16_t sourceId, uint16_t paramsId,
                  Cell& output, float rate, float maxSpeed, uint32_t& rejected,
                  Error& error, uint32_t line) {
    if (r.lowKey != r.highKey) return error.set(line,"Conditional SFZ requires fixed-key regions");
    if (!r.highVelocity) { output=Cell{}; return true; } // no playable Note On velocity
    Region fixed=r;
    fixed.tune += float(int(r.lowKey)-int(r.root))*float(r.pitchKeytrack);
    fixed.lowKey=fixed.highKey=fixed.root=0;
    fixed.lowVelocity=0; fixed.highVelocity=127;
    VelocityPlan one; one.count=1; // all velocities map to the only temporary cell
    Cell cell[1][1];
    if (!compile(fixed,source,sourceId,paramsId,one,cell,rate,maxSpeed,rejected,error,line)) return false;
    output=cell[0][0];
    return true;
}
// Core1 only. One random draw per Note On, shared by every candidate/layer.
inline float randomUnit(uint32_t& state) {
    if (!state) state=0x9e3779b9u;
    state ^= state << 13; state ^= state >> 17; state ^= state << 5;
    return float(state >> 8) * (1.0f / 16777216.0f);
}
// Per-region counters advance on every hit of that region's fixed key, even
// across velocity/CC changes. No other key advances them. Reset by preset load.
inline bool matches(Region::Selection& s, uint8_t velocity, uint8_t cc64, float random) {
    const unsigned position=s.step+1;
    s.step=uint8_t(position == s.length ? 0 : position);
    return velocity >= s.lowVelocity && velocity <= s.highVelocity &&
        cc64 >= s.lowCC64 && cc64 <= s.highCC64 && position == s.position &&
        random >= s.lowRandom && random < s.highRandom;
}
inline bool matchesSelection(Region::Selection& s,uint8_t velocity,const Document& state,float random) {
    if(!matches(s,velocity,state.get(64),random)) return false;
    for(const auto& cc:s.cc) if(cc.number!=255 && (state.get(cc.number)<cc.low || state.get(cc.number)>cc.high)) return false;
    if(s.swLast!=255 && (s.swRange>=state.switchCount || state.switches[s.swRange].last!=s.swLast)) return false;
    return (s.swDown==255 || state.down(s.swDown)) && (s.swUp==255 || !state.down(s.swUp));
}
// Core1 only. Static fades are prepared at onset, CC fades update existing
// stereo gains. Equal-power uses sqrtf here, never in the audio renderer.
inline float fadeIn(unsigned value,unsigned low,unsigned high) {
    if(value>=high) return 1.0f;
    if(value<=low) return 0.0f;
    return float(value-low)/float(high-low);
}
inline float fadeShape(float value,bool power) { return power?sqrtf(value):value; }
inline float staticFade(const Region::Selection& s,uint8_t note,uint8_t velocity) {
    float key=1.0f,vel=1.0f;
    if(s.fades&1) key*=fadeShape(fadeIn(note,s.inKeyLow,s.inKeyHigh),s.power&1);
    if(s.fades&2) key*=fadeShape(1.0f-fadeIn(note,s.outKeyLow,s.outKeyHigh),s.power&1);
    if(s.fades&4) vel*=fadeShape(fadeIn(velocity,s.inVelLow,s.inVelHigh),s.power&2);
    if(s.fades&8) vel*=fadeShape(1.0f-fadeIn(velocity,s.outVelLow,s.outVelHigh),s.power&2);
    return key*vel;
}
inline float controllerFade(const Region::Selection& s,const Document& state) {
    float gain=1.0f;
    for(const auto& f:s.ccFade) if(f.number!=255) {
        const unsigned value=state.get(f.number);
        if(f.flags&1) gain*=fadeShape(fadeIn(value,f.inLow,f.inHigh),s.power&4);
        if(f.flags&2) gain*=fadeShape(1.0f-fadeIn(value,f.outLow,f.outHigh),s.power&4);
    }
    return gain;
}
inline bool fadesOnCC(const Region::Selection& s,uint8_t number) {
    for(const auto& f:s.ccFade) if(f.number==number) return true;
    return false;
}
} // namespace sfz
