#include "tests/support/allure_test_helpers.h"
#include "../../src/core/editor/hero_gear_edit.h"
#include "../../src/core/model/heroes/hero_identity.h"
#include "../../src/core/model/rules/last_stand_settings.h"
#include "../../src/core/model/wargear/gear_catalog.h"

#include <ostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckGt;
using lss::test::CheckNe;
using lss::test::CheckTrue;
using lss::test::JsonEscape;

// Ordinals for hero 0 (Farseer) from the standalone catalogue:
// armour 0 and 6 (level 0/1), accessories 3, 4, 13, commander 16 (level 5),
// main 1, 2, 7, offhand 5.
lss::HeroGear Gear(const unsigned* ordinals, const unsigned* cells, unsigned count) {
    lss::HeroGear gear = {};
    gear.present = gear.has_cells = true;
    gear.count = count;
    for (unsigned i = 0; i < count; ++i) {
        gear.ordinal[i] = ordinals[i];
        gear.cells[i] = cells[i];
    }
    return gear;
}

unsigned At(const lss::HeroGear& gear, unsigned cell) {
    if (cell >= lss::ui::kHeroGearCells) return 0xDEADu;
    unsigned byCell[lss::ui::kHeroGearCells];
    return lss::ui::HeroGearByCell(gear, byCell) ? byCell[cell] : 0xDEADu;
}

unsigned Equip(unsigned ordinal, unsigned cell) {
    return 1u + ordinal * 8u + cell;
}

std::string CellValueLabel(unsigned value) {
    return value == lss::ui::kHeroGearEmptyCell ? "<empty>" : std::to_string(value);
}

std::string FormatGearSnapshotJson(const lss::HeroGear& gear) {
    unsigned byCell[lss::ui::kHeroGearCells];
    const bool valid = lss::ui::HeroGearByCell(gear, byCell);
    std::ostringstream oss;
    oss << "{\n"
        << "  \"valid_cell_layout\": " << (valid ? "true" : "false") << ",\n"
        << "  \"count\": " << gear.count << ",\n"
        << "  \"cell_0_accessory_1\": \"" << (valid ? CellValueLabel(byCell[0u]) : "<invalid>") << "\",\n"
        << "  \"cell_1_accessory_2\": \"" << (valid ? CellValueLabel(byCell[1u]) : "<invalid>") << "\",\n"
        << "  \"cell_2_accessory_3\": \"" << (valid ? CellValueLabel(byCell[2u]) : "<invalid>") << "\",\n"
        << "  \"cell_3_armor\": \"" << (valid ? CellValueLabel(byCell[3u]) : "<invalid>") << "\",\n"
        << "  \"cell_4_commander\": \"" << (valid ? CellValueLabel(byCell[4u]) : "<invalid>") << "\",\n"
        << "  \"cell_5_main_weapon\": \"" << (valid ? CellValueLabel(byCell[5u]) : "<invalid>") << "\",\n"
        << "  \"cell_6_offhand\": \"" << (valid ? CellValueLabel(byCell[6u]) : "<invalid>") << "\"\n"
        << "}";
    return oss.str();
}

bool AcceptAll(const void*, unsigned, unsigned, const lss::HeroGear&) {
    return true;
}

// Treat ordinal 2 as two-handed: it refuses any off-hand item.
bool TwoHanded(const void*, unsigned, unsigned, const lss::HeroGear& gear) {
    bool twoHand = false, offhand = false;
    for (unsigned i = 0; i < gear.count; ++i) {
        if (gear.cells[i] == 5u && gear.ordinal[i] == 2u) twoHand = true;
        if (gear.cells[i] == 6u) offhand = true;
    }
    return !(twoHand && offhand);
}

// Model native sanitizer behavior for dual-wielding heroes (e.g. Farseer):
// one-handed main weapons (ordinals 1 and 7) require a non-empty offhand,
// while two-handed ordinal 2 refuses any offhand item.
bool DualWieldRequiresOffhand(const void*, unsigned, unsigned, const lss::HeroGear& gear) {
    bool twoHand = false, oneHand = false, offhand = false;
    for (unsigned i = 0; i < gear.count; ++i) {
        if (gear.cells[i] == 5u) {
            if (gear.ordinal[i] == 2u) twoHand = true;
            else oneHand = true;
        }
        if (gear.cells[i] == 6u) offhand = true;
    }
    return twoHand ? !offhand : (oneHand && offhand);
}

struct HeroCatalogFixture {
    lss::HeroGear starter;
    unsigned starterByCell[lss::ui::kHeroGearCells];
    unsigned twoHandedMainOrdinal;
};

