#include "final_stand_open_admission.h"

#include <limits.h>
#include <stddef.h>
#include <string.h>
#include <windows.h>

#include "../../hero_selection/roster/final_stand_roster.h"
#include "../../runtime/final_stand_host.h"
#include "../../../../adapters/dow2/network/open_party_sync.h"
#include "../../../../adapters/dow2/runtime/game_image/native_memory_guard.h"
#include "../../../../adapters/dow2/ui/hero_selection/roster/native_hero_roster.h"
#include "../../../../adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"
#include "../../../../adapters/dow2/ui/lobby/start/local_match_map_selection.h"
#include "../../../../core/match/match_runtime.h"
#include "../../../../core/model/heroes/blueprint_identity.h"
#include "../../../../core/version/product_version.h"
#include "../../../../ui/lobby/lobby_mode_selection.h"

namespace lss::final_stand {
namespace {

using namespace dow2::native_memory;

constexpr unsigned kExpectedImageBase = 0x00400000u;
constexpr unsigned kStubPageSize = 8192u;
constexpr unsigned kAllocWindow = 0x70000000u;
constexpr unsigned kLowestAllocAddr = 0x00010000u;
constexpr unsigned kMaxStubLen = 64u;
constexpr unsigned kUnsetUid = 0xFFFFFFFFu;

// 1. Host Registration (0x004486EE)
constexpr unsigned kHostRegSiteVa = 0x004486EEu;
constexpr unsigned kHostRegResumeVa = 0x004486F3u;
constexpr unsigned char kHostRegOriginal[5] = {0xB8u, 0x4Cu, 0xE7u, 0xF0u, 0x00u};
constexpr unsigned kNetworkManagerPtrRva = 0x00F35030u;
constexpr unsigned kStringIdCounterRva = 0x00F3503Cu;
constexpr unsigned kStoreOffset = 0xB10u;
constexpr unsigned kStoreVtableRva = 0x00CA9A68u;
constexpr unsigned kEngineHostAsyncVtableRva = 0x00CAF9B0u;
constexpr unsigned kStoreBaseOff = 0x04u;
constexpr unsigned kStoreCountOff = 0x0Cu;
constexpr unsigned kStoreRecStride = 24u;
constexpr unsigned kStoreInsertRva = 0x00158E00u;
constexpr unsigned char kStoreInsertHead[16] = {
    0x83u, 0xECu, 0x1Cu, 0x56u, 0x8Bu, 0xF0u, 0x85u, 0xF6u,
    0x75u, 0x25u, 0x6Au, 0x42u, 0x68u, 0xE8u, 0x99u, 0x0Au
};
constexpr unsigned kMatchInternalOff = 0x1908u;
constexpr unsigned kMatchInternalVtableRva = 0x00CAF9DCu;
constexpr unsigned kMatchInternalUidLoOff = 0x08u;
constexpr unsigned kMatchInternalUidHiOff = 0x0Cu;
constexpr unsigned kRosterBeginOff = 0x40u;
constexpr unsigned kRosterCountOff = dow2::kPartyRosterCountOffset;
constexpr unsigned kRosterUidLoOff = 0x130u;
constexpr unsigned kRosterUidHiOff = 0x134u;
constexpr char kHostAsyncKey[] = "HostAsync";

// 2. Start Eligibility (0x0044874D)
constexpr unsigned kEligibilitySiteVa = 0x0044874Du;
constexpr unsigned kEligibilityTakenVa = 0x00448761u;
constexpr unsigned kEligibilityFallthruVa = 0x00448753u;
constexpr unsigned char kEligibilityOriginal[6] = {0x83u, 0x7Du, 0xE4u, 0x01u, 0x77u, 0x0Eu};

// 3. Player Validation (0x00449544)
constexpr unsigned kPlayerValSiteVa = 0x00449544u;
constexpr unsigned kPlayerValResumeVa = 0x00449549u;
constexpr unsigned char kPlayerValOriginal[5] = {0xB8u, 0xCFu, 0x73u, 0xEFu, 0x00u};
constexpr unsigned kArbiterVtableRva = 0x00C8F878u;
constexpr unsigned kArbiterModeOff = 0x54u;
constexpr unsigned kArbiterVecBeginOff = 0x5Cu;
constexpr unsigned kArbiterVecEndOff = 0x60u;
constexpr unsigned kArbiterVecCapOff = 0x64u;
constexpr unsigned kStlAllocateIatRva = 0x00B87F3Cu;

// 4. Start Slots Fixup (0x004461FF)
constexpr unsigned kStartSlotsSiteVa = 0x004461FFu;
constexpr unsigned kStartSlotsResumeVa = 0x00446204u;
constexpr unsigned char kStartSlotsOriginal[5] = {0x8Bu, 0xFEu, 0x89u, 0x75u, 0xECu};
constexpr unsigned kBuilderTableBeginOff = 0x1E8u;
constexpr unsigned kBuilderTableCountOff = 0x1E0u;
constexpr unsigned kBuilderRowStride = 0xC8u;
constexpr unsigned kBuilderRowKindOff = 0x00u;
constexpr unsigned kBuilderRowUidLoOff = 0x08u;
constexpr unsigned kBuilderRowUidHiOff = 0x0Cu;
constexpr unsigned kBuilderRowTeamOff = 0x68u;
constexpr unsigned kBuilderRowRaceKeyOff = 0x70u;

// 5. Solo / Equal-Team Validate Bypass (0x0041A73B)
constexpr unsigned kSoloValSiteVa = 0x0041A73Bu;
constexpr unsigned kSoloValResumeVa = 0x0041A746u;
constexpr unsigned kSoloValFailVa = 0x0041A75Eu;
constexpr unsigned char kSoloValOriginal[11] = {
    0x83u, 0x7Du, 0xDCu, 0x02u, 0x7Cu, 0x1Du, 0x83u, 0xF9u, 0x02u, 0x7Cu, 0x18u
};

// 6. HostRace Race Publish Before (0x0044680C) & Restore (0x00446879)
constexpr unsigned kHostRaceBeforeSiteVa = 0x0044680Cu;
constexpr unsigned kHostRaceBeforeResumeVa = 0x00446813u;
constexpr unsigned char kHostRaceBeforeOriginal[7] = {0x81u, 0x7Bu, 0x70u, 0xFFu, 0x00u, 0x00u, 0x00u};
constexpr unsigned kHostRaceRestoreSiteVa = 0x00446879u;
constexpr unsigned kHostRaceRestoreResumeVa = 0x00446880u;
constexpr unsigned char kHostRaceRestoreOriginal[7] = {0xC6u, 0x86u, 0xA0u, 0x00u, 0x00u, 0x00u, 0x01u};
constexpr unsigned kHostRaceSelManagerRva = 0x00F3567Cu;
constexpr unsigned kHostRaceRaceFromRowRva = 0x003DDD10u;

// 7. MATY Removal (0x0045BA6F)
constexpr unsigned kMatySiteVa = 0x0045BA6Fu;
constexpr unsigned kMatyResumeVa = 0x0045BA74u;
constexpr unsigned kMatyTargetRva = 0x0001B9DCu;
constexpr unsigned char kMatyOriginal[5] = {0xE8u, 0x68u, 0xFFu, 0xFBu, 0xFFu};
constexpr unsigned kGiOptionVecOff = 0xD60u;
constexpr unsigned kMatyTag = 0x4D415459u;

// 8. SyncGameInfo (0x0041B39A)
constexpr unsigned kSyncGiSiteVa = 0x0041B39Au;
constexpr unsigned kSyncGiResumeVa = 0x0041B39Fu;
constexpr unsigned char kSyncGiOriginal[5] = {0xB8u, 0x7Eu, 0xEBu, 0xF0u, 0x00u};
constexpr unsigned kCopyNarrowNameRva = 0x00010078u;
constexpr unsigned char kCopyNarrowHead[6] = {0x8Bu, 0xC1u, 0x56u, 0x8Du, 0x70u, 0x01u};
constexpr unsigned kCopyWideNameRva = 0x00019E80u;
constexpr unsigned char kCopyWideHead[6] = {0x56u, 0xFFu, 0x15u, 0x74u, 0x7Fu, 0xF8u};
constexpr unsigned kGiSlotsPtrOff = 0x810u;
constexpr unsigned kGiSlotsCountOff = 0x814u;
constexpr unsigned kGiSlotStride = 0xA8u;
constexpr unsigned kGiSlotWideNameOff = 0x04u;
constexpr unsigned kGiSlotRaceNameOff = 0x10u;
constexpr unsigned kGiSlotRaceIdOff = 0x28u;
constexpr unsigned kFindRaceRva = 0x003A0210u;
constexpr unsigned char kFindRaceBodyHead[9] = {
    0x55u, 0x8Bu, 0x6Cu, 0x24u, 0x0Cu, 0x56u, 0x57u, 0x6Au, 0x04u
};

// 9. LastStandManager::GetSelectedMapName fallback (0x007A6030..0x007A604B)
// Vanilla DOW2.exe returns nullptr for Final Stand extra map indices >= 2,
// crashing LastStandManager::Activate (0x00471FF7 -> 0x0041167F) when
// re-entering Play from Main Menu after an extra FS arena.
// Patch 0x007A603D (`xor eax, eax`) -> `jmp short 0x007A6046` (L"Survive01").
constexpr unsigned kMapNameLookupVa = 0x007A6030u;
constexpr unsigned kMapNameNullBranchVa = 0x007A603Du;
constexpr unsigned char kMapNameLookupOriginal[28] = {
    0x8Bu, 0x40u, 0x58u,
    0x83u, 0xE8u, 0x00u,
    0x74u, 0x0Eu,
    0x83u, 0xE8u, 0x01u,
    0x74u, 0x03u,
    0x33u, 0xC0u,
    0xC3u,
    0xB8u, 0xB4u, 0xAAu, 0x0Cu, 0x01u, 0xC3u,
    0xB8u, 0xC8u, 0xAAu, 0x0Cu, 0x01u, 0xC3u
};
constexpr unsigned char kMapNameFallbackPatch[2] = {0xEBu, 0x07u};

// WorldwidePartyService::SetMapName
constexpr unsigned kPartyServiceVtableRva = dow2::kPartyServiceVtableRva;
constexpr unsigned kPartyServiceSetterSlotOff = 0x48u;
constexpr unsigned kSetMapNameRva = 0x0017AC90u;
constexpr unsigned kRosterStateOff = 0x78u;
constexpr unsigned kRosterStateLive = 3u;
constexpr unsigned kRosterLinkOff = 0x24u;
constexpr unsigned kRosterLinkFlagOff = 0x22u;
constexpr unsigned kRecordWideDataOff = 0x1B4u;
constexpr unsigned kRecordWideCapOff = 0x1B8u;
constexpr unsigned kRecordWideCountOff = 0x1BCu;

struct alignas(16) HostAsyncObject {
    const void* const* vtable;
    const char* text;
    unsigned capacity;
    unsigned length;
    unsigned storeBackref;
    unsigned stringId;
    unsigned hidden;
    unsigned char pad1C[0x0Cu];
    unsigned joinLo;
    unsigned joinHi;
    unsigned char pad30[0x8Cu];
    unsigned bc;
    unsigned char padC0[0x50u];
    unsigned char uidByte;
    unsigned char pad111[0x07u];
    unsigned hostLo;
    unsigned hostHi;
};
static_assert(offsetof(HostAsyncObject, vtable) == 0x00u);
static_assert(offsetof(HostAsyncObject, text) == 0x04u);
static_assert(offsetof(HostAsyncObject, capacity) == 0x08u);
static_assert(offsetof(HostAsyncObject, length) == 0x0Cu);
static_assert(offsetof(HostAsyncObject, storeBackref) == 0x10u);
static_assert(offsetof(HostAsyncObject, stringId) == 0x14u);
static_assert(offsetof(HostAsyncObject, hidden) == 0x18u);
static_assert(offsetof(HostAsyncObject, joinLo) == 0x28u);
static_assert(offsetof(HostAsyncObject, joinHi) == 0x2Cu);
static_assert(offsetof(HostAsyncObject, bc) == 0xBCu);
static_assert(offsetof(HostAsyncObject, uidByte) == 0x110u);
static_assert(offsetof(HostAsyncObject, hostLo) == 0x118u);
static_assert(offsetof(HostAsyncObject, hostHi) == 0x11Cu);

void* __fastcall HostAsyncDeletingDtor(void* self, void*, unsigned) { return self; }
void TryMaskNativeHostAsyncSuccessor(void* self);
int __fastcall HostAsyncAlive(void* self, void*) {
    TryMaskNativeHostAsyncSuccessor(self);
    return 1;
}
int __fastcall HostAsyncNoop(void*, void*) { return 0; }

const void* const kHostAsyncVtable[16] = {
    reinterpret_cast<const void*>(&HostAsyncDeletingDtor),
    reinterpret_cast<const void*>(&HostAsyncAlive),
    reinterpret_cast<const void*>(&HostAsyncNoop),
    reinterpret_cast<const void*>(&HostAsyncNoop),
    reinterpret_cast<const void*>(&HostAsyncNoop),
    reinterpret_cast<const void*>(&HostAsyncNoop),
    reinterpret_cast<const void*>(&HostAsyncNoop),
    reinterpret_cast<const void*>(&HostAsyncNoop),
    reinterpret_cast<const void*>(&HostAsyncNoop),
    reinterpret_cast<const void*>(&HostAsyncNoop),
    reinterpret_cast<const void*>(&HostAsyncNoop),
    reinterpret_cast<const void*>(&HostAsyncNoop),
    reinterpret_cast<const void*>(&HostAsyncNoop),
    reinterpret_cast<const void*>(&HostAsyncNoop),
    reinterpret_cast<const void*>(&HostAsyncNoop),
    reinterpret_cast<const void*>(&HostAsyncNoop),
};

__attribute__((noinline)) unsigned CallNativeStoreInsert(unsigned objVa, unsigned storeVa,
                                                         unsigned keyVa, unsigned insertFn) {
    unsigned result = 0u;
    __asm__ __volatile__(
        "movl %4, %%ecx\n\t"
        "pushl %%ebp\n\t"
        "pushl %%ebx\n\t"
        "pushl %%esi\n\t"
        "pushl %%edi\n\t"
        "pushl $0\n\t"
        "call *%%ecx\n\t"
        "popl %%edi\n\t"
        "popl %%esi\n\t"
        "popl %%ebx\n\t"
        "popl %%ebp\n\t"
        : "=a"(result)
        : "a"(objVa), "D"(storeVa), "d"(keyVa), "m"(insertFn)
        : "ecx", "esi", "ebx", "ebp", "memory", "cc");
    return result;
}

struct ValidatedUidPair {
    unsigned lo;
    unsigned hi;
};

using StlAllocFn = void* (__stdcall *)(unsigned);

SRWLOCK g_admLock = SRWLOCK_INIT;
bool g_installed = false;
unsigned g_imageBase = 0u;
unsigned char* g_stubPage = nullptr;
bool g_armed = false;
FinalStandOpenAdmissionContext g_ctx = {};

HostAsyncObject* g_hostAsyncObj = nullptr;
bool g_hostAsyncPlaced = false;
unsigned g_hostAsyncManager = 0u;
unsigned g_hostAsyncKey = 0u;
unsigned g_hostAsyncUidLo = 0u;
unsigned g_hostAsyncUidHi = 0u;

ValidatedUidPair* g_validatedBlock = nullptr;
unsigned g_lastPlacedArbiter = 0u;
unsigned g_lastPlacedBlock = 0u;

bool g_hostRaceSwapped = false;
unsigned g_hostRaceSwappedRow = 0u;
unsigned g_hostRaceSavedKey = 0u;

void* AllocHostAsyncPage() {
    static constexpr unsigned kCandidates[] = {
        0x70000000u, 0x60000000u, 0x50000000u, 0x40000000u,
        0x30000000u, 0x20000000u, 0x18000000u,
    };
    for (unsigned candidate : kCandidates) {
        void* p = VirtualAlloc(reinterpret_cast<void*>(candidate), 0x1000u,
                               MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (p) return p;
    }
    return VirtualAlloc(nullptr, 0x1000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
}

bool FindLivePartyRecord(unsigned imageBase, unsigned ps, unsigned* recOut,
                         unsigned* partyUidLoOut, unsigned* partyUidHiOut) {
    if (recOut) *recOut = 0u;
    if (partyUidLoOut) *partyUidLoOut = 0u;
    if (partyUidHiOut) *partyUidHiOut = 0u;
    unsigned psVt = 0u, partyCount = 0u, partyArr = 0u;
    if (!imageBase || !ps ||
        !ReadU32(ps, &psVt) || psVt != imageBase + kPartyServiceVtableRva ||
        !ReadU32(ps + kRosterCountOff, &partyCount) || partyCount < 1u || partyCount > 32u ||
        !ReadU32(ps + kRosterBeginOff, &partyArr) || !partyArr) {
        return false;
    }
    unsigned selLo = 0u, selHi = 0u;
    const bool hasSelected =
        ReadU32(imageBase + dow2::kPartySelectedUidLoRva, &selLo) &&
        ReadU32(imageBase + dow2::kPartySelectedUidHiRva, &selHi) &&
        (selLo != 0u || selHi != 0u);

    unsigned chosenRec = 0u, chosenLo = 0u, chosenHi = 0u;
    for (unsigned i = 0u; i < partyCount; ++i) {
        const unsigned entryOffset = i * dow2::kPartyEntryStride;
        if (partyArr > 0xFFFFFFFFu - entryOffset - sizeof(unsigned)) break;
        unsigned rec = 0u, state = 0u, link = 0u, lo = 0u, hi = 0u;
        unsigned char linkFlag = 0u;
        if (!ReadU32(partyArr + entryOffset, &rec) || !rec ||
            !RangeReadable(rec, kRecordWideCountOff + sizeof(unsigned)) ||
            !ReadU32(rec + kRosterStateOff, &state) || state != kRosterStateLive ||
            !ReadU32(rec + kRosterLinkOff, &link) || !link ||
            !ReadU8(link + kRosterLinkFlagOff, &linkFlag) || linkFlag == 0u ||
            !ReadU32(rec + kRosterUidLoOff, &lo) ||
            !ReadU32(rec + kRosterUidHiOff, &hi)) {
            continue;
        }
        if ((lo == 0u && hi == 0u) || (lo == kUnsetUid && hi == kUnsetUid)) continue;
        const bool selectedMatch = hasSelected && lo == selLo && hi == selHi;
        if (!chosenRec || selectedMatch) {
            chosenRec = rec;
            chosenLo = lo;
            chosenHi = hi;
            if (selectedMatch) break;
        }
    }
    if (!chosenRec) return false;
    if (recOut) *recOut = chosenRec;
    if (partyUidLoOut) *partyUidLoOut = chosenLo;
    if (partyUidHiOut) *partyUidHiOut = chosenHi;
    return true;
}

void TryMaskNativeHostAsyncSuccessor(void* self) {
    if (!self) return;
    const unsigned image = g_imageBase;
    const unsigned selfVa = reinterpret_cast<unsigned>(self);
    if (!image || selfVa > 0xFFFFFFFFu - sizeof(HostAsyncObject)) return;
    auto* own = static_cast<HostAsyncObject*>(self);
    if (own->vtable != kHostAsyncVtable || own->text != kHostAsyncKey ||
        own->length != 9u || own->hidden != 0u || !own->storeBackref) {
        return;
    }
    const unsigned store = own->storeBackref;
    unsigned storeVt = 0u, count = 0u, base = 0u;
    if (!ReadU32(store, &storeVt) || storeVt != image + kStoreVtableRva ||
        !ReadU32(store + kStoreCountOff, &count) || count == 0u || count > 0x1000u ||
        !ReadU32(store + kStoreBaseOff, &base) || !base ||
        base > 0xFFFFFFFFu - count * kStoreRecStride) {
        return;
    }
    unsigned ownerIndex = 0xFFFFFFFFu;
    bool duplicateOwner = false;
    for (unsigned i = 0u; i < count; ++i) {
        const unsigned rec = base + i * kStoreRecStride;
        unsigned recObj = 0u, recKey = 0u;
        if (!ReadU32(rec, &recObj) || !ReadU32(rec + 0x10u, &recKey)) return;
        if (recObj == selfVa && recKey == own->stringId) {
            if (ownerIndex != 0xFFFFFFFFu) {
                duplicateOwner = true;
                break;
            }
            ownerIndex = i;
        }
    }
    if (duplicateOwner || ownerIndex == 0xFFFFFFFFu) return;
    for (unsigned j = ownerIndex + 1u; j < count; ++j) {
        const unsigned rec = base + j * kStoreRecStride;
        unsigned recObj = 0u, recKey = 0u;
        if (!ReadU32(rec, &recObj) || !ReadU32(rec + 0x10u, &recKey)) return;
        if (!recObj || recObj > 0xFFFFFFFFu - 0x19u) continue;
        unsigned nativeVt = 0u, namePtr = 0u, nameCap = 0u, nameLen = 0u, nativeStore = 0u, nativeId = 0u;
        unsigned char hidden = 0u;
        if (!ReadU32(recObj, &nativeVt)) return;
        if (nativeVt != image + kEngineHostAsyncVtableRva) continue;
        if (!ReadU32(recObj + 0x04u, &namePtr) ||
            !ReadU32(recObj + 0x08u, &nameCap) ||
            !ReadU32(recObj + 0x0Cu, &nameLen) ||
            !ReadU32(recObj + 0x10u, &nativeStore) ||
            !ReadU32(recObj + 0x14u, &nativeId) ||
            !ReadU8(recObj + 0x18u, &hidden)) {
            return;
        }
        if (nameLen != 9u || nameCap < 10u || nativeStore != store ||
            nativeId != recKey || hidden != 0u ||
            !namePtr || !RangeReadable(namePtr, 10u) ||
            memcmp(reinterpret_cast<const void*>(namePtr), kHostAsyncKey, 10u) != 0) {
            continue;
        }
        own->hidden = 1u;
        return;
    }
}

bool FitsRel32(unsigned fromNext, unsigned to) {
    const long long diff = static_cast<long long>(to) - static_cast<long long>(fromNext);
    return diff >= static_cast<long long>(INT_MIN) && diff <= static_cast<long long>(INT_MAX);
}

void WriteU32At(unsigned char* p, unsigned v) {
    memcpy(p, &v, sizeof(v));
}

void WriteRel32At(unsigned char* p, unsigned fromNext, unsigned to) {
    const int rel = static_cast<int>(static_cast<long long>(to) - static_cast<long long>(fromNext));
    memcpy(p, &rel, sizeof(rel));
}

unsigned char* AllocateStubPage(unsigned anchor) {
    const unsigned minAddr = anchor > kAllocWindow ? (anchor - kAllocWindow) : kLowestAllocAddr;
    const unsigned maxAddr = anchor < (0xFFFFFFFFu - kAllocWindow) ? (anchor + kAllocWindow) : 0xFFFF0000u;
    const unsigned start = minAddr < kLowestAllocAddr ? kLowestAllocAddr : minAddr;
    unsigned cursor = start;
    while (cursor < maxAddr) {
        MEMORY_BASIC_INFORMATION mbi = {};
        if (!VirtualQuery(reinterpret_cast<const void*>(cursor), &mbi, sizeof(mbi))) break;
        const unsigned baseAddr = reinterpret_cast<unsigned>(mbi.BaseAddress);
        const unsigned regionEnd = (baseAddr <= 0xFFFFFFFFu - static_cast<unsigned>(mbi.RegionSize))
            ? (baseAddr + static_cast<unsigned>(mbi.RegionSize))
            : 0xFFFFFFFFu;
        if (mbi.State == MEM_FREE && mbi.RegionSize >= kStubPageSize) {
            const unsigned aligned = (baseAddr + 0xFFFFu) & ~0xFFFFu;
            if (aligned >= start && aligned <= maxAddr - kStubPageSize &&
                aligned + kStubPageSize <= regionEnd &&
                FitsRel32(kHostRegResumeVa, aligned) &&
                FitsRel32(kMatyResumeVa, aligned + 0x1800u)) {
                void* p = VirtualAlloc(reinterpret_cast<void*>(aligned), kStubPageSize,
                                       MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
                if (p) {
                    memset(p, 0, kStubPageSize);
                    return static_cast<unsigned char*>(p);
                }
            }
        }
        if (regionEnd <= cursor) break;
        cursor = regionEnd;
    }
    return nullptr;
}

template <unsigned N>
bool SiteMatches(unsigned va, const unsigned char (&want)[N]) {
    return PageExecutableInImage(va, g_imageBase) && RangeReadable(va, N) &&
        memcmp(reinterpret_cast<const void*>(va), want, N) == 0;
}

bool PatchJmpSite(unsigned siteVa, unsigned stealLen, unsigned stubVa) {
    if (stealLen < 5u || stealLen > 16u) return false;
    unsigned char patch[16];
    memset(patch, 0x90, stealLen);
    patch[0] = 0xE9u;
    WriteRel32At(patch + 1u, siteVa + 5u, stubVa);
    DWORD old = 0u, ignored = 0u;
    void* site = reinterpret_cast<void*>(siteVa);
    if (!VirtualProtect(site, stealLen, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(site, patch, stealLen);
    FlushInstructionCache(GetCurrentProcess(), site, stealLen);
    VirtualProtect(site, stealLen, old, &ignored);
    return true;
}

bool PatchRawBytes(unsigned siteVa, const unsigned char* bytes, unsigned len) {
    if (!bytes || !len) return false;
    DWORD old = 0u, ignored = 0u;
    void* site = reinterpret_cast<void*>(siteVa);
    if (!VirtualProtect(site, len, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(site, bytes, len);
    FlushInstructionCache(GetCurrentProcess(), site, len);
    VirtualProtect(site, len, old, &ignored);
    return true;
}

unsigned BuildStandardStub(unsigned char* buf, unsigned stubVa, unsigned handlerVa,
                           const unsigned char* replay, unsigned replayLen, unsigned resumeVa,
                           bool replayIsCall = false, unsigned callTargetVa = 0u) {
    unsigned off = 0u;
    buf[off++] = 0x9Cu; // pushfd
    buf[off++] = 0x60u; // pushad
    buf[off++] = 0x54u; // push esp
    buf[off++] = 0xB8u; // mov eax, handler
    WriteU32At(buf + off, handlerVa);
    off += 4u;
    buf[off++] = 0xFFu; // call eax
    buf[off++] = 0xD0u;
    buf[off++] = 0x83u; // add esp, 4
    buf[off++] = 0xC4u;
    buf[off++] = 0x04u;
    buf[off++] = 0x61u; // popad
    buf[off++] = 0x9Du; // popfd
    if (replayIsCall) {
        buf[off++] = 0xE8u;
        WriteRel32At(buf + off, stubVa + off + 4u, callTargetVa);
        off += 4u;
    } else if (replay && replayLen) {
        memcpy(buf + off, replay, replayLen);
        off += replayLen;
    }
    buf[off++] = 0xE9u;
    WriteRel32At(buf + off, stubVa + off + 4u, resumeVa);
    off += 4u;
    return off;
}

// 1. Host Registration Handler
void __attribute__((force_align_arg_pointer)) __cdecl OnHostRegistration(unsigned* saved) {
    (void)saved;
    AcquireSRWLockExclusive(&g_admLock);
    const bool active = g_armed && g_ctx.isHost && !g_hostAsyncPlaced;
    const unsigned image = g_imageBase;
    if (!active || !image) {
        ReleaseSRWLockExclusive(&g_admLock);
        return;
    }
    unsigned manager = 0u;
    if (!ReadU32(image + kNetworkManagerPtrRva, &manager) || !manager ||
        manager > 0xFFFFFFFFu - (kMatchInternalOff + 0x10u)) {
        ReleaseSRWLockExclusive(&g_admLock);
        return;
    }
    const unsigned store = manager + kStoreOffset;
    const unsigned mi = manager + kMatchInternalOff;
    const unsigned ps = manager + dow2::kPartyServiceOffset;
    unsigned storeVt = 0u, storeCount = 0u, miVt = 0u, miLo = 0u, miHi = 0u;
    if (!ReadU32(store, &storeVt) || storeVt != image + kStoreVtableRva ||
        !ReadU32(store + kStoreCountOff, &storeCount) || storeCount != 0u ||
        !ReadU32(mi, &miVt) || miVt != image + kMatchInternalVtableRva ||
        !ReadU32(mi + kMatchInternalUidLoOff, &miLo) ||
        !ReadU32(mi + kMatchInternalUidHiOff, &miHi) ||
        miLo != kUnsetUid || miHi != kUnsetUid) {
        ReleaseSRWLockExclusive(&g_admLock);
        return;
    }
    unsigned partyRec = 0u, uidLo = 0u, uidHi = 0u;
    if (!FindLivePartyRecord(image, ps, &partyRec, &uidLo, &uidHi)) {
        ReleaseSRWLockExclusive(&g_admLock);
        return;
    }
    unsigned strCounter = 0u;
    if (!ReadU32(image + kStringIdCounterRva, &strCounter)) {
        ReleaseSRWLockExclusive(&g_admLock);
        return;
    }
    if (!PageWritable(mi + kMatchInternalUidLoOff, 8u)) {
        ReleaseSRWLockExclusive(&g_admLock);
        return;
    }
    void* objPage = AllocHostAsyncPage();
    if (!objPage) {
        ReleaseSRWLockExclusive(&g_admLock);
        return;
    }
    const unsigned objVa = reinterpret_cast<unsigned>(objPage);
    const bool useObjKey = (strCounter > 0u && strCounter < 0x80000000u && objVa > strCounter);
    const unsigned desiredKey = useObjKey ? objVa : (strCounter + 1u);
    if (!useObjKey && !PageWritable(image + kStringIdCounterRva, 4u)) {
        VirtualFree(objPage, 0, MEM_RELEASE);
        ReleaseSRWLockExclusive(&g_admLock);
        return;
    }
    auto* obj = static_cast<HostAsyncObject*>(objPage);
    memset(obj, 0, sizeof(*obj));
    obj->vtable = kHostAsyncVtable;
    obj->text = kHostAsyncKey;
    obj->capacity = 0x40u;
    obj->length = 9u;
    obj->storeBackref = 0u;
    obj->stringId = desiredKey;
    obj->hidden = 0u;
    obj->joinLo = kUnsetUid;
    obj->joinHi = kUnsetUid;
    obj->bc = 0u;
    obj->uidByte = 0u;
    obj->hostLo = kUnsetUid;
    obj->hostHi = kUnsetUid;

    if (!useObjKey) {
        *reinterpret_cast<unsigned*>(image + kStringIdCounterRva) = desiredKey;
    }
    *reinterpret_cast<unsigned*>(mi + kMatchInternalUidLoOff) = uidLo;
    *reinterpret_cast<unsigned*>(mi + kMatchInternalUidHiOff) = uidHi;

    const unsigned insertFn = image + kStoreInsertRva;
    const unsigned keyVa = reinterpret_cast<unsigned>(kHostAsyncKey);
    const unsigned retKey = CallNativeStoreInsert(objVa, store, keyVa, insertFn);
    if (retKey == desiredKey) {
        g_hostAsyncObj = obj;
        g_hostAsyncPlaced = true;
        g_hostAsyncManager = manager;
        g_hostAsyncKey = retKey;
        g_hostAsyncUidLo = uidLo;
        g_hostAsyncUidHi = uidHi;
    } else {
        if (!useObjKey) {
            *reinterpret_cast<unsigned*>(image + kStringIdCounterRva) = strCounter;
        }
        *reinterpret_cast<unsigned*>(mi + kMatchInternalUidLoOff) = kUnsetUid;
        *reinterpret_cast<unsigned*>(mi + kMatchInternalUidHiOff) = kUnsetUid;
        VirtualFree(objPage, 0, MEM_RELEASE);
    }
    ReleaseSRWLockExclusive(&g_admLock);
}

void RollbackHostAsyncLocked(unsigned image) {
    if (!g_hostAsyncPlaced || !g_hostAsyncManager) return;
    const unsigned store = g_hostAsyncManager + kStoreOffset;
    const unsigned mi = g_hostAsyncManager + kMatchInternalOff;
    unsigned storeVt = 0u, count = 0u, base = 0u;
    if (image && ReadU32(store, &storeVt) && storeVt == image + kStoreVtableRva &&
        ReadU32(store + kStoreCountOff, &count) && count > 0u && count <= 0x100u &&
        ReadU32(store + kStoreBaseOff, &base) && base && PageWritable(base, count * kStoreRecStride) &&
        PageWritable(store + kStoreCountOff, 4u)) {
        const unsigned objVa = reinterpret_cast<unsigned>(g_hostAsyncObj);
        for (unsigned i = 0u; i < count; ++i) {
            unsigned recObj = 0u;
            if (ReadU32(base + i * kStoreRecStride, &recObj) && recObj == objVa) {
                for (unsigned j = i; j + 1u < count; ++j) {
                    memmove(reinterpret_cast<void*>(base + j * kStoreRecStride),
                            reinterpret_cast<const void*>(base + (j + 1u) * kStoreRecStride),
                            kStoreRecStride);
                }
                *reinterpret_cast<unsigned*>(store + kStoreCountOff) = count - 1u;
                break;
            }
        }
    }
    unsigned miVt = 0u, miLo = 0u, miHi = 0u;
    if (image && ReadU32(mi, &miVt) && miVt == image + kMatchInternalVtableRva &&
        ReadU32(mi + kMatchInternalUidLoOff, &miLo) && ReadU32(mi + kMatchInternalUidHiOff, &miHi) &&
        miLo == g_hostAsyncUidLo && miHi == g_hostAsyncUidHi &&
        PageWritable(mi + kMatchInternalUidLoOff, 8u)) {
        *reinterpret_cast<unsigned*>(mi + kMatchInternalUidLoOff) = kUnsetUid;
        *reinterpret_cast<unsigned*>(mi + kMatchInternalUidHiOff) = kUnsetUid;
    }
    // Quarantine the unlinked page for process lifetime: never free, zero, or reuse.
    g_hostAsyncObj = nullptr;
    g_hostAsyncPlaced = false;
    g_hostAsyncManager = 0u;
    g_hostAsyncKey = 0u;
    g_hostAsyncUidLo = 0u;
    g_hostAsyncUidHi = 0u;
}

// 2. Start Eligibility Handler
unsigned __attribute__((force_align_arg_pointer)) __cdecl OnStartEligibility(unsigned* saved) {
    AcquireSRWLockShared(&g_admLock);
    const bool active = g_armed && g_ctx.isHost;
    const unsigned wantHumans = g_ctx.expectedHumans;
    const unsigned image = g_imageBase;
    ReleaseSRWLockShared(&g_admLock);
    if (!active || !image || !saved) return 0u;

    const unsigned ebp = saved[2];
    if (!ebp || !PageCovers(ebp - 0x14Cu, 4u) || !PageCovers(ebp - 0x24u, 0x10u)) return 0u;
    unsigned memberCount = 0u, begin = 0u, arbiter = 0u, mode = 0u;
    if (!ReadU32(ebp - 0x1Cu, &memberCount) || memberCount != wantHumans ||
        !ReadU32(ebp - 0x24u, &begin) || !begin ||
        !ReadU32(ebp - 0x14Cu, &arbiter) || !arbiter ||
        !ReadU32(arbiter + kArbiterModeOff, &mode) || mode != 3u) {
        return 0u;
    }
    if (!PageWritable(begin, memberCount * 0x158u)) return 0u;
    for (unsigned i = 0u; i < memberCount; ++i) {
        *reinterpret_cast<unsigned char*>(begin + i * 0x158u + 0x124u) = 1u;
    }
    return 1u;
}

// 3. Player Validation Handler
void __attribute__((force_align_arg_pointer)) __cdecl OnPlayerValidation(unsigned* saved) {
    AcquireSRWLockExclusive(&g_admLock);
    const bool active = g_armed && g_ctx.isHost;
    const FinalStandOpenAdmissionContext ctx = g_ctx;
    const unsigned image = g_imageBase;
    if (!active || !image || !saved) {
        ReleaseSRWLockExclusive(&g_admLock);
        return;
    }

    const unsigned arbiter = saved[6]; // ECX = arbiter
    if (!arbiter || !PageCovers(arbiter, 0x68u)) {
        ReleaseSRWLockExclusive(&g_admLock);
        return;
    }
    unsigned vt = 0u, mode = 0u, vecBegin = 0u, vecEnd = 0u, vecCap = 0u;
    if (!ReadU32(arbiter, &vt) || vt != image + kArbiterVtableRva ||
        !ReadU32(arbiter + kArbiterModeOff, &mode) || mode != 3u ||
        !ReadU32(arbiter + kArbiterVecBeginOff, &vecBegin) ||
        !ReadU32(arbiter + kArbiterVecEndOff, &vecEnd) ||
        !ReadU32(arbiter + kArbiterVecCapOff, &vecCap)) {
        ReleaseSRWLockExclusive(&g_admLock);
        return;
    }
    const unsigned pairCount = (ctx.expectedHumans == 3u) ? 2u : 1u;
    if (arbiter == g_lastPlacedArbiter && g_lastPlacedBlock != 0u &&
        vecBegin == g_lastPlacedBlock && vecCap == g_lastPlacedBlock + 16u &&
        PageWritable(g_lastPlacedBlock, 16u) &&
        PageWritable(arbiter + kArbiterVecEndOff, 4u)) {
        auto* pairs = reinterpret_cast<ValidatedUidPair*>(g_lastPlacedBlock);
        pairs[0] = {ctx.guestUidLo[0], ctx.guestUidHi[0]};
        pairs[1] = (ctx.expectedHumans == 3u)
            ? ValidatedUidPair{ctx.guestUidLo[1], ctx.guestUidHi[1]}
            : ValidatedUidPair{ctx.guestUidLo[0], ctx.guestUidHi[0]};
        *reinterpret_cast<unsigned*>(arbiter + kArbiterVecEndOff) =
            g_lastPlacedBlock + pairCount * 8u;
        ReleaseSRWLockExclusive(&g_admLock);
        return;
    }
    if (vecBegin == 0u && vecEnd == 0u && vecCap == 0u &&
        g_validatedBlock != nullptr &&
        PageWritable(arbiter + kArbiterVecBeginOff, 12u)) {
        ValidatedUidPair* block = g_validatedBlock;
        const unsigned blockVa = reinterpret_cast<unsigned>(block);
        block[0] = {ctx.guestUidLo[0], ctx.guestUidHi[0]};
        block[1] = (ctx.expectedHumans == 3u)
            ? ValidatedUidPair{ctx.guestUidLo[1], ctx.guestUidHi[1]}
            : ValidatedUidPair{ctx.guestUidLo[0], ctx.guestUidHi[0]};
        *reinterpret_cast<unsigned*>(arbiter + kArbiterVecBeginOff) = blockVa;
        *reinterpret_cast<unsigned*>(arbiter + kArbiterVecEndOff) = blockVa + pairCount * 8u;
        *reinterpret_cast<unsigned*>(arbiter + kArbiterVecCapOff) = blockVa + 16u;
        g_lastPlacedArbiter = arbiter;
        g_lastPlacedBlock = blockVa;
        g_validatedBlock = nullptr; // Ownership transferred to engine arbiter destructor.
    }
    ReleaseSRWLockExclusive(&g_admLock);
}

// 4. Start Slots Fixup Handler
void __attribute__((force_align_arg_pointer)) __cdecl OnStartSlotsFixup(unsigned* saved) {
    AcquireSRWLockShared(&g_admLock);
    const bool active = g_armed;
    const FinalStandOpenAdmissionContext ctx = g_ctx;
    ReleaseSRWLockShared(&g_admLock);
    if (!active || !saved) return;

    const unsigned ebp = saved[2];
    if (!ebp || !PageCovers(ebp - 0x1E8u, 16u) || !PageCovers(ebp + 8u, 4u)) return;
    unsigned arg = 0u, begin = 0u, count = 0u;
    if (!ReadU32(ebp + 8u, &arg) || arg > 1u ||
        !ReadU32(ebp - kBuilderTableBeginOff, &begin) || !begin ||
        !ReadU32(ebp - kBuilderTableCountOff, &count) || count == 0u || count > 8u) {
        return;
    }
    if (!PageWritable(begin, count * kBuilderRowStride)) return;

    unsigned occupied = 0u;
    unsigned firstPlaceholder = 0u;
    for (unsigned i = 0u; i < count; ++i) {
        const unsigned row = begin + i * kBuilderRowStride;
        const unsigned kind = *reinterpret_cast<const unsigned*>(row + kBuilderRowKindOff);
        const unsigned lo = *reinterpret_cast<const unsigned*>(row + kBuilderRowUidLoOff);
        const unsigned hi = *reinterpret_cast<const unsigned*>(row + kBuilderRowUidHiOff);
        if (lo != kUnsetUid || hi != kUnsetUid) {
            ++occupied;
        } else if (kind == 0u && !firstPlaceholder) {
            firstPlaceholder = row;
        }
    }
    if (occupied != ctx.expectedHumans) return;

    for (unsigned i = 0u; i < count; ++i) {
        const unsigned row = begin + i * kBuilderRowStride;
        const unsigned lo = *reinterpret_cast<const unsigned*>(row + kBuilderRowUidLoOff);
        const unsigned hi = *reinterpret_cast<const unsigned*>(row + kBuilderRowUidHiOff);
        if (lo != kUnsetUid || hi != kUnsetUid) {
            *reinterpret_cast<unsigned*>(row + kBuilderRowTeamOff) = 0u;
        }
    }
    if (firstPlaceholder) {
        *reinterpret_cast<unsigned*>(firstPlaceholder + kBuilderRowTeamOff) = 1u;
        if (ctx.hasAiSlot) {
            *reinterpret_cast<unsigned*>(firstPlaceholder + kBuilderRowKindOff) = 2u;
        }
    }
    for (unsigned i = 0u; i < count; ++i) {
        const unsigned row = begin + i * kBuilderRowStride;
        if (*reinterpret_cast<const unsigned*>(row + kBuilderRowTeamOff) > 1u) {
            *reinterpret_cast<unsigned*>(row + kBuilderRowTeamOff) = 1u;
        }
    }
}

// 5. Solo/Equal-Team Validate Bypass Handler
unsigned __attribute__((force_align_arg_pointer)) __cdecl OnSoloValidate(unsigned* saved) {
    AcquireSRWLockShared(&g_admLock);
    const bool active = g_armed && !g_ctx.hasAiSlot;
    const unsigned wantHumans = g_ctx.expectedHumans;
    ReleaseSRWLockShared(&g_admLock);
    if (!active || !saved) return 0u;

    const unsigned ebp = saved[2];
    const unsigned teams = saved[6]; // ECX = teams
    if (!ebp || teams != 1u || !PageCovers(ebp - 0x24u, 4u)) return 0u;
    unsigned occ = 0u;
    return (ReadU32(ebp - 0x24u, &occ) && occ == wantHumans) ? 1u : 0u;
}

// 6. HostRace Race Publish & Restore
bool ResolveAuthoredHeroRace(unsigned image, unsigned heroIndex, unsigned* raceOut) {
    if (!raceOut || !image || heroIndex >= AuthoredHeroCount()) return false;
    const char* targetBlueprint = AuthoredHeroBlueprint(heroIndex);
    if (!targetBlueprint) return false;
    unsigned mgr = 0u, vec = 0u, begin = 0u, end = 0u;
    unsigned char ready = 0u;
    if (!ReadU32(image + kHostRaceSelManagerRva, &mgr) || !mgr || !PageCovers(mgr, 0x14u) ||
        !ReadU8(mgr + 0x0Cu, &ready) || !ready ||
        !ReadU32(mgr + 0x10u, &vec) || !vec || !PageCovers(vec, 0x10u) ||
        !ReadU32(vec, &begin) || !ReadU32(vec + 4u, &end) || end <= begin || ((end - begin) & 3u) != 0u) {
        return false;
    }
    const unsigned count = (end - begin) / 4u;
    if (count == 0u || count > 64u || !PageCovers(begin, count * 4u)) return false;
    const auto resolveFilename = dow2::ResolveNativeBlueprintFilename(image);
    if (!resolveFilename) return false;

    const void* matchedRec = nullptr;
    for (unsigned i = 0u; i < count; ++i) {
        unsigned rec = 0u, sbp = 0u;
        if (!ReadU32(begin + i * 4u, &rec) || !rec || !ReadU32(rec, &sbp) || !sbp) continue;
        const char* fn = resolveFilename(reinterpret_cast<void*>(sbp));
        char copy[lss::ui::kHeroSelectionFilenameCapacity];
        if (!dow2::CopyNativeHeroFilename(reinterpret_cast<unsigned>(fn), copy, sizeof(copy))) continue;
        if (lss::SameBlueprint(copy, targetBlueprint)) {
            matchedRec = reinterpret_cast<const void*>(rec);
            break;
        }
    }
    if (!matchedRec) return false;
    using RaceFromRow = unsigned (__stdcall *)(const void*);
    const unsigned raceId = reinterpret_cast<RaceFromRow>(image + kHostRaceRaceFromRowRva)(matchedRec);
    if (raceId >= 0xFFu) return false;
    *raceOut = raceId;
    return true;
}

void __attribute__((force_align_arg_pointer)) __cdecl OnHostRaceBefore(unsigned* saved) {
    AcquireSRWLockExclusive(&g_admLock);
    g_hostRaceSwapped = false;
    g_hostRaceSwappedRow = 0u;
    g_hostRaceSavedKey = 0u;
    if (!g_armed || !g_imageBase || !saved) {
        ReleaseSRWLockExclusive(&g_admLock);
        return;
    }
    const unsigned row = saved[4]; // EBX
    if (!row || !PageWritable(row + kBuilderRowRaceKeyOff, 4u) || !PageCovers(row, 0x74u)) {
        ReleaseSRWLockExclusive(&g_admLock);
        return;
    }
    unsigned lo = 0u, hi = 0u;
    if (!ReadU32(row + kBuilderRowUidLoOff, &lo) || !ReadU32(row + kBuilderRowUidHiOff, &hi)) {
        ReleaseSRWLockExclusive(&g_admLock);
        return;
    }
    unsigned targetHero = 0xFFFFFFFFu;
    if (lo == g_ctx.hostUidLo && hi == g_ctx.hostUidHi) {
        targetHero = g_ctx.hostHeroIndex;
    } else {
        for (unsigned g = 0u; g < g_ctx.guestCount && g < 2u; ++g) {
            if (lo == g_ctx.guestUidLo[g] && hi == g_ctx.guestUidHi[g]) {
                targetHero = g_ctx.guestHeroIndex[g];
                break;
            }
        }
    }
    const unsigned oldKey = *reinterpret_cast<const unsigned*>(row + kBuilderRowRaceKeyOff);
    unsigned raceId = 0u;
    if (oldKey != 0xFFu && targetHero < AuthoredHeroCount() &&
        ResolveAuthoredHeroRace(g_imageBase, targetHero, &raceId) && oldKey != raceId) {
        g_hostRaceSavedKey = oldKey;
        g_hostRaceSwappedRow = row;
        g_hostRaceSwapped = true;
        *reinterpret_cast<unsigned*>(row + kBuilderRowRaceKeyOff) = raceId;
    }
    ReleaseSRWLockExclusive(&g_admLock);
}

void __attribute__((force_align_arg_pointer)) __cdecl OnHostRaceRestore(unsigned* saved) {
    AcquireSRWLockExclusive(&g_admLock);
    if (g_hostRaceSwapped && saved && saved[4] == g_hostRaceSwappedRow &&
        PageWritable(g_hostRaceSwappedRow + kBuilderRowRaceKeyOff, 4u)) {
        *reinterpret_cast<unsigned*>(g_hostRaceSwappedRow + kBuilderRowRaceKeyOff) = g_hostRaceSavedKey;
    }
    g_hostRaceSwapped = false;
    g_hostRaceSwappedRow = 0u;
    g_hostRaceSavedKey = 0u;
    ReleaseSRWLockExclusive(&g_admLock);
}

// 7. MATY Removal Handler
void __attribute__((force_align_arg_pointer)) __cdecl OnMatySite(unsigned* saved) {
    AcquireSRWLockShared(&g_admLock);
    const bool active = g_armed;
    ReleaseSRWLockShared(&g_admLock);
    if (!active || !saved) return;

    const unsigned entryEsp = saved[3] + 4u;
    unsigned gi = 0u;
    if (!ReadU32(entryEsp, &gi) || !gi || !PageCovers(gi + kGiOptionVecOff, 12u)) return;
    unsigned begin = 0u, end = 0u;
    if (!ReadU32(gi + kGiOptionVecOff, &begin) || !ReadU32(gi + kGiOptionVecOff + 4u, &end) ||
        !begin || end <= begin || ((end - begin) % 8u) != 0u) {
        return;
    }
    const unsigned count = (end - begin) / 8u;
    if (count > 256u || !PageWritable(begin, count * 8u) ||
        !PageWritable(gi + kGiOptionVecOff + 4u, 4u)) {
        return;
    }
    for (unsigned i = 0u; i < count; ++i) {
        if (*reinterpret_cast<const unsigned*>(begin + i * 8u) == kMatyTag) {
            if (i + 1u < count) {
                memmove(reinterpret_cast<void*>(begin + i * 8u),
                        reinterpret_cast<const void*>(begin + (i + 1u) * 8u),
                        (count - i - 1u) * 8u);
            }
            *reinterpret_cast<unsigned*>(gi + kGiOptionVecOff + 4u) = end - 8u;
            break;
        }
    }
}

void AssignNarrowSlotString(unsigned image, const char* src, unsigned dstVa) {
    if (!image || !src || !dstVa) return;
    using CopyNarrow = void (__thiscall *)(const char*, void*);
    reinterpret_cast<CopyNarrow>(image + kCopyNarrowNameRva)(src, reinterpret_cast<void*>(dstVa));
}

void AssignWideSlotString(unsigned image, const wchar_t* src, unsigned dstVa) {
    if (!image || !src || !dstVa) return;
    const unsigned copy = image + kCopyWideNameRva;
    asm volatile("push %[dst]\n\tcall *%[copy]"
        : : "S"(src), [dst] "r"(dstVa), [copy] "r"(copy)
        : "eax", "ecx", "edx", "cc", "memory");
}

// 8. SyncGameInfo Handler
void __attribute__((force_align_arg_pointer)) __cdecl OnSyncGameInfo(unsigned* saved) {
    AcquireSRWLockShared(&g_admLock);
    const bool active = g_armed;
    const FinalStandOpenAdmissionContext ctx = g_ctx;
    const unsigned image = g_imageBase;
    ReleaseSRWLockShared(&g_admLock);
    if (!active || !image || !saved) return;

    const unsigned entryEsp = saved[3] + 4u;
    unsigned gi = 0u;
    if (!ReadU32(entryEsp + 4u, &gi) || !gi ||
        gi > 0xFFFFFFFFu - (kGiSlotsCountOff + 4u) ||
        !PageCovers(gi + kGiSlotsPtrOff, 8u)) {
        return;
    }
    unsigned base = 0u, count = 0u;
    if (!ReadU32(gi + kGiSlotsPtrOff, &base) ||
        !ReadU32(gi + kGiSlotsCountOff, &count) ||
        count != 8u || !base ||
        base > 0xFFFFFFFFu - count * kGiSlotStride ||
        !PageCovers(base, count * kGiSlotStride) ||
        !PageWritable(base, count * kGiSlotStride)) {
        return;
    }

    const unsigned type0 = *reinterpret_cast<const unsigned*>(base);
    if (type0 != 0u && type0 != 3u) return;
    unsigned race0Ptr = 0u;
    if (!ReadU32(base + kGiSlotRaceNameOff, &race0Ptr) || !race0Ptr) return;
    char raceBuf[64] = {};
    unsigned raceLen = 0u;
    while (raceLen < sizeof(raceBuf) - 1u) {
        unsigned char ch = 0u;
        if (!ReadU8(race0Ptr + raceLen, &ch)) return;
        raceBuf[raceLen] = static_cast<char>(ch);
        if (ch == 0u) break;
        ++raceLen;
    }
    if (raceLen == 0u || raceLen >= sizeof(raceBuf) - 1u ||
        strcmp(raceBuf, "Unknown_Race") == 0) {
        return;
    }
    const unsigned raceId0 = *reinterpret_cast<const unsigned*>(base + kGiSlotRaceIdOff);
    const char* const computerRace = MatchRuntime::ResolveComputerSlotRace(raceBuf);
    unsigned computerRaceId = raceId0;
    if (strcmp(computerRace, raceBuf) != 0) {
        computerRaceId = 0xFFu;
        if (image <= 0xFFFFFFFFu - (kFindRaceRva + 7u + sizeof(kFindRaceBodyHead)) &&
            PageExecutableInImage(image + kFindRaceRva, image) &&
            SiteMatches(image + kFindRaceRva + 7u, kFindRaceBodyHead)) {
            using FindRaceFn = unsigned char (__stdcall *)(const char*);
            const unsigned resolvedId = reinterpret_cast<FindRaceFn>(image + kFindRaceRva)(computerRace);
            if (resolvedId < 0xFFu) {
                computerRaceId = resolvedId;
            }
        }
    }

    for (unsigned idx = 1u; idx < count; ++idx) {
        const unsigned slot = base + idx * kGiSlotStride;
        const unsigned typeWas = *reinterpret_cast<const unsigned*>(slot);
        if (typeWas == 0u || typeWas == 3u) continue;
        if (typeWas != 1u && typeWas != 4u) {
            *reinterpret_cast<unsigned*>(slot) = 1u;
        }
        unsigned racePtr = 0u;
        ReadU32(slot + kGiSlotRaceNameOff, &racePtr);
        unsigned char ch0 = 0u;
        const bool raceEmpty = !racePtr || !ReadU8(racePtr, &ch0) || ch0 == 0u;
        const bool raceUnknown = !raceEmpty &&
            RangeReadable(racePtr, 13u) &&
            memcmp(reinterpret_cast<const void*>(racePtr), "Unknown_Race", 13u) == 0;
        char curRaceBuf[64] = {};
        if (!raceEmpty && !raceUnknown) {
            for (unsigned i = 0u; i + 1u < sizeof(curRaceBuf); ++i) {
                unsigned char ch = 0u;
                if (!ReadU8(racePtr + i, &ch) || ch == 0u) break;
                curRaceBuf[i] = static_cast<char>(ch);
            }
        }
        const bool raceLacksAi = !raceEmpty && !raceUnknown &&
            !MatchRuntime::ComputerSlotRaceHasAiPersonality(curRaceBuf);
        if (raceEmpty || raceUnknown || raceLacksAi) {
            AssignNarrowSlotString(image, computerRace, slot + kGiSlotRaceNameOff);
        }
        if (computerRaceId < 0xFFu) {
            const unsigned curRaceId = *reinterpret_cast<const unsigned*>(slot + kGiSlotRaceIdOff);
            if (curRaceId == 0xFFu || curRaceId == 0xFFFFFFFFu || raceLacksAi) {
                *reinterpret_cast<unsigned*>(slot + kGiSlotRaceIdOff) = computerRaceId;
            }
        }
        if (idx == 2u && ctx.hasAiSlot) {
            const unsigned captionIdx = ctx.origAiSlot < 2u ? ctx.origAiSlot : 1u;
            AssignWideSlotString(image, lss::ui::kSlotKindCaptions[captionIdx],
                                 slot + kGiSlotWideNameOff);
        } else {
            unsigned widePtr = 0u;
            ReadU32(slot + kGiSlotWideNameOff, &widePtr);
            unsigned char wlo = 0u, whi = 0u;
            const bool wideEmpty = !widePtr ||
                !ReadU8(widePtr, &wlo) || !ReadU8(widePtr + 1u, &whi) ||
                (wlo == 0u && whi == 0u);
            if (wideEmpty) {
                AssignWideSlotString(image, L"AI Companion", slot + kGiSlotWideNameOff);
            }
        }
    }
}

bool AllocateValidatedBlock(unsigned image) {
    if (g_validatedBlock) return true;
    StlAllocFn allocFn = nullptr;
    unsigned iatVal = 0u;
    if (ReadU32(image + kStlAllocateIatRva, &iatVal) && iatVal) {
        allocFn = reinterpret_cast<StlAllocFn>(iatVal);
    } else if (HMODULE stl = GetModuleHandleW(L"STLPort.dll")) {
        allocFn = reinterpret_cast<StlAllocFn>(
            reinterpret_cast<uintptr_t>(GetProcAddress(stl, "?allocate@__new_alloc@_STL@@SGPAXI@Z")));
    }
    if (!allocFn) return false;
    void* mem = allocFn(16u);
    if (!mem || !PageWritable(reinterpret_cast<unsigned>(mem), 16u)) return false;
    memset(mem, 0, 16u);
    g_validatedBlock = static_cast<ValidatedUidPair*>(mem);
    return true;
}

bool BuildConditionalStub(unsigned char* buf, unsigned stubVa, unsigned handlerVa,
                          unsigned site, bool isEligibility) {
    unsigned off = 0u;
    buf[off++] = 0x9Cu; // pushfd
    buf[off++] = 0x60u; // pushad
    buf[off++] = 0x54u; // push esp
    buf[off++] = 0xB8u; // mov eax, handler
    WriteU32At(buf + off, handlerVa);
    off += 4u;
    buf[off++] = 0xFFu; // call eax
    buf[off++] = 0xD0u;
    buf[off++] = 0x83u; // add esp, 4
    buf[off++] = 0xC4u;
    buf[off++] = 0x04u;
    buf[off++] = 0x84u; // test al, al
    buf[off++] = 0xC0u;
    buf[off++] = 0x75u; // jnz forced
    const unsigned jnzDispOff = off++;
    buf[off++] = 0x61u; // popad
    buf[off++] = 0x9Du; // popfd
    if (isEligibility) {
        // cmp dword ptr [ebp-0x1C], 1 ; ja taken ; jmp fallthru
        buf[off++] = 0x83u; buf[off++] = 0x7Du; buf[off++] = 0xE4u; buf[off++] = 0x01u;
        buf[off++] = 0x0Fu; buf[off++] = 0x87u;
        WriteRel32At(buf + off, stubVa + off + 4u, kEligibilityTakenVa);
        off += 4u;
        buf[off++] = 0xE9u;
        WriteRel32At(buf + off, stubVa + off + 4u, kEligibilityFallthruVa);
        off += 4u;
        buf[jnzDispOff] = static_cast<unsigned char>(off - (jnzDispOff + 1u));
        buf[off++] = 0x61u; // popad
        buf[off++] = 0x9Du; // popfd
        // Reproduce cmp dword ptr [ebp-0x1C], 1 so entry flags at 0x00448761 match vanilla.
        buf[off++] = 0x83u; buf[off++] = 0x7Du; buf[off++] = 0xE4u; buf[off++] = 0x01u;
        buf[off++] = 0xE9u;
        WriteRel32At(buf + off, stubVa + off + 4u, kEligibilityTakenVa);
        off += 4u;
    } else {
        (void)site;
        // cmp dword ptr [ebp-0x24], 2 ; jl fail ; cmp ecx, 2 ; jl fail ; jmp resume
        buf[off++] = 0x83u; buf[off++] = 0x7Du; buf[off++] = 0xDCu; buf[off++] = 0x02u;
        buf[off++] = 0x0Fu; buf[off++] = 0x8Cu;
        WriteRel32At(buf + off, stubVa + off + 4u, kSoloValFailVa);
        off += 4u;
        buf[off++] = 0x83u; buf[off++] = 0xF9u; buf[off++] = 0x02u;
        buf[off++] = 0x0Fu; buf[off++] = 0x8Cu;
        WriteRel32At(buf + off, stubVa + off + 4u, kSoloValFailVa);
        off += 4u;
        buf[off++] = 0xE9u;
        WriteRel32At(buf + off, stubVa + off + 4u, kSoloValResumeVa);
        off += 4u;
        buf[jnzDispOff] = static_cast<unsigned char>(off - (jnzDispOff + 1u));
        buf[off++] = 0x61u; // popad
        buf[off++] = 0x9Du; // popfd
        buf[off++] = 0xE9u;
        WriteRel32At(buf + off, stubVa + off + 4u, kSoloValResumeVa);
        off += 4u;
    }
    return off <= 96u;
}

} // namespace

bool InstallFinalStandOpenAdmission(unsigned imageBase) {
    AcquireSRWLockExclusive(&g_admLock);
    if (g_installed) {
        const bool same = g_imageBase == imageBase;
        ReleaseSRWLockExclusive(&g_admLock);
        return same;
    }
    if (!FinalStandHostActive() || imageBase != kExpectedImageBase) {
        ReleaseSRWLockExclusive(&g_admLock);
        return false;
    }
    g_imageBase = imageBase;

    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(&InstallFinalStandOpenAdmission), &self)) {
        ReleaseSRWLockExclusive(&g_admLock);
        return false;
    }

    if (!SiteMatches(kHostRegSiteVa, kHostRegOriginal) ||
        !SiteMatches(imageBase + kStoreInsertRva, kStoreInsertHead) ||
        !SiteMatches(kEligibilitySiteVa, kEligibilityOriginal) ||
        !SiteMatches(kPlayerValSiteVa, kPlayerValOriginal) ||
        !SiteMatches(kStartSlotsSiteVa, kStartSlotsOriginal) ||
        !SiteMatches(kSoloValSiteVa, kSoloValOriginal) ||
        !SiteMatches(kHostRaceBeforeSiteVa, kHostRaceBeforeOriginal) ||
        !SiteMatches(kHostRaceRestoreSiteVa, kHostRaceRestoreOriginal) ||
        !SiteMatches(kMatySiteVa, kMatyOriginal) ||
        !SiteMatches(kSyncGiSiteVa, kSyncGiOriginal) ||
        !SiteMatches(imageBase + kCopyNarrowNameRva, kCopyNarrowHead) ||
        !SiteMatches(imageBase + kCopyWideNameRva, kCopyWideHead) ||
        !SiteMatches(kMapNameLookupVa, kMapNameLookupOriginal)) {
        ReleaseSRWLockExclusive(&g_admLock);
        return false;
    }
    if (!AllocateValidatedBlock(imageBase)) {
        ReleaseSRWLockExclusive(&g_admLock);
        return false;
    }

    unsigned char* page = AllocateStubPage(imageBase);
    if (!page) {
        ReleaseSRWLockExclusive(&g_admLock);
        return false;
    }
    g_stubPage = page;
    const unsigned baseVa = reinterpret_cast<unsigned>(page);

    lss::open_sync::OpenPartySyncRuntimePorts syncPorts = {};
    syncPorts.stubPageVa = baseVa;
    syncPorts.stubPageBytes = kStubPageSize;
    syncPorts.logLine = nullptr;
    if (!lss::open_sync::InstallOpenPartySyncHook(imageBase, syncPorts)) {
        ReleaseSRWLockExclusive(&g_admLock);
        return false;
    }
    lss::open_sync::SetOpenSyncLocalProductId(lss::version::kProductLssFs);

    BuildStandardStub(page + 0x0000u, baseVa + 0x0000u, reinterpret_cast<unsigned>(&OnHostRegistration),
                      kHostRegOriginal, sizeof(kHostRegOriginal), kHostRegResumeVa);
    BuildConditionalStub(page + 0x0100u, baseVa + 0x0100u, reinterpret_cast<unsigned>(&OnStartEligibility),
                         kEligibilitySiteVa, true);
    BuildStandardStub(page + 0x0200u, baseVa + 0x0200u, reinterpret_cast<unsigned>(&OnPlayerValidation),
                      kPlayerValOriginal, sizeof(kPlayerValOriginal), kPlayerValResumeVa);
    BuildStandardStub(page + 0x0300u, baseVa + 0x0300u, reinterpret_cast<unsigned>(&OnStartSlotsFixup),
                      kStartSlotsOriginal, sizeof(kStartSlotsOriginal), kStartSlotsResumeVa);
    BuildConditionalStub(page + 0x0400u, baseVa + 0x0400u, reinterpret_cast<unsigned>(&OnSoloValidate),
                         kSoloValSiteVa, false);
    BuildStandardStub(page + 0x0500u, baseVa + 0x0500u, reinterpret_cast<unsigned>(&OnHostRaceBefore),
                      kHostRaceBeforeOriginal, sizeof(kHostRaceBeforeOriginal), kHostRaceBeforeResumeVa);
    BuildStandardStub(page + 0x0600u, baseVa + 0x0600u, reinterpret_cast<unsigned>(&OnHostRaceRestore),
                      kHostRaceRestoreOriginal, sizeof(kHostRaceRestoreOriginal), kHostRaceRestoreResumeVa);
    BuildStandardStub(page + 0x0700u, baseVa + 0x0700u, reinterpret_cast<unsigned>(&OnMatySite),
                      nullptr, 0u, kMatyResumeVa, true, imageBase + kMatyTargetRva);
    BuildStandardStub(page + 0x0800u, baseVa + 0x0800u, reinterpret_cast<unsigned>(&OnSyncGameInfo),
                      kSyncGiOriginal, sizeof(kSyncGiOriginal), kSyncGiResumeVa);
    FlushInstructionCache(GetCurrentProcess(), page, kStubPageSize);

    const bool ok =
        PatchJmpSite(kHostRegSiteVa, sizeof(kHostRegOriginal), baseVa + 0x0000u) &&
        PatchJmpSite(kEligibilitySiteVa, sizeof(kEligibilityOriginal), baseVa + 0x0100u) &&
        PatchJmpSite(kPlayerValSiteVa, sizeof(kPlayerValOriginal), baseVa + 0x0200u) &&
        PatchJmpSite(kStartSlotsSiteVa, sizeof(kStartSlotsOriginal), baseVa + 0x0300u) &&
        PatchJmpSite(kSoloValSiteVa, sizeof(kSoloValOriginal), baseVa + 0x0400u) &&
        PatchJmpSite(kHostRaceBeforeSiteVa, sizeof(kHostRaceBeforeOriginal), baseVa + 0x0500u) &&
        PatchJmpSite(kHostRaceRestoreSiteVa, sizeof(kHostRaceRestoreOriginal), baseVa + 0x0600u) &&
        PatchJmpSite(kMatySiteVa, sizeof(kMatyOriginal), baseVa + 0x0700u) &&
        PatchJmpSite(kSyncGiSiteVa, sizeof(kSyncGiOriginal), baseVa + 0x0800u) &&
        PatchRawBytes(kMapNameNullBranchVa, kMapNameFallbackPatch, sizeof(kMapNameFallbackPatch));
    g_installed = ok;
    ReleaseSRWLockExclusive(&g_admLock);
    return ok;
}

bool FinalStandOpenAdmissionReady() {
    AcquireSRWLockShared(&g_admLock);
    const bool ready = g_installed && lss::open_sync::IsOpenPartySyncInstalled();
    ReleaseSRWLockShared(&g_admLock);
    return ready;
}

bool ArmFinalStandOpenAdmission(const FinalStandOpenAdmissionContext& ctx) {
    if ((ctx.expectedHumans != 2u && ctx.expectedHumans != 3u) ||
        ctx.guestCount != ctx.expectedHumans - 1u ||
        !lss::open_sync::IsValidAccountUid(ctx.hostUidLo, ctx.hostUidHi) ||
        ctx.hostHeroIndex >= AuthoredHeroCount() || !ctx.freezeGeneration) {
        return false;
    }
    for (unsigned g = 0u; g < ctx.guestCount; ++g) {
        if (!lss::open_sync::IsValidAccountUid(ctx.guestUidLo[g], ctx.guestUidHi[g]) ||
            ctx.guestHeroIndex[g] >= AuthoredHeroCount()) {
            return false;
        }
    }
    AcquireSRWLockExclusive(&g_admLock);
    if (!g_installed) {
        ReleaseSRWLockExclusive(&g_admLock);
        return false;
    }
    if (ctx.isHost && !g_validatedBlock && !AllocateValidatedBlock(g_imageBase)) {
        ReleaseSRWLockExclusive(&g_admLock);
        return false;
    }
    g_ctx = ctx;
    g_armed = true;
    ReleaseSRWLockExclusive(&g_admLock);
    return true;
}

void DisarmFinalStandOpenAdmission(unsigned imageBase, bool rollbackHostAsync) {
    AcquireSRWLockExclusive(&g_admLock);
    if (rollbackHostAsync) RollbackHostAsyncLocked(imageBase ? imageBase : g_imageBase);
    g_armed = false;
    g_ctx = {};
    g_hostRaceSwapped = false;
    g_hostRaceSwappedRow = 0u;
    g_hostRaceSavedKey = 0u;
    ReleaseSRWLockExclusive(&g_admLock);
}

bool ApplyFinalStandOpenMapName(unsigned imageBase, const char* scenarioKey) {
    if (!imageBase || !scenarioKey || !*scenarioKey) return false;
    const size_t keyLen = strnlen(scenarioKey, lss::ui::kLocalMatchMapKeyCapacity);
    if (!keyLen || keyLen >= lss::ui::kLocalMatchMapKeyCapacity) return false;

    wchar_t wideBuf[lss::ui::kLocalMatchMapKeyCapacity] = {};
    const int units = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, scenarioKey,
                                          static_cast<int>(keyLen), wideBuf, ARRAYSIZE(wideBuf) - 1u);
    if (units <= 0 || units >= static_cast<int>(ARRAYSIZE(wideBuf))) return false;
    wideBuf[units] = L'\0';

    unsigned manager = 0u;
    if (!ReadU32(imageBase + kNetworkManagerPtrRva, &manager) || !manager ||
        manager > 0xFFFFFFFFu - (kMatchInternalOff + 0x10u)) {
        return false;
    }
    const unsigned ps = manager + dow2::kPartyServiceOffset;
    unsigned psVt = 0u, setterTarget = 0u;
    if (!ReadU32(ps, &psVt) || psVt != imageBase + kPartyServiceVtableRva ||
        !ReadU32(psVt + kPartyServiceSetterSlotOff, &setterTarget) ||
        setterTarget != imageBase + kSetMapNameRva) {
        return false;
    }
    unsigned rec0 = 0u, uidLo = 0u, uidHi = 0u;
    if (!FindLivePartyRecord(imageBase, ps, &rec0, &uidLo, &uidHi)) {
        return false;
    }

    const lss::ui::LocalMatchMapWideDescriptor desc = {
        wideBuf, static_cast<unsigned>(units + 1), static_cast<unsigned>(units)
    };
    using SetMapNameFn = void (__stdcall *)(void*, unsigned, unsigned,
                                            const lss::ui::LocalMatchMapWideDescriptor*);
    reinterpret_cast<SetMapNameFn>(setterTarget)(reinterpret_cast<void*>(ps), uidLo, uidHi, &desc);

    unsigned storedWide = 0u, storedCap = 0u, storedUnits = 0u;
    if (!ReadU32(rec0 + kRecordWideDataOff, &storedWide) ||
        !ReadU32(rec0 + kRecordWideCapOff, &storedCap) ||
        !ReadU32(rec0 + kRecordWideCountOff, &storedUnits) ||
        !storedWide || storedUnits != static_cast<unsigned>(units) ||
        storedCap < storedUnits + 1u ||
        !RangeReadable(storedWide, (storedUnits + 1u) * sizeof(wchar_t))) {
        return false;
    }
    return memcmp(reinterpret_cast<const void*>(storedWide), wideBuf,
                  (storedUnits + 1u) * sizeof(wchar_t)) == 0;
}

} // namespace lss::final_stand
