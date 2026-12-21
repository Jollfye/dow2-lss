#ifndef LSS_SETTINGS_VALUES_H
#define LSS_SETTINGS_VALUES_H

#include "last_stand_settings.h"
#include <string.h>

namespace lss {

// Compare persisted values, not native-validation results or structure padding.
inline bool SameGearValues(const HeroGear& a, const HeroGear& b) {
    if (a.present != b.present) return false;
    if (!a.present) return true;
    return a.count == b.count && a.count <= kHeroGearMax &&
        a.has_cells == b.has_cells &&
        memcmp(a.ordinal, b.ordinal, a.count * sizeof(unsigned)) == 0 &&
        (!a.has_cells || memcmp(a.cells, b.cells, sizeof(a.cells)) == 0);
}

inline bool SamePaintValues(const HeroPaint& a, const HeroPaint& b) {
    return a.present == b.present && (!a.present || (a.race == b.race &&
        a.ordinal == b.ordinal && a.definition == b.definition && SameHeroPaintScheme(a.scheme, b.scheme)));
}

inline bool SameHostProfileValues(const HostHeroProfile& a, const HostHeroProfile& b) {
    return a.has_loadout == b.has_loadout && (!a.has_loadout ||
        (a.level == b.level && SameGearValues(a.gear, b.gear)));
}

inline bool SameSettingsValues(const LastStandSettings& a, const LastStandSettings& b) {
    if (a.game_mode != b.game_mode || a.native_hero_editor_enabled != b.native_hero_editor_enabled ||
        a.diagnostics.logs != b.diagnostics.logs || a.diagnostics.tracing != b.diagnostics.tracing ||
        a.diagnostics.developer_probes != b.diagnostics.developer_probes) return false;
    for (unsigned s = 0u; s < kCompanionCount; ++s) {
        const CompanionSettings& x = a.companions[s];
        const CompanionSettings& y = b.companions[s];
        if (x.kind != y.kind || x.level != y.level || x.has_hero != y.has_hero ||
            (x.has_hero && x.hero != y.hero) || !SameGearValues(x.selected_gear, y.selected_gear))
            return false;
        for (unsigned h = 0u; h < kHeroCount; ++h) {
            const HeroLoadout& p = x.hero_loadouts[h];
            const HeroLoadout& q = y.hero_loadouts[h];
            if (p.has_loadout != q.has_loadout || (p.has_loadout && p.level != q.level) ||
                !SameGearValues(p.gear, q.gear) || !SamePaintValues(p.paint, q.paint)) return false;
        }
    }
    for (unsigned h = 0u; h < kHeroCount; ++h)
        if (!SameHostProfileValues(a.host_profiles.solo[h], b.host_profiles.solo[h]) ||
            !SameHostProfileValues(a.host_profiles.ai[h], b.host_profiles.ai[h])) return false;
    return true;
}

}  // namespace lss
#endif
