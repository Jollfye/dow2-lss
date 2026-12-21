#include "tests/support/allure_test_helpers.h"
#include "tests/support/session_state_helpers.h"
#include "../../src/core/editor/editor_draft.h"

#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>

namespace {

unsigned beforeRevisionCalls = 0u;
unsigned explicitPaintCalls = 0u;
lss::ui::StoredAiHeroProfileResult stubResult[2][8] = {};
lss::ui::StoredAiHeroProfile stubProfiles[2][8] = {};

void ResetStubs() {
    beforeRevisionCalls = 0u;
    explicitPaintCalls = 0u;
    std::memset(stubResult, 0, sizeof(stubResult));
    std::memset(stubProfiles, 0, sizeof(stubProfiles));
}

lss::ui::StoredAiHeroProfileResult ReadStubProfile(unsigned slot, unsigned hero,
                                                   lss::ui::StoredAiHeroProfile* out) {
    if (slot >= 2u || hero >= 8u || !out) return lss::ui::AI_HERO_PROFILE_INVALID;
    *out = stubProfiles[slot][hero];
    return stubResult[slot][hero];
}

int HeroIndexOf(const char* token) {
    if (!token) return -1;
    if (std::strcmp(token, "farseer") == 0) return 0;
    if (std::strcmp(token, "mekboy") == 0) return 1;
    return -1;
}

bool IsNativeDefault(unsigned, const LssSessionSlotV1* tuple) {
    return !tuple || tuple->gear_count == 0u;
}

void BeforeRevision() { ++beforeRevisionCalls; }
void ReportExplicitPaint() { ++explicitPaintCalls; }

lss::ui::EditorDraftPorts MakePorts() {
    return {&ReadStubProfile, &HeroIndexOf, &IsNativeDefault,
            &BeforeRevision, &ReportExplicitPaint};
}

LssSessionStateV1 MakeDraftTestSession(unsigned level = 12u) {
    LssSessionStateV1 state = lss::test::MakeEditableSession(LSS_MODE_AI, 7u);
    state.validity = LSS_SNAPSHOT_SELECTION_VALID;
    state.slots[0].level = level;
    state.slots[0].gear[0] = 0u;
    state.slots[0].gear[1] = 1u;
    return state;
}

std::string PaintKindName(lss::HeroPaintKind kind) {
    switch (kind) {
    case lss::HeroPaintKind::Stock: return "Stock";
    case lss::HeroPaintKind::Authored: return "Authored";
    default: return "None";
    }
}

std::string FormatDraftStateJson(const lss::ui::DetachedAiCustomDraft& d) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"active\": " << (d.active ? "true" : "false") << ",\n"
        << "  \"slot\": " << d.slot << ",\n"
        << "  \"stage\": " << d.stage << ",\n"
        << "  \"generation\": " << d.generation << ",\n"
        << "  \"revision\": " << d.revision << ",\n"
        << "  \"hero_index\": " << d.heroIndex << ",\n"
        << "  \"source_hero_index\": " << d.sourceHeroIndex << ",\n"
        << "  \"source_level\": " << d.sourceLevel << ",\n"
        << "  \"level\": " << d.level << ",\n"
        << "  \"has_gear\": " << (d.hasGear ? "true" : "false") << ",\n"
        << "  \"gear_count\": " << d.gearCount << ",\n"
        << "  \"gear\": [";
    for (unsigned i = 0u; i < d.gearCount && i < 7u; ++i) {
        if (i > 0u) oss << ", ";
        oss << d.gear[i];
    }
    oss << "],\n"
        << "  \"has_gear_cells\": " << (d.hasGearCells ? "true" : "false") << ",\n"
        << "  \"gear_cells\": [";
    for (unsigned i = 0u; i < d.gearCount && i < 7u; ++i) {
        if (i > 0u) oss << ", ";
        oss << d.gearCells[i];
    }
    oss << "],\n"
        << "  \"has_paint\": " << (d.hasPaint ? "true" : "false") << ",\n"
        << "  \"paint_race\": " << d.paintRace << ",\n"
        << "  \"paint_ordinal\": " << d.paintOrdinal << ",\n"
        << "  \"paint_definition\": " << d.paintDefinition << ",\n"
        << "  \"paint_scheme_kind\": \"" << PaintKindName(d.paintScheme.kind) << "\",\n"
        << "  \"paint_scheme_key\": \"" << lss::test::JsonEscape(d.paintScheme.key) << "\"\n"
        << "}";
    return oss.str();
}

