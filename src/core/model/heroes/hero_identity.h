#ifndef LSS_HERO_IDENTITY_H
#define LSS_HERO_IDENTITY_H

namespace lss {

// Last Stand hero IDs persisted by LSS.ini; native adapters map their own index spaces.
enum LastStandHeroId : unsigned {
    HERO_FARSEER = 0u,
    HERO_MEKBOY = 1u,
    HERO_CAPTAIN = 2u,
    HERO_HIVE_TYRANT = 3u,
    HERO_CHAOS_SORCERER = 4u,
    HERO_LORD_GENERAL = 5u,
    HERO_SHAS_O_COMMANDER = 6u,
    HERO_OVERLORD = 7u,
    HERO_COUNT = 8u
};
enum { kHeroCount = HERO_COUNT };
const char* HeroToken(unsigned index);
// Blueprint for the persisted standalone hero ID. Native row order is resolved
// by the editor adapter. Final Stand supplies its own authored catalogue.
const char* HeroBlueprint(unsigned index);
// Texture path relative to the game texture root, without an extension.
const char* HeroPortrait(unsigned index);
// Stock debrief texture from the squad's race directory and squad_ui_ext icon_name.
const char* HeroDebriefPortrait(unsigned index);

} // namespace lss
#endif
