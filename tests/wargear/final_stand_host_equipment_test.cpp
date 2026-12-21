#include "tests/support/allure_test_helpers.h"
#include "../../src/variants/lssfs/wargear/final_stand_gear_presentation.h"
#include "../../src/variants/lssfs/wargear/final_stand_host_equipment.h"
#include "../../src/variants/lssfs/hero_selection/roster/final_stand_roster.h"
#include "../../src/variants/lssfs/lobby/start/final_stand_local_start.h"
#include "../../src/variants/lssfs/runtime/final_stand_host.h"
#include "../../src/adapters/dow2/ui/hero_selection/roster/native_hero_roster.h"
#include "../../src/adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"
#include "../../src/adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include "../../src/adapters/dow2/ui/wargear/native_last_stand_wargear.h"

#include <cstdio>
#include <cstring>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

namespace {
unsigned mountChecks = 0u;
bool mountAvailable = true;
}

namespace lss::runtime {

bool GetVerifiedGameImage(VerifiedGameImage* out) {
    ++mountChecks;
    *out = {};
    if (!mountAvailable) return false;
    out->module = GetModuleHandleW(nullptr);
    out->image_base = reinterpret_cast<ULONG_PTR>(out->module);
    std::strcpy(out->sha256, LSS_SUPPORTED_GAME_SHA256);
    return true;
}

} // namespace lss::runtime

extern "C" DWORD WINAPI LssFsQueryHostStatusV1() {
    return static_cast<DWORD>(lss::final_stand::HostStatus::FinalStandHostObserved);
}

namespace lss::dow2 {

#ifdef LSS_FINAL_STAND_FULL_ROSTER_TEST
NativeBlueprintFilename ResolveNativeBlueprintFilename(unsigned) { return nullptr; }
bool CopyNativeHeroFilename(unsigned, char*, unsigned) { return false; }
bool ReadNativeLastStandPartySnapshot(unsigned, NativeLastStandPartySnapshot*) { return false; }
bool ReadNativeLastStandPartySize(unsigned, unsigned*) { return false; }
#endif
unsigned ReadNativeLastStandHeroPrestige(unsigned, unsigned) { return 0u; }
unsigned FindNativeLastStandPrestigeWargear(unsigned, unsigned, unsigned, const char*,
                                          const InventoryWargearImage*) { return 0u; }
unsigned FindNativeLastStandEquippedWargear(unsigned, unsigned, unsigned, const char*, unsigned*) { return 0u; }

} // namespace lss::dow2

#ifndef LSS_FINAL_STAND_FULL_ROSTER_TEST
bool ReplayFinalStandInventoryHover(lss::final_stand::FinalStandHostProfile profile,
                                   const lss::final_stand::LocalHostMissionLoadout& native,
                                   const unsigned& mountChecks);
#endif

namespace {

using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckGe;
using lss::test::CheckGt;
using lss::test::CheckTrue;
using lss::test::JsonEscape;

class FinalStandHostEquipmentFixtureBase : public ::testing::Test {
public:
    void SetUp() override {
        mountChecks = 0u;
        mountAvailable = true;
    }

    void TearDown() override {
        mountChecks = 0u;
        mountAvailable = true;
    }