HeroCatalogFixture BuildHeroCatalogFixture(unsigned hero) {
    HeroCatalogFixture fixture = {};
    for (unsigned cell = 0u; cell < lss::ui::kHeroGearCells; ++cell) {
        fixture.starterByCell[cell] = lss::ui::kHeroGearEmptyCell;
    }
    fixture.twoHandedMainOrdinal = lss::ui::kHeroGearEmptyCell;
    fixture.starter.present = fixture.starter.has_cells = true;

    for (unsigned ordinal = 0u; ordinal < lss::ui::kNativeGearRuleCount; ++ordinal) {
        const auto* rule = lss::ui::NativeGearRuleFor(ordinal);
        if (!rule || rule->hero != hero) continue;
        if (rule->cellClass == lss::ui::NATIVE_GEAR_MAIN && rule->pair == 0 &&
            fixture.twoHandedMainOrdinal == lss::ui::kHeroGearEmptyCell) {
            fixture.twoHandedMainOrdinal = ordinal;
        }
        if (rule->minLevel != 0u || ordinal >= lss::ui::kStandaloneOrdinaryGearCount) continue;
        unsigned cell = lss::ui::kHeroGearEmptyCell;
        if (rule->cellClass == lss::ui::NATIVE_GEAR_ARMOR &&
            fixture.starterByCell[3u] == lss::ui::kHeroGearEmptyCell) {
            cell = 3u;
        } else if (rule->cellClass == lss::ui::NATIVE_GEAR_COMMANDER &&
                   fixture.starterByCell[4u] == lss::ui::kHeroGearEmptyCell) {
            cell = 4u;
        } else if (rule->cellClass == lss::ui::NATIVE_GEAR_MAIN) {
            if (fixture.starterByCell[5u] == lss::ui::kHeroGearEmptyCell) cell = 5u;
            else if (fixture.starterByCell[6u] == lss::ui::kHeroGearEmptyCell) cell = 6u;
        } else if (rule->cellClass == lss::ui::NATIVE_GEAR_OFFHAND &&
                   fixture.starterByCell[6u] == lss::ui::kHeroGearEmptyCell) {
            cell = 6u;
        }
        if (cell != lss::ui::kHeroGearEmptyCell) {
            fixture.starterByCell[cell] = ordinal;
            fixture.starter.ordinal[fixture.starter.count] = ordinal;
            fixture.starter.cells[fixture.starter.count++] = cell;
        }
    }
    return fixture;
}

bool RealisticCatalogValid(const void* context, unsigned hero, unsigned level, const lss::HeroGear& gear) {
    const auto* fixture = static_cast<const HeroCatalogFixture*>(context);
    unsigned byCell[lss::ui::kHeroGearCells];
    if (!lss::ui::HeroGearByCell(gear, byCell)) return false;
    if (byCell[3u] == lss::ui::kHeroGearEmptyCell || byCell[5u] == lss::ui::kHeroGearEmptyCell) return false;
    const auto* mainRule = lss::ui::NativeGearRuleFor(byCell[5u]);
    if (!mainRule || mainRule->hero != hero || mainRule->minLevel > level ||
        mainRule->cellClass != lss::ui::NATIVE_GEAR_MAIN) return false;
    for (unsigned cell = 0u; cell < lss::ui::kHeroGearCells; ++cell) {
        if (byCell[cell] == lss::ui::kHeroGearEmptyCell) continue;
        const auto* rule = lss::ui::NativeGearRuleFor(byCell[cell]);
        if (!rule || rule->hero != hero || rule->minLevel > level) return false;
        if (cell < 3u && rule->cellClass != lss::ui::NATIVE_GEAR_ACCESSORY) return false;
        if (cell == 3u && rule->cellClass != lss::ui::NATIVE_GEAR_ARMOR) return false;
        if (cell == 4u && rule->cellClass != lss::ui::NATIVE_GEAR_COMMANDER) return false;
        if (cell == 5u && rule->cellClass != lss::ui::NATIVE_GEAR_MAIN) return false;
        if (cell == 6u) {
            const bool starterOffhandMain =
                rule->cellClass == lss::ui::NATIVE_GEAR_MAIN &&
                byCell[cell] == fixture->starterByCell[6u];
            if (rule->cellClass != lss::ui::NATIVE_GEAR_OFFHAND && !starterOffhandMain) return false;
            if (mainRule->pair == 0) return false;
        }
    }
    return true;
}

unsigned ExpectedCellForRule(const lss::ui::NativeGearRule& rule) {
    switch (rule.cellClass) {
    case lss::ui::NATIVE_GEAR_ACCESSORY: return 0u;
    case lss::ui::NATIVE_GEAR_ARMOR: return 3u;
    case lss::ui::NATIVE_GEAR_COMMANDER: return 4u;
    case lss::ui::NATIVE_GEAR_MAIN: return 5u;
    case lss::ui::NATIVE_GEAR_OFFHAND: return 6u;
    default: return lss::ui::kHeroGearEmptyCell;
    }
}

