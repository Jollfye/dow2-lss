#ifndef LSS_STOCK_PRESTIGE_WARGEAR_H
#define LSS_STOCK_PRESTIGE_WARGEAR_H

#include "../heroes/blueprint_identity.h"
#include "../heroes/hero_identity.h"

namespace lss {

// The stock Last Stand roster awards the same three accessories to each hero.
// Final Stand also has hero-specific prestige gear outside this set.
inline unsigned StockPrestigeWargearRank(const char* heroBlueprint, const char* itemBlueprint) {
    constexpr const char* tokens[] = {
        "wargear/wargear/core/race_marine/accessories/survive/point_booster_1",
        "wargear/wargear/core/race_marine/accessories/survive/point_booster_2",
        "wargear/wargear/core/race_marine/accessories/survive/point_booster_3"
    };
    unsigned rank = 0u;
    for (const char* token : tokens) {
        ++rank;
        if (!SameBlueprint(itemBlueprint, token)) continue;
        for (unsigned hero = 0u; hero < kHeroCount; ++hero) {
            if (SameBlueprint(heroBlueprint, HeroBlueprint(hero))) return rank;
        }
        break;
    }
    return 0u;
}

} // namespace lss

#endif
