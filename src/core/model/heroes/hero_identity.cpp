#include "hero_identity.h"

namespace lss {
namespace {
struct HeroIdentity {
    LastStandHeroId id;
    const char* token;
    const char* blueprint;
    const char* portrait;
    const char* debriefPortrait;
};

constexpr HeroIdentity kHeroes[] = {
    { HERO_FARSEER, "farseer", "sbps\\core\\race_eldar\\survive\\farseer_hero",
      "generic\\fe\\game_setup\\heroes\\hero_xs_eldar_farseer", "eldar/portraits/eld_farseer" },
    { HERO_MEKBOY, "mekboy", "sbps\\core\\race_ork\\survive\\mekboy_hero",
      "generic\\fe\\game_setup\\heroes\\hero_xs_ork_mekboy", "orks/portraits/ork_mek_boy_hero" },
    { HERO_CAPTAIN, "tacmarine", "sbps\\core\\race_marine\\survive\\tactical_marine_hero",
      "generic\\fe\\game_setup\\heroes\\hero_xs_sm_tacmarine", "space_marines/portraits/sm_tactical_marine" },
    { HERO_HIVE_TYRANT, "hive_tyrant", "sbps\\core\\race_tyranid\\survive\\hive_tyrant_hero",
      "generic\\fe\\game_setup\\heroes\\hero_xs_tyranid_hive_tyrant", "tyranids/portraits/tyr_hive_tyrant" },
    { HERO_CHAOS_SORCERER, "chaos_sorcerer", "sbps\\core\\race_chaos\\survive\\chaos_sorcerer_hero",
      "generic\\fe\\game_setup\\heroes\\hero_xs_csm_sorceror", "chaos_marines/portraits/csm_sorcerer" },
    { HERO_LORD_GENERAL, "ig_commander", "sbps\\core\\race_imperial_guard\\survive\\ig_commander_hero",
      "generic\\fe\\game_setup\\heroes\\hero_xs_ig_commander", "imperial_guard/portraits/ig_commander" },
    { HERO_SHAS_O_COMMANDER, "tau_commander", "sbps\\core\\race_tau\\survive\\commander_hero",
      "generic\\fe\\game_setup\\heroes\\hero_xs_tau_commander", "tau/portraits/tau_commander" },
    { HERO_OVERLORD, "necron_overlord", "sbps\\core\\race_necron\\survive\\necron_overlord_hero",
      "generic\\fe\\game_setup\\heroes\\hero_xs_necron_overlord", "necron/portraits/necron_overlord" },
};
static_assert(sizeof(kHeroes) / sizeof(kHeroes[0]) == kHeroCount, "hero count changed");

const HeroIdentity* FindHeroIdentity(unsigned index) {
    return index < kHeroCount && kHeroes[index].id == index ? &kHeroes[index] : nullptr;
}

} // namespace

const char* HeroToken(unsigned index) {
    const auto* hero = FindHeroIdentity(index);
    return hero ? hero->token : nullptr;
}

const char* HeroBlueprint(unsigned index) {
    const auto* hero = FindHeroIdentity(index);
    return hero ? hero->blueprint : nullptr;
}

const char* HeroPortrait(unsigned index) {
    const auto* hero = FindHeroIdentity(index);
    return hero ? hero->portrait : nullptr;
}

const char* HeroDebriefPortrait(unsigned index) {
    const auto* hero = FindHeroIdentity(index);
    return hero ? hero->debriefPortrait : nullptr;
}
} // namespace lss
