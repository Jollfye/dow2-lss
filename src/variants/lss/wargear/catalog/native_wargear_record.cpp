#include "native_wargear_record.h"

#include <string.h>
#include <windows.h>

#include "../../../../adapters/dow2/ui/hero_selection/roster/hero_selection_roster_identity.h"
#include "../../../../adapters/dow2/ui/hero_selection/roster/native_hero_roster.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include "../../../../core/model/heroes/companion_profile.h"
#include "../../../../core/model/wargear/gear_catalog.h"
#include "../../../../core/model/wargear/stock_prestige_wargear.h"
#include "../../../../core/model/heroes/hero_identity.h"
#include "../../../../core/model/rules/last_stand_settings.h"
#include "../../hero_selection/roster/lss_hero_roster.h"
#include "../../runtime/game_image/native_game_image.h"
#include "../../runtime/game_image/native_runtime_access.h"
#include "native_wargear_catalogue.h"

namespace lss::ui {
using lss::dow2::NativeLastStandGearPair;

NativeAiHeroEquipmentRecord g_nativeAiHeroEquipment = {};

namespace {

// Expected art comes from the standalone catalogue packaged with the module.
#include "companion_expected_art_by_ordinal.inc"

constexpr unsigned kNativeGearArtCount =
    sizeof(kNativeAiGearExpectedArtByOrdinal) / sizeof(kNativeAiGearExpectedArtByOrdinal[0]);

struct NativeWargearRecordAccess {
    bool (*isDefaultShield)(unsigned item);
    bool (*verifiedImage)();
    bool (*onEngineThread)();
};

}  // namespace

static bool ReadNativeWargearFilename(unsigned getterVa, unsigned pbg,
                                           const char** filenameOut) {
    if (filenameOut) *filenameOut = 0;
    if (!getterVa || !pbg || !filenameOut ||
        !ExecutableRange(getterVa, 1u) || pbg > 0xFFFFFFFFu - 0x58u ||
        !ReadableRange(pbg + 0x4Cu, 0x0Du) ||
        *(const unsigned*)(pbg + 0x4Cu) != 0x15u ||
        *(const unsigned char*)(pbg + 0x55u) == 0u) return false;
    typedef const char* (__thiscall *GetFilenameFn)(void* pbg);
    GetFilenameFn getFilename = (GetFilenameFn)(ULONG_PTR)getterVa;
    // PBG type/load and SimEngine IAT/module ownership were checked before this call.
    *filenameOut = getFilename((void*)(ULONG_PTR)pbg);
    return true;
}

static bool NativeWargearFilenamePrintableAscii(const char* filename) {
    if (!filename || !filename[0]) return false;
    const unsigned char* cursor = (const unsigned char*)filename;
    for (; *cursor; ++cursor)
        if (*cursor < 0x20u || *cursor > 0x7Eu) return false;
    return true;
}

static bool CopyWargearFilename(unsigned item, char (&filename)[512]) {
    unsigned getter = 0u, simEngine = 0u;
    const char* nativeFilename = nullptr;
    return ResolveNativeWargearFilenameGetter(&getter, &simEngine, nullptr) &&
        ReadNativeWargearFilename(getter, item, &nativeFilename) && nativeFilename &&
        lss::dow2::CopyNativeHeroFilename((unsigned)(ULONG_PTR)nativeFilename, filename, sizeof(filename)) &&
        NativeWargearFilenamePrintableAscii(filename);
}

// The Tau commander starts with a shield that has no catalogue ordinal or list row.
bool NativeAiTauDefaultShieldItemIdentity(unsigned item) {
    char filename[512] = {};
    return CopyWargearFilename(item, filename) &&
        lstrcmpA(filename, "wargear\\wargear\\core\\race_tau\\weapon_ranged\\survive\\shield_default") == 0;
}

bool MatchesNativeTauDefaultShield(unsigned hero, unsigned cell, const lss::dow2::NativeLastStandGearPair& actual,
                                   const lss::dow2::NativeLastStandGearPair& nativeDefault) {
    return hero == lss::HERO_SHAS_O_COMMANDER && cell == 6u && actual.nativeItem &&
        actual.SemanticFlags() == 0x100u && memcmp(&actual, &nativeDefault, sizeof(actual)) == 0 &&
        NativeAiTauDefaultShieldItemIdentity(actual.nativeItem);
}

static const NativeWargearRecordAccess& WargearRecordAccess() {
    static constexpr NativeWargearRecordAccess access = {
        &NativeAiTauDefaultShieldItemIdentity,
        &VerifiedStandaloneGameImage,
        []() {
            const DWORD engineThread = NativeEngineThreadId();
            return engineThread && GetCurrentThreadId() == engineThread;
        },
    };
    return access;
}

bool NativeAiRecordCellsValid(const NativeLastStandInventoryRecord& record,
                               const unsigned ordinalsByCell[7], unsigned heroIndex,
                               unsigned level, const char** why,
                                bool verifiedNativeDefault) {
    const DWORD engineThread = NativeEngineThreadId();
    if (why) *why = "native_cell_hero_level_or_join";
    if (!ordinalsByCell || heroIndex >= lss::kHeroCount || level < 1u || level > 20u ||
        !engineThread || GetCurrentThreadId() != engineThread || !record.heroPbg)
        return false;
    unsigned currentPbg = 0u;
    if (!NativeDefaultCurrentHero(heroIndex, &currentPbg) || currentPbg != record.heroPbg) {
        if (why) *why = "native_cell_current_resource_refused";
        return false;
    }
    return NativeGearRecordCellsValid(record, ordinalsByCell, heroIndex, level, why, verifiedNativeDefault);
}

bool NativeAiMappedLoadoutValid(unsigned heroIndex, unsigned level,
                                const unsigned* gear, unsigned gearCount, const char** why,
                                const unsigned* gearCells, NativeLastStandInventoryRecord* recordOut,
                                unsigned* ordinalsByCellOut) {
    const DWORD engineThread = NativeEngineThreadId();
    if (why) *why = "native_mapped_cells_context_unproved";
    if (!gear || gearCount < 2u || gearCount > 7u ||
        heroIndex >= lss::kHeroCount || level < 1u || level > 20u ||
        !g_gameImage || g_testEngine || lstrcmpiA(g_seenSha256, kExeSha256) != 0 ||
        !engineThread || GetCurrentThreadId() != engineThread) return false;
    unsigned currentPbg = 0u;
    if (!NativeDefaultCurrentHero(heroIndex, &currentPbg)) {
        if (why) *why = "native_mapped_cells_current_resource_refused";
        return false;
    }
    NativeLastStandInventoryRecord record = {};
    unsigned ordinalsByCell[7];
    if (!MapNativeGearOrdinals(heroIndex, currentPbg, level, gear, gearCount,
                               gearCells, why, record, ordinalsByCell) ||
        !NativeAiRecordCellsValid(record, ordinalsByCell, heroIndex, level, why)) return false;
    if (recordOut) *recordOut = record;
    if (ordinalsByCellOut) memcpy(ordinalsByCellOut, ordinalsByCell, sizeof(ordinalsByCell));
    return true;
}

bool ReadNativeAiGearItemIdentity(unsigned item, unsigned ordinal,
                                  unsigned* nativeTypeOut, unsigned* rawSlotOut,
                                  const char** refusalOut, unsigned* definitionOut,
                                  bool verifiedNativeDefault) {
    if (definitionOut) *definitionOut = 0u;
    if (refusalOut) *refusalOut = "item_unreadable";
    if (!item || item > 0xFFFFFFFFu - 0x58u ||
        !ReadableRange(item + 0x4Cu, 0x0Du)) return false;
    if (*(const unsigned*)(item + 0x4Cu) != 0x15u) {
        if (refusalOut) *refusalOut = "item_not_pbg_type_15";
        return false;
    }
    if (*(const unsigned char*)(item + 0x55u) == 0u) {
        if (refusalOut) *refusalOut = "item_not_loaded";
        return false;
    }
    if (!ReadableRange(item + 0x0Cu, 8u)) {
        if (refusalOut) *refusalOut = "property_header_unreadable";
        return false;
    }
    const unsigned propertyBase = *(const unsigned*)(item + 0x0Cu);
    const unsigned propertyCount = *(const unsigned*)(item + 0x10u);
    if (propertyCount > 64u || (propertyCount && !propertyBase) ||
        (propertyCount && propertyBase > 0xFFFFFFFFu - propertyCount * 8u) ||
        (propertyCount && !ReadableRange(propertyBase, propertyCount * 8u))) {
        if (refusalOut) *refusalOut = "property_table_bounds";
        return false;
    }
    unsigned definition = 0u;
    unsigned matches = 0u;
    for (unsigned i = 0u; i < propertyCount; ++i) {
        const unsigned entry = propertyBase + i * 8u;
        const unsigned key = *(const unsigned*)entry;
        if (key == kNativeWargearPropertyTag) {
            definition = *(const unsigned*)(entry + 4u);
            ++matches;
        }
    }
    if (matches != 1u || !definition ||
        definition > 0xFFFFFFFFu - 0x80u ||
        !ReadableRange(definition + 0x78u, 8u)) {
        if (refusalOut) *refusalOut = matches == 0u ?
            "wargear_property_missing" : "wargear_property_duplicate_or_unreadable";
        return false;
    }
    if (ordinal == 0xFFFFFFFFu) {
        // The full native filename is the identity for this noncatalogue default;
        // indexed items keep their original ordinal/art join below. Authored slot2
        // is native raw slot1; the existing cell reader still checks overrides/handedness.
        if (!verifiedNativeDefault || !WargearRecordAccess().isDefaultShield(item) ||
            *(const unsigned*)(definition + 0x78u) != 0u ||
            *(const unsigned*)(definition + 0x7Cu) != 1u) {
            if (refusalOut) *refusalOut = "tau_native_default_identity_type_or_slot";
            return false;
        }
    } else {
        if (ordinal >= kNativeGearArtCount || !kNativeAiGearExpectedArtByOrdinal[ordinal]) {
            if (refusalOut) *refusalOut = "expected_art_missing";
            return false;
        }
        const unsigned prestige = StandalonePrestigeWargearRank(ordinal);
        if (prestige) {
            const NativeGearRule* rule = NativeGearRuleFor(ordinal);
            char blueprint[512] = {};
            if (!rule || !CopyWargearFilename(item, blueprint) ||
                lss::StockPrestigeWargearRank(lss::HeroBlueprint(rule->hero), blueprint) != prestige) {
                if (refusalOut) *refusalOut = "prestige_blueprint_mismatch";
                return false;
            }
        }
        const char* expectedArt = kNativeAiGearExpectedArtByOrdinal[ordinal];
        const unsigned expectedArtLength = (unsigned)lstrlenA(expectedArt);
        if (expectedArtLength == 0u || expectedArtLength > 256u ||
            definition > 0xFFFFFFFFu - (0x25Cu + expectedArtLength + 1u) ||
            !ReadableRange(definition + 0x25Cu, expectedArtLength + 1u) ||
            memcmp((const void*)(ULONG_PTR)(definition + 0x25Cu), expectedArt,
                   expectedArtLength + 1u) != 0) {
            if (refusalOut) *refusalOut = "ordinal_art_readback_mismatch";
            return false;
        }
    }
    if (nativeTypeOut) *nativeTypeOut = *(const unsigned*)(definition + 0x78u);
    if (rawSlotOut) *rawSlotOut = *(const unsigned*)(definition + 0x7Cu);
    if (definitionOut) *definitionOut = definition;
    if (refusalOut) *refusalOut = "none";
    return true;
}

bool NativeAiGearCategoryForDefinition(unsigned nativeType, unsigned rawSlot,
                                       unsigned* categoryOut) {
    if (!categoryOut) return false;
    // Only the five observed (nativeType, slotIndexMinusOne) pairs are classified.
    // rawSlot 0 means the observed null slot; rawSlot 1 means slotIndexMinusOne 0.
    if (nativeType == 0u && (rawSlot == 0u || rawSlot == 1u)) {
        *categoryOut = 0u;
        return true;
    }
    if (nativeType == 1u && rawSlot == 0u) {
        *categoryOut = 1u;
        return true;
    }
    if (nativeType == 2u && rawSlot == 0u) {
        *categoryOut = 2u;
        return true;
    }
    if (nativeType == 3u && rawSlot == 0u) {
        *categoryOut = 3u;
        return true;
    }
    return false;
}

// The stock assignment's physical cell families, from 7E04C0/query_9 assembly.
// Accessories require an explicit cell; this route never guesses 7E0670 auto-placement.
bool NativeAiGearCellCategoryMatches(unsigned cell, unsigned category) {
    return (category == 0u && (cell == 5u || cell == 6u)) ||
        (category == 1u && cell == 3u) || (category == 2u && cell < 3u) ||
        (category == 3u && cell == 4u);
}

// Read-only transcription of the stock assignment's weapon, ARMOR, accessory and commander cases.
// 7E04F2 supplies record->heroPbg as ESI to 7F2570/7F25A0; those getters use
// one matching definition+434..438 override, otherwise definition+7C/+80.
// No engine assignment, getter, or shared-provider mutator is called here.
bool ReadNativeAiSavedGearCell(unsigned item, unsigned ordinal, unsigned heroPbg,
                               unsigned* cellOut, unsigned* categoryOut,
                               unsigned* twoHandOut, const char** refusalOut,
                               unsigned accessoryCell, bool verifiedNativeDefault) {
    if (refusalOut) *refusalOut = "saved_native_slot_map_unproved";
    if (!cellOut || !categoryOut || !twoHandOut || !heroPbg) return false;
    *cellOut = 0xFFFFFFFFu;
    *categoryOut = 0xFFFFFFFFu;
    *twoHandOut = 0xFFFFFFFFu;
    unsigned nativeType = 0u, rawSlot = 0u, definition = 0u;
    if (!ReadNativeAiGearItemIdentity(item, ordinal, &nativeType, &rawSlot,
            refusalOut, &definition, verifiedNativeDefault) ||
        !NativeAiGearCategoryForDefinition(nativeType, rawSlot, categoryOut)) return false;
    if (nativeType == 1u && *categoryOut == 1u) {
        *cellOut = 3u; // Stock 7E05F1: current record +38.
        *twoHandOut = 0u;
        if (refusalOut) *refusalOut = "none";
        return true;
    }
    if (nativeType == 2u && *categoryOut == 2u) {
        if (accessoryCell >= 3u) {
            if (refusalOut) *refusalOut = "saved_accessory_explicit_cell_required";
            return false;
        }
        *cellOut = accessoryCell; // Stock 7E05FD..7E0634: explicit target0..2.
        *twoHandOut = 0u;
        if (refusalOut) *refusalOut = "none";
        return true;
    }
    if (nativeType == 3u && *categoryOut == 3u) {
        *cellOut = 4u; // Stock 7E0652: current record +40.
        *twoHandOut = 0u;
        if (refusalOut) *refusalOut = "none";
        return true;
    }
    if (nativeType != 0u || *categoryOut != 0u) {
        if (refusalOut) *refusalOut = "saved_cell_class_out_of_scope";
        return false;
    }
    if (definition > 0xFFFFFFFFu - 0x43Cu ||
        !ReadableRange(definition + 0x80u, 1u) ||
        !ReadableRange(definition + 0x434u, 8u)) {
        if (refusalOut) *refusalOut = "saved_weapon_override_header_unreadable";
        return false;
    }
    const unsigned begin = *(const unsigned*)(definition + 0x434u);
    const unsigned end = *(const unsigned*)(definition + 0x438u);
    if ((begin & 3u) || (end & 3u) || end < begin ||
        (end - begin) / sizeof(unsigned) > 64u ||
        (begin == 0u && end != 0u) ||
        (end != begin && (begin < 0x10000u || !ReadableRange(begin, end - begin)))) {
        if (refusalOut) *refusalOut = "saved_weapon_override_bounds_unproved";
        return false;
    }
    unsigned effectiveSlot = rawSlot;
    unsigned twoHand = *(const unsigned char*)(definition + 0x80u);
    unsigned matches = 0u;
    for (unsigned address = begin; address < end; address += sizeof(unsigned)) {
        const unsigned entry = *(const unsigned*)address;
        if (entry < 0x10000u || (entry & 3u) || entry > 0xFFFFFFFFu - 0x2Cu ||
            !ReadableRange(entry, 0x2Cu)) {
            if (refusalOut) *refusalOut = "saved_weapon_override_entry_unreadable";
            return false;
        }
        if (*(const unsigned*)entry != heroPbg) continue;
        if (++matches != 1u) {
            if (refusalOut) *refusalOut = "saved_weapon_hero_override_ambiguous";
            return false;
        }
        effectiveSlot = *(const unsigned*)(entry + 0x28u);
        twoHand = *(const unsigned char*)(entry + 0x24u);
    }
    if (effectiveSlot > 1u) {
        if (refusalOut) *refusalOut = "saved_weapon_effective_slot_not_main5_or_offhand6";
        return false;
    }
    if (twoHand > 1u) {
        if (refusalOut) *refusalOut = "saved_weapon_handedness_unproved";
        return false;
    }
    // Stock 7E059F/7E05D0: effective weapon slot0/1 -> record+48/+50, cells5/6.
    *cellOut = 5u + effectiveSlot;
    *twoHandOut = twoHand;
    if (refusalOut) *refusalOut = "none";
    return true;
}

bool NativeGearRecordCellsValid(const lss::dow2::NativeLastStandInventoryRecord& record,
                                const unsigned ordinalsByCell[7], unsigned heroIndex,
                                unsigned level, const char** why, bool verifiedNativeDefault) {
    unsigned mainTwoHand = 0xFFFFFFFFu, offhandTwoHand = 0xFFFFFFFFu;
    for (unsigned cell = 0u; cell < 7u; ++cell) {
        const lss::dow2::NativeLastStandGearPair& pair = record.gear[cell];
        if (!pair.nativeItem) {
            if (!pair.SemanticFlagsValid() || ordinalsByCell[cell] != 0xFFFFFFFFu) {
                if (why) *why = "native_empty_cell_has_flags_or_ordinal";
                return false;
            }
            continue;
        }
        if (!pair.SemanticFlagsValid()) {
            if (why) *why = "native_cell_flags_unproved";
            return false;
        }
        const unsigned flags = pair.SemanticFlags();
        const unsigned ordinal = ordinalsByCell[cell];
        const NativeGearRule* rule = NativeGearRuleFor(ordinal);
        const bool tauNativeDefault = ordinal == 0xFFFFFFFFu && heroIndex == lss::HERO_SHAS_O_COMMANDER &&
            cell == 6u && flags == 0x100u;
        if (!tauNativeDefault && (!rule || rule->hero != heroIndex || rule->minLevel > level)) {
            if (why) *why = "native_cell_ordinal_hero_or_level";
            return false;
        }
        for (unsigned earlier = 0u; earlier < cell; ++earlier) {
            if (record.gear[earlier].nativeItem &&
                (ordinalsByCell[earlier] == ordinal ||
                 record.gear[earlier].nativeItem == pair.nativeItem)) {
                if (why) *why = "native_cell_duplicate_item_or_ordinal";
                return false;
            }
        }
        unsigned nativeType = 0u, rawSlot = 0u, category = 0xFFFFFFFFu;
        const char* refusal = 0;
        if (!ReadNativeAiGearItemIdentity(pair.nativeItem, ordinal, &nativeType,
                &rawSlot, &refusal, NULL, verifiedNativeDefault)) {
            if (why) *why = refusal ? refusal : "native_cell_identity_unproved";
            return false;
        }
        if (!NativeAiGearCategoryForDefinition(nativeType, rawSlot, &category)) {
            if (why) *why = "native_cell_category_unproved";
            return false;
        }
        if (cell < 3u || cell == 4u) {
            // 7E0630 writes type2 to cells0..2; 7E0652 writes type3 to cell4.
            if (!((cell < 3u && nativeType == 2u && category == 2u) ||
                  (cell == 4u && nativeType == 3u && category == 3u))) {
                if (why) *why = "native_accessory_or_commander_cell_mismatch";
                return false;
            }
            continue;
        }
        unsigned mappedCell = 0xFFFFFFFFu, mappedCategory = 0xFFFFFFFFu;
        unsigned twoHand = 0xFFFFFFFFu;
        if (!ReadNativeAiSavedGearCell(pair.nativeItem, ordinal, record.heroPbg,
                &mappedCell, &mappedCategory, &twoHand, &refusal,
                0xFFFFFFFFu, verifiedNativeDefault)) {
            if (why) *why = refusal ? refusal : "native_cell_slot_map_unproved";
            return false;
        }
        if (mappedCell != cell || mappedCategory != category) {
            if (why) *why = "native_effective_cell_mismatch";
            return false;
        }
        if (cell == 5u) mainTwoHand = twoHand;
        if (cell == 6u) offhandTwoHand = twoHand;
    }
    if (!record.gear[3].nativeItem || !record.gear[5].nativeItem) {
        if (why) *why = "native_armor3_and_main5_required";
        return false;
    }
    if (record.gear[6].nativeItem && (mainTwoHand != 0u || offhandTwoHand != 0u)) {
        if (why) *why = "native_offhand_requires_one_handed_pair";
        return false;
    }
    if (why) *why = "valid";
    return true;
}

// The caller proves the loaded hero. Use the native catalogue and physical
// cells to assemble a private record without altering the active provider.
bool MapNativeGearOrdinals(unsigned heroIndex, unsigned heroPbg, unsigned level, const unsigned* gear,
                           unsigned gearCount, const unsigned* gearCells, const char** why,
                           lss::dow2::NativeLastStandInventoryRecord& record, unsigned (&ordinalsByCell)[7]) {
    const unsigned catalogueVa = NativeRuntimeVa(kNativeAiGearCatalogueGetterVa);
    const unsigned lookupVa = NativeRuntimeVa(kNativeAiGearOrdinalLookupVa);
    if (!ExecutableRange(catalogueVa, 1u) || !ExecutableRange(lookupVa, 1u)) {
        if (why) *why = "native_mapped_cells_catalogue_functions";
        return false;
    }
    typedef unsigned (__cdecl *CatalogueFn)(void);
    typedef unsigned (__stdcall *LookupFn)(unsigned, short);
    const unsigned catalogue = ((CatalogueFn)(ULONG_PTR)catalogueVa)();
    if (!catalogue || !ReadableRange(catalogue, sizeof(unsigned))) {
        if (why) *why = "native_mapped_cells_catalogue_unreadable";
        return false;
    }
    record = {};
    record.heroPbg = heroPbg;
    for (unsigned cell = 0u; cell < 7u; ++cell) ordinalsByCell[cell] = 0xFFFFFFFFu;
    unsigned accessoryCell = 0u;
    for (unsigned i = 0u; i < gearCount; ++i) {
        const NativeGearRule* rule = NativeGearRuleFor(gear[i]);
        if (!rule || rule->hero != heroIndex || rule->minLevel > level) {
            if (why) *why = "native_mapped_cells_ordinal_hero_or_level";
            return false;
        }
        const unsigned item = ((LookupFn)(ULONG_PTR)lookupVa)(catalogue, (short)gear[i]);
        unsigned cell = 0xFFFFFFFFu, category = 0xFFFFFFFFu, twoHand = 0xFFFFFFFFu;
        const char* refusal = 0;
        if (!ReadNativeAiSavedGearCell(item, gear[i], record.heroPbg,
                &cell, &category, &twoHand, &refusal,
                gearCells ? gearCells[i] : accessoryCell)) {
            if (why) *why = refusal ? refusal : "native_mapped_cells_slot_map_unproved";
            return false;
        }
        if (!NativeAiGearCellCategoryMatches(cell, category) || record.gear[cell].nativeItem ||
            (gearCells && cell != gearCells[i])) {
            if (why) *why = "native_mapped_cells_collision_or_layout";
            return false;
        }
        if (category == 2u) ++accessoryCell;
        record.gear[cell].nativeItem = item;
        ordinalsByCell[cell] = gear[i];
    }
    return true;
}

// The native producer writes equipment into a caller-owned inventory record.
bool ProduceNativeAiDefaultCurrentRecord(NativeLastStandInventoryRecord* record, const char** refusalOut) {
    const auto refuse = [&](const char* reason) -> bool {
        if (refusalOut) *refusalOut = reason;
        return false;
    };
    const unsigned producerVa = NativeRuntimeVa(kNativeWargearDefaultProducerVa);
    if (!record || sizeof(*record) != 0x58u) return refuse("producer_record_shape");
    if (!record->heroPbg || !ReadableRange(record->heroPbg, sizeof(unsigned)))
        return refuse("producer_hero_pbg");
    const auto& access = WargearRecordAccess();
    if (!access.verifiedImage()) return refuse("producer_build");
    if (!access.onEngineThread()) return refuse("producer_engine_thread");
    if (!ExecutableRange(producerVa, 1u)) return refuse("producer_code");
    const unsigned pbg = record->heroPbg;
    typedef void (__stdcall *DefaultGearFn)(NativeLastStandInventoryRecord*);
    ((DefaultGearFn)(ULONG_PTR)producerVa)(record);
    if (record->heroPbg != pbg) return refuse("producer_output_hero_pbg");
    return true;
}

bool ReadNativeRecordGearValues(unsigned hero, unsigned level, unsigned catalogue,
                                const NativeLastStandInventoryRecord& record,
                                bool verifiedNativeDefault, lss::HeroGear* gear,
                                const char** refusalOut) {
    const auto refuse = [&](const char* reason) -> bool {
        if (refusalOut) *refusalOut = reason;
        return false;
    };
    const auto& access = WargearLoadoutAccess();
    const unsigned getterVa = NativeRuntimeVa(kNativeAiGearCatalogueGetterVa);
    const unsigned lookupVa = NativeRuntimeVa(kNativeAiGearOrdinalLookupVa);
    if (!gear || !ExecutableRange(getterVa, 1u) || !ExecutableRange(lookupVa, 1u))
        return refuse("record_catalogue_code_or_output");
    typedef unsigned (__cdecl *CatalogueFn)(void);
    typedef unsigned (__stdcall *LookupFn)(unsigned, short);
    if (((CatalogueFn)(ULONG_PTR)getterVa)() != catalogue) return refuse("record_catalogue_identity");
    LookupFn lookup = (LookupFn)(ULONG_PTR)lookupVa;
    unsigned ordinalsByCell[7], count = 0u;
    for (unsigned c = 0u; c < 7u; ++c) ordinalsByCell[c] = 0xFFFFFFFFu;
    lss::HeroGear result = {};
    for (unsigned cell = 0u; cell < 7u; ++cell) {
        const NativeLastStandGearPair& pair = record.gear[cell];
        if (!pair.nativeItem) continue;
        unsigned matches = 0u, found = 0xFFFFFFFFu;
        for (unsigned ordinal = 0u; ordinal <= kCustomGearOrdinalMax; ++ordinal) {
            const NativeGearRule* candidate = NativeGearRuleFor(ordinal);
            if (candidate && candidate->hero == hero && lookup(catalogue, (short)ordinal) == pair.nativeItem) { found = ordinal; ++matches; }
        }
        // A verified native Tau shield may occupy cell6 without a catalogue ordinal.
        // Record validation requires the exact Tau hero, cell and default flag.
        if (verifiedNativeDefault && !matches && cell == 6u &&
            pair.SemanticFlags() == 0x100u &&
            WargearRecordAccess().isDefaultShield(pair.nativeItem)) continue;
        const NativeGearRule* rule = NativeGearRuleFor(found);
        if (matches != 1u || !rule || rule->hero != hero || rule->minLevel > level || count >= 7u)
            return refuse("record_item_ordinal_join_or_rule");
        ordinalsByCell[cell] = found;
        result.ordinal[count] = found;
        result.cells[count++] = cell;
    }
    const char* why = 0;
    if (!access.validCells(record, ordinalsByCell, hero, level, &why, verifiedNativeDefault))
        return refuse(why ? why : "record_native_cells");
    const auto validLoadout = verifiedNativeDefault ? access.validLoadout : &NativeHostLoadoutValid;
    if (!validLoadout(hero, level, result.ordinal, count, &why, result.cells))
        return refuse(why ? why : "record_mapped_loadout");
    result.present = true;
    result.has_cells = true;
    result.count = count;
    result.validation = lss::CONFIG_VALID;
    *gear = result;
    return true;
}

}  // namespace lss::ui
