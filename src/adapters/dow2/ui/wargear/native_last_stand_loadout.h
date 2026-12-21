#pragma once

namespace lss::dow2 {

inline constexpr unsigned kNativeLastStandGearCells = 7u;

struct NativeLastStandGearPair {
    unsigned nativeItem;
    unsigned flags;

    // Two boolean bytes precede the padding in the native cell.
    unsigned SemanticFlags() const { return flags & 0xFFFFu; }
    bool SemanticFlagsValid() const {
        const unsigned value = SemanticFlags();
        return nativeItem ? (value & 0xFFu) <= 1u && (value >> 8) <= 1u : value == 0u;
    }
};

struct NativeLastStandInventoryRecord {
    unsigned heroPbg;
    unsigned reserved[7];
    NativeLastStandGearPair gear[kNativeLastStandGearCells];
};

struct NativeHeroMovieView;

struct NativeLastStandHostLoadout {
    const NativeLastStandInventoryRecord* selectedRow;
    unsigned heroPbg;
    NativeLastStandGearPair gear[kNativeLastStandGearCells];

    bool operator==(const NativeLastStandHostLoadout& other) const;
};

// Copy the selected inventory row on the verified game's UI thread.
// Consume its native asset references during the current UI action.
bool ReadNativeLastStandHostLoadout(unsigned imageBase, NativeLastStandHostLoadout* loadout);
bool ReadNativeLastStandHeroLoadout(unsigned imageBase, const NativeHeroMovieView& view,
                                   unsigned heroPbg, NativeLastStandHostLoadout* loadout);
bool ReadNativeLastStandHostLevel(unsigned imageBase, const NativeLastStandHostLoadout& host, unsigned* level);
// On the game UI thread, read the prestige threshold from the unique native
// inventory row for this hero. Missing or ambiguous records give no unlocks.
unsigned ReadNativeLastStandHeroPrestige(unsigned imageBase, unsigned heroPbg);
bool ReadNativeLastStandWargearIcon(unsigned imageBase, unsigned item, char* path, unsigned capacity);

} // namespace lss::dow2