void SeedValidFarseerProfile(unsigned level, bool withCellsAndPaint) {
    stubResult[0][0] = lss::ui::AI_HERO_PROFILE_VALID;
    stubProfiles[0][0].level = level;
    stubProfiles[0][0].gearCount = 2u;
    stubProfiles[0][0].gear[0] = 0u;
    stubProfiles[0][0].gear[1] = 1u;
    if (withCellsAndPaint) {
        stubProfiles[0][0].hasGearCells = true;
        stubProfiles[0][0].gearCells[0] = 3u;
        stubProfiles[0][0].gearCells[1] = 5u;
        stubProfiles[0][0].hasPaint = true;
        stubProfiles[0][0].paintRace = 4u;
        stubProfiles[0][0].paintOrdinal = 2u;
        stubProfiles[0][0].paintDefinition = 9u;
        stubProfiles[0][0].paintScheme = {lss::HeroPaintKind::Stock, "Ulthwe"};
    }
}

class EditorDraftTestSuite : public ::testing::Test {
protected:
    void SetUp() override {
        ResetStubs();
    }
};

TEST_F(EditorDraftTestSuite, BeginValidatesHeroIdentityAndHydratesSavedProfile) {
    allure::test()
        .name("Opening the custom AI editor validates hero identity and restores the saved profile")
        .description(
            "When a player opens the custom hero editor for an AI companion slot, the draft state "
            "machine must reject mismatched hero indices against the saved slot hero, hydrate the "
            "saved loadout and paint scheme for the matching hero, and advance the draft revision.\n\n"
            "**Technical terms:**\n\n"
            "1. `EditorDraftOwner::Begin` — initializes a detached AI custom draft at stage 1 if the slot hero matches.\n"
            "2. `DetachedAiDraftMatches` — checks that the active draft matches the editable `LssSessionStateV1` generation and slot.\n"
            "3. `HeroPaintScheme` — stock or authored paint scheme identity attached to the hero profile.")
        .epic("Hero Editor & Wargear")
        .feature("Detached AI Companion Draft State Machine")
        .story("Editor Entry & Saved Profile Hydration")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    const LssSessionStateV1 state = MakeDraftTestSession(12u);
    lss::ui::EditorDraftOwner owner(MakePorts());

    allure::step("Prepare stored Farseer profile with Ulthwe stock paint scheme", [&]() {
        SeedValidFarseerProfile(12u, true);
    });

    allure::step("Reject Begin when requested heroIndex (1) conflicts with saved hero (farseer = 0)", [&]() {
        const bool ok = owner.Begin(0u, 1u, &state);
        lss::test::AttachJson("Draft after mismatched Begin", FormatDraftStateJson(owner.Current()));
        lss::test::CheckFalse("Begin refuses mismatched heroIndex", ok);
    });

    allure::step("Open draft with matching Farseer heroIndex (0)", [&]() {
        const bool ok = owner.Begin(0u, 0u, &state);
        lss::test::AttachJson("Hydrated draft after Begin", FormatDraftStateJson(owner.Current()));
        allure::step("Verify hydrated hero, paint scheme, revision, and session match", [&]() {
            lss::test::CheckTrue("Begin succeeds for matching heroIndex", ok);
            lss::test::CheckTrue("Saved Stock Ulthwe paint scheme is restored",
                                 lss::SameHeroPaintScheme(owner.Current().paintScheme,
                                                          stubProfiles[0][0].paintScheme));
            lss::test::CheckEq("Draft revision increments to 1", owner.Revision(), 1u);
            lss::test::CheckEq("beforeRevision port invoked once", beforeRevisionCalls, 1u);
            lss::test::CheckTrue("DetachedAiDraftMatches confirms draft matches active session",
                                 lss::ui::DetachedAiDraftMatches(&owner.Current(), &state));
        });
    });
}

