#include "native_wargear_operations.h"

#include <string.h>

#include "../../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include "../../../../core/model/heroes/hero_identity.h"
#include "../../../../core/model/rules/last_stand_settings.h"
#include "../../runtime/game_image/native_runtime_access.h"
#include "../catalog/native_wargear_catalogue.h"
#include "../catalog/native_wargear_level.h"
#include "../catalog/native_wargear_record.h"

namespace lss::ui {
namespace {

using lss::dow2::NativeLastStandGearPair;
using lss::dow2::NativeLastStandInventoryRecord;

bool BuildNativeDefaults(unsigned heroIndex, unsigned level, NativeHeroCatalogueView* envOut,
                         NativeLastStandInventoryRecord* defaultsOut, const char** why) {
    const auto refuse = [&](const char* reason) -> bool {
        if (why) *why = reason;
        return false;
    };
    if (!envOut || !defaultsOut || heroIndex >= lss::kHeroCount || level < 1u || level > 20u)
        return refuse("native_defaults_args");
    NativeHeroCatalogueView env = {};
    if (!NativeDefaultPreflight(heroIndex, &env, why)) return false;
    NativeLastStandInventoryRecord defaults = {};
    if (!NativeDefaultSetLocalLevel(env, level, &defaults, why)) return false;
    const unsigned xp = defaults.reserved[0];
    if (!ProduceNativeAiDefaultCurrentRecord(&defaults, why) ||
        defaults.heroPbg != env.heroPbg || defaults.reserved[0] != xp)
        return refuse("native_defaults_producer");
    if (!ReadableRange(env.sim + 0x897A4u, 8u) ||
        *(const unsigned*)(env.sim + 0x897A4u) != env.impl ||
        !(*(const unsigned*)(env.sim + 0x897A8u) & 1u) ||
        !NativeDefaultLastStandContext())
        return refuse("native_defaults_env_changed");
    *envOut = env;
    *defaultsOut = defaults;
    return true;
}

}  // namespace

bool BuildNativeStarterGear(unsigned heroIndex, unsigned level, lss::HeroGear* starterOut,
                            NativeLastStandInventoryRecord* defaultsRecordOut, const char** why) {
    if (!starterOut) {
        if (why) *why = "native_starter_output";
        return false;
    }
    NativeHeroCatalogueView env = {};
    NativeLastStandInventoryRecord defaults = {};
    if (!BuildNativeDefaults(heroIndex, level, &env, &defaults, why) ||
        !ReadNativeRecordGearValues(heroIndex, level, env.catalogue, defaults, true, starterOut, why))
        return false;
    if (defaultsRecordOut) *defaultsRecordOut = defaults;
    return true;
}

bool BuildNativeProjectedInventoryRecord(unsigned heroIndex, unsigned level, const lss::HeroGear& gear,
                                         NativeLastStandInventoryRecord* out, const char** why, bool localHost) {
    const auto refuse = [&](const char* reason) -> bool {
        if (why) *why = reason;
        return false;
    };
    if (!out || heroIndex >= lss::kHeroCount || level < 1u || level > 20u ||
        !gear.present || !gear.has_cells || gear.count < 2u || gear.count > lss::kHeroGearMax)
        return refuse("projected_record_args");
    NativeHeroCatalogueView env = {};
    NativeLastStandInventoryRecord defaults = {}, wanted = {};
    unsigned ordinals[7] = {};
    if (!BuildNativeDefaults(heroIndex, level, &env, &defaults, why) ||
        !MapNativeGearOrdinals(heroIndex, env.heroPbg, level, gear.ordinal, gear.count,
                               gear.cells, why, wanted, ordinals) ||
        wanted.heroPbg != env.heroPbg)
        return false;

    unsigned earnedRank = 0u;
    if (!StandalonePrestigeLoadoutAllowed(heroIndex, gear.ordinal, gear.count, localHost, &earnedRank))
        return refuse("prestige_wargear_locked");
    // Stock CanEquip inspects the private hero record when checking prestige gear.
    defaults.reserved[1] = earnedRank;
    const unsigned checkVa = NativeRuntimeVa(kNativeWargearCanEquipVa);
    const unsigned assignVa = NativeRuntimeVa(kNativeWargearAssignVa);
    const unsigned sanitizeVa = NativeRuntimeVa(kNativeWargearSanitizeVa);
    if (!ExecutableRange(checkVa, 1u) || !ExecutableRange(assignVa, 1u) || !ExecutableRange(sanitizeVa, 1u))
        return refuse("projected_record_native_functions");

    using CanEquipFn = unsigned char (__stdcall*)(NativeLastStandInventoryRecord*,
                                                  const NativeLastStandGearPair*, unsigned, void*, unsigned);
    using AssignFn = void (__stdcall*)(NativeLastStandInventoryRecord*, unsigned, unsigned, void*, unsigned);
    using SanitizeFn = void (__stdcall*)(NativeLastStandInventoryRecord*, void*);

    NativeLastStandInventoryRecord result = defaults;
    memset(result.gear, 0, sizeof(result.gear));
    constexpr unsigned kOrder[7] = {3u, 5u, 6u, 0u, 1u, 2u, 4u};
    for (unsigned i = 0u; i < 7u; ++i) {
        const unsigned cell = kOrder[i];
        NativeLastStandGearPair pair = wanted.gear[cell];
        if (!pair.nativeItem) continue;
        if (defaults.gear[cell].nativeItem == pair.nativeItem) pair = defaults.gear[cell];
        if (!reinterpret_cast<CanEquipFn>(static_cast<ULONG_PTR>(checkVa))(&result, &pair, cell, nullptr, 0u))
            return refuse("projected_record_ineligible");
        reinterpret_cast<AssignFn>(static_cast<ULONG_PTR>(assignVa))(&result, pair.nativeItem, cell, nullptr, 0u);
        if (result.gear[cell].nativeItem != pair.nativeItem || result.gear[cell].SemanticFlags() != 0u)
            return refuse("projected_record_assign_failed");
        result.gear[cell].flags = pair.flags;
    }
    const NativeLastStandInventoryRecord assigned = result;
    reinterpret_cast<SanitizeFn>(static_cast<ULONG_PTR>(sanitizeVa))(&result, nullptr);
    if (result.heroPbg != assigned.heroPbg ||
        memcmp(result.reserved, assigned.reserved, sizeof(result.reserved)) != 0)
        return refuse("projected_record_header_changed");

    for (unsigned cell = 0u; cell < 7u; ++cell) {
        if (wanted.gear[cell].nativeItem) {
            if (result.gear[cell].nativeItem != wanted.gear[cell].nativeItem ||
                memcmp(&result.gear[cell], &assigned.gear[cell], sizeof(result.gear[cell])) != 0)
                return refuse("projected_record_cell_changed");
            continue;
        }
        if (result.gear[cell].nativeItem) {
            if (!MatchesNativeTauDefaultShield(heroIndex, cell, result.gear[cell], defaults.gear[cell]))
                return refuse("projected_record_unexpected_cell");
        }
    }
    if (!NativeGearRecordCellsValid(result, ordinals, heroIndex, level, why, true)) return false;
    *out = result;
    if (why) *why = "valid";
    return true;
}

bool ValidateNativeDetachedHostLoadout(const void*, unsigned heroIndex, unsigned level,
                                      const lss::HeroGear& candidate) {
    NativeLastStandInventoryRecord projected = {};
    return BuildNativeProjectedInventoryRecord(heroIndex, level, candidate, &projected, nullptr, true);
}

bool ValidateNativeDetachedLoadout(const void*, unsigned heroIndex, unsigned level,
                                   const lss::HeroGear& candidate) {
    NativeLastStandInventoryRecord projected = {};
    return BuildNativeProjectedInventoryRecord(heroIndex, level, candidate, &projected, nullptr);
}

bool EnsureNativeHeroGearCells(unsigned heroIndex, unsigned heroPbg, unsigned level, lss::HeroGear* gear) {
    if (!gear || !gear->present || gear->count < 2u || gear->count > lss::kHeroGearMax) return false;
    if (gear->has_cells) return true;
    NativeLastStandInventoryRecord dummy = {};
    unsigned byCell[7] = {};
    if (!MapNativeGearOrdinals(heroIndex, heroPbg, level, gear->ordinal, gear->count,
                               nullptr, nullptr, dummy, byCell))
        return false;
    unsigned matched = 0u;
    for (unsigned i = 0u; i < gear->count; ++i) {
        for (unsigned cell = 0u; cell < 7u; ++cell) {
            if (byCell[cell] == gear->ordinal[i]) {
                gear->cells[i] = cell;
                ++matched;
                break;
            }
        }
    }
    gear->has_cells = (matched == gear->count);
    gear->validation = lss::CONFIG_VALID;
    return gear->has_cells;
}

}  // namespace lss::ui
