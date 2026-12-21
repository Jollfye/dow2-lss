#pragma once

#include "../../src/core/model/rules/settings_values.h"

#include <cstring>

namespace lss { namespace test {

inline bool SameHeroGear(const lss::HeroGear& a, const lss::HeroGear& b) {
    if (a.present != b.present || a.count != b.count ||
        a.has_cells != b.has_cells || a.validation != b.validation) {
        return false;
    }
    for (unsigned i = 0u; i < lss::kHeroGearMax; ++i) {
        if (a.ordinal[i] != b.ordinal[i] || a.cells[i] != b.cells[i]) {
            return false;
        }
    }
    return true;
}

inline bool SameHeroPaint(const lss::HeroPaint& a, const lss::HeroPaint& b) {
    return a.present == b.present &&
        a.race == b.race &&
        a.ordinal == b.ordinal &&
        a.definition == b.definition &&
        a.validation == b.validation &&
        a.scheme.kind == b.scheme.kind &&
        std::memcmp(a.scheme.key, b.scheme.key, sizeof(a.scheme.key)) == 0;
}

inline bool SameHeroLoadout(const lss::HeroLoadout& a, const lss::HeroLoadout& b) {
    return a.has_loadout == b.has_loadout &&
        a.level == b.level &&
        SameHeroGear(a.gear, b.gear) &&
        SameHeroPaint(a.paint, b.paint);
}

inline bool SameCompanionSettings(const lss::CompanionSettings& a, const lss::CompanionSettings& b) {
    if (a.kind != b.kind || a.level != b.level || a.has_hero != b.has_hero ||
        a.hero != b.hero || a.random_level != b.random_level ||
        !SameHeroGear(a.selected_gear, b.selected_gear)) {
        return false;
    }
    for (unsigned i = 0u; i < lss::kHeroCount; ++i) {
        if (!SameHeroLoadout(a.hero_loadouts[i], b.hero_loadouts[i])) {
            return false;
        }
    }
    return true;
}

inline void SetAllCompanionOriginsAbsent(lss::LastStandSettingsOrigins* origins) {
    if (!origins) {
        return;
    }
    for (unsigned s = 0u; s < lss::kCompanionCount; ++s) {
        lss::CompanionSettingsOrigins& c = origins->companions[s];
        c.active_level = lss::CONFIG_ORIGIN_ABSENT;
        c.hero_identity = lss::CONFIG_ORIGIN_ABSENT;
        c.selected_gear = lss::CONFIG_ORIGIN_ABSENT;
        for (unsigned h = 0u; h < lss::kHeroCount; ++h) {
            c.hero_profiles[h].loadout = lss::CONFIG_ORIGIN_ABSENT;
            c.hero_profiles[h].paint = lss::CONFIG_ORIGIN_ABSENT;
        }
    }
    for (unsigned h = 0u; h < lss::kHeroCount; ++h) {
        origins->host_profiles.solo[h] = lss::CONFIG_ORIGIN_ABSENT;
        origins->host_profiles.ai[h] = lss::CONFIG_ORIGIN_ABSENT;
    }
}

inline lss::LastStandSettingsOrigins AbsentSettingsOrigins() {
    lss::LastStandSettingsOrigins origins = {};
    SetAllCompanionOriginsAbsent(&origins);
    return origins;
}

} } // namespace lss::test
