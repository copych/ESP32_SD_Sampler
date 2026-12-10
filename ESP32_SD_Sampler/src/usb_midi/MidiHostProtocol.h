#pragma once
#include <stdint.h>
#include <string.h>

namespace SamplerUsbHost {
enum eMessage : uint8_t { MESSAGE_NOTE_OFF, MESSAGE_NOTE_ON, MESSAGE_CC,
    MESSAGE_PITCH_BEND, MESSAGE_PROGRAM, MESSAGES_COUNT };
struct Message {
    eMessage type;
    uint8_t channel, a, b; // channel 1..16, matching the existing MIDI callbacks
};
inline bool decode(const uint8_t* p, Message& out, uint8_t receiveChannel) {
    if ((p[0]>>4)!=0) return false; // one MIDI 1.0 cable
    const unsigned kind=p[1]>>4;
    if ((p[0]&15)!=kind || p[2]>127 || (kind!=12 && p[3]>127)) return false;
    const uint8_t channel=(p[1]&15)+1;
    if (receiveChannel && channel!=receiveChannel) return false;
    eMessage type;
    switch (kind) {
        case 8: type=MESSAGE_NOTE_OFF; break;
        case 9: type=p[3] ? MESSAGE_NOTE_ON : MESSAGE_NOTE_OFF; break;
        case 11: type=MESSAGE_CC; break;
        case 12: type=MESSAGE_PROGRAM; break;
        case 14: type=MESSAGE_PITCH_BEND; break;
        default: return false;
    }
    out={type,channel,p[2],p[3]}; return true;
}
inline int pitchBend(const Message& message) { return (int(message.a)|(int(message.b)<<7))-8192; }

// One transfer is outstanding at a time; it is not resubmitted until this batch
// drains. No ring, allocation or musical handler in a completion callback.
class PacketBatch {
    uint8_t packets[64]={};
    uint8_t cursor=0, count=0;
public:
    bool empty() const { return cursor==count; }
    void clear() { cursor=count=0; }
    bool accept(const uint8_t* data, int length) {
        if (!empty() || length<0 || length>int(sizeof(packets)) || (length&3) || (!data && length)) return false;
        if (length) memcpy(packets,data,unsigned(length));
        cursor=0; count=uint8_t(length); return true;
    }
    bool next(Message& message, uint8_t receiveChannel, uint32_t& ignored) {
        while (cursor<count) {
            const uint8_t* p=packets+cursor; cursor+=4;
            if (decode(p,message,receiveChannel)) return true;
            ++ignored;
        }
        return false;
    }
};
}