TEST_F(EditorDraftTestSuite, StageOneLevelEditsAndNativePaintCapture) {
    allure::test()
        .name("Stage-1 editor updates valid levels, rejects invalid bounds/stages, and captures native paint")
        .description(
            "On the hero selection screen (stage 1), a player can adjust the companion's level "
            "between 1 and 20 and preview a chapter paint scheme. Level edits outside stage 1 or "
            "above level 20 must be refused, while native paint previews record both raw preview "
            "bytes and explicit paint counters.\n\n"
            "**Technical terms:**\n\n"
            "1. `SetLevel` — updates `draft_.level` only when `stage == 1` and `1 <= level <= 20`.\n"
            "2. `CaptureNativePaint` — copies `0x130` native preview bytes and stages the selected `HeroPaintScheme`.")
        .epic("Hero Editor & Wargear")
        .feature("Detached AI Companion Draft State Machine")
        .story("Stage-1 Level & Paint Preview Edits")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    const LssSessionStateV1 state = MakeDraftTestSession(12u);
    lss::ui::EditorDraftOwner owner(MakePorts());

    allure::step("Begin stage-1 draft for Farseer", [&]() {
        SeedValidFarseerProfile(12u, true);
        lss::test::CheckTrue("Begin succeeds", owner.Begin(0u, 0u, &state));
    });

    allure::step("Update level to 18 in stage 1 and verify invalid stage/level rejections", [&]() {
        const bool setValid = owner.SetLevel(1u, 0u, 18u);
        const bool setStage2 = owner.SetLevel(2u, 0u, 19u);
        const bool setOverMax = owner.SetLevel(1u, 0u, 25u);
        lss::test::AttachJson("Draft after stage-1 level edits", FormatDraftStateJson(owner.Current()));

        allure::step("Verify level edit outcomes", [&]() {
            lss::test::CheckTrue("SetLevel succeeds in stage 1 for level 18", setValid);
            lss::test::CheckEq("Draft level is updated to 18", owner.Current().level, 18u);
            lss::test::CheckFalse("SetLevel refuses non-stage-1 argument (stage = 2)", setStage2);
            lss::test::CheckFalse("SetLevel refuses out-of-range level 25 (> 20)", setOverMax);
        });
    });

    allure::step("Capture native paint preview with Authored Red Guard scheme", [&]() {
        unsigned char paintBytes[0x130] = {};
        paintBytes[0] = 0xAAu;
        const lss::HeroPaintScheme selected = {lss::HeroPaintKind::Authored, "Red Guard"};
        owner.CaptureNativePaint(0u, 4u, 3u, 11u, paintBytes, true, selected);
        lss::test::AttachJson("Draft after CaptureNativePaint", FormatDraftStateJson(owner.Current()));

        allure::step("Verify paint preview bytes, ordinal, and explicit callback count", [&]() {
            lss::test::CheckEq("Explicit paint callback invoked once", explicitPaintCalls, 1u);
            lss::test::CheckEq("Draft paintOrdinal is 3", owner.Current().paintOrdinal, 3u);
            lss::test::CheckEq("Captured paintPreview[0] equals 0xAA",
                               static_cast<unsigned>(owner.Current().paintPreview[0]), 0xAAu);
            lss::test::CheckTrue("Draft paintScheme matches Authored Red Guard",
                                 lss::SameHeroPaintScheme(owner.Current().paintScheme, selected));
        });
    });
}

