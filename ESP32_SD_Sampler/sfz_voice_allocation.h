#pragma once
#include <stdint.h>

#ifndef SFZ_MAX_SAME_NOTES
#define SFZ_MAX_SAME_NOTES 2
#endif
static_assert(SFZ_MAX_SAME_NOTES>=1 && SFZ_MAX_SAME_NOTES<=32,"SFZ same-note voice limit must be 1..32");

namespace sfz {
// Core1 only. Count every occupied slot, including sustain, ordinary releases,
// forced/choked releases and silent CC-fade layers. Plan before starting any
// sibling layers so this strike cannot evict itself. No allocation or PCM reads.
template<class Voice>
uint32_t sameNoteVictims(const Voice* voices,unsigned allocated,uint8_t note,
                         unsigned cap,unsigned incoming) {
    if(allocated>32 || incoming>cap) return 0;
    unsigned count=0;
    for(unsigned i=0;i<allocated;++i)
        if(voices[i].isActive() && voices[i].getMidiNote()==note) ++count;
    uint32_t mask=0;
    while(count+incoming>cap) {
        int victim=-1;unsigned bestPriority=0;uint32_t oldest=0;
        for(unsigned i=0;i<allocated;++i) {
            const auto& voice=voices[i];
            if((mask&(1u<<i)) || !voice.isActive() || voice.getMidiNote()!=note) continue;
            const unsigned priority=voice.isDying()?2:(!voice.isPressed()?1:0);
            const uint32_t age=voice.getPlayedFrames();
            if(victim<0 || priority>bestPriority || (priority==bestPriority && age>oldest)) {
                victim=int(i);bestPriority=priority;oldest=age;
            }
        }
        if(victim<0) break;
        mask|=1u<<unsigned(victim);--count;
    }
    return mask;
}
} // namespace sfz
