#include "native_wargear_level.h"

#include <string.h>
#include <windows.h>

#include "../../../../core/model/wargear/gear_catalog.h"
#include "../../../../core/model/heroes/hero_identity.h"
#include "../../../../core/model/rules/last_stand_settings.h"
#include "../../runtime/game_image/native_runtime_access.h"
#include "native_wargear_catalogue.h"
#include "native_wargear_record.h"

namespace lss::ui {

using lss::dow2::NativeLastStandGearPair;

// Read only engine thresholds for an already joined hero and a caller-owned local record.
bool QueryNativeHeroExperienceCore(unsigned heroPbg, unsigned level, unsigned maxLevel,
                                   bool handoff, float* currentOut, float* requiredOut,
                                   float* previousOut) {
    (void)handoff;
    if (!heroPbg || !currentOut || !requiredOut || !previousOut || level < 1u ||
        level > maxLevel || maxLevel > 255u) return false;
    unsigned instanceVa = 0u, groupVa = 0u, emptyVa = 0u;
    if (!ReadNativeU32(NativeRuntimeVa(0x00F88130u), &instanceVa) ||
        !ReadNativeU32(NativeRuntimeVa(0x00F88134u), &groupVa) ||
        !ReadNativeU32(NativeRuntimeVa(0x00F88150u), &emptyVa) ||
        !ExecutableRange(instanceVa, 1u) || !ExecutableRange(groupVa, 1u) ||
        !ExecutableRange(emptyVa, 1u)) return false;
    typedef unsigned (__cdecl *InstanceFn)(void);
    typedef unsigned (__cdecl *EmptyGroupIdFn)(void);
    typedef unsigned (__thiscall *GetGroupFn)(void*, unsigned, unsigned);
    const unsigned manager = ((InstanceFn)(ULONG_PTR)instanceVa)();
    if (!manager || !ReadableRange(manager, sizeof(unsigned))) return false;
    GetGroupFn getGroup = (GetGroupFn)(ULONG_PTR)groupVa;
    unsigned group = getGroup((void*)(ULONG_PTR)manager, 7u, 0u);
    if (!group) {
        const unsigned empty = ((EmptyGroupIdFn)(ULONG_PTR)emptyVa)();
        group = getGroup((void*)(ULONG_PTR)manager, 7u, empty);
    }
    if (!group || group > 0xFFFFFFFFu - 0x56u || !ReadableRange(group, 0x56u) ||
        *(const unsigned*)(group + 0x4Cu) != 7u ||
        *(const unsigned char*)(group + 0x55u) == 0u) return false;
    const unsigned properties = *(const unsigned*)(group + 0x0Cu);
    const unsigned propertyCount = *(const unsigned*)(group + 0x10u);
    if (!properties || !propertyCount || propertyCount > 64u ||
        properties > 0xFFFFFFFFu - propertyCount * 8u ||
        !ReadableRange(properties, propertyCount * 8u)) return false;
    unsigned leveling = 0u, matches = 0u;
    for (unsigned i = 0u; i < propertyCount; ++i) {
        if (*(const unsigned*)(properties + i * 8u) == NativeRuntimeVa(0x01301AE4u)) {
            leveling = *(const unsigned*)(properties + i * 8u + 4u);
            ++matches;
        }
    }
    if (matches != 1u || !leveling || leveling > 0xFFFFFFFFu - 0x70u ||
        !ReadableRange(leveling + 0x64u, 12u)) return false;
    const unsigned begin = *(const unsigned*)(leveling + 0x64u);
    const unsigned end = *(const unsigned*)(leveling + 0x68u);
    const unsigned capacity = *(const unsigned*)(leveling + 0x6Cu);
    const unsigned nextLevel = level < maxLevel ? level + 1u : level;
    if (!begin || (begin & 3u) || end < begin || capacity < end ||
        ((end - begin) & 15u) || (end - begin) / 16u > 256u ||
        nextLevel >= (end - begin) / 16u ||
        !ReadableRange(begin, end - begin)) return false;
    float previous = -1.0f;
    for (unsigned i = 0u; i <= nextLevel; ++i) {
        const unsigned bits = *(const unsigned*)(begin + i * 16u);
        float threshold = 0.0f;
        memcpy(&threshold, &bits, sizeof(threshold));
        if ((bits & 0x7F800000u) == 0x7F800000u || threshold < 0.0f ||
            threshold < previous) return false;
        previous = threshold;
    }
    NativeLastStandInventoryRecord record;
    memset(&record, 0, sizeof(record));
    record.heroPbg = heroPbg;
    record.reserved[0] = *(const unsigned*)(begin + level * 16u);
    const unsigned getterVa = NativeRuntimeVa(kNativeWargearLevelGetterVa);
    if (!ExecutableRange(getterVa, 1u)) return false;
    typedef unsigned (__stdcall *CurrentLevelFn)(const NativeLastStandInventoryRecord*);
    const unsigned nativeLevel = ((CurrentLevelFn)(ULONG_PTR)getterVa)(&record);
    if (nativeLevel != level) return false;
    memcpy(currentOut, &record.reserved[0], sizeof(*currentOut));
    memcpy(previousOut, &record.reserved[0], sizeof(*previousOut));
    const unsigned nextBits = *(const unsigned*)(begin + nextLevel * 16u);
    memcpy(requiredOut, &nextBits, sizeof(*requiredOut));
    return true;
}

bool NativeDefaultSetLocalLevel(const NativeHeroCatalogueView& env, unsigned level,
                                 NativeLastStandInventoryRecord* record, const char** refusalOut) {
    const auto refuse = [&](const char* reason) -> bool {
        if (refusalOut) *refusalOut = reason;
        return false;
    };
    unsigned rows = 0u, count = 0u;
    if (!record || level < 1u || level > 20u) return refuse("level_record_or_range");
    if (*(const unsigned*)(env.heroLeveling + 0x44u) < level) return refuse("level_native_hero_cap");
    if (!kNativeWargearCatalogue.ReadVector(env.leveling + 0x64u, 16u, 256u, &rows, &count) || level >= count)
        return refuse("level_threshold_rows");
    float previous = -1.0f;
    for (unsigned i = 0u; i <= level; ++i) {
        const unsigned bits = *(const unsigned*)(rows + i * 16u);
        float threshold = 0.0f;
        memcpy(&threshold, &bits, 4u);
        if ((bits & 0x7F800000u) == 0x7F800000u || threshold < 0.0f || threshold < previous)
            return refuse("level_threshold_values");
        previous = threshold;
    }
    record->heroPbg = env.heroPbg;
    record->reserved[0] = *(const unsigned*)(rows + level * 16u);
    const unsigned getter = NativeRuntimeVa(kNativeWargearLevelGetterVa);
    if (!ExecutableRange(getter, 1u)) return refuse("level_getter_code");
    typedef unsigned (__stdcall *LevelFn)(const NativeLastStandInventoryRecord*);
    if (((LevelFn)(ULONG_PTR)getter)(record) != level) return refuse("level_native_readback");
    return true;
}

// This is the actual pair decision used by normalization. The caller must first
// prove the source flags from the owned record or a native source-level rebuild.
bool BuildNativeAiDownlevelExpectedPairs(unsigned hero, unsigned sourceLevel,
        unsigned targetLevel, bool sourceFlagsProved, const NativeLastStandInventoryRecord& source,
        const unsigned sourceByCell[7], const NativeLastStandInventoryRecord& defaults,
        const unsigned defaultByCell[7], NativeLastStandInventoryRecord* out,
        unsigned outOrdinals[7], unsigned* outLockedCells, const char** why) {
    if (why) *why = "source_flags_unproved";
    if (!sourceFlagsProved || !sourceByCell || !defaultByCell || !out || !outOrdinals ||
        !outLockedCells) return false;
    NativeLastStandInventoryRecord expected = defaults;
    memset(expected.gear, 0, sizeof(expected.gear));
    unsigned ordinals[7], locked = 0u;
    for (unsigned cell = 0u; cell < 7u; ++cell) {
        ordinals[cell] = 0xFFFFFFFFu;
        if (!source.gear[cell].nativeItem) {
            if (source.gear[cell].SemanticFlags() || sourceByCell[cell] != 0xFFFFFFFFu) {
                if (why) *why = "source_empty_cell_changed";
                return false;
            }
            continue;
        }
        const NativeGearRule* rule = NativeGearRuleFor(sourceByCell[cell]);
        if (!rule || rule->hero != hero || rule->minLevel > sourceLevel) {
            if (why) *why = "source_cell_rule_changed";
            return false;
        }
        if (rule->minLevel > targetLevel) {
            locked |= 1u << cell;
            expected.gear[cell] = defaults.gear[cell];
            ordinals[cell] = defaultByCell[cell];
        } else {
            expected.gear[cell] = source.gear[cell];
            ordinals[cell] = sourceByCell[cell];
        }
    }
    if (!locked) {
        if (why) *why = "source_has_no_locked_cells";
        return false;
    }
    *out = expected;
    memcpy(outOrdinals, ordinals, sizeof(ordinals));
    *outLockedCells = locked;
    if (why) *why = "valid";
    return true;
}

// This is the same exact, ordered readback used by the normalizer. In
// particular, raw pair bytes remain part of the custody comparison.
NativeLevelTargetImageDifference NativeLevelTargetImageDifferenceFor(
        const NativeLastStandInventoryRecord& result, const NativeLastStandInventoryRecord& defaults,
        const NativeLastStandInventoryRecord& expected) {
    if (result.heroPbg != defaults.heroPbg) return NATIVE_LEVEL_TARGET_HERO_CHANGED;
    if (memcmp(result.reserved, defaults.reserved, sizeof(result.reserved)) != 0)
        return NATIVE_LEVEL_TARGET_RESERVED_CHANGED;
    if (memcmp(result.gear, expected.gear, sizeof(result.gear)) != 0)
        return NATIVE_LEVEL_TARGET_GEAR_CHANGED;
    return NATIVE_LEVEL_TARGET_IMAGE_MATCH;
}

// After the pinned native fallback, account for additions only when they are
// exact same-cell pairs from the freshly produced, validated target defaults.
// Build locally so a stale owner, other changed pair or invalid cell map never
// partially changes the expected image or its ordinal join.
bool ReconcileNativeLevelFallbackDefaults(void* context, NativeLevelGearContextStable stable,
        unsigned hero, unsigned targetLevel, const NativeLastStandInventoryRecord& source,
        const unsigned sourceByCell[7], const NativeLastStandInventoryRecord& result,
        const NativeLastStandInventoryRecord& defaults, const unsigned defaultByCell[7],
        NativeLastStandInventoryRecord* expected, unsigned expectedOrdinals[7]) {
    if (!stable || !sourceByCell || !defaultByCell || !expected || !expectedOrdinals ||
        hero >= lss::kHeroCount || targetLevel < 1u || targetLevel > 20u || !stable(context) ||
        result.heroPbg != defaults.heroPbg ||
        memcmp(result.reserved, defaults.reserved, sizeof(result.reserved)) != 0) return false;
    NativeLastStandInventoryRecord candidate = *expected;
    unsigned ordinals[7];
    memcpy(ordinals, expectedOrdinals, sizeof(ordinals));
    bool added = false;
    for (unsigned cell = 0u; cell < 7u; ++cell) {
        if (memcmp(&result.gear[cell], &candidate.gear[cell], sizeof(result.gear[cell])) == 0)
            continue;
        const NativeGearRule* rule = NativeGearRuleFor(defaultByCell[cell]);
        if (source.gear[cell].nativeItem || source.gear[cell].SemanticFlags() ||
            sourceByCell[cell] != 0xFFFFFFFFu || candidate.gear[cell].nativeItem ||
            candidate.gear[cell].SemanticFlags() || ordinals[cell] != 0xFFFFFFFFu ||
            !result.gear[cell].nativeItem ||
            memcmp(&result.gear[cell], &defaults.gear[cell], sizeof(result.gear[cell])) != 0) return false;
        if (defaultByCell[cell] == 0xFFFFFFFFu) {
            if (!MatchesNativeTauDefaultShield(hero, cell, result.gear[cell], defaults.gear[cell])) return false;
        } else if (!rule || rule->hero != hero || rule->minLevel > targetLevel) return false;
        candidate.gear[cell] = defaults.gear[cell];
        ordinals[cell] = defaultByCell[cell];
        added = true;
    }
    if (!added) return false;
    unsigned gear[7] = {}, cells[7] = {}, count = 0u;
    for (unsigned cell = 0u; cell < 7u; ++cell) {
        if (ordinals[cell] == 0xFFFFFFFFu) continue; // existing uncatalogued native default
        if (!candidate.gear[cell].nativeItem) return false;
        gear[count] = ordinals[cell]; cells[count++] = cell;
    }
    if (!NativeAiGearCellsMatchRules(hero, gear, count, cells) ||
        NativeLevelTargetImageDifferenceFor(result, defaults, candidate) != NATIVE_LEVEL_TARGET_IMAGE_MATCH ||
        !stable(context)) return false;
    *expected = candidate;
    memcpy(expectedOrdinals, ordinals, sizeof(ordinals));
    return true;
}
bool NormalizeNativeLevelGear(void* context, NativeLevelGearContextStable stable,
                              unsigned hero, unsigned sourceLevel, unsigned targetLevel,
                              const lss::HeroGear& source, lss::HeroGear* out, const char** why,
                              const HostNativeEditorIdentity* hostWitness) {

    const auto& native = WargearLoadoutAccess();
    const auto refuse = [&](const char* reason) -> bool { if (why) *why = reason; return false; };
    if (!stable || !out || hero >= lss::kHeroCount || targetLevel < 1u ||
        sourceLevel > 20u || targetLevel >= sourceLevel || !source.present ||
        source.count < 2u || source.count > 7u || !stable(context))
        return refuse("lobby_downlevel_context");
    // An ordinal-only accessory does not establish one of the three physical cells.
    for (unsigned i = 0u; i < source.count; ++i) {
        const NativeGearRule* rule = NativeGearRuleFor(source.ordinal[i]);
        if (!rule || rule->hero != hero || rule->minLevel > sourceLevel ||
            (!source.has_cells && rule->cellClass == NATIVE_GEAR_ACCESSORY))
            return refuse("lobby_downlevel_source_provenance");
    }
    NativeLastStandInventoryRecord mapped = {};
    unsigned sourceByCell[7];
    if (!native.mapLoadout(hero, sourceLevel, source.ordinal, source.count, why,
            source.has_cells ? source.cells : NULL, &mapped, sourceByCell) ||
        !stable(context)) return false;
    NativeHeroCatalogueView env = {};
    if (!native.preflight(hero, &env, why) || env.heroPbg != mapped.heroPbg ||
        !stable(context)) return false;
    unsigned earnedRank = 0u;
    if (!StandalonePrestigeLoadoutAllowed(hero, source.ordinal, source.count, hostWitness != nullptr, &earnedRank))
        return refuse("prestige_wargear_locked");
    const auto makeDefaults = [&](unsigned level, NativeLastStandInventoryRecord* record,
                                  lss::HeroGear* value) -> bool {
        *record = NativeLastStandInventoryRecord();
        *value = lss::HeroGear();
        if (!NativeDefaultSetLocalLevel(env, level, record, why) ||
            !stable(context)) return false;
        const unsigned xp = record->reserved[0];
        NativeHeroCatalogueView current = {};
        if (!ProduceNativeAiDefaultCurrentRecord(record, why) ||
            !stable(context) || record->heroPbg != env.heroPbg ||
            record->reserved[0] != xp ||
            !native.preflight(hero, &current, why) ||
            memcmp(&env, &current, sizeof(env)) != 0 ||
            !ReadNativeRecordGearValues(hero, level, env.catalogue, *record, true, value, why) ||
            !stable(context)) return false;
        return true;
    };
    NativeLastStandInventoryRecord sourceDefaults = {}, defaults = {};
    lss::HeroGear sourceValues = {}, defaultValues = {};
    if (!makeDefaults(sourceLevel, &sourceDefaults, &sourceValues) ||
        !makeDefaults(targetLevel, &defaults, &defaultValues))
        return refuse("lobby_downlevel_native_defaults_unproved");
    sourceDefaults.reserved[1] = defaults.reserved[1] = earnedRank;
    const unsigned checkVa = NativeRuntimeVa(kNativeWargearCanEquipVa);
    const unsigned assignVa = NativeRuntimeVa(kNativeWargearAssignVa);
    const unsigned fallbackVa = NativeRuntimeVa(kNativeWargearSanitizeVa);
    if (!ExecutableRange(checkVa, 1u) || !ExecutableRange(assignVa, 1u) ||
        !ExecutableRange(fallbackVa, 1u)) return refuse("lobby_downlevel_native_functions");
    typedef unsigned char (__stdcall *CanEquipFn)(NativeLastStandInventoryRecord*,
        const NativeLastStandGearPair*, unsigned, void*, unsigned);
    typedef void (__stdcall *AssignFn)(NativeLastStandInventoryRecord*, unsigned, unsigned, void*, unsigned);
    typedef void (__stdcall *FallbackFn)(NativeLastStandInventoryRecord*, void*);
    const unsigned order[7] = {3u, 5u, 6u, 0u, 1u, 2u, 4u};
    NativeLastStandInventoryRecord rebuilt = sourceDefaults, expectedSource = sourceDefaults;
    memset(rebuilt.gear, 0, sizeof(rebuilt.gear));
    memset(expectedSource.gear, 0, sizeof(expectedSource.gear));
    for (unsigned i = 0u; i < 7u; ++i) {
        const unsigned cell = order[i];
        if (!mapped.gear[cell].nativeItem) continue;
        NativeLastStandGearPair pair = mapped.gear[cell];
        if (sourceDefaults.gear[cell].nativeItem == pair.nativeItem) pair = sourceDefaults.gear[cell];
        if (!((CanEquipFn)(ULONG_PTR)checkVa)(&rebuilt, &pair, cell, NULL, 0u) ||
            !stable(context)) return refuse("lobby_downlevel_source_eligibility");
        ((AssignFn)(ULONG_PTR)assignVa)(&rebuilt, pair.nativeItem, cell, NULL, 0u);
        if (!stable(context) || rebuilt.gear[cell].nativeItem != pair.nativeItem ||
            rebuilt.gear[cell].SemanticFlags() != 0u) return refuse("lobby_downlevel_source_assignment");
        if (sourceDefaults.gear[cell].nativeItem == pair.nativeItem) rebuilt.gear[cell] = pair;
        expectedSource.gear[cell] = rebuilt.gear[cell];
    }
    ((FallbackFn)(ULONG_PTR)fallbackVa)(&rebuilt, NULL);
    if (!stable(context) || rebuilt.heroPbg != sourceDefaults.heroPbg ||
        memcmp(rebuilt.reserved, sourceDefaults.reserved, sizeof(rebuilt.reserved)) != 0)
        return refuse("lobby_downlevel_source_readback");
    // Tau's native fallback can restore its built-in shield to an unsaved offhand.
    // Validate the complete native record before comparing the catalogued equipment.
    const bool restoredShield = !mapped.gear[6].nativeItem && sourceByCell[6] == 0xFFFFFFFFu &&
        MatchesNativeTauDefaultShield(hero, 6u, rebuilt.gear[6], sourceDefaults.gear[6]);
    if (restoredShield) expectedSource.gear[6] = sourceDefaults.gear[6];
    if (memcmp(rebuilt.gear, expectedSource.gear, sizeof(rebuilt.gear)) != 0 ||
        !native.validCells(rebuilt, sourceByCell, hero, sourceLevel, why, restoredShield) ||
        !stable(context)) return refuse("lobby_downlevel_source_readback");
    if (restoredShield) rebuilt.gear[6] = mapped.gear[6];
    for (unsigned cell = 0u; cell < 7u; ++cell)
        if (rebuilt.gear[cell].nativeItem != mapped.gear[cell].nativeItem)
            return refuse("lobby_downlevel_source_cell_changed");
    unsigned defaultByCell[7];
    for (unsigned cell = 0u; cell < 7u; ++cell) defaultByCell[cell] = 0xFFFFFFFFu;
    for (unsigned i = 0u; i < defaultValues.count; ++i)
        defaultByCell[defaultValues.cells[i]] = defaultValues.ordinal[i];
    NativeLastStandInventoryRecord expected = {};
    unsigned expectedOrdinals[7], locked = 0u;
    if (!BuildNativeAiDownlevelExpectedPairs(hero, sourceLevel, targetLevel, true, rebuilt,
            sourceByCell, defaults, defaultByCell, &expected, expectedOrdinals, &locked, why)) return false;
    NativeLastStandInventoryRecord result = defaults;
    memset(result.gear, 0, sizeof(result.gear));
    for (unsigned i = 0u; i < 7u; ++i) {
        const unsigned cell = order[i];
        const NativeLastStandGearPair pair = expected.gear[cell];
        if (!pair.nativeItem) {
            if (pair.SemanticFlags() || expectedOrdinals[cell] != 0xFFFFFFFFu)
                return refuse("lobby_downlevel_empty_pair");
            continue;
        }
        if (expectedOrdinals[cell] == 0xFFFFFFFFu &&
            (hero != 6u || cell != 6u || memcmp(&pair, &defaults.gear[cell], sizeof(pair)) != 0))
            return refuse("lobby_downlevel_uncatalogued_pair");
        if (!((CanEquipFn)(ULONG_PTR)checkVa)(&result, &pair, cell, NULL, 0u) ||
            !stable(context)) return refuse("lobby_downlevel_target_eligibility");
        ((AssignFn)(ULONG_PTR)assignVa)(&result, pair.nativeItem, cell, NULL, 0u);
        if (!stable(context) || result.gear[cell].nativeItem != pair.nativeItem ||
            result.gear[cell].SemanticFlags() != 0u) return refuse("lobby_downlevel_target_assignment");
        result.gear[cell].flags = pair.flags;
    }
    ((FallbackFn)(ULONG_PTR)fallbackVa)(&result, NULL);
    if (!stable(context)) return refuse("lobby_downlevel_target_readback");
    NativeLevelTargetImageDifference difference =
        NativeLevelTargetImageDifferenceFor(result, defaults, expected);
    if (difference == NATIVE_LEVEL_TARGET_GEAR_CHANGED &&
        ReconcileNativeLevelFallbackDefaults(context, stable, hero, targetLevel, rebuilt, sourceByCell,
            result, defaults, defaultByCell, &expected, expectedOrdinals))
        difference = NativeLevelTargetImageDifferenceFor(result, defaults, expected);
    if (difference != NATIVE_LEVEL_TARGET_IMAGE_MATCH ||
        !native.validCells(result, expectedOrdinals, hero, targetLevel, why, true) ||
        !stable(context))
        return refuse("lobby_downlevel_target_readback");
    lss::HeroGear value = {};
    value.present = value.has_cells = true;
    for (unsigned cell = 0u; cell < 7u; ++cell) {
        if (expectedOrdinals[cell] == 0xFFFFFFFFu) continue;
        value.ordinal[value.count] = expectedOrdinals[cell];
        value.cells[value.count++] = cell;
    }
    if (!NativeAiGearCellsMatchRules(hero, value.ordinal, value.count, value.cells) ||
        !(hostWitness ? &NativeHostLoadoutValid : native.validLoadout)(hero, targetLevel, value.ordinal, value.count, why, value.cells) ||
        !stable(context)) return refuse("lobby_downlevel_target_loadout");
    *out = value;
    if (why) *why = "valid";
    return true;
}

} // namespace lss::ui
