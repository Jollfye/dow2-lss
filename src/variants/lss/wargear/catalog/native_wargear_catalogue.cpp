#include "native_wargear_catalogue.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"

#include "../../../../adapters/dow2/ui/hero_selection/roster/hero_selection_roster_identity.h"
#include "../../../../adapters/dow2/ui/hero_selection/roster/native_hero_roster.h"
#include "../../../../core/model/heroes/companion_profile.h"
#include "../../../../core/model/wargear/gear_catalog.h"
#include "../../../../core/model/heroes/hero_identity.h"
#include "../../../../core/model/rules/last_stand_settings.h"
#include "../../../../bootstrap/verification/supported_game.h"
#include "../../hero_selection/roster/lss_hero_roster.h"
#include "../../runtime/game_image/native_game_image.h"
#include "../../runtime/game_image/native_runtime_access.h"
#include "native_wargear_record.h"

namespace lss::ui {

const NativeWargearCatalogue kNativeWargearCatalogue{
    &NativeRuntimeVa, &ReadableRange, &ExecutableRange
};

bool ResolveNativeWargearFilenameGetter(unsigned* getterOut,
                                             unsigned* moduleBaseOut,
                                             const char** refusalOut) {
    if (refusalOut) *refusalOut = "not_checked";
    if (!getterOut || !moduleBaseOut) {
        if (refusalOut) *refusalOut = "diagnostic_output_missing";
        return false;
    }
    *getterOut = 0u;
    *moduleBaseOut = 0u;
    if (!g_gameImage || g_testEngine || g_base != kImageBase ||
        lstrcmpiA(g_seenSha256, kExeSha256) != 0) {
        if (refusalOut) *refusalOut = "pinned_game_image_guard";
        return false;
    }
    if (g_base > 0xFFFFFFFFu - kSizeOfImage) {
        if (refusalOut) *refusalOut = "game_image_range_overflow";
        return false;
    }
    const unsigned imageEnd = g_base + kSizeOfImage;
    const unsigned iatVa = NativeRuntimeVa(kImageBase + lss::dow2::kNativeHeroGetFilenameIatRva);
    if (iatVa < g_base || iatVa > imageEnd - sizeof(unsigned) ||
        !ReadableRange(iatVa, sizeof(unsigned))) {
        if (refusalOut) *refusalOut = "filename_iat_unreadable";
        return false;
    }
    const HMODULE simEngine = GetModuleHandleA("SimEngine.dll");
    if (!simEngine) {
        if (refusalOut) *refusalOut = "simengine_module_not_loaded";
        return false;
    }
    const unsigned getterVa = *(const unsigned*)iatVa;
    MEMORY_BASIC_INFORMATION mbi = {};
    if (!getterVa || VirtualQuery((const void*)getterVa, &mbi, sizeof(mbi)) != sizeof(mbi) ||
        mbi.AllocationBase != (void*)simEngine || !ExecutableRange(getterVa, 1u)) {
        if (refusalOut) *refusalOut = "filename_getter_not_simengine_executable";
        return false;
    }
    *getterOut = getterVa;
    *moduleBaseOut = (unsigned)(ULONG_PTR)simEngine;
    if (refusalOut) *refusalOut = "none";
    return true;
}

static bool NativeDefaultSimRoots(unsigned* simOut, unsigned* implOut, const char** refusalOut) {
    const auto refuse = [&](const char* reason) -> bool {
        if (refusalOut) *refusalOut = reason;
        return false;
    };
    if (!simOut || !implOut) return refuse("sim_roots_output");

    static unsigned s_verifiedSimBase = 0u;
    static char s_verifiedExeSha[65] = {};
    const HMODULE loadedSim = GetModuleHandleA("SimEngine.dll");
    const unsigned loadedSimVa = reinterpret_cast<unsigned>(loadedSim);
    unsigned sim = 0u;
    if (loadedSimVa != 0u && loadedSimVa == s_verifiedSimBase &&
        g_gameImage && !g_testEngine && g_base == kImageBase &&
        lstrcmpiA(g_seenSha256, kExeSha256) == 0 &&
        lstrcmpiA(s_verifiedExeSha, g_seenSha256) == 0) {
        sim = loadedSimVa;
    } else {
        unsigned getter = 0u;
        const char* why = 0;
        if (!ResolveNativeWargearFilenameGetter(&getter, &sim, &why))
            return refuse(why ? why : "sim_filename_getter");
        if (sim > 0xFFFFFFFFu - 0x897ACu) return refuse("sim_module_range");
        char sha[65];
#if defined(LSS_UNIFIED_RUNTIME)
        if (!Sha256LoadedModule((HMODULE)(ULONG_PTR)sim, sha, sizeof(sha)) ||
#else
        char path[MAX_PATH];
        const DWORD n = GetModuleFileNameA((HMODULE)(ULONG_PTR)sim, path, sizeof(path));
        if (!n || n >= sizeof(path) || !Sha256FileHex(path, sha, sizeof(sha)) ||
#endif
            lstrcmpiA(sha, LSS_SUPPORTED_SIM_ENGINE_SHA256) != 0)
            return refuse("sim_image_identity");
        const unsigned slots[4] = { 0x00F88128u, 0x00F88130u, 0x00F88134u, 0x00F88150u };
        const unsigned rvas[4] = { 0xC840u, 0x6A90u, 0x4EA0u, 0x6AF0u };
        for (unsigned i = 0u; i < 4u; ++i) {
            unsigned target = 0u;
            MEMORY_BASIC_INFORMATION mbi = {};
            if (!ReadNativeU32(NativeRuntimeVa(slots[i]), &target) || target != sim + rvas[i] ||
                !ExecutableRange(target, 1u) ||
                VirtualQuery((const void*)(ULONG_PTR)target, &mbi, sizeof(mbi)) != sizeof(mbi) ||
                mbi.AllocationBase != (void*)(ULONG_PTR)sim) {
                const char* const reasons[4] = { "sim_filename_import", "sim_instance_import",
                    "sim_group_import", "sim_empty_id_import" };
                return refuse(reasons[i]);
            }
        }
        const unsigned char filenameBytes[] = { 0x8B, 0x01, 0xC3 };
        const unsigned char instanceBytes[] = { 0x64, 0xA1, 0, 0, 0, 0 };
        const unsigned char groupBytes[] = { 0x8B, 0x54, 0x24, 0x08, 0x81, 0xFA, 0xFF, 0xFF, 0xFF, 0x7F };
        const unsigned char emptyBytes[] = { 0xB8, 0xFF, 0xFF, 0xFF, 0x7F, 0xC3 };
        if (!WindowMatches(sim + 0xC840u, filenameBytes, sizeof(filenameBytes)))
            return refuse("sim_filename_bytes");
        if (!WindowMatches(sim + 0x6A90u, instanceBytes, sizeof(instanceBytes)))
            return refuse("sim_instance_bytes");
        if (!WindowMatches(sim + 0x4EA0u, groupBytes, sizeof(groupBytes)))
            return refuse("sim_group_bytes");
        if (!WindowMatches(sim + 0x6AF0u, emptyBytes, sizeof(emptyBytes)))
            return refuse("sim_empty_id_bytes");
        s_verifiedSimBase = sim;
        lstrcpynA(s_verifiedExeSha, g_seenSha256, sizeof(s_verifiedExeSha));
    }
    // Instance's lazy constructor is forbidden. No code here initializes or changes its guard.
    if (!ReadableRange(sim + 0x897A4u, 8u) ||
        !(*(const unsigned*)(sim + 0x897A8u) & 1u)) return refuse("sim_initialized_manager_guard");
    const unsigned impl = *(const unsigned*)(sim + 0x897A4u);
    if (!impl || impl > 0xFFFFFFFFu - 0x40u || !ReadableRange(impl, 0x40u))
        return refuse("sim_manager_implementation");
    *simOut = sim;
    *implOut = impl;
    return true;
}

int NativeCurrentHeroBlueprint(unsigned pbg, const char** refusalOut) {
    const auto refuse = [&](const char* reason) -> int {
        if (refusalOut) *refusalOut = reason;
        return -1;
    };
    unsigned sim = 0u, impl = 0u, current = 0u;
    if (!pbg || pbg > 0xFFFFFFFFu - 0x58u || !ReadableRange(pbg, 0x58u) ||
        *(const unsigned*)(pbg + 0x4Cu) != 1u || !*(const unsigned char*)(pbg + 0x55u))
        return refuse("current_hero_pbg_type_load");
    if (!NativeDefaultSimRoots(&sim, &impl, refusalOut)) return -1;
    if (!kNativeWargearCatalogue.FindOwnedGroup(impl, 1u, *(const unsigned*)(pbg + 0x50u), &current))
        return refuse("current_hero_manager_group");
    if (current != pbg) return refuse("current_hero_manager_identity"); // Never relabel the capture.
    char filename[192] = {};
    if (!lss::dow2::CopyNativeHeroFilename(*(const unsigned*)pbg, filename, sizeof(filename)) ||
        *(const unsigned*)(sim + 0x897A4u) != impl ||
        !(*(const unsigned*)(sim + 0x897A8u) & 1u)) return refuse("current_hero_filename_or_manager_changed");
    const int hero = HeroSelectionRosterIdentity::CanonicalFromToken(filename);
    if (hero < 0 || lstrcmpA(filename, HeroSelectionRosterIdentity::Token(static_cast<unsigned>(hero))) != 0)
        return refuse("current_hero_filename_or_manager_changed");
    unsigned tuning = 0u, catalogue = 0u;
    if (!kNativeWargearCatalogue.FindOwnedGroup(impl, 7u, 0u, &tuning)) return refuse("current_hero_tuning_group");
    if (!tuning && !kNativeWargearCatalogue.FindOwnedGroup(impl, 7u, 0x7FFFFFFFu, &tuning))
        return refuse("current_hero_tuning_fallback");
    if (!kNativeWargearCatalogue.ReadProperty(tuning, 7u, 0x01301ACCu, &catalogue))
        return refuse("current_hero_catalogue_property");
    if (!kNativeWargearCatalogue.HasExpectedShape(catalogue, kCustomGearOrdinalMax + 1u)) return refuse("current_hero_catalogue_shape");
    return hero;
}

bool NativeDefaultCurrentHero(unsigned hero, unsigned* pbgOut, const char** refusalOut) {
    const DWORD engineThread = NativeEngineThreadId();
    if (!pbgOut || hero >= lss::kHeroCount || !g_installed || !g_gameImage || g_testEngine ||
        g_base != kImageBase || lstrcmpiA(g_seenSha256, kExeSha256) != 0 ||
        !engineThread || GetCurrentThreadId() != engineThread) {
        if (refusalOut) *refusalOut = "current_hero_provenance";
        return false;
    }
    unsigned pbg = 0u;
    if (!LssHeroPbgForCanonical(hero, &pbg, refusalOut)) return false;
    const int current = NativeCurrentHeroBlueprint(pbg, refusalOut);
    if (current < 0) return false;
    if (static_cast<unsigned>(current) != hero) {
        if (refusalOut) *refusalOut = "current_hero_filename_or_manager_changed";
        return false;
    }
    *pbgOut = pbg;
    return true;
}

bool NativeDefaultLastStandContext() {
    unsigned manager = 0u;
    if (!ReadNativeU32(NativeRuntimeVa(0x0133567Cu), &manager) || !manager ||
        manager > 0xFFFFFFFFu - 0x68u || !ReadableRange(manager, 0x68u) ||
        *(const unsigned*)manager != NativeRuntimeVa(0x010CB0D0u) ||
        *(const unsigned*)(manager + 4u) != NativeRuntimeVa(0x010CB0D8u) ||
        *(const unsigned*)(manager + 8u) != NativeRuntimeVa(0x010CB0E4u)) return false;
    if (*(const unsigned char*)(manager + 0x0Cu)) {
        const unsigned provider = *(const unsigned*)(manager + 0x10u);
        if (!provider || provider > 0xFFFFFFFFu - 0x10u || !ReadableRange(provider, 0x10u)) return false;
        const unsigned nativeRecord = *(const unsigned*)(provider + 0x0Cu);
        if (nativeRecord && !ReadableRange(nativeRecord, 0x58u)) return false;
    }
    return true; // Let native eligibility read the real flag/provider; do not copy HOST fields.
}

bool NativeDefaultPreflight(unsigned hero, NativeHeroCatalogueView* out, const char** refusalOut) {
    const auto refuse = [&](const char* reason) -> bool {
        if (refusalOut) *refusalOut = reason;
        return false;
    };
    NativeHeroCatalogueView env = {};
    if (!out) return refuse("preflight_output");
    if (!NativeDefaultCurrentHero(hero, &env.heroPbg, refusalOut)) return false;
    if (!NativeDefaultSimRoots(&env.sim, &env.impl, refusalOut)) return false;
    if (!kNativeWargearCatalogue.ReadHeroView(env, kCustomGearOrdinalMax + 1u, refusalOut))
        return false;
    *out = env;
    if (!NativeDefaultLastStandContext()) return refuse("preflight_last_stand_context");
    return true;
}

bool StandalonePrestigeLoadoutAllowed(unsigned hero, const unsigned* gear, unsigned count,
                                     bool localHost, unsigned* earnedRank) {
    *earnedRank = 0u;
    if (!gear || count > 7u) return false;
    const unsigned required = RequiredStandalonePrestige(gear, count);
    if (!required) return true;
    unsigned heroPbg = 0u;
    if (!localHost || !NativeDefaultCurrentHero(hero, &heroPbg)) return false;
    *earnedRank = lss::dow2::ReadNativeLastStandHeroPrestige(g_base, heroPbg);
    return required <= *earnedRank;
}

static bool NativeLoadoutValid(unsigned heroIndex, unsigned level, const unsigned* gear, unsigned gearCount,
                               const char** why, const unsigned* gearCells, bool localHost) {
    if (heroIndex >= lss::kHeroCount) { if (why) *why = "hero_invalid"; return false; }
    if (level < 1u || level > 20u) { if (why) *why = "level_invalid"; return false; }
    if (!gear || gearCount == 0u || gearCount > 7u) {
        if (why) *why = gearCount == 0u ? "empty_loadout_unproved" : "gear_count_invalid";
        return false;
    }
    unsigned earnedRank = 0u;
    if (!StandalonePrestigeLoadoutAllowed(heroIndex, gear, gearCount, localHost, &earnedRank)) {
        if (why) *why = "prestige_wargear_locked";
        return false;
    }
    unsigned cellCounts[5] = { 0u, 0u, 0u, 0u, 0u };
    const NativeGearRule* selectedRules[7] = { 0, 0, 0, 0, 0, 0, 0 };
    for (unsigned i = 0u; i < gearCount; ++i) {
        if (gear[i] > kCustomGearOrdinalMax) {
            if (why) *why = "gear_ordinal_invalid";
            return false;
        }
        const NativeGearRule* rule = NativeGearRuleFor(gear[i]);
        if (!rule) { if (why) *why = "gear_ordinal_unproved"; return false; }
        if (rule->hero != heroIndex) { if (why) *why = "gear_hero_mismatch"; return false; }
        if (level < rule->minLevel) { if (why) *why = "gear_level_locked"; return false; }
        if (rule->cellClass >= 5u) { if (why) *why = "gear_cell_unproved"; return false; }
        for (unsigned j = 0u; j < i; ++j) {
            if (gear[j] == gear[i]) { if (why) *why = "gear_duplicate"; return false; }
        }
        selectedRules[i] = rule;
        ++cellCounts[rule->cellClass];
    }
    // Native definitions and physical cells govern expanded and explicitly mapped loadouts.
    if (gearCells && !NativeAiGearCellsMatchRules(heroIndex, gear, gearCount, gearCells)) {
        if (why) *why = "native_cell_map_invalid";
        return false;
    }
    if (gearCount >= 3u || gearCells)
        return NativeAiMappedLoadoutValid(heroIndex, level, gear, gearCount, why, gearCells);
    const unsigned capacities[5] = { 1u, 3u, 1u, 1u, 1u };
    for (unsigned cell = 0u; cell < 5u; ++cell) {
        if (cellCounts[cell] > capacities[cell]) {
            if (why) *why = "gear_cell_capacity";
            return false;
        }
    }
    // A two-item loadout must contain armor and primary gear.
    if (cellCounts[NATIVE_GEAR_ARMOR] != 1u) {
        if (why) *why = "armor_required";
        return false;
    }
    if (cellCounts[NATIVE_GEAR_MAIN] != 1u) {
        if (why) *why = "primary_weapon_required";
        return false;
    }
    if (cellCounts[NATIVE_GEAR_OFFHAND]) {
        const NativeGearRule* main = 0;
        for (unsigned i = 0u; i < gearCount; ++i) {
            if (selectedRules[i]->cellClass == NATIVE_GEAR_MAIN) main = selectedRules[i];
        }
        if (!main) { if (why) *why = "offhand_main_required"; return false; }
        if (main->pair != 1) { if (why) *why = "offhand_pair_unproved"; return false; }
    }
    if (why) *why = "valid";
    return true;
}

bool NativeWargearCatalogue::ReadVector(unsigned header, unsigned stride, unsigned limit,
                             unsigned* beginOut, unsigned* countOut,
                             unsigned capacityOffset, NativeReadFailure* failure) const {
    if (capacityOffset != 8u && capacityOffset != 12u)
        return RefuseNativeRead(failure, "range_capacity_offset", capacityOffset);
    const unsigned headerBytes = capacityOffset + sizeof(unsigned);
    if (!stride) return RefuseNativeRead(failure, "range_stride");
    if (!beginOut || !countOut) return RefuseNativeRead(failure, "range_output");
    if (header > 0xFFFFFFFFu - headerBytes)
        return RefuseNativeRead(failure, "range_header_overflow", header, headerBytes);
    if (!readable_(header, headerBytes))
        return RefuseNativeRead(failure, "range_header_unreadable", header, headerBytes);
    const unsigned begin = *(const unsigned*)header;
    const unsigned end = *(const unsigned*)(header + 4u);
    const unsigned cap = *(const unsigned*)(header + capacityOffset);
    if ((begin & 3u) || (end & 3u) || (cap & 3u))
        return RefuseNativeRead(failure, "range_alignment", begin, end, cap);
    if (end < begin) return RefuseNativeRead(failure, "range_end_before_begin", end, begin, header);
    if (cap < end) return RefuseNativeRead(failure, "range_capacity_before_end", cap, end, header);
    if ((end - begin) % stride)
        return RefuseNativeRead(failure, "range_stride_remainder", end - begin, stride, header);
    if ((end - begin) / stride > limit)
        return RefuseNativeRead(failure, "range_count_limit", (end - begin) / stride, limit, header);
    if (!begin && end) return RefuseNativeRead(failure, "range_null_begin", end, 0u, header);
    if (end != begin && !readable_(begin, end - begin))
        return RefuseNativeRead(failure, "range_contents_unreadable", begin, end - begin, header);
    *beginOut = begin;
    *countOut = (end - begin) / stride;
    return true;
}

bool NativeWargearCatalogue::ReadProperty(unsigned pbg, unsigned type, unsigned key, unsigned* out,
                           NativeReadFailure* failure) const {
    if (!out) return RefuseNativeRead(failure, "property_output");
    if (!pbg) return RefuseNativeRead(failure, "property_null_object");
    if (pbg > 0xFFFFFFFFu - 0x58u) return RefuseNativeRead(failure, "property_object_overflow", pbg);
    if (!readable_(pbg, 0x58u)) return RefuseNativeRead(failure, "property_object_unreadable", pbg);
    if (*(const unsigned*)(pbg + 0x4Cu) != type)
        return RefuseNativeRead(failure, "property_type", *(const unsigned*)(pbg + 0x4Cu), type, pbg);
    if (!*(const unsigned char*)(pbg + 0x55u))
        return RefuseNativeRead(failure, "property_not_loaded", pbg);
    const unsigned entries = *(const unsigned*)(pbg + 0x0Cu);
    const unsigned count = *(const unsigned*)(pbg + 0x10u);
    if (!entries) return RefuseNativeRead(failure, "property_entries_null", pbg);
    if (!count) return RefuseNativeRead(failure, "property_count_zero", pbg);
    if (count > 64u) return RefuseNativeRead(failure, "property_count_limit", count, 64u, pbg);
    if (entries > 0xFFFFFFFFu - count * 8u)
        return RefuseNativeRead(failure, "property_entries_overflow", entries, count, pbg);
    if (!readable_(entries, count * 8u))
        return RefuseNativeRead(failure, "property_entries_unreadable", entries, count, pbg);
    unsigned value = 0u, matches = 0u;
    for (unsigned i = 0u; i < count; ++i) {
        if (*(const unsigned*)(entries + i * 8u) == resolveAddress_(key)) {
            value = *(const unsigned*)(entries + i * 8u + 4u);
            ++matches;
        }
    }
    if (matches != 1u) return RefuseNativeRead(failure, "property_match_count", matches, 1u, key);
    if (!value) return RefuseNativeRead(failure, "property_value_null", key, 0u, pbg);
    if (!readable_(value, 4u)) return RefuseNativeRead(failure, "property_value_unreadable", value, key, pbg);
    *out = value;
    return true;
}

// Read a group already owned by the native manager.
bool NativeWargearCatalogue::FindOwnedGroup(unsigned impl, unsigned type, unsigned id, unsigned* out,
                             NativeReadFailure* failure) const {
    if (!out) return RefuseNativeRead(failure, "owner_output");
    if (type > 0x15u) return RefuseNativeRead(failure, "owner_type", type, 0x15u);
    if (!readable_(impl, 0x40u)) return RefuseNativeRead(failure, "owner_impl_unreadable", impl);
    const unsigned rows = *(const unsigned*)(impl + (id < 0x7FFFFFFFu ? 0x30u : 0x3Cu));
    if (!rows) return RefuseNativeRead(failure, "owner_rows_null", impl, type, id);
    if (rows > 0xFFFFFFFFu - (type + 1u) * 12u)
        return RefuseNativeRead(failure, "owner_rows_overflow", rows, type, id);
    unsigned begin = 0u, count = 0u;
    if (!ReadVector(rows + type * 12u, 4u, 262144u, &begin, &count, 8u, failure)) return false;
    const unsigned index = id < 0x7FFFFFFFu ? id : id - 0x7FFFFFFFu;
    if (index >= count) { *out = 0u; return true; }
    *out = *(const unsigned*)(begin + index * 4u);
    return true;
}

bool NativeWargearCatalogue::HasExpectedShape(unsigned catalogue, unsigned ordinalCount) const {
    unsigned pages = 0u, pageCount = 0u;
    if (catalogue > 0xFFFFFFFFu - 16u ||
        !ReadVector(catalogue + 4u, 0x880u, 8u, &pages, &pageCount) || !pageCount)
        return false;
    unsigned total = 0u;
    for (unsigned family = 0u; family < 2u; ++family) {
        for (unsigned p = 0u; p < pageCount; ++p) {
            unsigned groups = 0u, groupCount = 0u;
            if (!ReadVector(pages + p * 0x880u + (family ? 0x10u : 4u),
                    12u, 256u, &groups, &groupCount)) return false;
            for (unsigned g = 0u; g < groupCount; ++g) {
                unsigned items = 0u, count = 0u;
                if (!ReadVector(groups + g * 12u, 4u,
                        ordinalCount, &items, &count) ||
                    count > ordinalCount - total) return false;
                total += count;
            }
        }
    }
    return total == ordinalCount;
}

bool NativeWargearCatalogue::HasWargearDefinition(unsigned item, NativeReadFailure* failure) const {
    unsigned definition = 0u;
    if (!ReadProperty(item, 0x15u, kNativeWargearPropertyTag, &definition, failure)) return false;
    if (definition > 0xFFFFFFFFu - 0x80u)
        return RefuseNativeRead(failure, "item_definition_overflow", definition, 0x80u, item);
    if (!readable_(definition, 0x80u))
        return RefuseNativeRead(failure, "item_definition_unreadable", definition, 0x80u, item);
    const unsigned type = *(const unsigned*)(definition + 0x78u);
    if (type > 3u) return RefuseNativeRead(failure, "item_type", type, 3u, definition);
    if (type != 0u) return true;
    // Only weapons own the native override/handedness fields; do not demand them of armor.
    if (definition > 0xFFFFFFFFu - 0x43Cu)
        return RefuseNativeRead(failure, "weapon_definition_overflow", definition, 0x43Cu, item);
    if (!readable_(definition + 0x80u, 1u))
        return RefuseNativeRead(failure, "weapon_flags_unreadable", definition + 0x80u);
    if (!readable_(definition + 0x434u, 8u))
        return RefuseNativeRead(failure, "weapon_overrides_header_unreadable", definition + 0x434u);
    const unsigned begin = *(const unsigned*)(definition + 0x434u);
    const unsigned end = *(const unsigned*)(definition + 0x438u);
    if ((begin & 3u) || (end & 3u))
        return RefuseNativeRead(failure, "weapon_overrides_alignment", begin, end, definition);
    if (end < begin) return RefuseNativeRead(failure, "weapon_overrides_order", end, begin, definition);
    if ((end - begin) / 4u > 64u)
        return RefuseNativeRead(failure, "weapon_overrides_count", (end - begin) / 4u, 64u, definition);
    if (!begin && end) return RefuseNativeRead(failure, "weapon_overrides_null_begin", end, 0u, definition);
    if (end != begin && !readable_(begin, end - begin))
        return RefuseNativeRead(failure, "weapon_overrides_unreadable", begin, end, definition);
    for (unsigned at = begin; at < end; at += 4u) {
        const unsigned entry = *(const unsigned*)at;
        if (entry < 0x10000u) return RefuseNativeRead(failure, "weapon_override_low", entry, 0x10000u, at);
        if (entry & 3u) return RefuseNativeRead(failure, "weapon_override_alignment", entry, 4u, at);
        if (entry > 0xFFFFFFFFu - 0x2Cu)
            return RefuseNativeRead(failure, "weapon_override_overflow", entry, 0x2Cu, at);
        if (!readable_(entry, 0x2Cu))
            return RefuseNativeRead(failure, "weapon_override_unreadable", entry, 0x2Cu, at);
    }
    return true;
}

// Hero factory entries have their own condition vector and property key.
bool NativeWargearCatalogue::ValidHeroFactoryEntry(unsigned entry) const {
    unsigned property = 0u;
    if (!ReadProperty(entry, 5u, 0x01301A90u, &property) ||
        property > 0xFFFFFFFFu - 0x244u || !readable_(property + 0x23Cu, 8u)) return false;
    const unsigned begin = *(const unsigned*)(property + 0x23Cu);
    const unsigned end = *(const unsigned*)(property + 0x240u);
    if ((begin & 3u) || (end & 3u) || end < begin || ((end - begin) & 7u) ||
        (end - begin) / 8u > 256u || (!begin && end) ||
        (end != begin && !readable_(begin, end - begin))) return false;
    for (unsigned at = begin; at < end; at += 8u) {
        const unsigned condition = *(const unsigned*)at;
        if (!condition) continue; // Native850390 skips null entries.
        if (condition > 0xFFFFFFFFu - 8u || !readable_(condition, 8u)) return false;
        const unsigned vtable = *(const unsigned*)condition;
        if (vtable > 0xFFFFFFFFu - 16u || !readable_(vtable, 16u) ||
            !executable_(*(const unsigned*)(vtable + 4u), 1u) ||
            !executable_(*(const unsigned*)(vtable + 0x0Cu), 1u)) return false;
    }
    return true; // Native eligibility remains authoritative; no predicate is called or forced here.
}

bool NativeWargearCatalogue::ReadHeroView(NativeHeroCatalogueView& env, unsigned ordinalCount,
                                         const char** refusalOut) const {
    const auto refuse = [&](const char* reason) -> bool {
        if (refusalOut) *refusalOut = reason;
        return false;
    };
    unsigned loadout = 0u, rows = 0u, count = 0u, defaults = 0u, tree = 0u;
    if (!FindOwnedGroup(env.impl, 7u, 0u, &env.tuning)) return refuse("preflight_tuning_group");
    if (!env.tuning && !FindOwnedGroup(env.impl, 7u, 0x7FFFFFFFu, &env.tuning))
        return refuse("preflight_tuning_fallback");
    if (!env.tuning) return refuse("preflight_tuning_absent");
    if (!ReadProperty(env.tuning, 7u, 0x01301AE4u, &env.leveling))
        return refuse("preflight_leveling_property");
    if (env.leveling > 0xFFFFFFFFu - 0x70u || !readable_(env.leveling, 0x70u))
        return refuse("preflight_leveling_shape");
    if (!ReadProperty(env.tuning, 7u, 0x01301ACCu, &env.catalogue))
        return refuse("preflight_catalogue_property");
    if (!ReadProperty(env.tuning, 7u, 0x01301AB8u, &env.factory))
        return refuse("preflight_factory_property");
    if (env.factory > 0xFFFFFFFFu - 0x20u || !readable_(env.factory, 0x20u))
        return refuse("preflight_factory_shape");
    if (!(tree = *(const unsigned*)(env.factory + 0x1Cu)) || !readable_(tree, 0x1Cu))
        return refuse("preflight_factory_tree");
    if (!ReadProperty(env.heroPbg, 1u, 0x01301AE8u, &env.heroLeveling))
        return refuse("preflight_hero_leveling_property");
    if (env.heroLeveling > 0xFFFFFFFFu - 0xFCu || !readable_(env.heroLeveling, 0xFCu))
        return refuse("preflight_hero_leveling_shape");
    if (!ReadProperty(env.heroPbg, 1u, 0x01301A88u, &loadout))
        return refuse("preflight_loadout_property");
    if (loadout > 0xFFFFFFFFu - 0x10u) return refuse("preflight_loadout_range");
    // The loadout vector stores a pool pointer before its capacity.
    if (!ReadVector(loadout + 4u, 16u, 256u, &rows, &count, 12u) || !count)
        return refuse("preflight_loadout_rows");
    if (!ReadProperty(*(const unsigned*)(rows + 8u), 0u, 0x01301AD8u, &defaults))
        return refuse("preflight_defaults_property");
    if (defaults > 0xFFFFFFFFu - 0x20u || !readable_(defaults, 0x20u))
        return refuse("preflight_defaults_shape");
    if (!HasExpectedShape(env.catalogue, ordinalCount)) return refuse("preflight_catalogue_shape");
    if (!ReadVector(defaults + 4u, 4u, 272u, &rows, &count))
        return refuse("preflight_default_item_rows");
    for (unsigned i = 0u; i < count; ++i)
        if (!HasWargearDefinition(*(const unsigned*)(rows + i * 4u)))
            return refuse("preflight_default_item_property");
    if (!ReadVector(env.heroLeveling + 0xECu, 4u, 272u, &rows, &count))
        return refuse("preflight_hero_factory_rows");
    for (unsigned i = 0u; i < count; ++i)
        if (!ValidHeroFactoryEntry(*(const unsigned*)(rows + i * 4u)))
            return refuse("preflight_hero_factory_property");
    if (!ReadVector(defaults + 0x10u, 32u, 256u, &rows, &count))
        return refuse("preflight_default_group_rows");
    for (unsigned i = 0u; i < count; ++i) {
        unsigned items = 0u, itemCount = 0u;
        if (!ReadVector(rows + i * 32u + 0x14u, 4u, 272u, &items, &itemCount))
            return refuse("preflight_default_group_item_rows");
        for (unsigned j = 0u; j < itemCount; ++j)
            if (!HasWargearDefinition(*(const unsigned*)(items + j * 4u)))
                return refuse("preflight_default_group_item_property");
    }
    return true;
}

bool NativeCustomLoadoutValid(unsigned hero, unsigned level, const unsigned* gear, unsigned count,
                              const char** why, const unsigned* cells) {
    return NativeLoadoutValid(hero, level, gear, count, why, cells, false);
}

bool NativeHostLoadoutValid(unsigned hero, unsigned level, const unsigned* gear, unsigned count,
                            const char** why, const unsigned* cells) {
    return NativeLoadoutValid(hero, level, gear, count, why, cells, true);
}

}  // namespace lss::ui
