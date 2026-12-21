#include "final_stand_local_host.h"

#include "../../../../adapters/dow2/runtime/game_image/native_memory_guard.h"
#include "../../../../adapters/dow2/ui/hero_selection/callbacks/native_hero_movie_callbacks.h"
#include "../../../../adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include <string.h>

namespace lss::final_stand {
namespace {

// The native Last Stand serializer passes the selected inventory row to the
// race lookup. SetPlayerRace obtains the canonical alias from that race ID.
constexpr unsigned kRaceFromInventoryRowRva = 0x003DDD10u;
constexpr unsigned kRaceAliasFromIdRva = 0x003A02C0u;
constexpr unsigned kPropertyBagManagerIatRva = 0x00B88130u;
constexpr unsigned kUnknownRace = 0xFFu;

template <unsigned Size>
bool NativeRoutineMatches(unsigned image, unsigned address, const unsigned char (&bytes)[Size]) {
    return dow2::native_memory::PageExecutableInImage(address, image) &&
        dow2::native_memory::PageCovers(address, Size) &&
        memcmp(reinterpret_cast<const void*>(address), bytes, Size) == 0;
}

} // namespace

bool ReadLocalLastStandHostRace(unsigned imageBase, const dow2::NativeLastStandHostLoadout& host,
                                LocalLastStandHostRace* race) {
    if (!race) return false;
    *race = {};
    if (!imageBase || imageBase > UINT_MAX - kPropertyBagManagerIatRva) return false;

    unsigned char raceLookup[] = {0x53, 0x8B, 0x1D, 0, 0, 0, 0, 0x55, 0x56, 0x57, 0x6A, 0x04};
    const unsigned managerIat = imageBase + kPropertyBagManagerIatRva;
    memcpy(raceLookup + 3, &managerIat, sizeof(managerIat));
    constexpr unsigned char aliasLookup[] = {0x50, 0xE8, 0x8A, 0xFE, 0xFF, 0xFF, 0x50, 0x6A, 0x04};
    const unsigned lookupRace = imageBase + kRaceFromInventoryRowRva;
    const unsigned lookupAlias = imageBase + kRaceAliasFromIdRva;
    if (!NativeRoutineMatches(imageBase, lookupRace, raceLookup) ||
        !NativeRoutineMatches(imageBase, lookupAlias, aliasLookup)) return false;

    dow2::NativeLastStandHostLoadout current;
    if (!dow2::ReadNativeLastStandHostLoadout(imageBase, &current) || !(current == host)) return false;

    using RaceFromInventoryRow = unsigned (__stdcall *)(const dow2::NativeLastStandInventoryRecord*);
    const unsigned id = reinterpret_cast<RaceFromInventoryRow>(lookupRace)(current.selectedRow);
    if (id >= kUnknownRace) return false;

    // This native lookup takes the race ID in EAX and returns the alias in EAX.
    unsigned alias = id;
    asm volatile("call *%[lookup]" : "+a"(alias) : [lookup] "r"(lookupAlias) : "ecx", "edx", "cc", "memory");
    LocalLastStandHostRace resolved = {id, {}};
    if (!dow2::CopyNativeMoviePayload(reinterpret_cast<const char*>(alias), resolved.alias,
                                     sizeof(resolved.alias))) return false;
    *race = resolved;
    return true;
}

} // namespace lss::final_stand