TEST(HeroGearEditTest, CellMasksMapCatalogOrdinalsAndPrestigeRewards) {
    allure::test()
        .name("Cell bitmasks map catalog ordinals and prestige rewards to the 7 equipment slots")
        .description(
            "In the Last Stand loadout screen, a hero has 7 equipment slots: 3 accessory slots (`cell 0..2`), armor (`cell 3`), commander wargear (`cell 4`), main weapon (`cell 5`), and off-hand (`cell 6`).\n\n"
            "This test verifies that:\n\n"
            "1. each item class maps to its exact allowed slot bitmask (`0x07` accessories, `0x08` armor, `0x10` commander, `0x60` weapon/off-hand), and unknown ordinals return `0`;\n"
            "2. all 24 prestige reward ordinals (`248..271`) match their owning hero, required prestige rank (`1..3`), and target commander or accessory cell mask.\n\n"
            "**Technical terms:**\n\n"
            "1. `cell 0..2` — three hero accessory slots (`mask 0x07`).\n"
            "2. `cell 3` — hero armor slot (`mask 0x08`).\n"
            "3. `cell 4` — commander wargear slot (`mask 0x10`).\n"
            "4. `cell 5..6` — main weapon (`cell 5`) and off-hand (`cell 6`) slots (`mask 0x60`).\n"
            "5. `HeroGearCellMask` — helper returning the allowed slot bitmask for a catalog ordinal.")
        .epic("Hero Editor & Wargear")
        .feature("Hero Gear Slot Editing")
        .story("Equipment cell bitmasks and prestige reward mapping")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("normal")
        .tag("cpp");

    allure::step("Verify base catalog item class masks", [&]() {
        const unsigned accMask = lss::ui::HeroGearCellMask(3u);
        const unsigned armorMask = lss::ui::HeroGearCellMask(0u);
        const unsigned cmdMask = lss::ui::HeroGearCellMask(16u);
        const unsigned weaponMask = lss::ui::HeroGearCellMask(1u);
        const unsigned unknownMask = lss::ui::HeroGearCellMask(9999u);

        std::ostringstream json;
        json << "{\n"
             << "  \"accessory_ordinal_3_mask\": " << accMask << ",\n"
             << "  \"armor_ordinal_0_mask\": " << armorMask << ",\n"
             << "  \"commander_ordinal_16_mask\": " << cmdMask << ",\n"
             << "  \"weapon_ordinal_1_mask\": " << weaponMask << ",\n"
             << "  \"unknown_ordinal_9999_mask\": " << unknownMask << "\n"
             << "}";
        AttachJson("Catalog cell bitmasks", json.str());

        CheckEq("Accessory ordinal 3 maps to cell 0..2 mask 0x07", accMask, 0x07u);
        CheckEq("Armor ordinal 0 maps to cell 3 mask 0x08", armorMask, 0x08u);
        CheckEq("Commander ordinal 16 maps to cell 4 mask 0x10", cmdMask, 0x10u);
        CheckEq("Weapon ordinal 1 maps to cell 5..6 mask 0x60", weaponMask, 0x60u);
        CheckEq("Unknown ordinal 9999 maps to mask 0", unknownMask, 0u);
    });

    allure::step("Verify prestige wargear ordinals across all 8 heroes and 3 ranks", [&]() {
        unsigned mismatchCount = 0u;
        std::ostringstream json;
        json << "{\n  \"prestige_items\": [";
        bool first = true;
        for (unsigned hero = 0u; hero < lss::kHeroCount; ++hero) {
            for (unsigned rank = 1u; rank <= 3u; ++rank) {
                const unsigned ordinal = 248u + hero * 3u + rank - 1u;
                const auto* rule = lss::ui::NativeGearRuleFor(ordinal);
                const unsigned actualRank = lss::ui::RequiredStandalonePrestige(&ordinal, 1u);
                const unsigned mask = lss::ui::HeroGearCellMask(ordinal);
                const unsigned expectedMask = (rank == 1u ? 0x10u : 0x07u);
                if (!first) json << ", ";
                first = false;
                json << "{\"hero\": \"" << lss::HeroToken(hero) << "\", \"rank\": " << rank
                     << ", \"ordinal\": " << ordinal << ", \"mask\": " << mask << "}";

                if (!rule || rule->hero != hero || actualRank != rank || mask != expectedMask) {
                    ++mismatchCount;
                    CheckTrue("Prestige ordinal " + std::to_string(ordinal) + " matches hero/rank/mask", false);
                }
            }
        }
        json << "]\n}";
        AttachJson("Prestige wargear mapping", json.str());

        CheckEq("All 24 prestige ordinals match hero ownership, rank, and cell mask", mismatchCount, 0u);
    });
}

