#include "native_last_stand_loadout.h"

#include <limits.h>
#include <stddef.h>
#include <string.h>

#include "../../runtime/game_image/native_last_stand_manager.h"
#include "../../runtime/game_image/native_memory_guard.h"
#include "../hero_selection/callbacks/native_hero_movie_callbacks.h"
#include "../hero_selection/roster/native_hero_roster.h"

namespace lss::dow2 {
namespace {

using native_memory::ReadNativeWord;

constexpr unsigned kInventoryProviderOffset = 0x10u;

struct NativeInventorySelection {
    unsigned begin;
    unsigned end;
    unsigned capacity;
    unsigned selectedRow;
};

bool CopyNativeInventorySelection(unsigned imageBase, NativeInventorySelection* selection) {
    unsigned manager = 0u, provider = 0u;
    if (!imageBase || imageBase > UINT_MAX - kLastStandManagerRva ||
        !ReadNativeWord(imageBase + kLastStandManagerRva, &manager) || !manager ||
        manager > UINT_MAX - kInventoryProviderOffset ||
        !ReadNativeWord(manager + kInventoryProviderOffset, &provider) ||
        !native_memory::RangeReadable(provider, sizeof(*selection))) return false;

    *selection = *reinterpret_cast<const NativeInventorySelection*>(provider);
    return selection->end > selection->begin && selection->capacity >= selection->end &&
        (selection->begin | selection->end | selection->capacity) % sizeof(unsigned) == 0u &&
        native_memory::RangeReadable(selection->begin, selection->end - selection->begin);
}

const NativeLastStandInventoryRecord* ReadHeroInventoryRecord(unsigned image, const NativeHeroMovieView& view) {
    NativeHeroMovieView current;
    NativeInventorySelection selection;
    if (!ReadCurrentNativeHeroSelection(image, &current) || !(current == view) ||
        !CopyNativeInventorySelection(image, &selection) ||
        view.nativeItem >= (selection.end - selection.begin) / sizeof(unsigned)) return nullptr;

    const unsigned address = reinterpret_cast<const unsigned*>(selection.begin)[view.nativeItem];
    return native_memory::RangeReadable(address, sizeof(NativeLastStandInventoryRecord))
        ? reinterpret_cast<const NativeLastStandInventoryRecord*>(address) : nullptr;
}

bool CopyNativeLoadout(const NativeLastStandInventoryRecord* record, NativeLastStandHostLoadout* loadout) {
    if (!native_memory::RangeReadable(record->heroPbg, sizeof(unsigned))) return false;
    NativeLastStandHostLoadout captured = {record, record->heroPbg, {}};
    for (unsigned cell = 0; cell < kNativeLastStandGearCells; ++cell) {
        const auto& gear = record->gear[cell];
        if (!gear.SemanticFlagsValid() ||
            (gear.nativeItem && !native_memory::RangeReadable(gear.nativeItem, sizeof(unsigned)))) return false;
        captured.gear[cell] = {gear.nativeItem, gear.SemanticFlags()};
    }
    *loadout = captured;
    return true;
}

unsigned NativeInventoryRank(unsigned imageBase, const NativeLastStandInventoryRecord& profile) {
    constexpr unsigned rva = 0x003E1930u;
    constexpr unsigned char prefix[] = {0x51, 0x53, 0x55, 0x8B, 0x6C, 0x24, 0x10, 0x56, 0x8B, 0x75, 0x00};
    constexpr unsigned returnOffset = 0x7Au;
    constexpr unsigned char suffix[] = {0x5E, 0x5D, 0x5B, 0x59, 0xC2, 0x04, 0x00};
    const unsigned experienceBits = profile.reserved[0];
    if (!imageBase || imageBase > UINT_MAX - rva - returnOffset - sizeof(suffix) ||
        (experienceBits & 0x80000000u) || (experienceBits & 0x7F800000u) == 0x7F800000u) return 0u;
    const unsigned getter = imageBase + rva;
    if (!native_memory::PageExecutableInImage(getter, imageBase) ||
        !native_memory::RangeReadable(getter, returnOffset + sizeof(suffix)) ||
        memcmp(reinterpret_cast<const void*>(getter), prefix, sizeof(prefix)) ||
        memcmp(reinterpret_cast<const void*>(getter + returnOffset), suffix, sizeof(suffix))) return 0u;
    using ReadLevel = unsigned (__stdcall *)(const NativeLastStandInventoryRecord*);
    return reinterpret_cast<ReadLevel>(getter)(&profile);
}

} // namespace

bool NativeLastStandHostLoadout::operator==(const NativeLastStandHostLoadout& other) const {
    if (selectedRow != other.selectedRow || heroPbg != other.heroPbg) return false;
    for (unsigned cell = 0; cell < kNativeLastStandGearCells; ++cell) {
        if (gear[cell].nativeItem != other.gear[cell].nativeItem ||
            gear[cell].SemanticFlags() != other.gear[cell].SemanticFlags()) return false;
    }
    return true;
}

bool ReadNativeLastStandHostLoadout(unsigned imageBase, NativeLastStandHostLoadout* loadout) {
    if (!loadout) return false;
    *loadout = {};
    NativeInventorySelection selection;
    if (!CopyNativeInventorySelection(imageBase, &selection) ||
        !native_memory::RangeReadable(selection.selectedRow, sizeof(NativeLastStandInventoryRecord))) return false;

    const auto* rows = reinterpret_cast<const unsigned*>(selection.begin);
    const unsigned count = (selection.end - selection.begin) / sizeof(unsigned);
    unsigned matches = 0u;
    for (unsigned row = 0; row < count; ++row) {
        if (rows[row] == selection.selectedRow) ++matches;
    }
    if (matches != 1u) return false;

    return CopyNativeLoadout(reinterpret_cast<const NativeLastStandInventoryRecord*>(selection.selectedRow), loadout);
}

unsigned ReadNativeLastStandHeroPrestige(unsigned imageBase, unsigned heroPbg) {
    static_assert(offsetof(NativeLastStandInventoryRecord, reserved) + sizeof(unsigned) == 8u);
    NativeInventorySelection selection;
    if (!heroPbg || !CopyNativeInventorySelection(imageBase, &selection)) return 0u;
    const unsigned count = (selection.end - selection.begin) / sizeof(unsigned);
    if (count > kNativeHeroSelectorCapacity) return 0u;
    const auto* rows = reinterpret_cast<const unsigned*>(selection.begin);
    const NativeLastStandInventoryRecord* match = nullptr;
    for (unsigned index = 0u; index < count; ++index) {
        if (!native_memory::RangeReadable(rows[index], sizeof(NativeLastStandInventoryRecord))) return 0u;
        const auto* row = reinterpret_cast<const NativeLastStandInventoryRecord*>(rows[index]);
        if (row->heroPbg != heroPbg) continue;
        if (match) return 0u;
        match = row;
    }
    // The native prestige inventory producer compares the zero-based group
    // number to row+8 as a signed integer. Group zero has no awards.
    return match && match->reserved[1] <= INT_MAX ? match->reserved[1] : 0u;
}

bool ReadNativeLastStandHeroLoadout(unsigned imageBase, const NativeHeroMovieView& view,
                                   unsigned heroPbg, NativeLastStandHostLoadout* loadout) {
    if (!loadout) return false;
    *loadout = {};
    if (!heroPbg || view.memberRow > 2u) return false;
    const auto* record = ReadHeroInventoryRecord(imageBase, view);
    NativeLastStandHostLoadout captured;
    if (!record || record->heroPbg != heroPbg || !CopyNativeLoadout(record, &captured) ||
        ReadHeroInventoryRecord(imageBase, view) != record) return false;
    *loadout = captured;
    return true;
}

bool ReadNativeLastStandWargearIcon(unsigned imageBase, unsigned item, char* path, unsigned capacity) {
    constexpr unsigned kWargearType = 0x15u;
    constexpr unsigned kWargearPropertyKeyRva = 0xF01A8Cu;
    constexpr unsigned kIconOffset = 0x25Cu;
    struct Property { unsigned key; unsigned data; };

    unsigned type = 0u, properties = 0u, count = 0u;
    unsigned char loaded = 0u;
    if (!imageBase || imageBase > UINT_MAX - kWargearPropertyKeyRva || !item || item > UINT_MAX - 0x55u ||
        !ReadNativeWord(item + 0x4Cu, &type) || type != kWargearType ||
        !native_memory::ReadU8(item + 0x55u, &loaded) || !loaded ||
        !ReadNativeWord(item + 0x0Cu, &properties) || !ReadNativeWord(item + 0x10u, &count) ||
        !count || count > 128u || !native_memory::RangeReadable(properties, count * sizeof(Property))) return false;

    const unsigned key = imageBase + kWargearPropertyKeyRva;
    const auto* entries = reinterpret_cast<const Property*>(properties);
    for (unsigned index = 0u; index < count; ++index) {
        const auto& entry = entries[index];
        if (entry.key != key) continue;
        return entry.data && entry.data <= UINT_MAX - kIconOffset &&
            CopyNativeMoviePayload(reinterpret_cast<const char*>(entry.data + kIconOffset), path, capacity);
    }
    return false;
}

bool ReadNativeHeroMovieLevel(unsigned imageBase, const NativeHeroMovieView& view,
                              unsigned heroPbg, unsigned* level) {
    if (!level) return false;
    *level = 0u;
    if (!heroPbg) return false;

    const auto* record = ReadHeroInventoryRecord(imageBase, view);
    if (!record) return false;
    const auto profile = *record;
    if (profile.heroPbg != heroPbg) return false;
    const unsigned rank = NativeInventoryRank(imageBase, profile);
    NativeHeroMovieView current;
    if (!rank || !ReadCurrentNativeHeroSelection(imageBase, &current) || !(current == view)) return false;
    *level = rank;
    return true;
}

bool ReadNativeLastStandHostLevel(unsigned imageBase, const NativeLastStandHostLoadout& host, unsigned* level) {
    if (!level) return false;
    *level = 0u;
    NativeLastStandHostLoadout current;
    if (!ReadNativeLastStandHostLoadout(imageBase, &current) || !(host == current)) return false;
    const auto profile = *current.selectedRow;
    const unsigned rank = NativeInventoryRank(imageBase, profile);
    if (!rank || !ReadNativeLastStandHostLoadout(imageBase, &current) || !(host == current)) return false;
    *level = rank;
    return true;
}

} // namespace lss::dow2
