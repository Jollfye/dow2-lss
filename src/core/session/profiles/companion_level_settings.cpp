#include "companion_level_settings.h"
#include "companion_settings_projection.h"
#include "../../model/wargear/level_gear_normalization.h"
#include "../../model/rules/settings_values.h"
#include <string.h>

namespace lss::ui {

bool CanObserveCompanionLobbyLevels(bool heroEditorActive, bool gearEditorActive, bool draftActive) {
    return !heroEditorActive && !gearEditorActive && !draftActive;
}

bool CustomCompanionLevelAccepted(const lss::LastStandSettings& settings,
                                  const lss::LastStandSettingsOrigins& origins,
                                  unsigned slot, unsigned level) {
    if (slot >= lss::kCompanionCount || level < 1u || level > 20u) return false;
    const lss::SettingsOrigin origin = origins.companions[slot].active_level;
    return (origin == lss::CONFIG_ORIGIN_VALID || origin == lss::CONFIG_ORIGIN_ABSENT) &&
        settings.companions[slot].level == level;
}

bool ChangeCustomCompanionLevel(unsigned slot, unsigned level, bool enabled,
                                const CompanionLevelSettingsPorts& ports,
                                unsigned* restoreLevel, const char** why) {
    if (restoreLevel) *restoreLevel = 0u;
    if (why) *why = "configuration_owner_unavailable";
    if (slot >= lss::kCompanionCount || !ports.copy || !ports.commit || !ports.gear) return false;
    lss::LastStandSettings before;
    lss::LastStandSettingsOrigins origins;
    unsigned revision = 0u;
    if (!ports.copy(ports.context, &before, &revision, &origins)) return false;
    const lss::CompanionSettings& source = before.companions[slot];
    const lss::CompanionSettingsOrigins& origin = origins.companions[slot];
    if ((origin.active_level != lss::CONFIG_ORIGIN_VALID &&
         origin.active_level != lss::CONFIG_ORIGIN_ABSENT) || source.level < 1u || source.level > 20u) {
        if (why) *why = "configuration_level_origin_unavailable";
        return false;
    }
    if (restoreLevel) *restoreLevel = source.level;
    if (level < 1u || level > 20u) { if (why) *why = "level_invalid"; return false; }
    if (level == source.level) { if (why) *why = "unchanged"; return true; }
    if (!enabled) { if (why) *why = "configuration_write_disabled"; return false; }

    if ((origin.hero_identity == lss::CONFIG_ORIGIN_ABSENT) != !source.has_hero ||
        (source.has_hero && (origin.hero_identity != lss::CONFIG_ORIGIN_VALID ||
                             source.hero >= lss::kHeroCount)) ||
        (origin.selected_gear != lss::CONFIG_ORIGIN_ABSENT &&
         origin.selected_gear != lss::CONFIG_ORIGIN_VALID) ||
        ((origin.selected_gear == lss::CONFIG_ORIGIN_VALID) != source.selected_gear.present)) {
        if (why) *why = "configuration_active_profile_unavailable";
        return false;
    }
    lss::LastStandSettings candidate = before;
    lss::CompanionSettings& target = candidate.companions[slot];
    if (source.has_hero) {
        const lss::HeroLoadout& profile = source.hero_loadouts[source.hero];
        StoredAiHeroProfile projected;
        const StoredAiHeroProfileResult result =
            ProjectStoredCompanionHeroProfile(before, origins, slot, source.hero, &projected);
        if (result == AI_HERO_PROFILE_INVALID ||
            (result == AI_HERO_PROFILE_ABSENT && (profile.has_loadout || profile.gear.present || profile.paint.present)) ||
            (result == AI_HERO_PROFILE_VALID && (profile.level != source.level ||
             (source.selected_gear.present &&
              (source.selected_gear.count != profile.gear.count ||
               source.selected_gear.count > lss::kHeroGearMax ||
               memcmp(source.selected_gear.ordinal, profile.gear.ordinal,
                      source.selected_gear.count * sizeof(unsigned)) != 0))))) {
            if (why) *why = "configuration_active_profile_inconsistent";
            return false;
        }
        if (source.selected_gear.present) {
            if (source.selected_gear.validation != lss::CONFIG_VALID) {
                if (why) *why = "configuration_active_gear_unavailable";
                return false;
            }
        }
        bool locked = false;
        const lss::HeroGear* savedGear[2] = {
            source.selected_gear.present ? &source.selected_gear : 0,
            result == AI_HERO_PROFILE_VALID ? &profile.gear : 0
        };
        for (unsigned i = 0u; i < 2u; ++i) {
            if (!savedGear[i]) continue;
            const char* gearWhy = 0;
            if (!ports.gear(ports.context, source.hero, level, *savedGear[i], &gearWhy)) {
                if (level >= source.level || !gearWhy || strcmp(gearWhy, "gear_level_locked") != 0) {
                    if (why) *why = gearWhy ? gearWhy : "configuration_native_gear_unproved";
                    return false;
                }
                locked = true;
            }
        }
        if (locked) {
            if (source.kind != LSS_SLOT_AI_CUSTOM) {
                if (why) *why = "configuration_companion_kind_unavailable";
                return false;
            }
            // Only the profile carries saved physical cells; the active alias is ordinal-only.
            const lss::HeroGear& authoritative = savedGear[1] ? *savedGear[1] : *savedGear[0];
            // Every source is checked; the shared helper checks the authoritative source.
            for (unsigned i = 0u; i < 2u; ++i) {
                if (savedGear[i] && savedGear[i] != &authoritative &&
                    !ports.gear(ports.context, source.hero, source.level, *savedGear[i], why)) return false;
            }
            lss::HeroGear normalized = {};
            if (!NormalizeLevelLockedGear(ports.context, ports.gear, ports.normalizeDownlevel,
                    source.hero, source.level, level, authoritative, &normalized, why)) return false;
            lss::HeroGear active = normalized;
            active.has_cells = false;
            memset(active.cells, 0, sizeof(active.cells));
            if (source.selected_gear.present) {
                if (!ports.gear(ports.context, source.hero, level, active, why)) return false;
                target.selected_gear = active;
            }
            // Preserve the physical cells when the old tuple only had an active alias.
            lss::HeroLoadout& updated = target.hero_loadouts[source.hero];
            updated.has_loadout = true;
            updated.gear = normalized;
        }
        if (result == AI_HERO_PROFILE_VALID || locked) {
            target.hero_loadouts[source.hero].level = level;
        }
    } else if (source.selected_gear.present) {
        if (why) *why = "configuration_gear_without_hero";
        return false;
    }
    target.level = level;
    if (!ports.commit(ports.context, candidate, revision, why)) {
        lss::LastStandSettings after;
        lss::LastStandSettingsOrigins afterOrigins;
        unsigned afterRevision = 0u;
        if (!ports.copy(ports.context, &after, &afterRevision, &afterOrigins) ||
            !lss::SameSettingsValues(before, after) ||
            (afterOrigins.companions[slot].active_level != lss::CONFIG_ORIGIN_VALID &&
             afterOrigins.companions[slot].active_level != lss::CONFIG_ORIGIN_ABSENT)) {
            if (restoreLevel) *restoreLevel = 0u;
        }
        return false;
    }
    lss::LastStandSettings after;
    lss::LastStandSettingsOrigins afterOrigins;
    unsigned afterRevision = 0u;
    if (!ports.copy(ports.context, &after, &afterRevision, &afterOrigins) ||
        afterRevision == revision || !lss::SameSettingsValues(candidate, after) ||
        afterOrigins.companions[slot].active_level != lss::CONFIG_ORIGIN_VALID ||
        (source.has_hero && target.hero_loadouts[source.hero].has_loadout &&
         afterOrigins.companions[slot].hero_profiles[source.hero].loadout != lss::CONFIG_ORIGIN_VALID)) {
        if (restoreLevel) *restoreLevel = 0u;
        if (why) *why = "configuration_commit_readback_unverified";
        return false;
    }
    if (restoreLevel) *restoreLevel = level;
    if (why) *why = "committed";
    return true;
}


}  // namespace lss::ui
