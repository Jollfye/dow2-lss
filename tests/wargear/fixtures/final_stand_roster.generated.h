constexpr unsigned kExperienceByLevel[] = {
    0u, 0u, 100u, 200u, 300u, 400u, 500u, 600u, 700u, 800u, 900u,
    1000u, 1100u, 1200u, 1300u, 1400u, 1500u, 1600u, 1700u, 1800u, 1900u,
};

constexpr const char* kWargearBlueprints[] = {
    "wargear/wargear/core/race_marine/armor/survive/power_default",
    "wargear/wargear/core/race_marine/weapon_ranged/survive/bolter_default",
    "wargear/wargear/core/race_marine/weapon_ranged/survive/bolt_pistol_hero",
    "wargear/wargear/core/race_marine/weapon_melee/survive/thunder_hammer_hero",
    "wargear/wargear/core/race_marine/weapon_ranged/survive/meltagun_hero",
    "wargear/wargear/core/race_marine/weapon_melee/survive/lightning_claw_hero",
    "wargear/wargear/core/race_marine/weapon_melee/survive/techmarine_axe_hero",
    "wargear/wargear/core/race_marine/armor/survive/power_balanced",
    "wargear/wargear/core/race_marine/armor/survive/power_health_regenerative",
    "wargear/wargear/core/race_marine/accessories/survive/drop_energy_generator",
    "wargear/wargear/core/race_marine/accessories/survive/rite_of_the_fallen",
    "wargear/wargear/core/race_marine/accessories/survive/stimpack",
    "wargear/wargear/core/race_finalstand_warboss/armor/survive/default_warboss",
    "wargear/wargear/core/race_finalstand_warboss/weapon_melee/survive/hammer_default_warboss",
    "wargear/wargear/core/race_ork/weapon_ranged/survive/slugga_default",
    "wargear/wargear/core/race_finalstand_warboss/weapon_ranged/survive/snazzy_shoota_warboss",
    "wargear/wargear/core/race_ork/weapon_ranged/survive/rokkit_launcha_hero",
    "wargear/wargear/xp2/campaign/race_ork/weapons_melee/ork_power_klaw_l7_epic_reward",
};

constexpr AuthoredWargear kHeroWargear[] = {
    {0u, 1u, true},
    {1u, 1u, true},
    {2u, 1u, false},
    {3u, 10u, false},
    {4u, 7u, false},
    {5u, 10u, false},
    {6u, 7u, false},
    {7u, 7u, false},
    {8u, 14u, false},
    {9u, 1u, false},
    {10u, 1u, false},
    {11u, 12u, false},
    {12u, 1u, true},
    {13u, 1u, true},
    {14u, 1u, true},
    {15u, 1u, false},
    {16u, 1u, false},
    {17u, 2u, false},
};

constexpr AuthoredHero kHeroes[] = {
    {"sbps/core/race_marine/survive/tactical_marine_hero", "p0", "sp0", 0u, 12u},
    {"sbps/core/race_ork/survive/finalstand_warboss_hero", "p1", "sp1", 12u, 6u},
};

constexpr AuthoredLevel kHeroLevels[][ARRAYSIZE(kExperienceByLevel) - 1] = {
    {
        {1u, 2u}, {2u, 18u}, {3u, 18u}, {4u, 18u}, {5u, 18u},
        {6u, 18u}, {7u, 4u}, {8u, 18u}, {9u, 18u}, {10u, 5u},
        {11u, 18u}, {12u, 11u}, {13u, 18u}, {14u, 8u}, {15u, 18u},
        {16u, 18u}, {17u, 18u}, {18u, 18u}, {19u, 18u}, {20u, 18u},
    },
    {
        {1u, 15u}, {2u, 17u}, {3u, 18u}, {4u, 18u}, {5u, 18u},
        {6u, 18u}, {7u, 18u}, {8u, 18u}, {9u, 18u}, {10u, 18u},
        {11u, 18u}, {12u, 18u}, {13u, 18u}, {14u, 18u}, {15u, 18u},
        {16u, 18u}, {17u, 18u}, {18u, 18u}, {19u, 18u}, {20u, 18u},
    },
};
