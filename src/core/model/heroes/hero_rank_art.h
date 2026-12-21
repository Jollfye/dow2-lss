#ifndef LSS_HERO_RANK_ART_H
#define LSS_HERO_RANK_ART_H

#include <cstdio>

namespace lss {

// Last Stand rank gem/badge texture paths matching the authored 12-hero table:
// 0..7 are standalone + Final Stand heroes, 8..11 are Final Stand-only heroes.
inline bool FormatHeroRankArt(unsigned heroIndex, unsigned level, char* gemOut, unsigned gemCap,
                              char* badgeOut, unsigned badgeCap) {
    static constexpr const char* kRankSuffixes[] = {
        "eldar", // 0: Farseer
        "orc",   // 1: Mekboy
        "sm",    // 2: Space Marine Captain
        "tyr",   // 3: Hive Tyrant
        "csm",   // 4: Chaos Sorcerer
        "ig",    // 5: Lord General
        "tau",   // 6: Shas'O Commander
        "nec",   // 7: Necron Overlord
        "orc",   // 8: Ork Warboss (Final Stand)
        "sm",    // 9: Sister / Apothecary (Final Stand)
        "sm",    // 10: Magos / Techmarine (Final Stand)
        "csm",   // 11: Daemonhost / Chaos Champion (Final Stand)
    };
    static constexpr unsigned kRankHeroCount =
        static_cast<unsigned>(sizeof(kRankSuffixes) / sizeof(kRankSuffixes[0]));
    if (!gemOut || !badgeOut || gemCap == 0u || badgeCap == 0u ||
        heroIndex >= kRankHeroCount || level == 0u || level > 20u) {
        return false;
    }
    const unsigned tier = (level - 1u) / 5u + 1u;
    const int gemLen = std::snprintf(
        gemOut, gemCap,
        "img://DATA:UI\\Textures\\generic\\last_stand_badges\\gems\\t%u_%s",
        tier, kRankSuffixes[heroIndex]);
    const int badgeLen = std::snprintf(
        badgeOut, badgeCap,
        "img://DATA:UI\\Textures\\generic\\last_stand_badges\\%u",
        level);
    if (gemLen < 0 || static_cast<unsigned>(gemLen) >= gemCap ||
        badgeLen < 0 || static_cast<unsigned>(badgeLen) >= badgeCap) {
        gemOut[0] = '\0';
        badgeOut[0] = '\0';
        return false;
    }
    return true;
}

} // namespace lss

#endif // LSS_HERO_RANK_ART_H