TEST(HeroGearEditTest, AutoSlotDirectEquipAndClearRules) {
    allure::test()
        .name("Auto-slot, direct equip, level/class guards, and starter armor clear protection")
        .description(
            "In the Last Stand loadout screen, a hero has 7 equipment slots: 3 accessory slots (`cell 0..2`), armor (`cell 3`), commander wargear (`cell 4`), main weapon (`cell 5`), and off-hand (`cell 6`).\n\n"
            "This test verifies that:\n\n"
            "1. selecting accessories without a target cell (`auto-slot`) fills `cell 0` then `cell 1`, while duplicate, level-locked, cross-hero, and wrong-slot equips are rejected;\n"
            "2. commander wargear unlocks at level 5 into `cell 4` and clears to `<empty>`;\n"
            "3. clearing upgraded armor restores starter armor in `cell 3`, and clearing starter armor or an already-empty accessory slot is rejected.\n\n"
            "**Technical terms:**\n\n"
            "1. `cell 0..2` — three hero accessory slots.\n"
            "2. `cell 3` — required hero armor slot (falls back to starter on clear).\n"
            "3. `cell 4` — commander wargear slot.\n"
            "4. `cell 5..6` — main weapon (`cell 5`) and off-hand (`cell 6`) slots.\n"
            "5. `auto-slot` (`cell 7`) — command picking the first empty compatible slot.")
        .epic("Hero Editor & Wargear")
        .feature("Hero Gear Slot Editing")
        .story("Auto-slot placement, slot class/level guards, and clear semantics")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    const unsigned starterOrd[] = {0u, 1u};
    const unsigned starterCells[] = {3u, 5u};
    const lss::HeroGear starter = Gear(starterOrd, starterCells, 2u);
    const lss::ui::HeroGearEditPorts accept = {nullptr, &AcceptAll};
    lss::HeroGear gear = starter;

    allure::step("Auto-slot accessories into cell 0 and cell 1", [&]() {
        const bool firstOk = lss::ui::ApplyHeroGearCommand(0u, 1u, starter, Equip(3u, 7u), accept, &gear);
        const bool secondOk = lss::ui::ApplyHeroGearCommand(0u, 1u, starter, Equip(4u, 7u), accept, &gear);
        AttachJson("Loadout after auto-slotting two accessories", FormatGearSnapshotJson(gear));

        CheckTrue("First auto-slot accessory succeeds", firstOk);
        CheckEq("First accessory placed in cell 0", At(gear, 0u), 3u);
        CheckTrue("Second auto-slot accessory succeeds", secondOk);
        CheckEq("Second accessory placed in cell 1", At(gear, 1u), 4u);
    });

    allure::step("Reject duplicate, level-locked, wrong-cell, and cross-hero equips", [&]() {
        const bool dupOk = lss::ui::ApplyHeroGearCommand(0u, 1u, starter, Equip(4u, 2u), accept, &gear);
        const bool lockedAccOk = lss::ui::ApplyHeroGearCommand(0u, 1u, starter, Equip(13u, 2u), accept, &gear);
        const bool lockedCmdOk = lss::ui::ApplyHeroGearCommand(0u, 1u, starter, Equip(16u, 4u), accept, &gear);
        const bool wrongCellOk = lss::ui::ApplyHeroGearCommand(0u, 1u, starter, Equip(3u, 3u), accept, &gear);
        const bool wrongHeroOk = lss::ui::ApplyHeroGearCommand(1u, 1u, starter, Equip(3u, 7u), accept, &gear);
        AttachJson("Loadout unchanged after invalid equip attempts", FormatGearSnapshotJson(gear));

        CheckFalse("Duplicate accessory 4 refused in cell 2", dupOk);
        CheckFalse("Level-locked accessory 13 refused at level 1", lockedAccOk);
        CheckFalse("Level-5 commander item 16 refused at level 1", lockedCmdOk);
        CheckFalse("Accessory 3 refused in armor cell 3", wrongCellOk);
        CheckFalse("Hero 0 item refused for hero 1", wrongHeroOk);
    });

    allure::step("Equip and clear commander wargear at level 5 in cell 4", [&]() {
        const bool cmdEquipOk = lss::ui::ApplyHeroGearCommand(0u, 5u, starter, Equip(16u, 4u), accept, &gear);
        const unsigned cmdAfterEquip = At(gear, 4u);
        const bool cmdClearOk =
            lss::ui::ApplyHeroGearCommand(0u, 5u, starter, lss::ui::kHeroGearClearCommand + 4u, accept, &gear);
        AttachJson("Loadout after commander equip and clear", FormatGearSnapshotJson(gear));

        CheckTrue("Commander 16 equips at level 5", cmdEquipOk);
        CheckEq("Cell 4 holds commander 16", cmdAfterEquip, 16u);
        CheckTrue("Clearing cell 4 succeeds", cmdClearOk);
        CheckEq("Cell 4 returns to empty", At(gear, 4u), lss::ui::kHeroGearEmptyCell);
    });

    allure::step("Replace armor in cell 3, restore starter armor, and protect starter slot", [&]() {
        const bool replaceOk = lss::ui::ApplyHeroGearCommand(0u, 1u, starter, Equip(6u, 3u), accept, &gear);
        const unsigned armorAfterReplace = At(gear, 3u);
        const bool clearUpgradedOk =
            lss::ui::ApplyHeroGearCommand(0u, 1u, starter, lss::ui::kHeroGearClearCommand + 3u, accept, &gear);
        const unsigned armorAfterClear = At(gear, 3u);
        const bool clearStarterOk =
            lss::ui::ApplyHeroGearCommand(0u, 1u, starter, lss::ui::kHeroGearClearCommand + 3u, accept, &gear);
        AttachJson("Loadout after armor clear protection check", FormatGearSnapshotJson(gear));

        CheckTrue("Upgraded armor 6 replaces starter in cell 3", replaceOk);
        CheckEq("Cell 3 holds armor 6", armorAfterReplace, 6u);
        CheckTrue("Clearing upgraded armor restores starter", clearUpgradedOk);
        CheckEq("Cell 3 restored to starter armor 0", armorAfterClear, 0u);
        CheckFalse("Clearing starter armor is rejected", clearStarterOk);
    });

    allure::step("Clear accessory from cell 0 and reject repeat clear on empty cell", [&]() {
        const bool clearAccOk =
            lss::ui::ApplyHeroGearCommand(0u, 1u, starter, lss::ui::kHeroGearClearCommand + 0u, accept, &gear);
        const unsigned accAfterClear = At(gear, 0u);
        const bool clearEmptyOk =
            lss::ui::ApplyHeroGearCommand(0u, 1u, starter, lss::ui::kHeroGearClearCommand + 0u, accept, &gear);
        AttachJson("Loadout after accessory clear", FormatGearSnapshotJson(gear));

        CheckTrue("Clearing accessory cell 0 succeeds", clearAccOk);
        CheckEq("Cell 0 is empty", accAfterClear, lss::ui::kHeroGearEmptyCell);
        CheckFalse("Clearing already-empty cell 0 is rejected", clearEmptyOk);
    });
}

