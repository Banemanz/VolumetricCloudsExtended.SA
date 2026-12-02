#pragma once
#include <cstddef>
#include <cstdint>

namespace vc::pass {
// GTA SA 1.0 US RenderEffects (gta-reversed / Plugin-SDK).
constexpr std::uint32_t Effects=0x53E170, CloudCall=0x53E1B4, NativeClouds=0x716380;
constexpr std::uint32_t Birds=0x712810, Skidmarks=0x720640, Ropes=0x556AE0, Glass=0x71CE20;

// x86 CALL rel32. Unsigned arithmetic also handles backwards calls and wrap.
inline bool calls(const unsigned char* code,std::uint32_t address,std::uint32_t target) {
    if(code[0]!=0xE8)return false;
    const auto rel=std::uint32_t(code[1]) | (std::uint32_t(code[2])<<8) |
        (std::uint32_t(code[3])<<16) | (std::uint32_t(code[4])<<24);
    return address+5+rel==target;
}

// Verify the original opening call sequence, not just a byte at a guessed
// address. Allow a short prologue; never search further into RenderEffects.
inline std::uint32_t earlyCall(const unsigned char* code,std::size_t size) {
    for(std::uint32_t i=0;i<=8 && i+20<=size;++i) {
        const auto address=Effects+i;
        if(calls(code+i,address,Birds) &&
           calls(code+i+5,address+5,Skidmarks) &&
           calls(code+i+10,address+10,Ropes) &&
           calls(code+i+15,address+15,Glass))
            return address;
    }
    return 0;
}
// Consume the early dispatch at the original call site. If the early hook
// never ran (e.g. another mod replaced it), the late site still renders once.
struct Dispatch {
    bool ranEarly=false;
    bool early(bool ownsLate) {return ranEarly=ownsLate;}
    bool late() {
        const bool draw=!ranEarly;
        ranEarly=false;
        return draw;
    }
};
}
