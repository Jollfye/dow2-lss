#ifndef LSS_FINAL_STAND_ROSTER_H
#define LSS_FINAL_STAND_ROSTER_H

namespace lss::final_stand {

struct AuthoredWargear {
    unsigned blueprintIndex;
    unsigned minimumLevel; // Zero requires a native prestige unlock.
    bool isDefault;
};

// These lookups share the progression catalogue compiled into the runtime.
int FindAuthoredHero(const char* blueprint);
unsigned AuthoredHeroCount();
const char* AuthoredHeroBlueprint(unsigned hero);
const char* AuthoredHeroPortrait(unsigned hero);
const char* AuthoredSmallHeroPortrait(unsigned hero);
unsigned AuthoredMaximumLevel();
unsigned AuthoredWargearCount();
const AuthoredWargear* AuthoredHeroWargear(unsigned hero, unsigned& count);
const AuthoredWargear* FindAuthoredHeroWargear(unsigned hero, const char* blueprint);
const char* AuthoredWargearBlueprint(unsigned blueprintIndex);

const char* FindAuthoredNextWargear(const char* hero, unsigned level);

} // namespace lss::final_stand

#endif