TEST_F(EditorDraftTestSuite, HeroSwitchingPreservesStagedEditsAndRejectsInvalidProfiles) {
    allure::test()
        .name("Switching heroes preserves in-session staged edits and isolates unreadable profiles")
        .description(
            "While the custom companion editor remains open, switching from Farseer to an unstored "
            "Mekboy loads default AI settings (level 20, empty gear/paint). Returning to Farseer "
            "restores the player's uncommitted edits, while attempting to switch to an invalid "
            "profile leaves the active hero and revision untouched.\n\n"
            "**Technical terms:**\n\n"
            "1. `SelectHero` — caches current hero edits in `stagedProfile*` arrays and loads target hero data.\n"
            "2. `kSessionRandomLevelDefault` — default AI level (`20`) assigned to unstored heroes.\n"
            "3. `AI_HERO_PROFILE_INVALID` — reader status rejecting corrupted or unreadable stored hero data.")
        .epic("Hero Editor & Wargear")
        .feature("Detached AI Companion Draft State Machine")
        .story("Per-Hero Staged Profile Cache")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    const LssSessionStateV1 state = MakeDraftTestSession(12u);
    lss::ui::EditorDraftOwner owner(MakePorts());
    const lss::HeroPaintScheme selected = {lss::HeroPaintKind::Authored, "Red Guard"};

    allure::step("Begin Farseer draft and stage level 18 + Authored Red Guard paint", [&]() {
        SeedValidFarseerProfile(12u, true);
        lss::test::CheckTrue("Begin succeeds", owner.Begin(0u, 0u, &state));
        lss::test::CheckTrue("SetLevel to 18 succeeds", owner.SetLevel(1u, 0u, 18u));
        unsigned char paintBytes[0x130] = {};
        paintBytes[0] = 0xAAu;
        owner.CaptureNativePaint(0u, 4u, 3u, 11u, paintBytes, true, selected);
    });

    allure::step("Switch to unstored Mekboy (hero 1, AI_HERO_PROFILE_ABSENT)", [&]() {
        stubResult[0][1] = lss::ui::AI_HERO_PROFILE_ABSENT;
        const bool switched = owner.SelectHero(0u, 1u, &state);
        lss::test::AttachJson("Draft after switching to unstored Mekboy", FormatDraftStateJson(owner.Current()));

        allure::step("Verify unstored hero defaults are loaded", [&]() {
            lss::test::CheckTrue("SelectHero to hero 1 succeeds", switched);
            lss::test::CheckEq("Active heroIndex is 1", owner.Current().heroIndex, 1u);
            lss::test::CheckEq("Level defaults to kSessionRandomLevelDefault (20)",
                               owner.Current().level, lss::ui::kSessionRandomLevelDefault);
            lss::test::CheckFalse("Unstored hero has no gear (hasGear = false)", owner.Current().hasGear);
            lss::test::CheckFalse("Unstored hero has no paint (hasPaint = false)", owner.Current().hasPaint);
            lss::test::CheckTrue("Unstored hero paintScheme key is empty", owner.Current().paintScheme.key[0] == '\0');
        });
    });

    allure::step("Switch back to Farseer (hero 0) and verify staged edits survive", [&]() {
        const bool switchedBack = owner.SelectHero(0u, 0u, &state);
        lss::test::AttachJson("Draft after switching back to Farseer", FormatDraftStateJson(owner.Current()));

        allure::step("Verify staged level and paint edits are restored", [&]() {
            lss::test::CheckTrue("SelectHero back to hero 0 succeeds", switchedBack);
            lss::test::CheckEq("Active heroIndex is 0", owner.Current().heroIndex, 0u);
            lss::test::CheckEq("Staged level 18 is restored", owner.Current().level, 18u);
            lss::test::CheckEq("Staged paintOrdinal 3 is restored", owner.Current().paintOrdinal, 3u);
            lss::test::CheckTrue("Staged Authored Red Guard paintScheme is restored",
                                 lss::SameHeroPaintScheme(owner.Current().paintScheme, selected));
        });
    });

    allure::step("Reject switch to hero 2 when stored profile is AI_HERO_PROFILE_INVALID", [&]() {
        stubResult[0][2] = lss::ui::AI_HERO_PROFILE_INVALID;
        const unsigned revBefore = owner.Revision();
        const bool switchedInvalid = owner.SelectHero(0u, 2u, &state);
        lss::test::AttachJson("Draft preserved after invalid target switch", FormatDraftStateJson(owner.Current()));

        allure::step("Verify active hero and revision remain unchanged", [&]() {
            lss::test::CheckFalse("SelectHero rejects invalid stored profile", switchedInvalid);
            lss::test::CheckEq("Active heroIndex stays 0", owner.Current().heroIndex, 0u);
            lss::test::CheckEq("Revision remains unchanged", owner.Revision(), revBefore);
        });
    });
}