TEST(HeroGearEditTest, TwoHandedAndOffhandExclusivityRules) {
    allure::test()
        .name("Two-handed main weapons and off-hand items enforce mutual exclusion and starter fallback")
        .description(
            "Among the 7 hero equipment slots (`cell 0..2` accessories, `cell 3` armor, `cell 4` commander, `cell 5` main weapon, `cell 6` off-hand), equipping a two-handed main weapon leaves no room for an off-hand item.\n\n"
            "This test verifies that:\n\n"
            "1. equipping a two-handed main weapon in `cell 5` automatically clears `cell 6`;\n"
            "2. equipping an off-hand item in `cell 6` swaps a two-handed main weapon back to a one-handed starter weapon, or is rejected when the hero's starter weapon itself is two-handed;\n"
            "3. clearing a temporary one-handed main weapon restores the two-handed starter weapon and drops any conflicting off-hand item.\n\n"
            "**Technical terms:**\n\n"
            "1. `cell 5` — required main weapon slot.\n"
            "2. `cell 6` — off-hand weapon or wargear slot.\n"
            "3. `HeroGearEditPorts` — callback interface enforcing handedness and loadout validity.")
        .epic("Hero Editor & Wargear")
        .feature("Hero Gear Slot Editing")
        .story("Two-handed main weapon and off-hand conflict resolution")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    const lss::ui::HeroGearEditPorts twoHand = {nullptr, &TwoHanded};

    allure::step("Verify one-handed starter weapon swaps cleanly with two-handed and off-hand items", [&]() {
        const unsigned starterOrd[] = {0u, 1u};
        const unsigned starterCells[] = {3u, 5u};
        const lss::HeroGear starter = Gear(starterOrd, starterCells, 2u);
        lss::HeroGear gear = starter;

        const bool offhandOk = lss::ui::ApplyHeroGearCommand(0u, 1u, starter, Equip(5u, 6u), twoHand, &gear);
        CheckTrue("Equipping off-hand 5 in cell 6 succeeds", offhandOk);
        CheckEq("Cell 6 holds off-hand 5", At(gear, 6u), 5u);

        const bool twoHandOk = lss::ui::ApplyHeroGearCommand(0u, 1u, starter, Equip(2u, 5u), twoHand, &gear);
        CheckTrue("Equipping two-handed main 2 in cell 5 succeeds", twoHandOk);
        CheckEq("Cell 5 holds two-handed main 2", At(gear, 5u), 2u);
        CheckEq("Off-hand cell 6 is cleared automatically", At(gear, 6u), lss::ui::kHeroGearEmptyCell);

        const bool swapOffhandOk = lss::ui::ApplyHeroGearCommand(0u, 1u, starter, Equip(5u, 6u), twoHand, &gear);
        AttachJson("Loadout after off-hand swaps out two-handed main", FormatGearSnapshotJson(gear));

        CheckTrue("Equipping off-hand 5 swaps two-handed main back to starter", swapOffhandOk);
        CheckEq("Cell 5 restored to starter one-handed main 1", At(gear, 5u), 1u);
        CheckEq("Cell 6 holds off-hand 5", At(gear, 6u), 5u);
    });

    allure::step("Verify two-handed starter refuses direct off-hand and drops off-hand when main is cleared", [&]() {
        const unsigned twoHandStarterOrd[] = {0u, 2u};
        const unsigned twoHandStarterCells[] = {3u, 5u};
        const lss::HeroGear twoHandStarter = Gear(twoHandStarterOrd, twoHandStarterCells, 2u);
        lss::HeroGear gear = twoHandStarter;

        const bool directOffhandOk =
            lss::ui::ApplyHeroGearCommand(0u, 1u, twoHandStarter, Equip(5u, 6u), twoHand, &gear);
        CheckFalse("Off-hand refused when starter main is two-handed", directOffhandOk);

        const bool equip1hOk =
            lss::ui::ApplyHeroGearCommand(0u, 1u, twoHandStarter, Equip(1u, 5u), twoHand, &gear);
        const bool equipOffhandOk =
            lss::ui::ApplyHeroGearCommand(0u, 1u, twoHandStarter, Equip(5u, 6u), twoHand, &gear);
        const bool clearMainOk =
            lss::ui::ApplyHeroGearCommand(0u, 1u, twoHandStarter, lss::ui::kHeroGearClearCommand + 5u,
                                          twoHand, &gear);
        AttachJson("Loadout after clearing 1H main onto two-handed starter", FormatGearSnapshotJson(gear));

        CheckTrue("Equipping one-handed main 1 succeeds", equip1hOk);
        CheckTrue("Equipping off-hand 5 alongside 1H main succeeds", equipOffhandOk);
        CheckTrue("Clearing cell 5 restores two-handed starter", clearMainOk);
        CheckEq("Cell 5 restored to two-handed starter 2", At(gear, 5u), 2u);
        CheckEq("Conflicting off-hand cell 6 is cleared", At(gear, 6u), lss::ui::kHeroGearEmptyCell);
    });
}

