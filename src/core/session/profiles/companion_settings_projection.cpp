#include "companion_settings_projection.h"
#include "../../model/heroes/hero_identity.h"
#include <string.h>

namespace lss::ui {

bool CompanionProfileWhollyAbsent(const lss::CompanionSettingsOrigins& origin) {
    if (origin.hero_identity != lss::CONFIG_ORIGIN_ABSENT ||
        origin.selected_gear != lss::CONFIG_ORIGIN_ABSENT) return false;
    for (unsigned h = 0u; h < lss::kHeroCount; ++h)
        if (origin.hero_profiles[h].loadout != lss::CONFIG_ORIGIN_ABSENT ||
            origin.hero_profiles[h].paint != lss::CONFIG_ORIGIN_ABSENT) return false;
    return true;
}

StoredAiHeroProfileResult ProjectStoredCompanionHeroProfile(
    const lss::LastStandSettings& settings, const lss::LastStandSettingsOrigins& origins,
    unsigned slot, unsigned hero, StoredAiHeroProfile* out) {
    if (!out || slot >= 2u || hero >= lss::kHeroCount) return AI_HERO_PROFILE_INVALID;
    const lss::HeroLoadout& profile = settings.companions[slot].hero_loadouts[hero];
    const lss::HeroProfileOrigins& origin = origins.companions[slot].hero_profiles[hero];
    if (origin.loadout == lss::CONFIG_ORIGIN_ABSENT && origin.paint == lss::CONFIG_ORIGIN_ABSENT)
        return AI_HERO_PROFILE_ABSENT;
    if (origin.loadout != lss::CONFIG_ORIGIN_VALID ||
        (origin.paint != lss::CONFIG_ORIGIN_VALID && origin.paint != lss::CONFIG_ORIGIN_ABSENT) ||
        !profile.has_loadout || !profile.gear.present ||
        profile.gear.validation != lss::CONFIG_VALID ||
        (origin.paint == lss::CONFIG_ORIGIN_VALID && !profile.paint.present) ||
        (origin.paint == lss::CONFIG_ORIGIN_ABSENT && profile.paint.present) ||
        (profile.paint.present && profile.paint.validation != lss::CONFIG_VALID))
        return AI_HERO_PROFILE_INVALID;
    memset(out, 0, sizeof(*out));
    out->level = profile.level;
    out->gearCount = profile.gear.count;
    memcpy(out->gear, profile.gear.ordinal, sizeof(out->gear));
    out->hasGearCells = profile.gear.has_cells;
    if (out->hasGearCells) memcpy(out->gearCells, profile.gear.cells, sizeof(out->gearCells));
    out->hasPaint = profile.paint.present;
    if (out->hasPaint) {
        out->paintRace = profile.paint.race;
        out->paintOrdinal = profile.paint.ordinal;
        out->paintDefinition = profile.paint.definition;
        out->paintScheme = profile.paint.scheme;
    }
    return AI_HERO_PROFILE_VALID;
}

bool ProjectCompanionSettingsToSession(
    const char* const kinds[2], LssSessionStateV1* session,
    const lss::LastStandSettings& settings, const lss::LastStandSettingsOrigins& origins,
    const CompanionSettingsProjectionPorts& ports, bool explicitLevels) {
    ports.retireCells(ports.context);
    if (!session || !kinds) return false;
    session->validity &= ~(LSS_SNAPSHOT_TUPLE_VALID | LSS_SNAPSHOT_CUSTOM_COMPLETE);
    memset(session->slots, 0, sizeof(session->slots));
    bool tupleValid = true, hasCustom = false, customComplete = true;
    for (unsigned i = 0u; i < 2u; ++i) {
        const LssSlotKindV1 kind = ports.kindFromText(ports.context, kinds[i]);
        if (kind == LSS_SLOT_UNKNOWN) return false;
        LssSessionSlotV1& target = session->slots[i];
        const lss::CompanionSettings& source = settings.companions[i];
        const lss::CompanionSettingsOrigins& origin = origins.companions[i];
        target.kind = kind;
        target.fields = LSS_SLOT_HAS_KIND;
        if (kind == LSS_SLOT_EMPTY || kind == LSS_SLOT_OPEN) continue;
        const unsigned level = lss::CompanionLobbyLevel(source, kind);
        if ((!explicitLevels && !(kind == LSS_SLOT_AI_RANDOM && source.random_level) &&
             origin.active_level != lss::CONFIG_ORIGIN_VALID &&
             origin.active_level != lss::CONFIG_ORIGIN_ABSENT) ||
            level < 1u || level > 20u) { tupleValid = false; continue; }
        target.level = level;
        target.fields |= LSS_SLOT_HAS_LEVEL;
        if (kind == LSS_SLOT_AI_RANDOM) continue;
        hasCustom = true;
        if (origin.hero_identity == lss::CONFIG_ORIGIN_ABSENT) {
            if (ports.effectiveDefault(ports.context, i, true, &target)) continue;
            if (ports.freshIdentityOnly(ports.context, i, &target)) {
                tupleValid = customComplete = false;
                continue;
            }
        }
        if (origin.hero_identity != lss::CONFIG_ORIGIN_VALID || !source.has_hero ||
            source.hero >= lss::kHeroCount || !lss::HeroToken(source.hero)) {
            tupleValid = customComplete = false;
            continue;
        }
        if (origin.selected_gear == lss::CONFIG_ORIGIN_ABSENT &&
            origin.hero_profiles[source.hero].loadout == lss::CONFIG_ORIGIN_ABSENT &&
            origin.hero_profiles[source.hero].paint == lss::CONFIG_ORIGIN_ABSENT) {
            if (ports.effectiveDefault(ports.context, i, false, &target)) continue;
        }
        ports.copyHero(ports.context, target.hero, lss::HeroToken(source.hero), sizeof(target.hero));
        target.fields |= LSS_SLOT_HAS_HERO;
        const lss::HeroLoadout& profile = source.hero_loadouts[source.hero];
        if ((origin.selected_gear != lss::CONFIG_ORIGIN_VALID &&
             origin.selected_gear != lss::CONFIG_ORIGIN_ABSENT) ||
            ((origin.selected_gear == lss::CONFIG_ORIGIN_VALID) != source.selected_gear.present) ||
            (source.selected_gear.present && source.selected_gear.validation != lss::CONFIG_VALID)) {
            tupleValid = customComplete = false;
            continue;
        }
        const lss::HeroGear* gear = source.selected_gear.present ? &source.selected_gear : 0;
        const lss::HeroProfileOrigins& profileOrigin = origin.hero_profiles[source.hero];
        if (profile.has_loadout) {
            if (profileOrigin.loadout != lss::CONFIG_ORIGIN_VALID ||
                (profileOrigin.paint != lss::CONFIG_ORIGIN_VALID &&
                 profileOrigin.paint != lss::CONFIG_ORIGIN_ABSENT) ||
                ((profileOrigin.paint == lss::CONFIG_ORIGIN_VALID) != profile.paint.present) ||
                !profile.gear.present || profile.gear.validation != lss::CONFIG_VALID ||
                (profile.paint.present && profile.paint.validation != lss::CONFIG_VALID) ||
                profile.level != source.level ||
                (gear && (gear->count != profile.gear.count ||
                 memcmp(gear->ordinal, profile.gear.ordinal, gear->count * sizeof(unsigned)) != 0))) {
                tupleValid = customComplete = false;
                continue;
            }
            gear = &profile.gear;
        } else if (profileOrigin.loadout != lss::CONFIG_ORIGIN_ABSENT ||
                   profileOrigin.paint != lss::CONFIG_ORIGIN_ABSENT) {
            tupleValid = customComplete = false;
            continue;
        }
        if (!gear || gear->count > lss::kHeroGearMax) {
            tupleValid = customComplete = false;
            continue;
        }
        target.gear_count = gear->count;
        memcpy(target.gear, gear->ordinal, sizeof(target.gear));
        target.fields |= LSS_SLOT_HAS_GEAR;
        if (gear->has_cells) ports.captureCells(ports.context, i, source.hero, &target, gear->cells);
    }
    if (tupleValid) session->validity |= LSS_SNAPSHOT_TUPLE_VALID;
    if (tupleValid && hasCustom && customComplete)
        session->validity |= LSS_SNAPSHOT_CUSTOM_COMPLETE;
    return tupleValid;
}

}  // namespace lss::ui