TEST_F(EditorDraftTestSuite, StageTwoGearClicksAndNativeRecordRollbacks) {
    allure::test()
        .name("Stage-2 gear edits and native record staging support clean rollback")
        .description(
            "Advancing from hero selection (stage 1) to wargear selection (stage 2) allows equipping "
            "items by ordinal, staging explicit native cell mappings, and rolling back to a prior "
            "draft snapshot if native confirmation fails.\n\n"
            "**Technical terms:**\n\n"
            "1. `EnterGear` — transitions draft from stage 1 to stage 2 and refuses duplicate entry.\n"
            "2. `ApplyGearClick` — equips or toggles an item ordinal and clears unproved `hasGearCells`.\n"
            "3. `StageNativeCurrentRecord` / `RollbackNativeCurrentRecord` — commits or reverts explicit `(gear, cells)` snapshots.")
        .epic("Hero Editor & Wargear")
        .feature("Detached AI Companion Draft State Machine")
        .story("Stage-2 Gear Selection & Native Record Rollback")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    const LssSessionStateV1 state = MakeDraftTestSession(5u);
    lss::ui::EditorDraftOwner owner(MakePorts());

    allure::step("Begin level-5 Farseer draft and enter stage-2 gear screen", [&]() {
        SeedValidFarseerProfile(5u, false);
        lss::test::CheckTrue("Begin succeeds", owner.Begin(0u, 0u, &state));
        lss::test::CheckTrue("EnterGear transitions to stage 2", owner.EnterGear(2u, 0u));
        lss::test::CheckEq("Draft stage is 2", owner.Current().stage, 2u);
        lss::test::CheckFalse("EnterGear refuses duplicate call when already in stage 2", owner.EnterGear(2u, 0u));
        lss::test::AttachJson("Draft at stage-2 entry", FormatDraftStateJson(owner.Current()));
    });

    const lss::ui::DetachedAiCustomDraft beforeClick = owner.Current();

    allure::step("Equip Farseer accessory ordinal 3 via legacy ApplyGearClick", [&]() {
        const bool clicked = owner.ApplyGearClick(0u, 3u, false);
        lss::test::AttachJson("Draft after ApplyGearClick(0, 3)", FormatDraftStateJson(owner.Current()));

        allure::step("Verify accessory equipped and legacy cell proof cleared", [&]() {
            lss::test::CheckTrue("ApplyGearClick equips valid accessory", clicked);
            lss::test::CheckEq("Draft gearCount increases to 3", owner.Current().gearCount, 3u);
            lss::test::CheckFalse("Legacy click clears hasGearCells proof", owner.Current().hasGearCells);
        });
    });

    allure::step("Stage native gear + cell record and then roll back to pre-click snapshot", [&]() {
        const unsigned stagedGear[7] = {0u, 1u, 3u};
        const unsigned stagedCells[7] = {3u, 5u, 0u};
        owner.StageNativeCurrentRecord(beforeClick, stagedGear, 3u, stagedCells);
        lss::test::AttachJson("Draft after StageNativeCurrentRecord", FormatDraftStateJson(owner.Current()));

        allure::step("Verify explicit cells are stored before rollback", [&]() {
            lss::test::CheckTrue("hasGearCells is true after staging native record", owner.Current().hasGearCells);
            lss::test::CheckEq("Staged cell[2] is 0", owner.Current().gearCells[2], 0u);
        });

        owner.RollbackNativeCurrentRecord(beforeClick);
        lss::test::AttachJson("Draft after RollbackNativeCurrentRecord", FormatDraftStateJson(owner.Current()));

        allure::step("Verify RollbackNativeCurrentRecord restores prior gearCount", [&]() {
            lss::test::CheckEq("gearCount restored to pre-click count (2)",
                               owner.Current().gearCount, beforeClick.gearCount);
        });
    });
}