TEST(HeroGearEditTest, DualWieldOffhandRequirementAndFallback) {
    allure::test()
        .name("Dual-wield heroes restore starter off-hand when returning from two-handed or clearing off-hand")
        .description(
            "Dual-wielding heroes require an off-hand item (`cell 6`) whenever a one-handed main weapon (`cell 5`) is equipped across the 7 equipment slots (`cell 0..2` accessories, `cell 3` armor, `cell 4` commander, `cell 5` main, `cell 6` off-hand).\n\n"
            "This test verifies that:\n\n"
            "1. equipping a two-handed main weapon clears `cell 6`, and clearing `cell 5` restores both starter main and starter off-hand;\n"
            "2. equipping a different one-handed main weapon after a two-handed weapon restores the starter off-hand;\n"
            "3. clearing a non-starter off-hand item falls back to the starter off-hand when required.\n\n"
            "**Technical terms:**\n\n"
            "1. `cell 5` — main weapon slot.\n"
            "2. `cell 6` — off-hand weapon slot, automatically restored to `starter` when dual-wield validation requires it.")
        .epic("Hero Editor & Wargear")
        .feature("Hero Gear Slot Editing")
        .story("Dual-wield starter off-hand restoration")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("normal")
        .tag("cpp");

    const unsigned dualStarterOrd[] = {0u, 1u, 5u};
    const unsigned dualStarterCells[] = {3u, 5u, 6u};
    const lss::HeroGear dualStarter = Gear(dualStarterOrd, dualStarterCells, 3u);
    const lss::ui::HeroGearEditPorts dualWield = {nullptr, &DualWieldRequiresOffhand};
    lss::HeroGear dualGear = dualStarter;

    allure::step("Equip two-handed weapon then clear main weapon to restore starter pair", [&]() {
        const bool twoHandOk =
            lss::ui::ApplyHeroGearCommand(0u, 1u, dualStarter, Equip(2u, 5u), dualWield, &dualGear);
        CheckTrue("Dual-wield hero equips two-handed main 2", twoHandOk);
        CheckEq("Cell 5 holds two-handed main 2", At(dualGear, 5u), 2u);
        CheckEq("Cell 6 off-hand cleared", At(dualGear, 6u), lss::ui::kHeroGearEmptyCell);

        const bool clearMainOk =
            lss::ui::ApplyHeroGearCommand(0u, 1u, dualStarter, lss::ui::kHeroGearClearCommand + 5u,
                                          dualWield, &dualGear);
        AttachJson("Loadout after clearing two-handed main", FormatGearSnapshotJson(dualGear));

        CheckTrue("Clearing two-handed main succeeds", clearMainOk);
        CheckEq("Cell 5 restored to starter 1", At(dualGear, 5u), 1u);
        CheckEq("Cell 6 restored to starter off-hand 5", At(dualGear, 6u), 5u);
    });

    allure::step("Equip one-handed weapon after two-handed and restore starter off-hand", [&]() {
        const bool twoHandOk =
            lss::ui::ApplyHeroGearCommand(0u, 1u, dualStarter, Equip(2u, 5u), dualWield, &dualGear);
        const bool oneHandOk =
            lss::ui::ApplyHeroGearCommand(0u, 1u, dualStarter, Equip(7u, 5u), dualWield, &dualGear);
        AttachJson("Loadout after equipping 1H main 7", FormatGearSnapshotJson(dualGear));

        CheckTrue("Equipping two-handed main 2 succeeds", twoHandOk);
        CheckTrue("Equipping one-handed main 7 succeeds", oneHandOk);
        CheckEq("Cell 5 holds one-handed main 7", At(dualGear, 5u), 7u);
        CheckEq("Cell 6 restored to starter off-hand 5", At(dualGear, 6u), 5u);
    });

    allure::step("Clear non-starter off-hand 8 and fall back to starter off-hand 5", [&]() {
        const unsigned customOffhandOrd[] = {0u, 1u, 8u};
        const unsigned customOffhandCells[] = {3u, 5u, 6u};
        lss::HeroGear customOffhandGear = Gear(customOffhandOrd, customOffhandCells, 3u);

        const bool clearOffhandOk =
            lss::ui::ApplyHeroGearCommand(0u, 1u, dualStarter, lss::ui::kHeroGearClearCommand + 6u,
                                          dualWield, &customOffhandGear);
        AttachJson("Loadout after clearing custom off-hand", FormatGearSnapshotJson(customOffhandGear));

        CheckTrue("Clearing non-starter off-hand succeeds", clearOffhandOk);
        CheckEq("Cell 6 restored to starter off-hand 5", At(customOffhandGear, 6u), 5u);
    });
}

TEST(HeroGearEditTest, RejectsMalformedCollidingCellsAndEmptyCommand) {
    allure::test()
        .name("Colliding cell assignments and zero commands are rejected safely")
        .description(
            "Before mutating any of the 7 hero equipment slots (`cell 0..2` accessories, `cell 3` armor, `cell 4` commander, `cell 5` main weapon, `cell 6` off-hand), the editor validates input layout integrity and command encoding.\n\n"
            "This test verifies that:\n\n"
            "1. a gear payload with two items claiming the same cell (`cell 3`) is rejected without modification;\n"
            "2. command `0` (no-op / uninitialized command) is rejected.\n\n"
            "**Technical terms:**\n\n"
            "1. `HeroGearByCell` — validates that `count <= 7` and every equipped item occupies a distinct cell `0..6`.")
        .epic("Hero Editor & Wargear")
        .feature("Hero Gear Slot Editing")
        .story("Input validation for malformed gear payloads and empty commands")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("normal")
        .tag("cpp");

    const unsigned starterOrd[] = {0u, 1u};
    const unsigned starterCells[] = {3u, 5u};
    const lss::HeroGear starter = Gear(starterOrd, starterCells, 2u);
    const lss::ui::HeroGearEditPorts accept = {nullptr, &AcceptAll};
    lss::HeroGear gear = starter;

    allure::step("Reject colliding cell layout and empty command 0", [&]() {
        lss::HeroGear broken = starter;
        broken.cells[1] = 3u;

        const bool collidingOk =
            lss::ui::ApplyHeroGearCommand(0u, 1u, starter, Equip(3u, 7u), accept, &broken);
        const bool emptyCmdOk =
            lss::ui::ApplyHeroGearCommand(0u, 1u, starter, 0u, accept, &gear);
        AttachJson("Malformed gear snapshot rejected", FormatGearSnapshotJson(broken));

        CheckFalse("Colliding cell payload is refused", collidingOk);
        CheckFalse("Command 0 is refused", emptyCmdOk);
    });
}

// -----------------------------------------------------------------------------
// Parameterized 8-hero catalog validation sweep (272 NativeGearRule entries)
// -----------------------------------------------------------------------------

struct HeroCatalogCase {
    const char* caseId;
    unsigned hero;
};

