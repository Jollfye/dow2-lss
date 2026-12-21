#pragma once

#include "../../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"

namespace lss { struct HeroGear; }

namespace lss::ui {

struct HostNativeEditorIdentity;
struct NativeHeroCatalogueView;
using lss::dow2::NativeLastStandInventoryRecord;

struct NativeAiHeroEquipmentRecord {
    bool valid;
    bool hasGear;
    bool hasGearCells;
    unsigned panel, slot, generation, hero, nativeIndex, level, thread;
    unsigned gearCount, gear[7], gearCells[7];
    lss::dow2::NativeLastStandInventoryRecord record; // Stable module-owned value; never a stack/provider alias.
};

inline bool operator==(const NativeAiHeroEquipmentRecord& a, const NativeAiHeroEquipmentRecord& b) {
    if (a.valid != b.valid || a.hasGear != b.hasGear || a.hasGearCells != b.hasGearCells ||
        a.panel != b.panel || a.slot != b.slot || a.generation != b.generation ||
        a.hero != b.hero || a.nativeIndex != b.nativeIndex || a.level != b.level ||
        a.thread != b.thread || a.gearCount != b.gearCount ||
        a.record.heroPbg != b.record.heroPbg) {
        return false;
    }
    for (unsigned i = 0u; i < 7u; ++i) {
        if (a.gear[i] != b.gear[i] || a.gearCells[i] != b.gearCells[i] ||
            a.record.reserved[i] != b.record.reserved[i] ||
            a.record.gear[i].nativeItem != b.record.gear[i].nativeItem ||
            a.record.gear[i].flags != b.record.gear[i].flags) {
            return false;
        }
    }
    return true;
}

extern NativeAiHeroEquipmentRecord g_nativeAiHeroEquipment;

struct NativeCompanionHeroEquipment {
    lss::dow2::NativeLastStandInventoryRecord record;
    unsigned count;
};

inline constexpr unsigned kNativeAiGearCatalogueGetterVa = 0x004458A4u;
inline constexpr unsigned kNativeAiGearOrdinalLookupVa = 0x008357E0u;

inline constexpr unsigned kNativeWargearDefaultProducerVa = 0x007E1110u;
inline constexpr unsigned kNativeWargearCanEquipVa = 0x007E1420u;
inline constexpr unsigned kNativeWargearAssignVa = 0x007E04C0u;
inline constexpr unsigned kNativeWargearSanitizeVa = 0x007E17C0u;
inline constexpr unsigned kNativeWargearLevelGetterVa = 0x007E1930u;

struct NativeWargearLoadoutAccess {
    bool (*preflight)(unsigned hero, NativeHeroCatalogueView*, const char** why);
    bool (*mapLoadout)(unsigned hero, unsigned level, const unsigned* gear, unsigned gearCount, const char** why,
                       const unsigned* gearCells, NativeLastStandInventoryRecord*, unsigned* ordinalsByCell);
    bool (*validCells)(const NativeLastStandInventoryRecord&, const unsigned* ordinalsByCell, unsigned hero,
                       unsigned level, const char** why, bool verifiedNativeDefault);
    bool (*validLoadout)(unsigned hero, unsigned level, const unsigned* gear, unsigned count,
                         const char** why, const unsigned* cells);
};

const NativeWargearLoadoutAccess& WargearLoadoutAccess();

bool ProduceNativeAiDefaultCurrentRecord(NativeLastStandInventoryRecord* record, const char** refusalOut = nullptr);
bool ReadNativeRecordGearValues(unsigned hero, unsigned level, unsigned catalogue,
                                const NativeLastStandInventoryRecord& record,
                                bool verifiedNativeDefault, lss::HeroGear* gear,
                                const char** refusalOut);

bool NativeAiTauDefaultShieldItemIdentity(unsigned item);
bool MatchesNativeTauDefaultShield(unsigned hero, unsigned cell, const lss::dow2::NativeLastStandGearPair& actual,
                                   const lss::dow2::NativeLastStandGearPair& nativeDefault);
bool NativeAiRecordCellsValid(const NativeLastStandInventoryRecord& record,
                              const unsigned ordinalsByCell[7], unsigned heroIndex,
                              unsigned level, const char** why, bool verifiedNativeDefault = false);
bool NativeAiMappedLoadoutValid(unsigned heroIndex, unsigned level, const unsigned* gear,
                                unsigned gearCount, const char** why, const unsigned* gearCells,
                                NativeLastStandInventoryRecord* recordOut = nullptr,
                                unsigned* ordinalsByCellOut = nullptr);

bool ReadNativeAiGearItemIdentity(unsigned item, unsigned ordinal,
                                  unsigned* nativeTypeOut, unsigned* rawSlotOut,
                                  const char** refusalOut, unsigned* definitionOut = nullptr,
                                  bool verifiedNativeDefault = false);
bool NativeAiGearCategoryForDefinition(unsigned nativeType, unsigned rawSlot, unsigned* categoryOut);
bool NativeAiGearCellCategoryMatches(unsigned cell, unsigned category);
bool ReadNativeAiSavedGearCell(unsigned item, unsigned ordinal, unsigned heroPbg,
                               unsigned* cellOut, unsigned* categoryOut, unsigned* twoHandOut,
                               const char** refusalOut, unsigned accessoryCell = 0xFFFFFFFFu,
                               bool verifiedNativeDefault = false);
bool NativeGearRecordCellsValid(const lss::dow2::NativeLastStandInventoryRecord& record,
                                const unsigned ordinalsByCell[7], unsigned heroIndex,
                                unsigned level, const char** why, bool verifiedNativeDefault);
bool MapNativeGearOrdinals(unsigned heroIndex, unsigned heroPbg, unsigned level, const unsigned* gear,
                           unsigned gearCount, const unsigned* gearCells, const char** why,
                           lss::dow2::NativeLastStandInventoryRecord& record, unsigned (&ordinalsByCell)[7]);

}  // namespace lss::ui
