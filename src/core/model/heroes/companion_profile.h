#ifndef LSS_COMPANION_PROFILE_H
#define LSS_COMPANION_PROFILE_H

#include "hero_paint_scheme.h"

namespace lss::ui {

const unsigned kSessionRandomLevelDefault = 20u;
const unsigned kCustomGearOrdinalMax = 271u;

struct StoredAiHeroProfile {
    unsigned level;
    unsigned gearCount;
    unsigned gear[7];
    bool hasPaint;
    unsigned paintRace;
    unsigned paintOrdinal;
    unsigned paintDefinition;
    bool hasGearCells;
    unsigned gearCells[7];
    HeroPaintScheme paintScheme;
};
enum StoredAiHeroProfileResult {
    AI_HERO_PROFILE_INVALID = -1, AI_HERO_PROFILE_ABSENT = 0, AI_HERO_PROFILE_VALID = 1
};

bool SessionCustomHeroTokenValid(const char* token);

} // namespace lss::ui
#endif