inline void PrintTo(const HeroCatalogCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

struct HeroParamName {
    std::string operator()(const ::testing::TestParamInfo<HeroCatalogCase>& info) const {
        return info.param.caseId;
    }
};

std::vector<HeroCatalogCase> BuildHeroCatalogCases() {
    return {
        {"Hero_0_Farseer", lss::HERO_FARSEER},
        {"Hero_1_Mekboy", lss::HERO_MEKBOY},
        {"Hero_2_Captain", lss::HERO_CAPTAIN},
        {"Hero_3_HiveTyrant", lss::HERO_HIVE_TYRANT},
        {"Hero_4_ChaosSorcerer", lss::HERO_CHAOS_SORCERER},
        {"Hero_5_LordGeneral", lss::HERO_LORD_GENERAL},
        {"Hero_6_ShasO", lss::HERO_SHAS_O_COMMANDER},
        {"Hero_7_Overlord", lss::HERO_OVERLORD},
    };
}

class HeroGearCatalogSuite : public ::testing::TestWithParam<HeroCatalogCase> {};

TEST_P(HeroGearCatalogSuite, ValidatesAllStockCatalogItemsForHero) {
    const HeroCatalogCase& tc = GetParam();
    const char* heroToken = lss::HeroToken(tc.hero);
    const std::string title = std::string("Catalog slot editing contract for hero ") + heroToken;
    allure::test()
        .name(title)
        .description(
            "Every Last Stand hero's wargear catalogue must obey the 7-slot equipment rules (`cell 0..2` accessories, `cell 3` armor, `cell 4` commander, `cell 5` main weapon, `cell 6` off-hand) across all 272 authored items.\n\n"
            "This test verifies that for the selected hero:\n\n"
            "1. starter armor (`cell 3`) and main weapon (`cell 5`) are present and cannot be cleared;\n"
            "2. every item belonging to this hero rejects cross-hero equip and below-minimum-level equip, and succeeds for both direct and `auto-slot` (`cell 7`) equip/clear round-trips once unlocked;\n"
            "3. off-hand items swap cleanly against any two-handed main weapon owned by the hero.\n\n"
            "**Technical terms:**\n\n"
            "1. `NativeGearRuleFor` — looks up the immutable `NativeGearRule` (`hero`, `cellClass`, `minLevel`, `pair`) for a catalog ordinal.\n"
            "2. `auto-slot` (`cell 7`) — command that places an item into the first compatible slot.")
        .epic("Hero Editor & Wargear")
        .feature("Hero Gear Slot Editing")
        .story("Full 8-hero catalog slot edit contract")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp")
        .parameter("hero", heroToken)
        .hiddenParameter("value", tc.caseId);

    const HeroCatalogFixture fixture = BuildHeroCatalogFixture(tc.hero);

    allure::step("Verify hero starter armor and main weapon", [&]() {
        AttachJson("Hero starter loadout", FormatGearSnapshotJson(fixture.starter));
        CheckNe("Starter armor in cell 3 is present",
                fixture.starterByCell[3u], lss::ui::kHeroGearEmptyCell);
        CheckNe("Starter main weapon in cell 5 is present",
                fixture.starterByCell[5u], lss::ui::kHeroGearEmptyCell);
    });

    allure::step("Sweep all 272 native gear rules for hero", [&]() {
        const lss::ui::HeroGearEditPorts ports = {&fixture, &RealisticCatalogValid};
        const unsigned otherHero = (tc.hero + 1u) % lss::kHeroCount;

        unsigned missingRules = 0u;
        unsigned unmappedTargetCells = 0u;
        unsigned heroRuleCount = 0u;
        unsigned crossHeroFailures = 0u;
        unsigned levelLockFailures = 0u;
        unsigned starterClearFailures = 0u;
        unsigned directRoundTripFailures = 0u;
        unsigned autoRoundTripFailures = 0u;
        unsigned swapFailures = 0u;
        std::ostringstream ordinalsJson;
        ordinalsJson << "[";
        bool firstOrd = true;

        for (unsigned ordinal = 0u; ordinal < lss::ui::kNativeGearRuleCount; ++ordinal) {
            const auto* rule = lss::ui::NativeGearRuleFor(ordinal);
            if (!rule) {
                ++missingRules;
                CheckTrue("Catalog rule present for ordinal " + std::to_string(ordinal), false);
                continue;
            }
            if (rule->hero != tc.hero) continue;

            ++heroRuleCount;
            if (!firstOrd) ordinalsJson << ", ";
            firstOrd = false;
            ordinalsJson << ordinal;

            const unsigned targetCell = ExpectedCellForRule(*rule);
            if (targetCell == lss::ui::kHeroGearEmptyCell) {
                ++unmappedTargetCells;
                CheckTrue("Target cell mapped for ordinal " + std::to_string(ordinal), false);
                continue;
            }

            lss::HeroGear otherGear = fixture.starter;
            if (lss::ui::ApplyHeroGearCommand(otherHero, 20u, fixture.starter,
                                              Equip(ordinal, 7u), ports, &otherGear)) {
                ++crossHeroFailures;
                CheckTrue("Cross-hero equip refused for ordinal " + std::to_string(ordinal), false);
            }

            const unsigned unlockLevel = rule->minLevel ? rule->minLevel : 1u;
            if (rule->minLevel > 1u) {
                lss::HeroGear locked = fixture.starter;
                if (lss::ui::ApplyHeroGearCommand(tc.hero, rule->minLevel - 1u, fixture.starter,
                                                  Equip(ordinal, targetCell), ports, &locked)) {
                    ++levelLockFailures;
                    CheckTrue("Below-min-level direct equip refused for ordinal " + std::to_string(ordinal), false);
                }
                if (lss::ui::ApplyHeroGearCommand(tc.hero, rule->minLevel - 1u, fixture.starter,
                                                  Equip(ordinal, 7u), ports, &locked)) {
                    ++levelLockFailures;
                    CheckTrue("Below-min-level auto equip refused for ordinal " + std::to_string(ordinal), false);
                }
            }

            if (At(fixture.starter, targetCell) == ordinal ||
                (targetCell == 5u && At(fixture.starter, 6u) == ordinal)) {
                if (targetCell == 3u || targetCell == 5u) {
                    lss::HeroGear unchanged = fixture.starter;
                    if (lss::ui::ApplyHeroGearCommand(tc.hero, 20u, fixture.starter,
                                                      lss::ui::kHeroGearClearCommand + targetCell,
                                                      ports, &unchanged)) {
                        ++starterClearFailures;
                        CheckTrue("Clearing starter required cell refused for ordinal " + std::to_string(ordinal), false);
                    }
                }
                continue;
            }

            lss::HeroGear direct = fixture.starter;
            if (!lss::ui::ApplyHeroGearCommand(tc.hero, unlockLevel, fixture.starter,
                                               Equip(ordinal, targetCell), ports, &direct) ||
                At(direct, targetCell) != ordinal) {
                ++directRoundTripFailures;
                CheckTrue("Direct equip succeeds at unlock level for ordinal " + std::to_string(ordinal), false);
            }
            if (!lss::ui::ApplyHeroGearCommand(tc.hero, unlockLevel, fixture.starter,
                                               lss::ui::kHeroGearClearCommand + targetCell,
                                               ports, &direct)) {
                ++directRoundTripFailures;
                CheckTrue("Clearing direct-equipped item succeeds for ordinal " + std::to_string(ordinal), false);
            }

            lss::HeroGear automatic = fixture.starter;
            if (!lss::ui::ApplyHeroGearCommand(tc.hero, 20u, fixture.starter,
                                               Equip(ordinal, 7u), ports, &automatic) ||
                At(automatic, targetCell) != ordinal) {
                ++autoRoundTripFailures;
                CheckTrue("Auto-slot equip succeeds at level 20 for ordinal " + std::to_string(ordinal), false);
            }
            if (!lss::ui::ApplyHeroGearCommand(tc.hero, 20u, fixture.starter,
                                               lss::ui::kHeroGearClearCommand + targetCell,
                                               ports, &automatic)) {
                ++autoRoundTripFailures;
                CheckTrue("Clearing auto-equipped item succeeds for ordinal " + std::to_string(ordinal), false);
            }

            if (rule->cellClass == lss::ui::NATIVE_GEAR_OFFHAND &&
                fixture.twoHandedMainOrdinal != lss::ui::kHeroGearEmptyCell) {
                lss::HeroGear swapped = fixture.starter;
                if (!lss::ui::ApplyHeroGearCommand(tc.hero, 20u, fixture.starter,
                                                   Equip(fixture.twoHandedMainOrdinal, 5u),
                                                   ports, &swapped) ||
                    At(swapped, 6u) != lss::ui::kHeroGearEmptyCell) {
                    ++swapFailures;
                    CheckTrue("Two-handed main clears offhand for ordinal " + std::to_string(ordinal), false);
                }
                if (!lss::ui::ApplyHeroGearCommand(tc.hero, 20u, fixture.starter,
                                                   Equip(ordinal, 7u), ports, &swapped) ||
                    At(swapped, 5u) != fixture.starterByCell[5u] ||
                    At(swapped, 6u) != ordinal) {
                    ++swapFailures;
                    CheckTrue("Auto offhand swaps two-handed main to starter for ordinal " + std::to_string(ordinal), false);
                }
            }
        }
        ordinalsJson << "]";

        std::ostringstream summary;
        summary << "{\n"
                << "  \"hero\": \"" << JsonEscape(heroToken) << "\",\n"
                << "  \"hero_rules_swept\": " << heroRuleCount << ",\n"
                << "  \"two_handed_main_ordinal\": \"" << CellValueLabel(fixture.twoHandedMainOrdinal) << "\",\n"
                << "  \"missing_rules\": " << missingRules << ",\n"
                << "  \"unmapped_target_cells\": " << unmappedTargetCells << ",\n"
                << "  \"cross_hero_failures\": " << crossHeroFailures << ",\n"
                << "  \"level_lock_failures\": " << levelLockFailures << ",\n"
                << "  \"starter_clear_failures\": " << starterClearFailures << ",\n"
                << "  \"direct_round_trip_failures\": " << directRoundTripFailures << ",\n"
                << "  \"auto_round_trip_failures\": " << autoRoundTripFailures << ",\n"
                << "  \"swap_failures\": " << swapFailures << ",\n"
                << "  \"ordinals\": " << ordinalsJson.str() << "\n"
                << "}";
        AttachJson("Hero catalog sweep summary", summary.str());

        allure::step("Verify zero catalog contract violations for hero", [&]() {
            CheckGt("At least one catalog rule exists for hero", heroRuleCount, 0u);
            CheckEq("All 272 catalog ordinals have valid rules", missingRules, 0u);
            CheckEq("All hero rules map to valid target cells", unmappedTargetCells, 0u);
            CheckEq("Zero cross-hero equip failures", crossHeroFailures, 0u);
            CheckEq("Zero below-min-level equip failures", levelLockFailures, 0u);
            CheckEq("Zero starter required-cell clear failures", starterClearFailures, 0u);
            CheckEq("Zero direct equip/clear round-trip failures", directRoundTripFailures, 0u);
            CheckEq("Zero auto-slot equip/clear round-trip failures", autoRoundTripFailures, 0u);
            CheckEq("Zero two-handed/offhand swap failures", swapFailures, 0u);
        });
    });
}

INSTANTIATE_TEST_SUITE_P(
    AllEightHeroes,
    HeroGearCatalogSuite,
    ::testing::ValuesIn(BuildHeroCatalogCases()),
    HeroParamName{});

} // namespace
