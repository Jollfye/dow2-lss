#ifndef LSS_HOST_PROFILE_PROJECTION_H
#define LSS_HOST_PROFILE_PROJECTION_H

#include "frozen_host_profile.h"
#include "../../model/rules/last_stand_settings.h"
#include "../../model/wargear/gear_catalog.h"
#include <string.h>

namespace lss::ui {

// Settings and origins are borrowed from one synchronous configuration copy.
// This input deliberately contains no selected hero or native player identity.
struct HostProfileFreezeInput {
    LssGlobalModeV1 mode;
    unsigned editable_generation;
    unsigned configuration_revision;
    const lss::LastStandSettings* settings;
    const lss::LastStandSettingsOrigins* origins;
};

// Copies are compared field by field, including validation and fixed-size array
// contents, without relying on padding or trusting any stored gear count.
inline bool SameFreezeGear(const lss::HeroGear& a, const lss::HeroGear& b) {
    return a.present == b.present && a.count == b.count && a.has_cells == b.has_cells &&
        a.validation == b.validation && memcmp(a.ordinal, b.ordinal, sizeof(a.ordinal)) == 0 &&
        memcmp(a.cells, b.cells, sizeof(a.cells)) == 0;
}

inline bool SameFreezeSettings(const lss::LastStandSettings& a,
                               const lss::LastStandSettings& b) {
    if (a.game_mode != b.game_mode || a.native_hero_editor_enabled != b.native_hero_editor_enabled ||
        a.diagnostics.logs != b.diagnostics.logs || a.diagnostics.tracing != b.diagnostics.tracing ||
        a.diagnostics.developer_probes != b.diagnostics.developer_probes ||
        strncmp(a.diagnostics.lobby_invite_base_url, b.diagnostics.lobby_invite_base_url,
                sizeof(a.diagnostics.lobby_invite_base_url)) != 0) return false;
    for (unsigned s = 0u; s < lss::kCompanionCount; ++s) {
        const lss::CompanionSettings& x = a.companions[s];
        const lss::CompanionSettings& y = b.companions[s];
        if (x.kind != y.kind || x.level != y.level || x.has_hero != y.has_hero ||
            x.hero != y.hero || !SameFreezeGear(x.selected_gear, y.selected_gear)) return false;
        for (unsigned h = 0u; h < lss::kHeroCount; ++h) {
            const lss::HeroLoadout& p = x.hero_loadouts[h];
            const lss::HeroLoadout& q = y.hero_loadouts[h];
            if (p.has_loadout != q.has_loadout || p.level != q.level || !SameFreezeGear(p.gear, q.gear) ||
                p.paint.present != q.paint.present || p.paint.race != q.paint.race ||
                p.paint.ordinal != q.paint.ordinal || p.paint.definition != q.paint.definition ||
                p.paint.validation != q.paint.validation) return false;
        }
    }
    for (unsigned h = 0u; h < lss::kHeroCount; ++h) {
        const lss::HostHeroProfile* x[2] = { &a.host_profiles.solo[h], &a.host_profiles.ai[h] };
        const lss::HostHeroProfile* y[2] = { &b.host_profiles.solo[h], &b.host_profiles.ai[h] };
        for (unsigned m = 0u; m < 2u; ++m)
            if (x[m]->has_loadout != y[m]->has_loadout || x[m]->level != y[m]->level ||
                !SameFreezeGear(x[m]->gear, y[m]->gear)) return false;
    }
    return true;
}

inline bool SameFreezeOrigins(const lss::LastStandSettingsOrigins& a,
                              const lss::LastStandSettingsOrigins& b) {
    for (unsigned s = 0u; s < lss::kCompanionCount; ++s) {
        const lss::CompanionSettingsOrigins& x = a.companions[s];
        const lss::CompanionSettingsOrigins& y = b.companions[s];
        if (x.active_level != y.active_level || x.hero_identity != y.hero_identity ||
            x.selected_gear != y.selected_gear) return false;
        for (unsigned h = 0u; h < lss::kHeroCount; ++h)
            if (x.hero_profiles[h].loadout != y.hero_profiles[h].loadout ||
                x.hero_profiles[h].paint != y.hero_profiles[h].paint) return false;
    }
    for (unsigned h = 0u; h < lss::kHeroCount; ++h)
        if (a.host_profiles.solo[h] != b.host_profiles.solo[h] ||
            a.host_profiles.ai[h] != b.host_profiles.ai[h]) return false;
    return true;
}

inline bool HostProfileGearShapeValid(unsigned hero, const lss::HostHeroProfile& profile) {
    return hero < lss::kHeroCount && profile.has_loadout && profile.level >= 1u && profile.level <= 20u &&
        profile.gear.present && profile.gear.count <= LSS_FROZEN_HOST_GEAR_MAX &&
        StandaloneGearProfileValid(hero, profile.level, profile.gear.ordinal,
                                   profile.gear.has_cells ? profile.gear.cells : nullptr,
                                   profile.gear.count);
}

// Start and the editable lobby require a fully validated stored profile.
inline bool HostStoredProfileValid(unsigned hero, const lss::HostHeroProfile* source,
                                   const lss::SettingsOrigin* origin) {
    return source && origin && *origin == lss::CONFIG_ORIGIN_VALID &&
        source->gear.validation == lss::CONFIG_VALID && HostProfileGearShapeValid(hero, *source);
}

inline void ProjectFrozenHostEntry(const LssSessionStateV1& candidate,
                                   const HostProfileFreezeInput& input,
                                   LssGlobalModeV1 mode, unsigned hero,
                                   LssFrozenHostProfileEntryV1* out) {
    memset(out, 0, sizeof(*out));
    const lss::HostHeroProfile* source = lss::HostProfileForMode(*input.settings, mode, hero);
    const lss::SettingsOrigin* origin = lss::HostProfileOriginForMode(*input.origins, mode, hero);
    out->state = LSS_FROZEN_HOST_ENTRY_REFUSED;
    if (!source || !origin) return;
    out->origin = static_cast<LssU32>(*origin);
    LssFrozenHostProfileV1& value = out->profile;
    value.abi_version = LSS_FROZEN_HOST_PROFILE_ABI_V1;
    value.struct_size = sizeof(value);
    value.generation = value.freeze_generation = candidate.generation;
    value.global_mode = mode;
    value.target = LSS_HOST_TARGET_LOCAL_HOST_HUMAN_V1;
    value.hero_id = hero;
    value.configuration_revision = input.configuration_revision;

    const bool absent = *origin == lss::CONFIG_ORIGIN_ABSENT &&
                        !source->has_loadout && !source->gear.present;
    if (absent) { out->state = LSS_FROZEN_HOST_ENTRY_ABSENT; return; }
    value.profile_present = source->has_loadout ? 1u : 0u;
    value.level = source->level;
    value.gear_count = source->gear.count;
    value.has_cells = source->gear.has_cells ? 1u : 0u;
    const unsigned copyCount = source->gear.count < LSS_FROZEN_HOST_GEAR_MAX ?
        source->gear.count : LSS_FROZEN_HOST_GEAR_MAX;
    for (unsigned i = 0u; i < copyCount; ++i) {
        value.gear[i] = source->gear.ordinal[i];
        if (source->gear.has_cells) value.cells[i] = source->gear.cells[i];
    }
    if (HostStoredProfileValid(hero, source, origin))
        out->state = LSS_FROZEN_HOST_ENTRY_VALID;
}

inline bool ProjectFrozenHostBank(const LssSessionStateV1& editable,
                                  const LssSessionStateV1& candidate,
                                  const HostProfileFreezeInput& input,
                                  LssFrozenHostProfileBankV1* out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (editable.abi_version != LSS_SESSION_STATE_ABI_V1 ||
        editable.struct_size < sizeof(editable) || editable.phase != LSS_SESSION_EDITABLE ||
        editable.start_kind != LSS_START_NONE ||
        candidate.abi_version != LSS_SESSION_STATE_ABI_V1 ||
        candidate.struct_size < sizeof(candidate) || candidate.phase != LSS_SESSION_EDITABLE ||
        candidate.start_kind != LSS_START_LOCAL ||
        (candidate.validity & (LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID)) !=
            (LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID) ||
        LssFrozenHostBankModeIndexV1(candidate.global_mode) < 0 ||
        input.mode != candidate.global_mode || editable.global_mode != candidate.global_mode ||
        input.editable_generation != editable.generation ||
        candidate.generation != editable.generation + 1u || !candidate.generation ||
        !input.settings || !input.origins || input.settings->game_mode != input.mode) return false;
    out->abi_version = LSS_FROZEN_HOST_BANK_ABI_V1;
    out->struct_size = sizeof(*out);
    out->generation = out->freeze_generation = candidate.generation;
    out->global_mode = candidate.global_mode;
    out->configuration_revision = input.configuration_revision;
    for (unsigned m = 0u; m < 2u; ++m) {
        const LssGlobalModeV1 mode = m == 0u ? LSS_MODE_SOLO : LSS_MODE_AI;
        for (unsigned h = 0u; h < lss::kHeroCount; ++h)
            ProjectFrozenHostEntry(candidate, input, mode, h, &out->profiles[m][h]);
    }
    return true;
}

}  // namespace lss::ui
#endif
