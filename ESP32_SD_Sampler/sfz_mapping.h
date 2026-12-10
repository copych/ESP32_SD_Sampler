#pragma once
#include "sfz_parser.h"
#include "pcm_stream.h"

namespace sfz {
struct VelocityPlan {
    bool boundary[129] = {};
    bool covered[128] = {};
    uint8_t column[128] = {};
    uint8_t count = 0;
    uint32_t regions = 0;
    void add(const Region& r) {
        ++regions;
        if (!r.highVelocity) return;
        boundary[r.lowVelocity ? r.lowVelocity : 1] = true;
        boundary[unsigned(r.highVelocity) + 1] = true;
        for(unsigned v=r.lowVelocity?r.lowVelocity:1;v<=r.highVelocity;++v) covered[v]=true;
    }
    bool finish(unsigned capacity, Error& error) {
        boundary[1] = boundary[128] = true;
        count = 0;
        for (unsigned v = 1; v < 128; ++v) {
            if (!covered[v]) { column[v]=UINT8_MAX; continue; }
            if (boundary[v] || v==1 || column[v-1]==UINT8_MAX) {
                if (count == capacity) return error.set(1, "Too many global velocity intervals");
                ++count;
            }
            column[v] = count - 1;
        }
        column[0] = column[1];
        return regions || error.set(1, "SFZ contains no regions");
    }
};

// Used only by the loader. Map stays the existing compact sample_t array.
template<class Source, class Cell, unsigned Keys, unsigned Layers>
bool compile(const Region& r, const Source& source, uint16_t sourceId, uint16_t paramsId,
             const VelocityPlan& velocities, Cell (&map)[Keys][Layers], float outputRate,
             float maxSpeed, uint32_t& rejectedKeys, Error& error, uint32_t line) {
    const unsigned frameBytes = unsigned(source.channels) * unsigned(source.bit_depth / 8);
    if (!frameBytes || !source.data_size || source.data_size % frameBytes)
        return error.set(line, "Invalid WAV frame size");
    uint32_t frames = source.data_size / frameBytes;
    if(r.params.end!=UINT32_MAX && r.params.end<frames) frames=r.params.end+1;
    if (r.params.offset >= frames) return error.set(line, "Sample offset exceeds PCM data");
    const bool looping = r.loop == continuous || r.loop == sustain || (r.loop == automatic && source.loop_points);
    uint32_t first = source.loop_points ? source.loop_first_smp : 0;
    uint64_t end = source.loop_points ? source.loop_last_smp : frames;
    if (r.loopStart >= 0) first = uint32_t(r.loopStart);
    if (r.loopEnd >= 0) end = uint64_t(r.loopEnd) + 1;
    if (looping && (first >= end || end > frames || r.params.offset >= end))
        return error.set(line, "Invalid SFZ loop interval/start offset");
    const float gain = powf(10.0f, r.volume * 0.05f);
    if (!r.highVelocity) return true;
    const unsigned low = velocities.column[r.lowVelocity ? r.lowVelocity : 1];
    const unsigned high = velocities.column[r.highVelocity];
    for (unsigned key = r.lowKey; key <= r.highKey; ++key) {
        const float semitones = float(int(key)-int(r.root))*float(r.pitchKeytrack)*0.01f + float(r.transpose) + r.tune*0.01f;
        const float speed = float(source.sample_rate) / outputRate * powf(2.0f, semitones / 12.0f);
        // Check overlap even where playback speed is unsupported: no hidden last-wins behavior.
        for (unsigned v = low; v <= high; ++v) {
            Cell& cell = map[key][v];
            if (cell.source != UINT16_MAX) return error.set(line, "Overlapping SFZ regions");
            cell.source = sourceId; cell.params = paramsId;
            cell.speed = speed; cell.amp = gain;
            cell.native_freq = true;
            cell.loop_mode = looping ? (r.loop == sustain ? LOOP_SUSTAIN : LOOP_FORWARD) : LOOP_NONE;
            cell.loop_first_smp = first; cell.loop_last_smp = uint32_t(end);
        }
        if (!isfinite(speed) || speed < 0.001f || speed > maxSpeed) ++rejectedKeys;
    }
    return true;
}
} // namespace sfz
