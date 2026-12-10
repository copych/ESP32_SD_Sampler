#pragma once
#include <stddef.h>
#include <stdint.h>

// Adapted from ESP32 Audio Sugar's MidiHostDescriptors.h (2026-12-08).
namespace SamplerUsbHost {
struct InputEndpoint { uint8_t interfaceNumber=0, address=0; uint16_t packetSize=0; };
constexpr bool findInput(const uint8_t* bytes, size_t length, InputEndpoint& out) {
    if (!bytes || length<9 || bytes[0]!=9 || bytes[1]!=2) return false;
    const unsigned total=unsigned(bytes[2])|(unsigned(bytes[3])<<8);
    if (total<9 || total>length) return false;
    bool streaming=false, midi1=false;
    uint8_t interfaceNumber=0;
    InputEndpoint found{};
    for (unsigned offset=9; offset<total;) {
        if (total-offset<2) return false;
        const uint8_t* d=bytes+offset;
        if (d[0]<2 || d[0]>total-offset) return false;
        if (d[1]==4) {
            if (d[0]<9) return false;
            streaming=d[3]==0 && d[5]==1 && d[6]==3 && d[7]==0;
            interfaceNumber=d[2]; midi1=false;
        } else if (streaming && d[1]==0x24 && d[0]>=7 && d[2]==1) {
            midi1=d[3]==0 && d[4]==1;
        } else if (streaming && midi1 && d[1]==5) {
            if (d[0]<7) return false;
            const unsigned size=unsigned(d[4])|(unsigned(d[5])<<8);
            if (!found.address && (d[2]&0x80) && (d[2]&15) &&
                (d[3]&3)==2 && size>=4 && size<=64 && !(size&3))
                found={interfaceNumber,d[2],uint16_t(size)};
        }
        offset+=d[0];
    }
    out=found;
    return found.address!=0;
}
}
