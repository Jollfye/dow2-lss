#include "companion_ready_settings.h"
#include "../model/heroes/hero_identity.h"
#include "../model/rules/settings_values.h"
#include <string.h>

namespace lss::ui {

bool WriteCompanionReadySettings(const LssSessionStateV1& current, unsigned slot,
                                 const DetachedAiCustomDraft& draft,
                                 const CompanionReadySettingsPorts& ports,
                                 const char** whyOut) {
    lss::LastStandSettings candidate;
    lss::LastStandSettingsOrigins origins;
    unsigned revision = 0u;
    if (!ports.copy(ports.context, &candidate, &revision, &origins)) {
        if (whyOut) *whyOut = "configuration_owner_unavailable";
        return false;
    }
    lss::CompanionSettings& companion = candidate.companions[slot];
    lss::HeroLoadout& previous = companion.hero_loadouts[draft.heroIndex];
    const lss::HeroProfileOrigins& activeOrigin = origins.companions[slot].hero_profiles[draft.heroIndex];
    if (!draft.hasPaint && activeOrigin.paint != lss::CONFIG_ORIGIN_ABSENT &&
        activeOrigin.paint != lss::CONFIG_ORIGIN_VALID) {
        if (whyOut) *whyOut = "configuration_active_paint_origin_unavailable";
        return false;
    }
    if (previous.has_loadout && previous.gear.has_cells && !draft.hasGearCells) {
        if (whyOut) *whyOut = "configuration_native_cell_map_discarded";
        return false;
    }
    // Preserve the old active-only source as a per-hero group at Ready, but
    // only when owner metadata proves the target group was wholly absent.
    const LssSessionSlotV1& source = current.slots[slot];
    const int sourceHero = ports.heroIndex(ports.context, source.hero);
    const char* nativeWhy = 0;
    bool implicitSourceBacksStage = false;
    if ((source.fields & (LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_GEAR)) ==
            (LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_GEAR) &&
        sourceHero >= 0 && (unsigned)sourceHero != draft.heroIndex &&
        !(draft.stagedProfileValid[sourceHero] && draft.stagedProfileHasGear[sourceHero])) {
        lss::HeroLoadout& sourceProfile = companion.hero_loadouts[sourceHero];
        const lss::HeroProfileOrigins& sourceOrigin = origins.companions[slot].hero_profiles[sourceHero];
        if (sourceOrigin.loadout == lss::CONFIG_ORIGIN_ABSENT &&
            sourceOrigin.paint == lss::CONFIG_ORIGIN_ABSENT) {
            if (source.gear_count > lss::kHeroGearMax ||
                !ports.gear(ports.context, (unsigned)sourceHero, source.level, source.gear,
                                          source.gear_count, &nativeWhy, NULL)) {
                if (whyOut) *whyOut = nativeWhy ? nativeWhy : "configuration_source_gear_unproved";
                return false;
            }
            const lss::CompanionSettingsOrigins& sourceOrigins = origins.companions[slot];
            const unsigned empty[7] = {};
            const bool levelOriginMatches =
                (sourceOrigins.active_level == lss::CONFIG_ORIGIN_ABSENT &&
                 source.level == kSessionRandomLevelDefault) ||
                (sourceOrigins.active_level == lss::CONFIG_ORIGIN_VALID &&
                 source.level == companion.level);
            const bool implicitSource = levelOriginMatches &&
                !companion.has_hero && !companion.selected_gear.present &&
                !sourceProfile.has_loadout && !sourceProfile.paint.present &&
                draft.stagedProfileValid[sourceHero] &&
                !draft.stagedProfileHasGear[sourceHero] &&
                !draft.stagedProfileGearCount[sourceHero] &&
                !draft.stagedProfileHasGearCells[sourceHero] &&
                draft.stagedProfileLevel[sourceHero] == source.level &&
                memcmp(draft.stagedProfileGear[sourceHero], empty, sizeof(empty)) == 0 &&
                memcmp(draft.stagedProfileGearCells[sourceHero], empty, sizeof(empty)) == 0 &&
                ports.profileWhollyAbsent && ports.profileWhollyAbsent(ports.context, sourceOrigins);
            const bool untouchedImplicitSource = implicitSource &&
                source.level == kSessionRandomLevelDefault &&
                !draft.stagedProfileHasPaint[sourceHero];
            if (!untouchedImplicitSource) {
                sourceProfile.has_loadout = true;
                sourceProfile.level = source.level;
                sourceProfile.gear = lss::HeroGear();
                sourceProfile.gear.present = true;
                sourceProfile.gear.count = source.gear_count;
                memcpy(sourceProfile.gear.ordinal, source.gear, sizeof(sourceProfile.gear.ordinal));
                implicitSourceBacksStage = implicitSource;
            }
        } else if (sourceOrigin.loadout != lss::CONFIG_ORIGIN_VALID ||
                   (sourceOrigin.paint != lss::CONFIG_ORIGIN_VALID &&
                    sourceOrigin.paint != lss::CONFIG_ORIGIN_ABSENT)) {
            if (whyOut) *whyOut = "configuration_source_profile_unavailable";
            return false;
        }
    }
    if (!ports.gear(ports.context, draft.heroIndex, draft.level, draft.gear, draft.gearCount,
                                  &nativeWhy, draft.hasGearCells ? draft.gearCells : NULL)) {
        if (whyOut) *whyOut = nativeWhy ? nativeWhy : "configuration_native_gear_unproved";
        return false;
    }
    for (unsigned h = 0u; h < lss::kHeroCount; ++h) {
        if (h == draft.heroIndex || !draft.stagedProfileValid[h]) continue;
        if (draft.stagedProfileLevel[h] < 1u || draft.stagedProfileLevel[h] > 20u ||
            draft.stagedProfileGearCount[h] > lss::kHeroGearMax ||
            (!draft.stagedProfileHasGear[h] && draft.stagedProfileGearCount[h] != 0u)) {
            if (whyOut) *whyOut = "configuration_staged_profile_invalid";
            return false;
        }
        lss::HeroLoadout& staged = companion.hero_loadouts[h];
        const lss::HeroProfileOrigins& stagedOrigin = origins.companions[slot].hero_profiles[h];
        if (!draft.stagedProfileHasPaint[h] && stagedOrigin.paint != lss::CONFIG_ORIGIN_ABSENT &&
            stagedOrigin.paint != lss::CONFIG_ORIGIN_VALID) {
            if (whyOut) *whyOut = "configuration_staged_paint_origin_unavailable";
            return false;
        }
        if (!staged.has_loadout && draft.stagedProfileLevel[h] == kSessionRandomLevelDefault &&
            !draft.stagedProfileHasGear[h] && !draft.stagedProfileGearCount[h] &&
            !draft.stagedProfileHasPaint[h]) continue;
        if (staged.has_loadout && staged.gear.has_cells && !draft.stagedProfileHasGearCells[h]) {
            if (whyOut) *whyOut = "configuration_staged_cells_discarded";
            return false;
        }
        const bool unchanged = (implicitSourceBacksStage && h == (unsigned)sourceHero) ||
            (staged.has_loadout && staged.level == draft.stagedProfileLevel[h] &&
             staged.gear.count == draft.stagedProfileGearCount[h] &&
             memcmp(staged.gear.ordinal, draft.stagedProfileGear[h], sizeof(staged.gear.ordinal)) == 0 &&
             staged.gear.has_cells == draft.stagedProfileHasGearCells[h] &&
             (!staged.gear.has_cells || memcmp(staged.gear.cells, draft.stagedProfileGearCells[h],
                                                sizeof(staged.gear.cells)) == 0));
        if (!unchanged) {
            if (draft.stagedProfileHasGear[h]) {
                if (!ports.gear(ports.context, h, draft.stagedProfileLevel[h], draft.stagedProfileGear[h],
                    draft.stagedProfileGearCount[h], &nativeWhy,
                    draft.stagedProfileHasGearCells[h] ? draft.stagedProfileGearCells[h] : NULL)) {
                    if (whyOut) *whyOut = nativeWhy ? nativeWhy : "configuration_staged_gear_unproved";
                    return false;
                }
                staged.gear = lss::HeroGear();
                staged.gear.present = true;
                staged.gear.count = draft.stagedProfileGearCount[h];
                memcpy(staged.gear.ordinal, draft.stagedProfileGear[h], sizeof(staged.gear.ordinal));
                staged.gear.has_cells = draft.stagedProfileHasGearCells[h];
                if (staged.gear.has_cells)
                    memcpy(staged.gear.cells, draft.stagedProfileGearCells[h], sizeof(staged.gear.cells));
            } else {
                // A newly painted hero can leave the hero screen before its Wargear screen is opened.
                const bool newProfile = h != static_cast<unsigned>(sourceHero) && !staged.has_loadout &&
                    stagedOrigin.loadout == lss::CONFIG_ORIGIN_ABSENT && stagedOrigin.paint == lss::CONFIG_ORIGIN_ABSENT;
                const char* starterWhy = nullptr;
                if (!newProfile || draft.stagedProfileHasGearCells[h] || !ports.starterGear ||
                    !ports.starterGear(ports.context, h, draft.stagedProfileLevel[h], &staged.gear, &starterWhy)) {
                    if (whyOut) *whyOut = starterWhy ? starterWhy : "configuration_staged_gear_unproved";
                    return false;
                }
            }
            staged.has_loadout = true;
            staged.level = draft.stagedProfileLevel[h];
        }
        if (draft.stagedProfileHasPaint[h]) {
            const HeroPaint chosen = {true, draft.stagedProfilePaintRace[h], draft.stagedProfilePaintOrdinal[h],
                draft.stagedProfilePaintDefinition[h], staged.paint.validation, draft.stagedProfilePaintScheme[h]};
            if (!SamePaintValues(staged.paint, chosen) && !ports.paint(ports.context, h, chosen)) {
                if (whyOut) *whyOut = "configuration_staged_paint_unproved";
                return false;
            }
            staged.paint = chosen;
        }
    }
    companion.level = draft.level;
    companion.has_hero = true;
    companion.hero = draft.heroIndex;
    companion.selected_gear = lss::HeroGear();
    companion.selected_gear.present = true;
    companion.selected_gear.count = draft.gearCount;
    memcpy(companion.selected_gear.ordinal, draft.gear, sizeof(companion.selected_gear.ordinal));
    previous.has_loadout = true;
    previous.level = draft.level;
    previous.gear = lss::HeroGear();
    previous.gear.present = true;
    previous.gear.count = draft.gearCount;
    memcpy(previous.gear.ordinal, draft.gear, sizeof(previous.gear.ordinal));
    previous.gear.has_cells = draft.hasGearCells;
    if (draft.hasGearCells) memcpy(previous.gear.cells, draft.gearCells, sizeof(previous.gear.cells));
    if (draft.hasPaint) {
        const HeroPaint chosen = {true, draft.paintRace, draft.paintOrdinal, draft.paintDefinition,
                                  previous.paint.validation, draft.paintScheme};
        if (!ports.paint(ports.context, draft.heroIndex, chosen)) {
            if (whyOut) *whyOut = "configuration_native_paint_unproved";
            return false;
        }
        previous.paint = chosen;
    }
    return ports.commit(ports.context, candidate, revision, whyOut);
}

}  // namespace lss::ui
