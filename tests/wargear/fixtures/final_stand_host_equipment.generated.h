// Tags: 0=none, 1=power_armour, 2=bolter, 3=bolt_pistol, 4=twohanded_hammer,
// 5=melta_gun, 6=ls_lightning_claw, 7=ls_power_axe_tech_only,
// 8=techmarine_armour, 9=apothecary_armour, 10=ls_tech_only, 11=ls_apoth_only,
// 12=default_armour
constexpr EquipmentRequirement kEquipmentRequirements[] = {
    // thunder_hammer_hero (0..3): Not(techmarine_armour), Not(apothecary_armour)
    {Requirement::Tag, 8u, 0u},
    {Requirement::Tag, 9u, 0u},
    {Requirement::Not, 0u, 1u},
    {Requirement::Not, 1u, 1u},
    // meltagun_hero (4..5): Not(False)
    {Requirement::False, 0u, 0u},
    {Requirement::Not, 4u, 1u},
    // lightning_claw_hero (6..9): Not(techmarine_armour), Not(apothecary_armour)
    {Requirement::Tag, 8u, 0u},
    {Requirement::Tag, 9u, 0u},
    {Requirement::Not, 6u, 1u},
    {Requirement::Not, 7u, 1u},
    // techmarine_axe_hero (10..14): Any(default_armour, techmarine_armour), Tag(techmarine_armour)
    {Requirement::Tag, 12u, 0u},
    {Requirement::Tag, 8u, 0u},
    {Requirement::Any, 10u, 2u},
    {Requirement::Tag, 8u, 0u},
    // power_balanced (14..19): Not(ls_lightning_claw), Not(twohanded_hammer), Not(ls_apoth_only)
    {Requirement::Tag, 6u, 0u},
    {Requirement::Tag, 4u, 0u},
    {Requirement::Tag, 11u, 0u},
    {Requirement::Not, 14u, 1u},
    {Requirement::Not, 15u, 1u},
    {Requirement::Not, 16u, 1u},
    // power_health_regenerative (20..25): Not(ls_lightning_claw), Not(twohanded_hammer), Not(ls_tech_only)
    {Requirement::Tag, 6u, 0u},
    {Requirement::Tag, 4u, 0u},
    {Requirement::Tag, 10u, 0u},
    {Requirement::Not, 20u, 1u},
    {Requirement::Not, 21u, 1u},
    {Requirement::Not, 22u, 1u},
    // drop_energy_generator (26..29): Not(power_armour), Not(apothecary_armour)
    {Requirement::Tag, 1u, 0u},
    {Requirement::Tag, 9u, 0u},
    {Requirement::Not, 26u, 1u},
    {Requirement::Not, 27u, 1u},
    // rite_of_the_fallen (30..33): Not(power_armour), Not(techmarine_armour)
    {Requirement::Tag, 1u, 0u},
    {Requirement::Tag, 8u, 0u},
    {Requirement::Not, 30u, 1u},
    {Requirement::Not, 31u, 1u},
};

constexpr AuthoredEquipment kEquipment[] = {
    {Placement::Armor, false, true, 1u, 0u, 0u},
    {Placement::PrimaryWeapon, true, true, 2u, 0u, 0u},
    {Placement::PrimaryWeapon, false, false, 3u, 0u, 0u},
    {Placement::PrimaryWeapon, true, false, 4u, 2u, 2u},
    {Placement::PrimaryWeapon, true, false, 5u, 5u, 1u},
    {Placement::OffhandWeapon, false, false, 6u, 8u, 2u},
    {Placement::OffhandWeapon, false, false, 7u, 12u, 2u},
    {Placement::Armor, false, false, 8u, 17u, 3u},
    {Placement::Armor, false, false, 9u, 23u, 3u},
    {Placement::Accessory, false, false, 10u, 28u, 2u},
    {Placement::Accessory, false, false, 11u, 32u, 2u},
    {Placement::Accessory, false, false, 0u, 0u, 0u},
    {Placement::Armor, false, false, 0u, 0u, 0u},
    {Placement::PrimaryWeapon, false, false, 0u, 0u, 0u},
    {Placement::OffhandWeapon, false, false, 0u, 0u, 0u},
    {Placement::PrimaryWeapon, false, false, 0u, 0u, 0u},
    {Placement::PrimaryWeapon, true, false, 0u, 0u, 0u},
    {Placement::OffhandWeapon, false, false, 0u, 0u, 0u},
};

constexpr FinalStandGearPresentation kGearPresentation[] = {
    {1u, 1u, 1u, 0u, "", {}},
    {2u, 0u, 1u, 0u, "", {}},
    {3u, 0u, 1u, 0u, "", {}},
    {4u, 0u, 1u, 2u, "", {}},
    {5u, 0u, 1u, 2u, "", {}},
    {6u, 0u, 2u, 2u, "", {}},
    {7u, 0u, 2u, 2u, "", {}},
    {8u, 1u, 1u, 1u, "", {}},
    {9u, 1u, 1u, 2u, "", {}},
    {10u, 2u, 1u, 1u, "", {}},
    {11u, 2u, 1u, 1u, "", {}},
    {12u, 2u, 1u, 1u, "", {}},
    {13u, 1u, 1u, 0u, "", {}},
    {14u, 0u, 1u, 0u, "", {}},
    {15u, 0u, 2u, 0u, "", {}},
    {16u, 0u, 1u, 1u, "", {}},
    {17u, 0u, 1u, 1u, "", {}},
    {18u, 0u, 2u, 2u, "", {}},
};

constexpr StarterEquipment kStarterEquipment[] = {
    {0u, 1u, 18u},
    {12u, 13u, 14u},
};

constexpr FinalStandEntityOffhand kEntityOffhands[] = {
    {999u, "", {0u, 0u, 0u, 0u, "", {}}},
};
