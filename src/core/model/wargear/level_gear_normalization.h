#ifndef LSS_LEVEL_GEAR_NORMALIZATION_H
#define LSS_LEVEL_GEAR_NORMALIZATION_H

#include "../rules/last_stand_settings.h"
#include <string.h>

namespace lss::ui {

typedef bool (*LevelGearCheck)(void*, unsigned, unsigned, const lss::HeroGear&, const char**);
typedef bool (*LevelGearNormalize)(void*, unsigned, unsigned, unsigned, const lss::HeroGear&,
                                   lss::HeroGear*, const char**);

constexpr char kGearLevelLocked[] = "gear_level_locked";

// The caller has proved the current loadout. A target-level lock is the
// reason to try a native fallback while lowering the level. The normalizer
// validates the result before publishing it.
template <typename Loadout, typename Check, typename Normalize>
bool SelectGearForLevelChange(const Loadout& source, unsigned sourceLevel, unsigned targetLevel,
                              const Check& checkTarget, const Normalize& normalize,
                              Loadout* out, const char** why, const char* unproved) {
    const char* targetWhy = nullptr;
    if (checkTarget(source, &targetWhy)) {
        *out = source;
        return true;
    }
    if (targetLevel < sourceLevel && targetWhy && strcmp(targetWhy, kGearLevelLocked) == 0)
        return normalize(out, why);
    if (why) *why = targetWhy ? targetWhy : unproved;
    return false;
}

// The caller has already established a target-level lock. Prove the source,
// borrow the native normalizer, and independently validate its result.
inline bool NormalizeLevelLockedGear(void* context, LevelGearCheck check,
                                     LevelGearNormalize normalize, unsigned hero,
                                     unsigned sourceLevel, unsigned targetLevel,
                                     const lss::HeroGear& source, lss::HeroGear* out,
                                     const char** why) {
    if (!check || !out || sourceLevel < 1u || sourceLevel > 20u ||
        targetLevel < 1u || targetLevel >= sourceLevel) {
        if (why) *why = "configuration_downlevel_context_invalid";
        return false;
    }
    if (!check(context, hero, sourceLevel, source, why)) return false;
    if (!normalize) {
        if (why) *why = "configuration_downlevel_normalization_unavailable";
        return false;
    }
    lss::HeroGear normalized = {};
    if (!normalize(context, hero, sourceLevel, targetLevel, source, &normalized, why)) return false;
    if (!normalized.present || !normalized.has_cells || normalized.count < 2u ||
        normalized.count > lss::kHeroGearMax || normalized.validation != lss::CONFIG_VALID) {
        if (why) *why = "configuration_normalized_gear_unavailable";
        return false;
    }
    if (!check(context, hero, targetLevel, normalized, why)) return false;
    *out = normalized;
    return true;
}

}  // namespace lss::ui
#endif
