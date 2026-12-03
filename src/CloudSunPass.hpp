#pragma once
#include <cstddef>
#include <cstdint>

namespace vc::sun {
// Verified against the US 1.0 disassembly. The corona loop uses EDI pointing
// at the current entry's attached entity; ID is at EDI-0x2C, EBX is zero.
// We intentionally do not depend on the corona array's base or capacity.
constexpr std::uint32_t CoronaCall=0x53E18E, NativeCoronas=0x6FAEC0;
constexpr std::uint32_t FilterSite=0x6FAF50, AcceptSite=0x6FAF59, SkipSite=0x6FB605;
constexpr std::uint32_t SpriteFlush=0x70CF20;
constexpr std::uint32_t SpriteCount=0xC6A158, SpriteSwitchZTest=0xC6A15C;
enum class Phase : std::uint8_t { All=0, Solar=1, Other=2 };

template<std::size_t N>
inline bool matches(const unsigned char* code,const unsigned char (&signature)[N]) {
    for(std::size_t i=0;i<N;++i)if(code[i]!=signature[i])return false;
    return true;
}
constexpr unsigned char EntryBytes[]={0x81,0xEC,0xB8,0,0,0,0xA1,0x3C,0x70,0xC1,0};
constexpr unsigned char FilterBytes[]={0x39,0x5F,0xD4,0x0F,0x84,0xAC,0x06,0,0};
constexpr unsigned char AcceptBytes[]={0x38,0x5F,0xF8,0x77,0x09,0x38,0x5F,0xF7};
constexpr unsigned char SkipBytes[]={0x8B,0x44,0x24,0x58,0x83,0xC7,0x3C};
constexpr unsigned char FlushBytes[]={0xA1,0x58,0xA1,0xC6,0,0x85,0xC0,0x0F,0x8E,0x80,0,0,0,
    0x8B,0x0D,0x5C,0xA1,0xC6,0};

constexpr bool admits(std::uint32_t id,Phase pass) {
    return id!=0 && (pass==Phase::All || (pass==Phase::Solar ? id<=2 : id>2));
}

#if defined(_MSC_VER) && defined(_M_IX86)
// Only modified while executing the native renderer on the game's render
// thread. Calls from other game paths keep the unfiltered original behaviour.
static volatile std::uint8_t filterPhase=0;
static volatile std::uintptr_t resumeAccept=AcceptSite,resumeSkip=SkipSite;
struct PhaseScope {
    std::uint8_t previous=filterPhase;
    explicit PhaseScope(Phase phase) {filterPhase=static_cast<std::uint8_t>(phase);}
    ~PhaseScope(){filterPhase=previous;}
};

// Replace exactly the original CMP/JZ, without clobbering any register or
// moving corona records. On either exit restore flags from the original CMP;
// the skip target overwrites flags before its next conditional branch.
__declspec(naked) static void Filter() {
    __asm {
        cmp [edi-2Ch], ebx
        jz vc_sun_skip_record
        cmp byte ptr [filterPhase], 0
        je vc_sun_accept_record
        cmp dword ptr [edi-2Ch], 2
        ja vc_sun_other_record
        cmp byte ptr [filterPhase], 2
        je vc_sun_skip_record
        jmp vc_sun_accept_record
    vc_sun_other_record:
        cmp byte ptr [filterPhase], 1
        je vc_sun_skip_record
    vc_sun_accept_record:
        cmp [edi-2Ch], ebx
        jmp dword ptr [resumeAccept]
    vc_sun_skip_record:
        cmp [edi-2Ch], ebx
        jmp dword ptr [resumeSkip]
    }
}
#endif
}