TEST_F(EditorDraftTestSuite, NormalizationBackAndNativeGuardClearTransitions) {
    allure::test()
        .name("Normalization adoption, back navigation, and native guard clear transition draft cleanly")
        .description(
            "Navigating back from the wargear screen returns the draft to stage 1. Adopting "
            "downlevel-normalized gear records explicit cell mappings with rollback support if "
            "owner proof fails, and clearing after a native guard invalidates the entire draft.\n\n"
            "**Technical terms:**\n\n"
            "1. `ReturnToHeroAfterNativeBack` — transitions `stage` back to `1`.\n"
            "2. `AdoptNormalizedGear` / `RollbackNormalizationAfterOwnerProof` — publishes or reverts normalized `(gear, cells)`.\n"
            "3. `ClearAfterNativeGuard` — zeros draft state and resets `heroIndex`/`sourceHeroIndex` to sentinel `9`.")
        .epic("Hero Editor & Wargear")
        .feature("Detached AI Companion Draft State Machine")
        .story("Normalization Adoption, Back Navigation & Guard Reset")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    const LssSessionStateV1 state = MakeDraftTestSession(5u);
    lss::ui::EditorDraftOwner owner(MakePorts());

    allure::step("Open draft, enter gear screen, and navigate back to hero selection (stage 1)", [&]() {
        SeedValidFarseerProfile(5u, false);
        lss::test::CheckTrue("Begin succeeds", owner.Begin(0u, 0u, &state));
        lss::test::CheckTrue("EnterGear succeeds", owner.EnterGear(2u, 0u));
        owner.ReturnToHeroAfterNativeBack();
        lss::test::AttachJson("Draft after ReturnToHeroAfterNativeBack", FormatDraftStateJson(owner.Current()));
        lss::test::CheckEq("Stage returns to 1 after native Back", owner.Current().stage, 1u);
    });

    allure::step("Adopt normalized gear and roll back after owner proof check", [&]() {
        const lss::ui::DetachedAiCustomDraft beforeNorm = owner.Current();
        const unsigned normGear[7] = {0u, 1u};
        const unsigned normCells[7] = {3u, 5u};
        owner.AdoptNormalizedGear(beforeNorm, normGear, 2u, normCells);
        lss::test::AttachJson("Draft after AdoptNormalizedGear", FormatDraftStateJson(owner.Current()));

        allure::step("Verify normalized gear and explicit cells are adopted", [&]() {
            lss::test::CheckEq("Normalized gearCount is 2", owner.Current().gearCount, 2u);
            lss::test::CheckTrue("Normalized draft sets hasGearCells = true", owner.Current().hasGearCells);
        });

        owner.RollbackNormalizationAfterOwnerProof(beforeNorm);
        lss::test::AttachJson("Draft after RollbackNormalizationAfterOwnerProof", FormatDraftStateJson(owner.Current()));

        allure::step("Verify pre-normalization draft is restored", [&]() {
            lss::test::CheckEq("gearCount matches pre-normalization count",
                               owner.Current().gearCount, beforeNorm.gearCount);
        });
    });

    allure::step("Clear draft after native guard and verify sentinel reset", [&]() {
        owner.ClearAfterNativeGuard();
        lss::test::AttachJson("Draft after ClearAfterNativeGuard", FormatDraftStateJson(owner.Current()));

        allure::step("Verify cleared draft state and session mismatch", [&]() {
            lss::test::CheckFalse("Cleared draft is inactive (active = false)", owner.Current().active);
            lss::test::CheckEq("Cleared heroIndex resets to sentinel 9", owner.Current().heroIndex, 9u);
            lss::test::CheckEq("Cleared sourceHeroIndex resets to sentinel 9", owner.Current().sourceHeroIndex, 9u);
            lss::test::CheckFalse("Cleared draft no longer matches session state",
                                  lss::ui::DetachedAiDraftMatches(&owner.Current(), &state));
        });
    });
}

} // namespace
