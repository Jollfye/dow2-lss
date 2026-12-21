#ifndef LSS_FINAL_STAND_HERO_PROGRESS_H
#define LSS_FINAL_STAND_HERO_PROGRESS_H

#include <windows.h>
#include "../../../../core/model/heroes/blueprint_identity.h"
#include "../../../../adapters/dow2/ui/hero_selection/roster/hero_selection_roster_rows.h"

namespace lss {
namespace final_stand {

using lss::SameBlueprint;

struct NativeHeroReward {
    unsigned owner;
    unsigned heroPbg;
    unsigned rewardLevel;
    unsigned itemId;
    char blueprint[lss::ui::kHeroSelectionFilenameCapacity];
};

// Borrowed copies from a single native editor observation.
struct HeroProgressRequest {
    unsigned mode;
    unsigned owner;
    unsigned nativeItem;
    unsigned heroPbg;
    unsigned level;
    unsigned rosterCount;
    const lss::ui::HeroSelectionCopiedRow* roster;
    const NativeHeroReward* reward;
};

struct HeroProgress {
    unsigned mode;
    unsigned owner;
    unsigned nativeItem;
    unsigned heroPbg;
    unsigned level;
    unsigned maximumLevel;
    unsigned currentXp;
    unsigned requiredXp;
    unsigned titleUcs;
    unsigned nextTitleUcs;
    unsigned nextRewardId;
    const char* heroBlueprint;
    const char* nextRewardBlueprint;
};

struct NativeHeroWargear {
    unsigned owner;
    unsigned heroPbg;
    unsigned itemId;
    char blueprint[lss::ui::kHeroSelectionFilenameCapacity];
};

enum class HeroWargearAccess : unsigned {
    Unknown,
    AvailableAtLevel,
    RequiresHigherLevel,
    RequiresNativeUnlock
};

struct HeroWargearLevel {
    unsigned itemId;
    unsigned minimumLevel;
    HeroWargearAccess access;
};

struct AuthoredHeroExperience {
    unsigned currentXp;
    unsigned requiredXp;
};

// The entry XP for this selected level and the next threshold, capped at the maximum.
bool ReadAuthoredHeroExperience(unsigned level, AuthoredHeroExperience* result);

// Returns the current level and authored next reward. Blueprint strings live
// with the DLL. A zero item ID means the native item still needs confirmation.
bool ResolveHeroProgress(const HeroProgressRequest& request, HeroProgress* result);

// Checks the authored level gate for an item observed on the current editor.
// The native editor still validates unlocks, slot compatibility and equipment.
bool ResolveHeroWargearLevel(const HeroProgressRequest& editor, const NativeHeroWargear& item,
                            HeroWargearLevel* result, const char** authoredBlueprint = nullptr);
bool IsDefaultHeroWargear(const HeroProgressRequest& editor, const NativeHeroWargear& item);

} // namespace final_stand
} // namespace lss

extern "C" BOOL WINAPI LssFsResolveHeroProgressV1(
    const lss::final_stand::HeroProgressRequest* request, lss::final_stand::HeroProgress* result);

extern "C" BOOL WINAPI LssFsResolveHeroWargearLevelV1(
    const lss::final_stand::HeroProgressRequest* editor, const lss::final_stand::NativeHeroWargear* item,
    lss::final_stand::HeroWargearLevel* result);

#endif