    void RunInventoryWargearImageAdmissionAndInvalidation();
    void RunRejectsOutOfRangeCellsAndBlueprintIndices();
    void RunSpaceMarineLoadoutCombinationsAndRequirements();
};

bool EndsWith(const char* text, const char* suffix) {
    if (!text || !suffix) return false;
    const size_t n = std::strlen(text);
    const size_t m = std::strlen(suffix);
    if (n < m) return false;
    for (size_t i = 0u; i < m; ++i) {
        char a = text[n - m + i];
        char b = suffix[i];
        if (a == '/') a = '\\';
        if (b == '/') b = '\\';
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

unsigned FindBlueprintIndex(const char* suffix) {
    const unsigned count = lss::final_stand::AuthoredWargearCount();
    for (unsigned i = 0u; i < count; ++i) {
        if (EndsWith(lss::final_stand::AuthoredWargearBlueprint(i), suffix)) return i;
    }
    return lss::final_stand::AuthoredWargearCount();
}

#ifdef LSS_FINAL_STAND_FULL_ROSTER_TEST
unsigned FirstSetCell(unsigned mask) {
    for (unsigned cell = 0u; cell < lss::final_stand::kFinalStandHostGearCells; ++cell) {
        if (mask & (1u << cell)) return cell;
    }
    return lss::final_stand::kFinalStandHostGearCells;
}
#endif

lss::final_stand::LocalHostMissionLoadout BuildNativeBaseline(unsigned heroIndex) {
    lss::final_stand::LocalHostMissionLoadout native = {};
    const char* heroBp = lss::final_stand::AuthoredHeroBlueprint(heroIndex);
    if (!heroBp) return native;
    std::snprintf(native.squad, sizeof(native.squad), "%s", heroBp);
    for (size_t i = 0u; native.squad[i]; ++i) {
        if (native.squad[i] == '/') native.squad[i] = '\\';
    }
    lss::final_stand::FinalStandCompanionLoadout comp = {};
    comp.level = 1u;
    std::snprintf(comp.hero, sizeof(comp.hero), "%s", native.squad);
    lss::final_stand::LocalCompanionEquipment baseline = {};
    if (lss::final_stand::ProjectLocalCompanionEquipment(comp, &baseline)) {
        std::memcpy(native.equipped, baseline.cells, sizeof(native.equipped));
    }
    return native;
}

lss::final_stand::FinalStandHostProfile MakeProfile(const char* squad, unsigned level) {
    lss::final_stand::FinalStandHostProfile profile = {};
    profile.mode = LSS_MODE_SOLO;
    profile.level = level;
    std::snprintf(profile.hero, sizeof(profile.hero), "%s", squad);
    return profile;
}

// Mirrors host inventory editor ApplyEdit automatic placement: empty matching cells first, then occupied cells.
bool AutoEquip(const lss::final_stand::FinalStandHostProfile& profile,
               const lss::final_stand::LocalHostMissionLoadout& native,
               unsigned blueprintIndex,
               lss::final_stand::FinalStandHostProfile* out) {
    lss::final_stand::LocalHostMissionLoadout projected = {};
    if (!lss::final_stand::ProjectLocalHostEquipment(profile, native, &projected)) return false;
    const char* bp = lss::final_stand::AuthoredWargearBlueprint(blueprintIndex);
    if (!bp) return false;
    for (const auto& cellBp : projected.equipped) {
        if (cellBp[0] && _stricmp(cellBp, bp) == 0) return false;
    }
    for (unsigned slot = 0u; slot < lss::final_stand::kFinalStandHostGearCells; ++slot) {
        if (!projected.equipped[slot][0] &&
            lss::final_stand::EquipLocalHostGear(profile, native, slot, blueprintIndex, out)) {
            return true;
        }
    }
    for (unsigned slot = 0u; slot < lss::final_stand::kFinalStandHostGearCells; ++slot) {
        if (projected.equipped[slot][0] &&
            lss::final_stand::EquipLocalHostGear(profile, native, slot, blueprintIndex, out)) {
            return true;
        }
    }
    return false;
}

bool HasOption(const std::vector<lss::final_stand::LocalHostGearOption>& options,
               unsigned blueprintIndex,
               unsigned* cellMaskOut = nullptr) {
    for (const auto& opt : options) {
        if (opt.blueprintIndex == blueprintIndex) {
            if (cellMaskOut) *cellMaskOut = opt.cellMask;
            return true;
        }
    }
    return false;
}

std::vector<lss::final_stand::LocalHostGearOption> ListOptions(
    const lss::final_stand::FinalStandHostProfile& profile,
    const lss::final_stand::LocalHostMissionLoadout& native) {
    const unsigned n = lss::final_stand::ListLocalHostGearOptions(profile, native, nullptr, 0u);
    std::vector<lss::final_stand::LocalHostGearOption> options(n);
    const unsigned written = lss::final_stand::ListLocalHostGearOptions(profile, native, options.data(), n);
    CheckEq("ListLocalHostGearOptions written count matches capacity query", written, n);
    return options;
}

bool ProjectedHasAt(const lss::final_stand::FinalStandHostProfile& profile,
                    const lss::final_stand::LocalHostMissionLoadout& native,
                    unsigned cell,
                    const char* suffix) {
    lss::final_stand::LocalHostMissionLoadout out = {};
    if (!lss::final_stand::ProjectLocalHostEquipment(profile, native, &out)) return false;
    if (!suffix || !*suffix) return out.equipped[cell][0] == '\0';
    return EndsWith(out.equipped[cell], suffix);
}

std::string CellLabel(const char* value) {
    return (value && value[0]) ? std::string(value) : std::string("<empty>");
}

std::string FormatProjectedLoadoutJson(const lss::final_stand::FinalStandHostProfile& profile,
                                       const lss::final_stand::LocalHostMissionLoadout& native) {
    lss::final_stand::LocalHostMissionLoadout out = {};
    const bool ok = lss::final_stand::ProjectLocalHostEquipment(profile, native, &out);
    std::ostringstream oss;
    oss << "{\n"
        << "  \"projected_ok\": " << (ok ? "true" : "false") << ",\n"
        << "  \"hero\": \"" << JsonEscape(profile.hero) << "\",\n"
        << "  \"level\": " << profile.level << ",\n"
        << "  \"cell_0_accessory_1\": \"" << JsonEscape(ok ? CellLabel(out.equipped[0u]) : "<invalid>") << "\",\n"
        << "  \"cell_1_accessory_2\": \"" << JsonEscape(ok ? CellLabel(out.equipped[1u]) : "<invalid>") << "\",\n"
        << "  \"cell_2_accessory_3\": \"" << JsonEscape(ok ? CellLabel(out.equipped[2u]) : "<invalid>") << "\",\n"
        << "  \"cell_3_armor\": \"" << JsonEscape(ok ? CellLabel(out.equipped[3u]) : "<invalid>") << "\",\n"
        << "  \"cell_4_commander\": \"" << JsonEscape(ok ? CellLabel(out.equipped[4u]) : "<invalid>") << "\",\n"
        << "  \"cell_5_primary_weapon\": \"" << JsonEscape(ok ? CellLabel(out.equipped[5u]) : "<invalid>") << "\",\n"
        << "  \"cell_6_offhand_weapon\": \"" << JsonEscape(ok ? CellLabel(out.equipped[6u]) : "<invalid>") << "\"\n"
        << "}";
    return oss.str();
}

bool ProfilesEqual(const lss::final_stand::FinalStandHostProfile& a,
                   const lss::final_stand::FinalStandHostProfile& b) {
    if (a.mode != b.mode || a.level != b.level || a.hasGear != b.hasGear ||
        std::strcmp(a.hero, b.hero) != 0) {
        return false;
    }
    for (unsigned cell = 0u; cell < lss::final_stand::kFinalStandHostGearCells; ++cell) {
        if (std::strcmp(a.desiredGear[cell], b.desiredGear[cell]) != 0) return false;
    }
    return true;
}

void FinalStandHostEquipmentFixtureBase::RunInventoryWargearImageAdmissionAndInvalidation() {
    allure::test()
        .name("Inventory wargear image caches verified host process proof and invalidates on thread or verification failure")
        .description(
            "When the Final Stand host opens the equipment screen, native wargear and tooltip lookups verify the "
            "running game executable once per visit and reuse that admission without re-hashing every hover.\n\n"
            "This test verifies that:\n\n"
            "1. an unbound `InventoryWargearImage` rejects matches until `Bind` succeeds on the UI thread;\n"
            "2. repeated lookups on the admitted image reuse the cached proof without triggering additional verification checks;\n"
            "3. a failed re-bind invalidates the prior proof, a later healthy bind regains it, and thread ID `0` is refused.\n\n"
            "**Technical terms:**\n\n"
            "1. `InventoryWargearImage` — UI-thread-affine proof caching the verified `DOW2.exe` base address.\n"
            "2. `GetVerifiedGameImage` — runtime verification callback returning module base and SHA-256 identity.")
        .epic("Hero Editor & Wargear")
        .feature("Final Stand Host Equipment & Inventory Bridge")
        .story("Verified game image caching and invalidation")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-wargear")
        .severity("critical")
        .tag("cpp");

    const unsigned image = reinterpret_cast<unsigned>(GetModuleHandleW(nullptr));
    const DWORD thread = GetCurrentThreadId();
    lss::dow2::InventoryWargearImage visit;

    allure::step("Verify initial unbound inventory image has no proof", [&]() {
        CheckFalse("Unopened inventory image does not match", visit.Matches(image));
    });

    allure::step("Bind admitted image and verify cached lookup reuse", [&]() {
        const bool bound = visit.Bind(image, thread);
        const bool matchSame = visit.Matches(image);
        const bool matchSameAgain = visit.Matches(image);
        const bool matchOffset = visit.Matches(image + 4u);

        std::ostringstream oss;
        oss << "{\n"
            << "  \"bound\": " << (bound ? "true" : "false") << ",\n"
            << "  \"match_same\": " << (matchSame ? "true" : "false") << ",\n"
            << "  \"match_offset\": " << (matchOffset ? "true" : "false") << ",\n"
            << "  \"mount_checks\": " << mountChecks << "\n"
            << "}";
        AttachJson("Admitted image proof state", oss.str());

        CheckTrue("Bind admits current game image", bound);
        CheckTrue("First Matches(image) succeeds", matchSame);
        CheckTrue("Second Matches(image) reuses cached proof", matchSameAgain);
        CheckFalse("Matches(image + 4) rejects mismatched address", matchOffset);
        CheckEq("GetVerifiedGameImage invoked exactly once", mountChecks, 1u);
    });

    allure::step("Simulate verification failure and verify prior proof invalidation", [&]() {
        mountAvailable = false;
        const bool rebound = visit.Bind(image, thread);
        const bool stillMatches = visit.Matches(image);

        CheckFalse("Bind fails when mount verification is unavailable", rebound);
        CheckFalse("Failed Bind invalidates previously admitted image", stillMatches);
        CheckEq("Mount checks incremented to 2", mountChecks, 2u);
    });

    allure::step("Regain fresh proof and reject invalid UI thread ID 0", [&]() {
        mountAvailable = true;
        const bool regained = visit.Bind(image, thread);
        CheckTrue("Bind regains fresh proof when verification recovers", regained);
        CheckEq("Mount checks incremented to 3", mountChecks, 3u);

        const bool zeroThreadBind = visit.Bind(image, 0u);
        const bool zeroThreadMatches = visit.Matches(image);
        CheckFalse("Bind with UI thread 0 is refused", zeroThreadBind);
        CheckFalse("Refused zero-thread Bind clears prior proof", zeroThreadMatches);
        CheckEq("Zero-thread Bind fails before calling GetVerifiedGameImage", mountChecks, 3u);
    });
}

void FinalStandHostEquipmentFixtureBase::RunRejectsOutOfRangeCellsAndBlueprintIndices() {
    allure::test()
        .name("Host equipment operations refuse out-of-range cells, invalid blueprint indices, and wrong-hero/wrong-cell edits")
        .description(
            "In the Final Stand loadout editor, a hero has 7 equipment cells (`0..6`). Out-of-bounds cell indices, "
            "non-existent wargear blueprint indices, wrong-slot placements, and invalid hero profiles must fail safely "
            "without corrupting the caller's draft profile.\n\n"
            "This test verifies that:\n\n"
            "1. `EquipLocalHostGear` and `ClearLocalHostGear` reject `cell >= 7` (`cell == 7`, `cell == 99`) and leave the output draft untouched;\n"
            "2. out-of-range `blueprintIndex` (`>= AuthoredWargearCount()`) is refused by `EquipLocalHostGear`, `AuthoredWargearBlueprint`, `IsFinalStandTwoHandedWeapon`, `FindFinalStandGearPresentation`, and `IsLocalHostFallbackGear`;\n"
            "3. placing an off-hand item into primary weapon cell 5, equipping another hero's wargear, clearing an empty slot or starter armor, and passing null output pointers are all rejected cleanly.\n\n"
            "**Technical terms:**\n\n"
            "1. `kFinalStandHostGearCells` — fixed count of 7 hero loadout cells (`0..2` accessories, `3` armor, `4` commander, `5` primary, `6` offhand).\n"
            "2. `AuthoredWargearCount` — upper bound for valid `blueprintIndex` entries in the compiled catalogue.\n"
            "3. `EquipLocalHostGear` / `ClearLocalHostGear` — draft-producing loadout mutators that must leave `*out` untouched on failure.")
        .epic("Hero Editor & Wargear")
        .feature("Final Stand Host Equipment & Inventory Bridge")
        .story("Boundary validation for cells, blueprint indices, and profiles")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-wargear")
        .severity("critical")
        .tag("cpp");

    const int smIdx = lss::final_stand::FindAuthoredHero("sbps/core/race_marine/survive/tactical_marine_hero");
    CheckGe("Space Marine hero exists in authored roster", smIdx, 0);
    ASSERT_GE(smIdx, 0);

    const auto native = BuildNativeBaseline(static_cast<unsigned>(smIdx));
    const auto base = MakeProfile(native.squad, 20u);
    const unsigned invalidBp = lss::final_stand::AuthoredWargearCount();
    const unsigned idxBoltPistol = FindBlueprintIndex("race_marine/weapon_ranged/survive/bolt_pistol_hero");
    const unsigned idxClaw = FindBlueprintIndex("race_marine/weapon_melee/survive/lightning_claw_hero");
    const unsigned idxSnazzy = FindBlueprintIndex("/snazzy_shoota_warboss");
    ASSERT_LT(idxBoltPistol, invalidBp);
    ASSERT_LT(idxClaw, invalidBp);
    ASSERT_LT(idxSnazzy, invalidBp);

    allure::step("Verify cell >= 7 boundaries on EquipLocalHostGear and ClearLocalHostGear", [&]() {
        auto draft = base;
        const bool equipCell7 = lss::final_stand::EquipLocalHostGear(base, native, 7u, idxBoltPistol, &draft);
        const bool equipCell99 = lss::final_stand::EquipLocalHostGear(base, native, 99u, idxBoltPistol, &draft);
        const bool clearCell7 = lss::final_stand::ClearLocalHostGear(base, native, 7u, &draft);
        const bool clearCell99 = lss::final_stand::ClearLocalHostGear(base, native, 99u, &draft);

        CheckFalse("EquipLocalHostGear rejects cell == 7", equipCell7);
        CheckFalse("EquipLocalHostGear rejects cell == 99", equipCell99);
        CheckFalse("ClearLocalHostGear rejects cell == 7", clearCell7);
        CheckFalse("ClearLocalHostGear rejects cell == 99", clearCell99);
        CheckTrue("Output profile remains untouched after out-of-range cell refusals", ProfilesEqual(draft, base));
    });

    allure::step("Verify out-of-range blueprintIndex boundaries across catalogue helpers", [&]() {
        auto draft = base;
        const bool equipAtCount = lss::final_stand::EquipLocalHostGear(base, native, 5u, invalidBp, &draft);
        const bool equipPastCount = lss::final_stand::EquipLocalHostGear(base, native, 5u, invalidBp + 100u, &draft);

        std::ostringstream oss;
        oss << "{\n"
            << "  \"authored_wargear_count\": " << invalidBp << ",\n"
            << "  \"equip_at_count\": " << (equipAtCount ? "true" : "false") << ",\n"
            << "  \"equip_past_count\": " << (equipPastCount ? "true" : "false") << "\n"
            << "}";
        AttachJson("Out-of-range blueprintIndex boundary results", oss.str());

        CheckFalse("EquipLocalHostGear rejects blueprintIndex == AuthoredWargearCount()", equipAtCount);
        CheckFalse("EquipLocalHostGear rejects blueprintIndex == AuthoredWargearCount() + 100", equipPastCount);
        CheckTrue("Output profile remains untouched after invalid blueprintIndex", ProfilesEqual(draft, base));
        CheckTrue("AuthoredWargearBlueprint returns nullptr at AuthoredWargearCount()",
                  lss::final_stand::AuthoredWargearBlueprint(invalidBp) == nullptr);
        CheckFalse("IsFinalStandTwoHandedWeapon returns false for out-of-range blueprintIndex",
                   lss::final_stand::IsFinalStandTwoHandedWeapon(invalidBp));
        CheckTrue("FindFinalStandGearPresentation returns nullptr for out-of-range blueprintIndex",
                  lss::final_stand::FindFinalStandGearPresentation(invalidBp) == nullptr);
        CheckFalse("IsLocalHostFallbackGear returns false for out-of-range blueprintIndex",
                   lss::final_stand::IsLocalHostFallbackGear(0u, native, invalidBp));
        CheckFalse("IsLocalHostFallbackGear returns false for out-of-range hero index",
                   lss::final_stand::IsLocalHostFallbackGear(lss::final_stand::AuthoredHeroCount(), native, 0u));
    });

    allure::step("Verify wrong-slot, cross-hero, starter-clear, invalid-level, and null-pointer guards", [&]() {
        auto draft = base;
        CheckFalse("Equipping offhand claw into primary cell 5 is rejected",
                   lss::final_stand::EquipLocalHostGear(base, native, 5u, idxClaw, &draft));
        CheckFalse("Equipping Warboss weapon on Space Marine profile is rejected",
                   lss::final_stand::EquipLocalHostGear(base, native, 5u, idxSnazzy, &draft));
        CheckFalse("Clearing already-empty accessory cell 0 is rejected",
                   lss::final_stand::ClearLocalHostGear(base, native, 0u, &draft));
        CheckFalse("Clearing starter armor cell 3 is rejected",
                   lss::final_stand::ClearLocalHostGear(base, native, 3u, &draft));
        CheckTrue("Draft remains untouched after semantic refusals", ProfilesEqual(draft, base));

        CheckFalse("EquipLocalHostGear rejects null output pointer",
                   lss::final_stand::EquipLocalHostGear(base, native, 5u, idxBoltPistol, nullptr));
        CheckFalse("ClearLocalHostGear rejects null output pointer",
                   lss::final_stand::ClearLocalHostGear(base, native, 5u, nullptr));
        CheckFalse("ProjectLocalHostEquipment rejects null output pointer",
                   lss::final_stand::ProjectLocalHostEquipment(base, native, nullptr));

        const auto zeroLevel = MakeProfile(native.squad, 0u);
        const auto overLevel = MakeProfile(native.squad, lss::final_stand::AuthoredMaximumLevel() + 1u);
        lss::final_stand::LocalHostMissionLoadout projected = {};
        CheckFalse("ProjectLocalHostEquipment rejects level 0",
                   lss::final_stand::ProjectLocalHostEquipment(zeroLevel, native, &projected));
        CheckFalse("ProjectLocalHostEquipment rejects level > AuthoredMaximumLevel",
                   lss::final_stand::ProjectLocalHostEquipment(overLevel, native, &projected));
        CheckEq("ListLocalHostGearOptions returns 0 for level 0",
                lss::final_stand::ListLocalHostGearOptions(zeroLevel, native, nullptr, 0u), 0u);
    });
}

void FinalStandHostEquipmentFixtureBase::RunSpaceMarineLoadoutCombinationsAndRequirements() {
    allure::test()
        .name("Space Marine host wargear handles 1H/2H weapon swaps and Techmarine/Apothecary armor requirements")
        .description(
            "In the Final Stand hero editor, the Space Marine Captain switches between two-handed weapons, one-handed "
            "weapon plus off-hand pairs, and specialized Techmarine or Apothecary kits with strict item prerequisites.\n\n"
            "This test verifies that:\n\n"
            "1. equipping `lightning_claw_hero` (direct or automatic) clears the two-handed starter bolter, and clearing the claw restores `bolter_default`;\n"
            "2. pairing 1H `bolt_pistol_hero` with `lightning_claw_hero` coexists, clearing the pistol preserves the claw, and equipping 2H `thunder_hammer_hero` clears the claw;\n"
            "3. `meltagun_hero` (with `Not(False)` requirement) equips and clears cleanly;\n"
            "4. Techmarine (`techmarine_axe_hero`, `drop_energy_generator`) and Apothecary (`rite_of_the_fallen`) gear require their respective specialized armors, and dropping or replacing that armor automatically removes dependent gear.\n\n"
            "**Technical terms:**\n\n"
            "1. `AutoEquip` — mirrors host inventory automatic placement (empty matching cell first, then occupied cell).\n"
            "2. `Requirement::Not(False)` — requirement rule verified on `meltagun_hero`.\n"
            "3. `power_balanced` / `power_health_regenerative` — Techmarine and Apothecary armor prerequisites.")
        .epic("Hero Editor & Wargear")
        .feature("Final Stand Host Equipment & Inventory Bridge")
        .story("Space Marine weapon pairings and armor requirement rules")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-wargear")
        .severity("critical")
        .tag("cpp");

    const int smIdx = lss::final_stand::FindAuthoredHero("sbps/core/race_marine/survive/tactical_marine_hero");
    CheckGe("Space Marine hero exists in authored roster", smIdx, 0);
    ASSERT_GE(smIdx, 0);

    const auto native = BuildNativeBaseline(static_cast<unsigned>(smIdx));
    const unsigned idxClaw = FindBlueprintIndex("race_marine/weapon_melee/survive/lightning_claw_hero");
    const unsigned idxHammer = FindBlueprintIndex("race_marine/weapon_melee/survive/thunder_hammer_hero");
    const unsigned idxBoltPistol = FindBlueprintIndex("race_marine/weapon_ranged/survive/bolt_pistol_hero");
    const unsigned idxMeltagun = FindBlueprintIndex("race_marine/weapon_ranged/survive/meltagun_hero");
    const unsigned idxPlasmaGun = FindBlueprintIndex("race_marine/weapon_ranged/survive/plasma_gun_hero");
    const unsigned idxTechArmor = FindBlueprintIndex("race_marine/armor/survive/power_balanced");
    const unsigned idxTechAxe = FindBlueprintIndex("race_marine/weapon_melee/survive/techmarine_axe_hero");
    const unsigned idxDropGen = FindBlueprintIndex("race_marine/accessories/survive/drop_energy_generator");
    const unsigned idxApothArmor = FindBlueprintIndex("race_marine/armor/survive/power_health_regenerative");
    const unsigned idxRite = FindBlueprintIndex("race_marine/accessories/survive/rite_of_the_fallen");

    const unsigned invalid = lss::final_stand::AuthoredWargearCount();
    ASSERT_TRUE(idxClaw < invalid && idxHammer < invalid && idxBoltPistol < invalid && idxMeltagun < invalid &&
                idxTechArmor < invalid && idxTechAxe < invalid && idxDropGen < invalid &&
                idxApothArmor < invalid && idxRite < invalid);

    const auto base = MakeProfile(native.squad, 20u);

    allure::step("Verify level-20 Space Marine option cell masks", [&]() {
        const auto opts = ListOptions(base, native);
        unsigned mask = 0u;
        CheckTrue("lightning_claw_hero listed at cell 6", HasOption(opts, idxClaw, &mask) && mask == (1u << 6u));
        CheckTrue("meltagun_hero listed at cell 5", HasOption(opts, idxMeltagun, &mask) && mask == (1u << 5u));
        if (idxPlasmaGun < invalid) {
            CheckTrue("plasma_gun_hero listed at cell 5", HasOption(opts, idxPlasmaGun, &mask) && mask == (1u << 5u));
        }
    });

    auto draft = base;
    allure::step("Direct equip and clear lightning_claw_hero against 2H starter bolter", [&]() {
        CheckTrue("Equip lightning_claw_hero directly in cell 6",
                  lss::final_stand::EquipLocalHostGear(base, native, 6u, idxClaw, &draft));
        AttachJson("After direct lightning_claw_hero equip", FormatProjectedLoadoutJson(draft, native));
        CheckTrue("Primary cell 5 becomes empty", ProjectedHasAt(draft, native, 5u, ""));
        CheckTrue("Offhand cell 6 holds lightning_claw_hero", ProjectedHasAt(draft, native, 6u, "lightning_claw_hero"));

        CheckTrue("Clear lightning_claw_hero from cell 6",
                  lss::final_stand::ClearLocalHostGear(draft, native, 6u, &draft));
        CheckTrue("Primary cell 5 restores bolter_default", ProjectedHasAt(draft, native, 5u, "bolter_default"));
        CheckTrue("Offhand cell 6 becomes empty", ProjectedHasAt(draft, native, 6u, ""));
    });

    allure::step("AutoEquip lightning_claw_hero over 2H starter and thunder_hammer_hero", [&]() {
        CheckTrue("AutoEquip lightning_claw_hero over bolter_default", AutoEquip(base, native, idxClaw, &draft));
        CheckTrue("Primary cell 5 is empty after AutoEquip claw", ProjectedHasAt(draft, native, 5u, ""));
        CheckTrue("Offhand cell 6 holds lightning_claw_hero", ProjectedHasAt(draft, native, 6u, "lightning_claw_hero"));

        CheckTrue("Equip thunder_hammer_hero in cell 5",
                  lss::final_stand::EquipLocalHostGear(base, native, 5u, idxHammer, &draft));
        CheckTrue("AutoEquip lightning_claw_hero replaces thunder_hammer_hero",
                  AutoEquip(draft, native, idxClaw, &draft));
        CheckTrue("Primary cell 5 is empty after replacing hammer", ProjectedHasAt(draft, native, 5u, ""));
        CheckTrue("Offhand cell 6 holds lightning_claw_hero", ProjectedHasAt(draft, native, 6u, "lightning_claw_hero"));
    });

    allure::step("Pair 1H bolt_pistol_hero with claw, clear pistol, and overwrite with 2H thunder_hammer_hero", [&]() {
        CheckTrue("AutoEquip bolt_pistol_hero alongside lightning_claw_hero",
                  AutoEquip(draft, native, idxBoltPistol, &draft));
        CheckTrue("Cell 5 holds bolt_pistol_hero", ProjectedHasAt(draft, native, 5u, "bolt_pistol_hero"));
        CheckTrue("Cell 6 keeps lightning_claw_hero", ProjectedHasAt(draft, native, 6u, "lightning_claw_hero"));

        CheckTrue("Clear bolt_pistol_hero from cell 5",
                  lss::final_stand::ClearLocalHostGear(draft, native, 5u, &draft));
        CheckTrue("Primary cell 5 is empty while claw stays equipped", ProjectedHasAt(draft, native, 5u, ""));
        CheckTrue("Offhand cell 6 preserves lightning_claw_hero", ProjectedHasAt(draft, native, 6u, "lightning_claw_hero"));

        CheckTrue("Re-pair bolt_pistol_hero and equip 2H thunder_hammer_hero",
                  AutoEquip(draft, native, idxBoltPistol, &draft) && AutoEquip(draft, native, idxHammer, &draft));
        AttachJson("After 2H thunder_hammer_hero overwrite", FormatProjectedLoadoutJson(draft, native));
        CheckTrue("Cell 5 holds thunder_hammer_hero", ProjectedHasAt(draft, native, 5u, "thunder_hammer_hero"));
        CheckTrue("Cell 6 is cleared by 2H primary", ProjectedHasAt(draft, native, 6u, ""));
    });

    allure::step("Verify meltagun_hero and Techmarine/Apothecary prerequisite enforcement", [&]() {
        CheckTrue("meltagun_hero equips and clears cleanly",
                  AutoEquip(base, native, idxMeltagun, &draft) &&
                  ProjectedHasAt(draft, native, 5u, "meltagun_hero") &&
                  lss::final_stand::ClearLocalHostGear(draft, native, 5u, &draft));

        CheckFalse("techmarine_axe_hero refused with power_default", AutoEquip(base, native, idxTechAxe, &draft));
        CheckFalse("drop_energy_generator refused with power_default", AutoEquip(base, native, idxDropGen, &draft));
        CheckFalse("rite_of_the_fallen refused with power_default", AutoEquip(base, native, idxRite, &draft));

        CheckTrue("Equip power_balanced + techmarine_axe_hero + drop_energy_generator",
                  AutoEquip(base, native, idxTechArmor, &draft) &&
                  AutoEquip(draft, native, idxTechAxe, &draft) &&
                  AutoEquip(draft, native, idxDropGen, &draft));
        AttachJson("Full Techmarine kit loadout", FormatProjectedLoadoutJson(draft, native));
        CheckTrue("Cell 3 holds power_balanced", ProjectedHasAt(draft, native, 3u, "power_balanced"));
        CheckTrue("Cell 6 holds techmarine_axe_hero", ProjectedHasAt(draft, native, 6u, "techmarine_axe_hero"));
        CheckTrue("Cell 0 holds drop_energy_generator", ProjectedHasAt(draft, native, 0u, "drop_energy_generator"));

        auto clawFromTech = draft;
        CheckTrue("Equipping lightning_claw_hero from Techmarine kit succeeds by dropping incompatible gear",
                  lss::final_stand::EquipLocalHostGear(draft, native, 6u, idxClaw, &clawFromTech));
        CheckTrue("Armor reverted to power_default", ProjectedHasAt(clawFromTech, native, 3u, "power_default"));
        CheckTrue("Offhand updated to lightning_claw_hero", ProjectedHasAt(clawFromTech, native, 6u, "lightning_claw_hero"));
        CheckTrue("Dependent drop_energy_generator cleared from cell 0", ProjectedHasAt(clawFromTech, native, 0u, ""));

        CheckTrue("Clearing power_balanced drops Techmarine-only gear cleanly",
                  lss::final_stand::ClearLocalHostGear(draft, native, 3u, &draft));
        CheckTrue("Cell 3 reverted to power_default", ProjectedHasAt(draft, native, 3u, "power_default"));
        CheckTrue("Cell 0 dependent accessory cleared", ProjectedHasAt(draft, native, 0u, ""));
        CheckTrue("Cell 6 dependent axe cleared", ProjectedHasAt(draft, native, 6u, ""));

        CheckTrue("rite_of_the_fallen equips under power_health_regenerative",
                  AutoEquip(base, native, idxApothArmor, &draft) && AutoEquip(draft, native, idxRite, &draft));
    });
}

#ifndef LSS_FINAL_STAND_FULL_ROSTER_TEST

class FinalStandHostEquipmentTest : public FinalStandHostEquipmentFixtureBase {};

TEST_F(FinalStandHostEquipmentTest, InventoryWargearImageAdmissionAndInvalidation) {
    RunInventoryWargearImageAdmissionAndInvalidation();
}

TEST_F(FinalStandHostEquipmentTest, RejectsOutOfRangeCellsAndBlueprintIndices) {
    RunRejectsOutOfRangeCellsAndBlueprintIndices();
}

TEST_F(FinalStandHostEquipmentTest, SpaceMarineLoadoutCombinationsAndRequirements) {
    RunSpaceMarineLoadoutCombinationsAndRequirements();
}

TEST_F(FinalStandHostEquipmentTest, WarbossSlotZeroAndDualWieldingRules) {
    allure::test()
        .name("Warboss slot-0 primary weapons and off-hand dual-wielding transitions preserve or restore starter gear")
        .description(
            "The Ork Warboss carries both a starter melee hammer and a starter off-hand slugga, and unlocks "
            "one-handed and two-handed ranged primaries.\n\n"
            "This test verifies that:\n\n"
            "1. `snazzy_shoota_warboss` is offered at primary weapon cell 5 and preserves starter `slugga_default` in cell 6;\n"
            "2. equipping two-handed `rokkit_launcha_hero` clears the off-hand slot;\n"
            "3. clearing the two-handed primary restores both starter `hammer_default_warboss` and `slugga_default`;\n"
            "4. equipping `ork_power_klaw_l7_epic_reward` places it cleanly in off-hand cell 6.\n\n"
            "**Technical terms:**\n\n"
            "1. `cell 5` / `cell 6` — primary weapon and off-hand weapon cells.\n"
            "2. `IsLocalHostFallbackGear` — identifies starter items restored automatically when a slot is cleared.")
        .epic("Hero Editor & Wargear")
        .feature("Final Stand Host Equipment & Inventory Bridge")
        .story("Warboss 1H/2H primary and offhand interactions")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-wargear")
        .severity("normal")
        .tag("cpp");

    const int wbIdx = lss::final_stand::FindAuthoredHero("sbps/core/race_ork/survive/finalstand_warboss_hero");
    CheckGe("Warboss hero exists in authored roster", wbIdx, 0);
    ASSERT_GE(wbIdx, 0);

    const auto native = BuildNativeBaseline(static_cast<unsigned>(wbIdx));
    const unsigned idxSnazzy = FindBlueprintIndex("/snazzy_shoota_warboss");
    const unsigned idxRokkit = FindBlueprintIndex("/rokkit_launcha_hero");
    const unsigned idxKlaw = FindBlueprintIndex("/ork_power_klaw_l7_epic_reward");
    const unsigned invalid = lss::final_stand::AuthoredWargearCount();
    ASSERT_TRUE(idxSnazzy < invalid && idxRokkit < invalid && idxKlaw < invalid);

    const auto prof = MakeProfile(native.squad, 2u);
    allure::step("Verify snazzy_shoota_warboss option is listed at primary cell 5", [&]() {
        const auto opts = ListOptions(prof, native);
        unsigned mask = 0u;
        CheckTrue("snazzy_shoota_warboss cellMask equals (1 << 5)",
                  HasOption(opts, idxSnazzy, &mask) && mask == (1u << 5u));
    });

    auto draft = prof;
    allure::step("Equip 1H snazzy_shoota_warboss, swap to 2H rokkit_launcha_hero, clear, and equip power klaw", [&]() {
        CheckTrue("AutoEquip snazzy_shoota_warboss succeeds", AutoEquip(prof, native, idxSnazzy, &draft));
        CheckTrue("Cell 5 holds snazzy_shoota_warboss", ProjectedHasAt(draft, native, 5u, "snazzy_shoota_warboss"));
        CheckTrue("Cell 6 preserves starter slugga_default", ProjectedHasAt(draft, native, 6u, "slugga_default"));

        CheckTrue("AutoEquip 2H rokkit_launcha_hero succeeds", AutoEquip(draft, native, idxRokkit, &draft));
        CheckTrue("Cell 5 holds rokkit_launcha_hero", ProjectedHasAt(draft, native, 5u, "rokkit_launcha_hero"));
        CheckTrue("Cell 6 offhand cleared by 2H primary", ProjectedHasAt(draft, native, 6u, ""));

        CheckTrue("Clearing 2H primary succeeds", lss::final_stand::ClearLocalHostGear(draft, native, 5u, &draft));
        CheckTrue("Cell 5 restores hammer_default_warboss", ProjectedHasAt(draft, native, 5u, "hammer_default_warboss"));
        CheckTrue("Cell 6 restores slugga_default", ProjectedHasAt(draft, native, 6u, "slugga_default"));

        CheckTrue("AutoEquip ork_power_klaw_l7_epic_reward succeeds", AutoEquip(draft, native, idxKlaw, &draft));
        AttachJson("Warboss final loadout with power klaw", FormatProjectedLoadoutJson(draft, native));
        CheckTrue("Cell 6 holds ork_power_klaw_l7_epic_reward",
                  ProjectedHasAt(draft, native, 6u, "ork_power_klaw_l7_epic_reward"));
    });
}

TEST_F(FinalStandHostEquipmentTest, HoverReplaySharesOneInventoryAdmission) {
    allure::test()
        .name("Host inventory hover, comparison tooltip, return, and edit replay share one verified image admission")
        .description(
            "During a single visit to the host wargear inventory movie, hovering equipped items, hovering available "
            "items for side-by-side comparison, returning to equipped hover, and applying an edit must reuse one "
            "admitted `InventoryWargearImage` proof and invalidate it when `End()` closes the movie.\n\n"
            "**Technical terms:**\n\n"
            "1. `HostInventoryEditor` — detached movie owner handling `Begin`, `ReadEdits`, hover tooltips, and `End`.\n"
            "2. `ReplayFinalStandInventoryHover` — deterministic movie replay verifying tooltip slot calls and single mount check.")
        .epic("Hero Editor & Wargear")
        .feature("Final Stand Host Equipment & Inventory Bridge")
        .story("Detached host inventory hover and edit replay")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-wargear")
        .severity("critical")
        .tag("cpp");

    const auto native = BuildNativeBaseline(0u);
    const unsigned before = mountChecks;
    bool replayed = false;

    allure::step("Replay host inventory begin, hover comparison sequence, edit, and end", [&]() {
        replayed = ReplayFinalStandInventoryHover(MakeProfile(native.squad, 20u), native, mountChecks);

        std::ostringstream oss;
        oss << "{\n"
            << "  \"hero_squad\": \"" << JsonEscape(native.squad) << "\",\n"
            << "  \"replay_passed\": " << (replayed ? "true" : "false") << ",\n"
            << "  \"mount_checks_before\": " << before << ",\n"
            << "  \"mount_checks_after\": " << mountChecks << "\n"
            << "}";
        AttachJson("Host inventory hover replay summary", oss.str());

        allure::step("Verify hover replay succeeded with exactly one mount admission check", [&]() {
            CheckTrue("ReplayFinalStandInventoryHover passes", replayed);
            CheckEq("Mount checks incremented by exactly 1", mountChecks, before + 1u);
        });
    });
}

struct PortableHeroCase {
    const char* paramName;
    unsigned heroIndex;
    const char* heroBlueprint;
};

inline void PrintTo(const PortableHeroCase& tc, std::ostream* os) {
    *os << tc.paramName;
}

struct PortableHeroParamName {
    std::string operator()(const ::testing::TestParamInfo<PortableHeroCase>& info) const {
        return info.param.paramName;
    }
};

std::vector<PortableHeroCase> BuildPortableHeroCases() {
    std::vector<PortableHeroCase> cases;
    const unsigned count = lss::final_stand::AuthoredHeroCount();
    for (unsigned i = 0u; i < count; ++i) {
        const char* bp = lss::final_stand::AuthoredHeroBlueprint(i);
        const char* name = lss::BlueprintBasename(bp);
        cases.push_back({name && *name ? name : "hero", i, bp});
    }
    return cases;
}

class CompanionLoadoutSweepSuite : public ::testing::TestWithParam<PortableHeroCase> {};

TEST_P(CompanionLoadoutSweepSuite, ProjectsAndRollsRandomCompanionLoadouts) {
    const PortableHeroCase& tc = GetParam();
    allure::test()
        .name(std::string("Fixture companion projection and random rolls succeed for ") + tc.paramName)
        .description(
            "AI companions in Final Stand must project valid baseline gear and produce legal randomized loadouts "
            "across progression levels and random seeds.\n\n"
            "**Technical terms:**\n\n"
            "1. `ProjectLocalCompanionEquipment` — resolves baseline companion equipment at a given level.\n"
            "2. `RollRandomCompanionEquipment` — draws a compatible random loadout with at least one weapon equipped.")
        .epic("Hero Editor & Wargear")
        .feature("Final Stand Host Equipment & Inventory Bridge")
        .story("Companion loadout projection and random equipment sweep")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-wargear")
        .severity("normal")
        .tag("cpp")
        .parameter("Hero", tc.paramName)
        .parameter("Blueprint", tc.heroBlueprint ? tc.heroBlueprint : "<null>")
        .hiddenParameter("value", tc.paramName);

    unsigned projectionFailures = 0u;
    unsigned rollFailures = 0u;
    unsigned emptyRollFailures = 0u;
    unsigned combinationsChecked = 0u;

    allure::step("Sweep companion projection and 8 random seeds across levels 1, 7, 10, 14, 20", [&]() {
        for (unsigned level : {1u, 7u, 10u, 14u, 20u}) {
            lss::final_stand::FinalStandCompanionLoadout comp = {};
            comp.level = level;
            std::snprintf(comp.hero, sizeof(comp.hero), "%s", tc.heroBlueprint);
            lss::final_stand::LocalCompanionEquipment eq = {};
            if (!lss::final_stand::ProjectLocalCompanionEquipment(comp, &eq)) {
                ++projectionFailures;
                CheckTrue("ProjectLocalCompanionEquipment succeeds at level " + std::to_string(level), false);
            }
            for (unsigned seed = 1u; seed <= 8u; ++seed) {
                ++combinationsChecked;
                lss::final_stand::CompanionMissionLoadout rolled = {};
                if (!lss::final_stand::RollRandomCompanionEquipment(tc.heroBlueprint, level, seed, &rolled)) {
                    ++rollFailures;
                    CheckTrue("RollRandomCompanionEquipment succeeds at level " + std::to_string(level) +
                                  " seed " + std::to_string(seed),
                              false);
                } else if (rolled.equippedCount < 1u) {
                    ++emptyRollFailures;
                    CheckGe("Rolled loadout has >= 1 item", rolled.equippedCount, 1u);
                }
            }
        }

        std::ostringstream oss;
        oss << "{\n"
            << "  \"hero\": \"" << JsonEscape(tc.paramName) << "\",\n"
            << "  \"combinations_checked\": " << combinationsChecked << ",\n"
            << "  \"projection_failures\": " << projectionFailures << ",\n"
            << "  \"roll_failures\": " << rollFailures << ",\n"
            << "  \"empty_roll_failures\": " << emptyRollFailures << "\n"
            << "}";
        AttachJson("Companion sweep summary", oss.str());

        allure::step("Verify zero companion projection or random roll failures", [&]() {
            CheckEq("Zero projection failures", projectionFailures, 0u);
            CheckEq("Zero random roll failures", rollFailures, 0u);
            CheckEq("Zero empty random loadouts", emptyRollFailures, 0u);
        });
    });
}

INSTANTIATE_TEST_SUITE_P(
    PortableFixtureHeroes,
    CompanionLoadoutSweepSuite,
    ::testing::ValuesIn(BuildPortableHeroCases()),
    PortableHeroParamName{});

#else

class FinalStandHostEquipmentRosterTest : public FinalStandHostEquipmentFixtureBase {};

TEST_F(FinalStandHostEquipmentRosterTest, InventoryWargearImageAdmissionAndInvalidation) {
    RunInventoryWargearImageAdmissionAndInvalidation();
}

TEST_F(FinalStandHostEquipmentRosterTest, RejectsOutOfRangeCellsAndBlueprintIndices) {
    RunRejectsOutOfRangeCellsAndBlueprintIndices();
}

TEST_F(FinalStandHostEquipmentRosterTest, SpaceMarineLoadoutCombinationsAndRequirements) {
    RunSpaceMarineLoadoutCombinationsAndRequirements();
}

TEST_F(FinalStandHostEquipmentRosterTest, FullRosterHasTwelveAuthoredHeroesAndWarbossPrimary) {
    allure::test()
        .name("Full Final Stand roster contains 12 authored heroes and exposes Warboss snazzy shoota at cell 5")
        .description(
            "Verifies that the full generated Final Stand roster includes all 12 playable heroes and lists "
            "`snazzy_shoota_warboss` in primary weapon cell 5 for the Ork Warboss.\n\n"
            "**Technical terms:**\n\n"
            "1. `AuthoredHeroCount` — returns the count of heroes compiled from `final_stand_roster.generated.h`.\n"
            "2. `ListLocalHostGearOptions` — verifies `snazzy_shoota_warboss` maps to primary cell bitmask `1 << 5`.")
        .epic("Hero Editor & Wargear")
        .feature("Final Stand Host Equipment & Inventory Bridge")
        .story("Full 12-hero Final Stand roster sweep")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-wargear")
        .severity("critical")
        .tag("cpp");

    allure::step("Verify AuthoredHeroCount equals 12 and Warboss snazzy_shoota_warboss cell mask", [&]() {
        CheckEq("AuthoredHeroCount equals 12", lss::final_stand::AuthoredHeroCount(), 12u);

        const int wbIdx = lss::final_stand::FindAuthoredHero("sbps/core/race_ork/survive/finalstand_warboss_hero");
        const unsigned idxSnazzy = FindBlueprintIndex("/snazzy_shoota_warboss");
        CheckTrue("Warboss hero exists in full roster", wbIdx >= 0);
        CheckTrue("snazzy_shoota_warboss exists in full roster", idxSnazzy < lss::final_stand::AuthoredWargearCount());
        if (wbIdx >= 0) {
            const auto wbNative = BuildNativeBaseline(static_cast<unsigned>(wbIdx));
            const auto wbOpts = ListOptions(MakeProfile(wbNative.squad, 20u), wbNative);
            unsigned wbMask = 0u;
            CheckTrue("Warboss snazzy_shoota_warboss listed at cell 5",
                      HasOption(wbOpts, idxSnazzy, &wbMask) && wbMask == (1u << 5u));
        }
    });
}

struct FullRosterHeroCase {
    const char* paramName;
    unsigned heroIndex;
    const char* heroBlueprint;
};

inline void PrintTo(const FullRosterHeroCase& tc, std::ostream* os) {
    *os << tc.paramName;
}

struct FullRosterHeroParamName {
    std::string operator()(const ::testing::TestParamInfo<FullRosterHeroCase>& info) const {
        return info.param.paramName;
    }
};

std::vector<FullRosterHeroCase> BuildFullRosterHeroCases() {
    std::vector<FullRosterHeroCase> cases;
    const unsigned count = lss::final_stand::AuthoredHeroCount();
    for (unsigned i = 0u; i < count; ++i) {
        const char* bp = lss::final_stand::AuthoredHeroBlueprint(i);
        const char* name = lss::BlueprintBasename(bp);
        cases.push_back({name && *name ? name : "hero", i, bp});
    }
    return cases;
}

class FullRosterHeroSweepSuite : public ::testing::TestWithParam<FullRosterHeroCase> {};

TEST_P(FullRosterHeroSweepSuite, SweepsAllHeroWargearAndCompanionLoadouts) {
    const FullRosterHeroCase& tc = GetParam();
    allure::test()
        .name(std::string("Full roster sweep validates all unlockable gear and companion rolls for ") + tc.paramName)
        .description(
            "Every unlockable wargear item for a Final Stand hero must enforce its minimum unlock level, "
            "support direct-cell and automatic equipping/clearing round-trips, and allow AI companions "
            "to project baseline gear and roll valid random loadouts.\n\n"
            "This test verifies that:\n\n"
            "1. every non-default level-unlocked item appears in `ListLocalHostGearOptions` at level 20 with a valid cell mask;\n"
            "2. items with `minimumLevel > 1` are hidden and refused at `minimumLevel - 1`;\n"
            "3. direct cell equip/clear at unlock level and automatic equip/clear at level 20 succeed cleanly;\n"
            "4. companion baseline projection and random rolls succeed across levels `{1, 5, 10, 15, 20}` and seeds `1..8`.\n\n"
            "**Technical terms:**\n\n"
            "1. `ListLocalHostGearOptions` — enumerates level-eligible wargear options and allowed cell bitmasks.\n"
            "2. `EquipLocalHostGear` / `ClearLocalHostGear` — applies and clears individual cell edits on a detached host profile.\n"
            "3. `RollRandomCompanionEquipment` — generates a valid randomized companion loadout for a seed and level.")
        .epic("Hero Editor & Wargear")
        .feature("Final Stand Host Equipment & Inventory Bridge")
        .story("Full 12-hero Final Stand roster sweep")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-wargear")
        .severity("critical")
        .tag("cpp")
        .parameter("Hero", tc.paramName)
        .parameter("Blueprint", tc.heroBlueprint ? tc.heroBlueprint : "<null>")
        .hiddenParameter("value", tc.paramName);

    const auto native = BuildNativeBaseline(tc.heroIndex);
    const auto prof20 = MakeProfile(native.squad, 20u);
    const auto opts20 = ListOptions(prof20, native);

    const unsigned idxTechArmor = FindBlueprintIndex("/power_balanced");
    const unsigned idxApothArmor = FindBlueprintIndex("/power_health_regenerative");
    const unsigned idxTechAxe = FindBlueprintIndex("/techmarine_axe_hero");
    const unsigned idxDropGen = FindBlueprintIndex("/drop_energy_generator");
    const unsigned idxRite = FindBlueprintIndex("/rite_of_the_fallen");

    unsigned gearCount = 0u;
    const auto* gear = lss::final_stand::AuthoredHeroWargear(tc.heroIndex, gearCount);
    CheckTrue("Hero has authored wargear", gear != nullptr && gearCount > 0u);
    ASSERT_TRUE(gear != nullptr && gearCount > 0u);

    unsigned unlockableCount = 0u;
    unsigned missingOptionFailures = 0u;
    unsigned levelLockFailures = 0u;
    unsigned directRoundTripFailures = 0u;
    unsigned autoRoundTripFailures = 0u;

    allure::step("Sweep every non-default level-unlocked wargear item for hero", [&]() {
        for (unsigned i = 0u; i < gearCount; ++i) {
            const auto& item = gear[i];
            if (!item.minimumLevel || item.isDefault) continue;
            ++unlockableCount;

            const char* itemBp = lss::final_stand::AuthoredWargearBlueprint(item.blueprintIndex);
            if (!itemBp) {
                ++missingOptionFailures;
                CheckTrue("AuthoredWargearBlueprint non-null", false);
                continue;
            }

            unsigned cellMask = 0u;
            if (!HasOption(opts20, item.blueprintIndex, &cellMask) || cellMask == 0u) {
                ++missingOptionFailures;
                CheckTrue(std::string("Item listed at level 20: ") + itemBp, false);
                continue;
            }

            if (item.minimumLevel > 1u) {
                const auto lockedProf = MakeProfile(native.squad, item.minimumLevel - 1u);
                const auto lockedOpts = ListOptions(lockedProf, native);
                const unsigned firstCell = FirstSetCell(cellMask);
                auto lockedDraft = lockedProf;
                if (HasOption(lockedOpts, item.blueprintIndex) ||
                    lss::final_stand::EquipLocalHostGear(lockedProf, native, firstCell, item.blueprintIndex, &lockedDraft)) {
                    ++levelLockFailures;
                    CheckTrue(std::string("Item locked below minimumLevel: ") + itemBp, false);
                }
            }

            auto startProf = MakeProfile(native.squad, item.minimumLevel == 20u ? 20u : item.minimumLevel);
            if (item.blueprintIndex == idxTechAxe || item.blueprintIndex == idxDropGen) {
                startProf.level = 20u;
                if (!AutoEquip(startProf, native, idxTechArmor, &startProf)) {
                    ++directRoundTripFailures;
                    CheckTrue(std::string("Equip prerequisite power_balanced for ") + itemBp, false);
                    continue;
                }
            } else if (item.blueprintIndex == idxRite) {
                startProf.level = 20u;
                if (!AutoEquip(startProf, native, idxApothArmor, &startProf)) {
                    ++directRoundTripFailures;
                    CheckTrue(std::string("Equip prerequisite power_health_regenerative for ") + itemBp, false);
                    continue;
                }
            }

            const unsigned cell = FirstSetCell(cellMask);
            if (cell >= lss::final_stand::kFinalStandHostGearCells) {
                ++directRoundTripFailures;
                CheckTrue(std::string("Valid target cell in mask for ") + itemBp, false);
                continue;
            }

            auto direct = startProf;
            lss::final_stand::LocalHostMissionLoadout clearedOut = {};
            if (!lss::final_stand::EquipLocalHostGear(startProf, native, cell, item.blueprintIndex, &direct) ||
                !ProjectedHasAt(direct, native, cell, itemBp) ||
                !lss::final_stand::ClearLocalHostGear(direct, native, cell, &direct) ||
                !lss::final_stand::ProjectLocalHostEquipment(direct, native, &clearedOut) ||
                EndsWith(clearedOut.equipped[cell], itemBp)) {
                ++directRoundTripFailures;
                CheckTrue(std::string("Direct equip/clear round-trip for ") + itemBp, false);
            }

            auto start20 = startProf;
            start20.level = 20u;
            auto automatic = start20;
            if (!AutoEquip(start20, native, item.blueprintIndex, &automatic) ||
                !ProjectedHasAt(automatic, native, cell, itemBp) ||
                !lss::final_stand::ClearLocalHostGear(automatic, native, cell, &automatic)) {
                ++autoRoundTripFailures;
                CheckTrue(std::string("Automatic equip/clear round-trip for ") + itemBp, false);
            }
        }

        std::ostringstream oss;
        oss << "{\n"
            << "  \"hero\": \"" << JsonEscape(tc.paramName) << "\",\n"
            << "  \"authored_wargear_count\": " << gearCount << ",\n"
            << "  \"unlockable_items_swept\": " << unlockableCount << ",\n"
            << "  \"missing_option_failures\": " << missingOptionFailures << ",\n"
            << "  \"level_lock_failures\": " << levelLockFailures << ",\n"
            << "  \"direct_round_trip_failures\": " << directRoundTripFailures << ",\n"
            << "  \"auto_round_trip_failures\": " << autoRoundTripFailures << "\n"
            << "}";
        AttachJson("Full roster hero wargear sweep summary", oss.str());

        allure::step("Verify zero wargear sweep failures for hero", [&]() {
            CheckGt("Unlockable items swept > 0", unlockableCount, 0u);
            CheckEq("Zero missing level-20 option failures", missingOptionFailures, 0u);
            CheckEq("Zero level-lock enforcement failures", levelLockFailures, 0u);
            CheckEq("Zero direct equip/clear failures", directRoundTripFailures, 0u);
            CheckEq("Zero automatic equip/clear failures", autoRoundTripFailures, 0u);
        });
    });

    unsigned companionProjectionFailures = 0u;
    unsigned companionRollFailures = 0u;
    unsigned companionEmptyRollFailures = 0u;

    allure::step("Sweep companion projection and random rolls across levels 1, 5, 10, 15, 20", [&]() {
        for (unsigned level : {1u, 5u, 10u, 15u, 20u}) {
            lss::final_stand::FinalStandCompanionLoadout comp = {};
            comp.level = level;
            std::snprintf(comp.hero, sizeof(comp.hero), "%s", tc.heroBlueprint);
            lss::final_stand::LocalCompanionEquipment eq = {};
            if (!lss::final_stand::ProjectLocalCompanionEquipment(comp, &eq)) {
                ++companionProjectionFailures;
                CheckTrue("ProjectLocalCompanionEquipment succeeds at level " + std::to_string(level), false);
            }
            for (unsigned seed = 1u; seed <= 8u; ++seed) {
                lss::final_stand::CompanionMissionLoadout rolled = {};
                if (!lss::final_stand::RollRandomCompanionEquipment(tc.heroBlueprint, level, seed, &rolled)) {
                    ++companionRollFailures;
                    CheckTrue("RollRandomCompanionEquipment succeeds at level " + std::to_string(level) +
                                  " seed " + std::to_string(seed),
                              false);
                } else if (rolled.equippedCount < 1u) {
                    ++companionEmptyRollFailures;
                    CheckGe("Rolled loadout has >= 1 item", rolled.equippedCount, 1u);
                }
            }
        }

        allure::step("Verify zero companion projection or random roll failures", [&]() {
            CheckEq("Zero companion projection failures", companionProjectionFailures, 0u);
            CheckEq("Zero companion random roll failures", companionRollFailures, 0u);
            CheckEq("Zero empty companion random loadouts", companionEmptyRollFailures, 0u);
        });
    });
}

INSTANTIATE_TEST_SUITE_P(
    FullRosterHeroes,
    FullRosterHeroSweepSuite,
    ::testing::ValuesIn(BuildFullRosterHeroCases()),
    FullRosterHeroParamName{});

#endif

} // namespace
