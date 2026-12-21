#include "tests/support/allure_test_helpers.h"
#include "tests/support/settings_test_helpers.h"
#include "src/core/session/profiles/companion_settings_projection.h"
#include "src/core/session/profiles/companion_level_settings.h"

#include <cstdio>
#include <cstring>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct Fake {
    char events[64];
    unsigned length;
    bool defaultAvailable;
    bool identityAvailable;
    bool argumentsOk;
    unsigned captureSlot;
    unsigned captureHero;
    unsigned captureCell;
};

void Event(Fake& f, char c) {
    if (f.length + 1u < sizeof(f.events)) {
        f.events[f.length++] = c;
        f.events[f.length] = '\0';
    } else {
        f.argumentsOk = false;
    }
}

void Retire(void* p) {
    Event(*static_cast<Fake*>(p), 'R');
}

LssSlotKindV1 Kind(void* p, const char* text) {
    Event(*static_cast<Fake*>(p), 'K');
    if (!text) {
        return LSS_SLOT_UNKNOWN;
    }
    if (!std::strcmp(text, "custom")) {
        return LSS_SLOT_AI_CUSTOM;
    }
    if (!std::strcmp(text, "random")) {
        return LSS_SLOT_AI_RANDOM;
    }
    if (!std::strcmp(text, "empty")) {
        return LSS_SLOT_EMPTY;
    }
    if (!std::strcmp(text, "open")) {
        return LSS_SLOT_OPEN;
    }
    return LSS_SLOT_UNKNOWN;
}

bool Default(void* p, unsigned slot, bool first, LssSessionSlotV1* tuple) {
    Fake& f = *static_cast<Fake*>(p);
    Event(f, first ? 'D' : 'd');
    Event(f, 'r');
    f.argumentsOk = f.argumentsOk && slot == 0u && tuple && tuple->level == 15u;
    if (!f.defaultAvailable || !tuple) {
        return false;
    }
    std::strcpy(tuple->hero, "native");
    tuple->fields |= LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR;
    tuple->gear_count = 1u;
    tuple->gear[0] = 77u;
    Event(f, 'c');
    return true;
}

bool Identity(void* p, unsigned slot, LssSessionSlotV1* tuple) {
    Fake& f = *static_cast<Fake*>(p);
    Event(f, 'I');
    Event(f, 'r');
    f.argumentsOk = f.argumentsOk && slot == 0u && tuple;
    if (!f.identityAvailable) {
        return false;
    }
    std::strcpy(tuple->hero, "fresh");
    tuple->fields |= LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_LEVEL;
    return true;
}

void CopyHero(void* p, char* out, const char* value, unsigned size) {
    Event(*static_cast<Fake*>(p), 'H');
    std::strncpy(out, value, size - 1u);
    out[size - 1u] = '\0';
}

void Capture(void* p, unsigned slot, unsigned hero, LssSessionSlotV1* tuple, const unsigned* cells) {
    Fake& f = *static_cast<Fake*>(p);
    Event(f, 'C');
    f.captureSlot = slot;
    f.captureHero = hero;
    f.captureCell = cells[0];
    f.argumentsOk = f.argumentsOk && tuple && tuple->gear_count == 2u && tuple->gear[0] == 11u;
}

lss::ui::CompanionSettingsProjectionPorts Ports(Fake& f) {
    const lss::ui::CompanionSettingsProjectionPorts p = {
        &f, Retire, Kind, Default, Identity, CopyHero, Capture
    };
    return p;
}

void Reset(Fake& f) {
    std::memset(&f, 0, sizeof(f));
    f.argumentsOk = true;
}

void ValidProfile(lss::LastStandSettings& settings, lss::LastStandSettingsOrigins& origins) {
    lss::CompanionSettings& c = settings.companions[0];
    lss::CompanionSettingsOrigins& o = origins.companions[0];
    c.level = 15u;
    c.has_hero = true;
    c.hero = 2u;
    o.active_level = lss::CONFIG_ORIGIN_VALID;
    o.hero_identity = lss::CONFIG_ORIGIN_VALID;
    o.selected_gear = lss::CONFIG_ORIGIN_VALID;
    c.selected_gear.present = true;
    c.selected_gear.validation = lss::CONFIG_VALID;
    c.selected_gear.count = 2u;
    c.selected_gear.ordinal[0] = 11u;
    c.selected_gear.ordinal[1] = 12u;

    lss::HeroLoadout& h = c.hero_loadouts[2];
    h.has_loadout = true;
    h.level = 15u;
    h.gear = c.selected_gear;
    h.gear.has_cells = true;
    h.gear.cells[0] = 6u;
    h.gear.cells[1] = 3u;
    h.paint.present = true;
    h.paint.validation = lss::CONFIG_VALID;
    h.paint.race = 4u;
    h.paint.ordinal = 5u;
    h.paint.definition = 6u;
    h.paint.scheme = { lss::HeroPaintKind::Stock, "SM_Bloodravens" };
    o.hero_profiles[2].loadout = lss::CONFIG_ORIGIN_VALID;
    o.hero_profiles[2].paint = lss::CONFIG_ORIGIN_VALID;
}

struct LevelFake {
    lss::LastStandSettings settings;
    lss::LastStandSettingsOrigins origins;
    unsigned revision;
    unsigned copies;
    unsigned commits;
    unsigned gearChecks;
    unsigned minimumLevel;
    unsigned failCopyAt;
    unsigned corruptAfterCommit;
    bool failCommit;
    bool mutateHostOnFailure;
    bool corruptHostReadback;
};

bool LevelCopy(void* context, lss::LastStandSettings* value, unsigned* revision,
               lss::LastStandSettingsOrigins* origins) {
    LevelFake& f = *static_cast<LevelFake*>(context);
    if (++f.copies == f.failCopyAt) {
        return false;
    }
    *value = f.settings;
    *revision = f.revision;
    *origins = f.origins;
    if (f.corruptAfterCommit && f.commits >= f.corruptAfterCommit) {
        value->companions[1].level = 4u;
    }
    if (f.corruptHostReadback && f.commits) {
        value->host_profiles.ai[lss::HERO_CAPTAIN].level = 4u;
    }
    return true;
}

bool LevelCommit(void* context, const lss::LastStandSettings& candidate, unsigned revision,
                 const char** why) {
    LevelFake& f = *static_cast<LevelFake*>(context);
    if (f.failCommit || revision != f.revision) {
        if (f.mutateHostOnFailure) {
            f.settings.host_profiles.ai[lss::HERO_CAPTAIN].level = 4u;
        }
        if (why) {
            *why = "conflict";
        }
        return false;
    }
    ++f.commits;
    ++f.revision;
    f.settings = candidate;
    for (unsigned s = 0u; s < lss::kCompanionCount; ++s) {
        f.origins.companions[s].active_level = lss::CONFIG_ORIGIN_VALID;
    }
    return true;
}

bool LevelGear(void* context, unsigned hero, unsigned level, const lss::HeroGear& gear,
               const char** why) {
    LevelFake& f = *static_cast<LevelFake*>(context);
    ++f.gearChecks;
    if (hero != 2u || !gear.present || level < f.minimumLevel) {
        if (why) {
            *why = "gear_level_locked";
        }
        return false;
    }
    return true;
}

lss::ui::CompanionLevelSettingsPorts LevelPorts(LevelFake& f) {
    const lss::ui::CompanionLevelSettingsPorts p = { &f, LevelCopy, LevelCommit, LevelGear, nullptr };
    return p;
}

std::string LevelFakeJson(const LevelFake& f, unsigned restoreLevel, const char* why) {
    std::ostringstream oss;
    oss << "{"
        << "\"restore_level\":" << restoreLevel << ","
        << "\"why\":\"" << lss::test::JsonEscape(why ? why : "") << "\","
        << "\"commits\":" << f.commits << ","
        << "\"copies\":" << f.copies << ","
        << "\"gear_checks\":" << f.gearChecks << ","
        << "\"slot0_level\":" << f.settings.companions[0].level << ","
        << "\"slot0_hero2_level\":" << f.settings.companions[0].hero_loadouts[2].level << ","
        << "\"slot1_level\":" << f.settings.companions[1].level
        << "}";
    return oss.str();
}

std::string SessionProjectionJson(const Fake& f, bool projected, const LssSessionStateV1& session) {
    std::ostringstream oss;
    oss << "{"
        << "\"projected\":" << (projected ? "true" : "false") << ","
        << "\"events\":\"" << lss::test::JsonEscape(f.events) << "\","
        << "\"arguments_ok\":" << (f.argumentsOk ? "true" : "false") << ","
        << "\"capture_slot\":" << f.captureSlot << ","
        << "\"capture_hero\":" << f.captureHero << ","
        << "\"capture_cell\":" << f.captureCell << ","
        << "\"slot0_hero\":\"" << lss::test::JsonEscape(session.slots[0].hero) << "\","
        << "\"slot0_level\":" << session.slots[0].level << ","
        << "\"slot0_fields\":" << session.slots[0].fields << ","
        << "\"slot0_gear0\":" << session.slots[0].gear[0] << ","
        << "\"slot0_gear1\":" << session.slots[0].gear[1] << ","
        << "\"validity\":" << session.validity
        << "}";
    return oss.str();
}

LevelFake SeedBaselineLevelFake() {
    LevelFake f = {};
    f.origins = lss::test::AbsentSettingsOrigins();
    ValidProfile(f.settings, f.origins);
    f.settings.companions[0].hero_loadouts[4].has_loadout = true;
    f.settings.companions[0].hero_loadouts[4].level = 8u;
    f.settings.companions[0].hero_loadouts[4].gear.present = true;
    f.settings.companions[0].hero_loadouts[4].gear.count = 1u;
    f.settings.companions[0].hero_loadouts[4].gear.ordinal[0] = 42u;
    f.settings.companions[1].level = 18u;
    return f;
}

TEST(CompanionSettingsProjectionTest, LevelChangePreservesGearPaintOtherHeroesAndSibling) {
    allure::test()
        .name("Companion level transaction updates active level atomically while preserving gear, paint, and siblings")
        .description(
            "Changing a custom AI companion's level in the lobby dropdown must update both the companion's active level and its active hero's loadout level without disturbing gear, slot cells, chapter paint, other heroes, or the sibling companion.\n\n"
            "This test verifies that:\n\n"
            "1. changing slot 0 from level 15 to level 1 atomically preserves selected gear, hero gear/cells/paint, hero 4, and companion 1;\n"
            "2. changing slot 0 to level 20 commits cleanly through the same transaction;\n"
            "3. Start acceptance validates the exact slot and verified level;\n"
            "4. lobby level observation stays suspended whenever an editor or draft is active.\n\n"
            "**Technical terms:**\n\n"
            "1. `ChangeCustomCompanionLevel` — atomic read-validate-commit-readback transaction for companion level edits.\n"
            "2. `CustomCompanionLevelAccepted` — Start-gate predicate verifying slot level and origin agreement.\n"
            "3. `CanObserveCompanionLobbyLevels` — guard suspending lobby level polling during active edits.")
        .epic("Lobby & Session Rules")
        .feature("Companion Settings Projection & Normalization")
        .story("Custom Companion Level Transactions & Guards")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("blocker")
        .tag("cpp");

    LevelFake f = SeedBaselineLevelFake();
    const lss::LastStandSettings original = f.settings;
    unsigned restore = 0u;
    const char* why = nullptr;

    allure::step("Downlevel custom companion slot 0 from 15 to 1", [&]() {
        const bool ok = lss::ui::ChangeCustomCompanionLevel(0u, 1u, true, LevelPorts(f), &restore, &why);
        lss::test::AttachJson("State after downlevel to 1", LevelFakeJson(f, restore, why));
        allure::step("Verify atomic level update and preservation of gear, paint, other heroes, and sibling", [&]() {
            lss::test::CheckTrue("ChangeCustomCompanionLevel(1) succeeds", ok);
            lss::test::CheckEq("Restore level equals 1", restore, 1u);
            lss::test::CheckEq("Commits count is 1", f.commits, 1u);
            lss::test::CheckEq("Gear checks count is 2", f.gearChecks, 2u);
            lss::test::CheckEq("Companion 0 level is 1", f.settings.companions[0].level, 1u);
            lss::test::CheckEq("Active hero 2 loadout level is 1", f.settings.companions[0].hero_loadouts[2].level, 1u);
            lss::test::CheckTrue("Selected gear preserved",
                lss::test::SameHeroGear(f.settings.companions[0].selected_gear,
                                        original.companions[0].selected_gear));
            lss::test::CheckTrue("Hero 2 gear and cells preserved",
                lss::test::SameHeroGear(f.settings.companions[0].hero_loadouts[2].gear,
                                        original.companions[0].hero_loadouts[2].gear));
            lss::test::CheckTrue("Hero 2 paint preserved",
                lss::test::SameHeroPaint(f.settings.companions[0].hero_loadouts[2].paint,
                                         original.companions[0].hero_loadouts[2].paint));
            lss::test::CheckTrue("Other hero 4 loadout preserved",
                lss::test::SameHeroLoadout(f.settings.companions[0].hero_loadouts[4],
                                           original.companions[0].hero_loadouts[4]));
            lss::test::CheckTrue("Sibling companion 1 preserved",
                lss::test::SameCompanionSettings(f.settings.companions[1], original.companions[1]));
        });
    });

    allure::step("Uplevel custom companion slot 0 to level 20 and verify Start/observation gates", [&]() {
        const bool ok = lss::ui::ChangeCustomCompanionLevel(0u, 20u, true, LevelPorts(f), &restore, &why);
        lss::test::AttachJson("State after uplevel to 20", LevelFakeJson(f, restore, why));
        lss::test::CheckTrue("ChangeCustomCompanionLevel(20) succeeds", ok);
        lss::test::CheckEq("Restore level equals 20", restore, 20u);
        lss::test::CheckEq("Companion 0 level is 20", f.settings.companions[0].level, 20u);
        lss::test::CheckEq("Hero 2 loadout level is 20", f.settings.companions[0].hero_loadouts[2].level, 20u);
        lss::test::CheckTrue("Start accepts verified slot 0 level 20",
            lss::ui::CustomCompanionLevelAccepted(f.settings, f.origins, 0u, 20u));
        lss::test::CheckFalse("Start rejects mismatched level 19",
            lss::ui::CustomCompanionLevelAccepted(f.settings, f.origins, 0u, 19u));
        lss::test::CheckFalse("Start rejects out-of-range slot 2",
            lss::ui::CustomCompanionLevelAccepted(f.settings, f.origins, 2u, 20u));
        lss::test::CheckTrue("Observation allowed when no editor or draft is active",
            lss::ui::CanObserveCompanionLobbyLevels(false, false, false));
        lss::test::CheckFalse("Observation suspended when hero editor active",
            lss::ui::CanObserveCompanionLobbyLevels(true, false, false));
        lss::test::CheckFalse("Observation suspended when gear editor active",
            lss::ui::CanObserveCompanionLobbyLevels(false, true, false));
        lss::test::CheckFalse("Observation suspended when draft active",
            lss::ui::CanObserveCompanionLobbyLevels(false, false, true));
    });
}

enum class LevelRefusalKind {
    LevelZeroOutOfRange,
    LevelTwentyOneOutOfRange,
    LockedGearBelowMinimum,
    PendingActiveProfilePaint,
    InvalidActiveLevelOrigin,
    WritesDisabled,
    CommitConflict,
    ReadbackCopyFailure,
    PostCommitMismatchedReadback,
};

struct LevelRefusalCase {
    const char* caseId;
    const char* label;
    LevelRefusalKind kind;
    unsigned targetLevel;
    unsigned expectedRestore;
    bool expectSettingsUnchanged;
    bool checkStartRefused;
};

[[maybe_unused]] void PrintTo(const LevelRefusalCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

class CompanionLevelRefusalTest : public ::testing::TestWithParam<LevelRefusalCase> {};

TEST_P(CompanionLevelRefusalTest, RejectsInvalidOrUnverifiedLevelChange) {
    const LevelRefusalCase& tc = GetParam();
    allure::test()
        .name(std::string("Companion level transaction refuses invalid/unverified change: ") + tc.label)
        .description(
            "Invalid level bounds, level-locked gear, unverified configuration origins, disabled writes, commit conflicts, and readback mismatches must all be rejected cleanly while restoring either the verified prior level or 0 when integrity cannot be proven.\n\n"
            "This test verifies that:\n\n"
            "1. ChangeCustomCompanionLevel returns false for the injected refusal condition;\n"
            "2. restoreLevel matches either the verified prior level (20) or 0 for unverified state;\n"
            "3. stored settings remain unchanged when no commit occurs.\n\n"
            "**Technical terms:**\n\n"
            "1. `restoreLevel` — rollback level returned to the lobby UI on transaction refusal (0 when unverified).\n"
            "2. `corruptAfterCommit` — simulated post-commit readback mismatch.")
        .epic("Lobby & Session Rules")
        .feature("Companion Settings Projection & Normalization")
        .story("Custom Companion Level Transactions & Guards")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp")
        .hiddenParameter("value", tc.caseId)
        .parameter("fault", tc.label)
        .parameter("requested_level", std::to_string(tc.targetLevel));

    LevelFake f = SeedBaselineLevelFake();
    unsigned restore = 0u;
    const char* why = nullptr;
    ASSERT_TRUE(lss::ui::ChangeCustomCompanionLevel(0u, 20u, true, LevelPorts(f), &restore, &why));
    const lss::LastStandSettings accepted = f.settings;
    const unsigned initialCommits = f.commits;
    bool enabled = true;

    allure::step("Configure refusal condition", [&]() {
        switch (tc.kind) {
        case LevelRefusalKind::LevelZeroOutOfRange:
        case LevelRefusalKind::LevelTwentyOneOutOfRange:
            break;
        case LevelRefusalKind::LockedGearBelowMinimum:
            f.minimumLevel = 11u;
            break;
        case LevelRefusalKind::PendingActiveProfilePaint:
            f.origins.companions[0].hero_profiles[2].paint = lss::CONFIG_ORIGIN_PENDING;
            break;
        case LevelRefusalKind::InvalidActiveLevelOrigin:
            f.origins.companions[0].active_level = lss::CONFIG_ORIGIN_INVALID;
            break;
        case LevelRefusalKind::WritesDisabled:
            enabled = false;
            break;
        case LevelRefusalKind::CommitConflict:
            f.failCommit = true;
            break;
        case LevelRefusalKind::ReadbackCopyFailure:
            f.failCommit = true;
            f.failCopyAt = f.copies + 2u;
            break;
        case LevelRefusalKind::PostCommitMismatchedReadback:
            f.corruptAfterCommit = f.commits + 1u;
            break;
        }
    });

    allure::step("Execute ChangeCustomCompanionLevel and verify refusal & restoreLevel", [&]() {
        const bool ok = lss::ui::ChangeCustomCompanionLevel(
            0u, tc.targetLevel, enabled, LevelPorts(f), &restore, &why);
        lss::test::AttachJson("Level refusal outcome", LevelFakeJson(f, restore, why));

        lss::test::CheckFalse("ChangeCustomCompanionLevel returns false", ok);
        lss::test::CheckEq("restoreLevel matches expectation", restore, tc.expectedRestore);
        if (tc.kind != LevelRefusalKind::PostCommitMismatchedReadback) {
            lss::test::CheckEq("Commit count unchanged", f.commits, initialCommits);
        }
        if (tc.expectSettingsUnchanged) {
            lss::test::CheckTrue("Settings remained byte-identical",
                std::memcmp(&f.settings, &accepted, sizeof(accepted)) == 0);
        }
        if (tc.checkStartRefused) {
            lss::test::CheckFalse("Start rejects unproved active level",
                lss::ui::CustomCompanionLevelAccepted(f.settings, f.origins, 0u, 20u));
        }
    });
}

const std::vector<LevelRefusalCase>& LevelRefusalCases() {
    static const std::vector<LevelRefusalCase> kCases = {
        { "level_zero", "Level 0 out of range", LevelRefusalKind::LevelZeroOutOfRange, 0u, 20u, true, false },
        { "level_21", "Level 21 out of range", LevelRefusalKind::LevelTwentyOneOutOfRange, 21u, 20u, true, false },
        { "locked_gear", "Level-locked gear rejects downlevel to 10", LevelRefusalKind::LockedGearBelowMinimum, 10u, 20u, true, false },
        { "pending_paint", "Pending active profile paint origin", LevelRefusalKind::PendingActiveProfilePaint, 12u, 20u, true, false },
        { "invalid_active_level", "Invalid active level origin refuses restore and Start", LevelRefusalKind::InvalidActiveLevelOrigin, 12u, 0u, true, true },
        { "writes_disabled", "Disabled writes restore prior level", LevelRefusalKind::WritesDisabled, 12u, 20u, true, false },
        { "commit_conflict", "Commit revision conflict verifies and restores prior level", LevelRefusalKind::CommitConflict, 12u, 20u, true, false },
        { "readback_copy_failure", "Unverified readback copy failure cannot authorize restore", LevelRefusalKind::ReadbackCopyFailure, 12u, 0u, true, false },
        { "post_commit_mismatch", "Post-commit readback mismatch clears restore level", LevelRefusalKind::PostCommitMismatchedReadback, 12u, 0u, false, false },
    };
    return kCases;
}

INSTANTIATE_TEST_SUITE_P(
    CompanionLevelRefusals,
    CompanionLevelRefusalTest,
    ::testing::ValuesIn(LevelRefusalCases()),
    ::testing::PrintToStringParamName());

TEST(CompanionSettingsProjectionTest, FreshSlotAndProfileOnlyGearLevelTransactions) {
    allure::test()
        .name("Fresh slot persists explicit level without inventing hero, and profile-only gear validates without inventing selected gear")
        .description(
            "Adjusting the level of a fresh custom companion slot must persist only the level without fabricating hero identity or gear; similarly, a slot with per-hero gear but absent selected gear must validate cleanly without creating redundant selected_gear.\n\n"
            "This test verifies that:\n\n"
            "1. changing a fresh slot 1 to level 3 commits level 3 with zero gear checks and leaves hero/gear absent;\n"
            "2. changing a profile-only slot 0 to level 18 validates via 1 gear check without synthesizing `selected_gear`.\n\n"
            "**Technical terms:**\n\n"
            "1. `selected_gear` — top-level slot gear group distinct from per-hero `hero_loadouts[i].gear`.")
        .epic("Lobby & Session Rules")
        .feature("Companion Settings Projection & Normalization")
        .story("Custom Companion Level Transactions & Guards")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("normal")
        .tag("cpp");

    unsigned restore = 0u;
    const char* why = nullptr;

    allure::step("Persist explicit level 3 on fresh companion slot 1 without fabricating hero or gear", [&]() {
        LevelFake fresh = {};
        fresh.origins = lss::test::AbsentSettingsOrigins();
        fresh.settings.companions[1].level = 20u;
        fresh.settings.companions[0].level = 7u;

        const bool ok = lss::ui::ChangeCustomCompanionLevel(1u, 3u, true, LevelPorts(fresh), &restore, &why);
        lss::test::AttachJson("Fresh slot level transaction", LevelFakeJson(fresh, restore, why));

        lss::test::CheckTrue("ChangeCustomCompanionLevel succeeds", ok);
        lss::test::CheckEq("restoreLevel equals 3", restore, 3u);
        lss::test::CheckEq("Slot 1 level updated to 3", fresh.settings.companions[1].level, 3u);
        lss::test::CheckFalse("Slot 1 has_hero stays false", fresh.settings.companions[1].has_hero);
        lss::test::CheckFalse("Slot 1 selected_gear stays absent", fresh.settings.companions[1].selected_gear.present);
        lss::test::CheckFalse("Slot 1 hero_loadouts[0] stays absent", fresh.settings.companions[1].hero_loadouts[0].has_loadout);
        lss::test::CheckEq("Sibling slot 0 level remains 7", fresh.settings.companions[0].level, 7u);
        lss::test::CheckEq("Zero gear checks needed on fresh slot", fresh.gearChecks, 0u);
    });

    allure::step("Validate level 18 on profile-only slot 0 without inventing selected_gear", [&]() {
        LevelFake profileOnly = {};
        profileOnly.origins = lss::test::AbsentSettingsOrigins();
        ValidProfile(profileOnly.settings, profileOnly.origins);
        profileOnly.settings.companions[0].selected_gear = lss::HeroGear();
        profileOnly.origins.companions[0].selected_gear = lss::CONFIG_ORIGIN_ABSENT;

        const bool ok = lss::ui::ChangeCustomCompanionLevel(0u, 18u, true, LevelPorts(profileOnly), &restore, &why);
        lss::test::AttachJson("Profile-only slot level transaction", LevelFakeJson(profileOnly, restore, why));

        lss::test::CheckTrue("ChangeCustomCompanionLevel succeeds", ok);
        lss::test::CheckEq("Single gear check ran on per-hero loadout", profileOnly.gearChecks, 1u);
        lss::test::CheckEq("Slot 0 level updated to 18", profileOnly.settings.companions[0].level, 18u);
        lss::test::CheckEq("Hero 2 loadout level updated to 18", profileOnly.settings.companions[0].hero_loadouts[2].level, 18u);
        lss::test::CheckFalse("selected_gear remains absent", profileOnly.settings.companions[0].selected_gear.present);
    });
}

TEST(CompanionSettingsProjectionTest, CompanionLevelCommitDetectsHostProfileTampering) {
    allure::test()
        .name("Companion level commit detects unexpected host profile mutations on failure and readback")
        .description(
            "A companion level transaction must never silently corrupt host hero profiles; if either a failed commit or post-commit readback reveals an altered host profile, the transaction must fail with restoreLevel = 0.\n\n"
            "This test verifies that:\n\n"
            "1. a failed commit that mutates `host_profiles.ai[CAPTAIN]` returns false and `restoreLevel = 0`;\n"
            "2. a post-commit readback showing an altered `host_profiles.ai[CAPTAIN]` returns false and `restoreLevel = 0`.\n\n"
            "**Technical terms:**\n\n"
            "1. `host_profiles.ai` — persistent AI-mode host hero loadouts verified as invariants during companion commits.")
        .epic("Lobby & Session Rules")
        .feature("Companion Settings Projection & Normalization")
        .story("Custom Companion Level Transactions & Guards")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("blocker")
        .tag("cpp");

    unsigned restore = 99u;
    const char* why = nullptr;

    allure::step("Detect host profile mutation during failed companion commit", [&]() {
        LevelFake failedHost = {};
        failedHost.origins = lss::test::AbsentSettingsOrigins();
        ValidProfile(failedHost.settings, failedHost.origins);
        failedHost.settings.host_profiles.ai[lss::HERO_CAPTAIN].has_loadout = true;
        failedHost.settings.host_profiles.ai[lss::HERO_CAPTAIN].level = 9u;
        failedHost.settings.host_profiles.ai[lss::HERO_CAPTAIN].gear =
            failedHost.settings.companions[0].hero_loadouts[lss::HERO_CAPTAIN].gear;
        failedHost.origins.host_profiles.ai[lss::HERO_CAPTAIN] = lss::CONFIG_ORIGIN_VALID;
        failedHost.failCommit = true;
        failedHost.mutateHostOnFailure = true;

        const bool ok = lss::ui::ChangeCustomCompanionLevel(0u, 18u, true, LevelPorts(failedHost), &restore, &why);
        lss::test::AttachJson("Failed commit host tampering outcome", LevelFakeJson(failedHost, restore, why));
        lss::test::CheckFalse("Transaction fails", ok);
        lss::test::CheckEq("restoreLevel cleared to 0", restore, 0u);
    });

    allure::step("Detect mismatched host profile during post-commit readback", [&]() {
        LevelFake readbackHost = {};
        readbackHost.origins = lss::test::AbsentSettingsOrigins();
        ValidProfile(readbackHost.settings, readbackHost.origins);
        readbackHost.settings.host_profiles.ai[lss::HERO_CAPTAIN].has_loadout = true;
        readbackHost.settings.host_profiles.ai[lss::HERO_CAPTAIN].level = 9u;
        readbackHost.settings.host_profiles.ai[lss::HERO_CAPTAIN].gear =
            readbackHost.settings.companions[0].hero_loadouts[lss::HERO_CAPTAIN].gear;
        readbackHost.origins.host_profiles.ai[lss::HERO_CAPTAIN] = lss::CONFIG_ORIGIN_VALID;
        readbackHost.corruptHostReadback = true;

        restore = 99u;
        const bool ok = lss::ui::ChangeCustomCompanionLevel(0u, 18u, true, LevelPorts(readbackHost), &restore, &why);
        lss::test::AttachJson("Readback host tampering outcome", LevelFakeJson(readbackHost, restore, why));
        lss::test::CheckFalse("Transaction fails", ok);
        lss::test::CheckEq("restoreLevel cleared to 0", restore, 0u);
    });
}

TEST(CompanionSettingsProjectionTest, DetectsWhollyAbsentCompanionOrigins) {
    allure::test()
        .name("CompanionProfileWhollyAbsent detects any present or invalid field across origins")
        .description(
            "Before treating an AI companion slot as completely fresh, the projection layer checks that no hero identity, selected gear, per-hero loadout, or per-hero paint origin is present or invalid.\n\n"
            "This test verifies that:\n\n"
            "1. all-absent origins report `CompanionProfileWhollyAbsent == true`;\n"
            "2. setting an unrelated hero's paint origin to INVALID makes it false;\n"
            "3. setting `selected_gear` origin to VALID makes it false.\n\n"
            "**Technical terms:**\n\n"
            "1. `CompanionProfileWhollyAbsent` — predicate checking whether all custom origins for a companion slot are `CONFIG_ORIGIN_ABSENT`.")
        .epic("Lobby & Session Rules")
        .feature("Companion Settings Projection & Normalization")
        .story("Companion Profile Absence & Stored Profile Projection")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("normal")
        .tag("cpp");

    lss::LastStandSettingsOrigins origins = lss::test::AbsentSettingsOrigins();
    allure::step("Verify all-absent, partial-paint, and selected-gear origin checks", [&]() {
        const bool allAbsent = lss::ui::CompanionProfileWhollyAbsent(origins.companions[0]);
        origins.companions[0].hero_profiles[7].paint = lss::CONFIG_ORIGIN_INVALID;
        const bool withInvalidPaint = lss::ui::CompanionProfileWhollyAbsent(origins.companions[0]);
        origins.companions[0].hero_profiles[7].paint = lss::CONFIG_ORIGIN_ABSENT;
        origins.companions[0].selected_gear = lss::CONFIG_ORIGIN_VALID;
        const bool withSelectedGear = lss::ui::CompanionProfileWhollyAbsent(origins.companions[0]);

        std::ostringstream oss;
        oss << "{\"all_absent\":" << (allAbsent ? "true" : "false")
            << ",\"with_invalid_paint\":" << (withInvalidPaint ? "true" : "false")
            << ",\"with_selected_gear\":" << (withSelectedGear ? "true" : "false") << "}";
        lss::test::AttachJson("CompanionProfileWhollyAbsent results", oss.str());

        lss::test::CheckTrue("All-absent origins return true", allAbsent);
        lss::test::CheckFalse("Other hero invalid paint prevents whole absence", withInvalidPaint);
        lss::test::CheckFalse("Valid selected gear prevents whole absence", withSelectedGear);
    });
}

TEST(CompanionSettingsProjectionTest, ProjectsStoredCompanionHeroProfileWithOriginAgreement) {
    allure::test()
        .name("Stored companion hero profile projection enforces origin agreement and preserves output on failure")
        .description(
            "When reading a saved custom hero profile for the lobby or editor, the projection must agree on loadout and paint origins, preserve output memory untouched on absent or invalid entries, and project gear, cells, and paint accurately on valid entries.\n\n"
            "This test verifies that:\n\n"
            "1. an absent profile returns `AI_HERO_PROFILE_ABSENT` and leaves output bytes untouched;\n"
            "2. valid paint without a loadout returns `AI_HERO_PROFILE_INVALID` and leaves output bytes untouched;\n"
            "3. a valid profile projects level, gear, physical cells, and paint scheme;\n"
            "4. mismatched paint origin vs value, valid loadout without paint, and pending loadout origin behave strictly.\n\n"
            "**Technical terms:**\n\n"
            "1. `ProjectStoredCompanionHeroProfile` — value/origin validator projecting `StoredAiHeroProfile`.\n"
            "2. `AI_HERO_PROFILE_ABSENT` / `AI_HERO_PROFILE_INVALID` / `AI_HERO_PROFILE_VALID` — tri-state projection result.")
        .epic("Lobby & Session Rules")
        .feature("Companion Settings Projection & Normalization")
        .story("Companion Profile Absence & Stored Profile Projection")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    lss::LastStandSettings settings = {};
    lss::LastStandSettingsOrigins origins = lss::test::AbsentSettingsOrigins();
    lss::ui::StoredAiHeroProfile out;
    unsigned char expectedBytes[sizeof(out)];
    unsigned char actualBytes[sizeof(out)];
    std::memset(expectedBytes, 0xa5, sizeof(expectedBytes));
    std::memcpy(&out, expectedBytes, sizeof(out));

    allure::step("Verify absent and paint-without-loadout cases leave sentinel buffer untouched", [&]() {
        const auto absentResult = lss::ui::ProjectStoredCompanionHeroProfile(settings, origins, 0u, 2u, &out);
        std::memcpy(actualBytes, &out, sizeof(out));
        lss::test::CheckEq("Absent profile returns AI_HERO_PROFILE_ABSENT",
            static_cast<unsigned>(absentResult), static_cast<unsigned>(lss::ui::AI_HERO_PROFILE_ABSENT));
        lss::test::CheckTrue("Absent profile leaves output buffer untouched",
            std::memcmp(actualBytes, expectedBytes, sizeof(expectedBytes)) == 0);

        origins.companions[0].hero_profiles[2].paint = lss::CONFIG_ORIGIN_VALID;
        const auto invalidResult = lss::ui::ProjectStoredCompanionHeroProfile(settings, origins, 0u, 2u, &out);
        std::memcpy(actualBytes, &out, sizeof(out));
        lss::test::CheckEq("Paint without loadout returns AI_HERO_PROFILE_INVALID",
            static_cast<unsigned>(invalidResult), static_cast<unsigned>(lss::ui::AI_HERO_PROFILE_INVALID));
        lss::test::CheckTrue("Invalid profile leaves output buffer untouched",
            std::memcmp(actualBytes, expectedBytes, sizeof(expectedBytes)) == 0);
    });

    allure::step("Verify valid profile projection and origin-vs-value agreement checks", [&]() {
        origins = lss::test::AbsentSettingsOrigins();
        ValidProfile(settings, origins);
        const auto validResult = lss::ui::ProjectStoredCompanionHeroProfile(settings, origins, 0u, 2u, &out);
        lss::test::CheckEq("Valid profile returns AI_HERO_PROFILE_VALID",
            static_cast<unsigned>(validResult), static_cast<unsigned>(lss::ui::AI_HERO_PROFILE_VALID));
        lss::test::CheckEq("Projected level is 15", out.level, 15u);
        lss::test::CheckEq("Projected gear count is 2", out.gearCount, 2u);
        lss::test::CheckEq("Projected gear[1] is 12", out.gear[1], 12u);
        lss::test::CheckTrue("Projected hasGearCells is true", out.hasGearCells);
        lss::test::CheckEq("Projected cell[0] is 6", out.gearCells[0], 6u);
        lss::test::CheckTrue("Projected hasPaint is true", out.hasPaint);
        lss::test::CheckEq("Projected paintRace is 4", out.paintRace, 4u);
        lss::test::CheckEq("Projected paintDefinition is 6", out.paintDefinition, 6u);
        lss::test::CheckTrue("Projected paintScheme matches settings",
            lss::SameHeroPaintScheme(out.paintScheme, settings.companions[0].hero_loadouts[2].paint.scheme));

        origins.companions[0].hero_profiles[2].paint = lss::CONFIG_ORIGIN_ABSENT;
        const auto mismatchPaint = lss::ui::ProjectStoredCompanionHeroProfile(settings, origins, 0u, 2u, &out);
        lss::test::CheckEq("Absent paint origin with present paint returns INVALID",
            static_cast<unsigned>(mismatchPaint), static_cast<unsigned>(lss::ui::AI_HERO_PROFILE_INVALID));

        settings.companions[0].hero_loadouts[2].paint.present = false;
        const auto noPaintValid = lss::ui::ProjectStoredCompanionHeroProfile(settings, origins, 0u, 2u, &out);
        lss::test::CheckEq("Valid loadout with absent paint returns VALID",
            static_cast<unsigned>(noPaintValid), static_cast<unsigned>(lss::ui::AI_HERO_PROFILE_VALID));
        lss::test::CheckFalse("hasPaint is false when paint absent", out.hasPaint);

        origins.companions[0].hero_profiles[2].loadout = lss::CONFIG_ORIGIN_PENDING;
        const auto pendingLoadout = lss::ui::ProjectStoredCompanionHeroProfile(settings, origins, 0u, 2u, &out);
        lss::test::AttachJson("Last stored profile check",
            std::string("{\"pending_loadout_result\":") +
            std::to_string(static_cast<unsigned>(pendingLoadout)) + "}");
        lss::test::CheckEq("Pending loadout returns INVALID even when paint absent",
            static_cast<unsigned>(pendingLoadout), static_cast<unsigned>(lss::ui::AI_HERO_PROFILE_INVALID));
    });
}

TEST(CompanionSettingsProjectionTest, ProjectsStoredProfileAndHandlesGearAndOriginRefusals) {
    allure::test()
        .name("Session projection captures physical cells on agreed gear and enforces origin/agreement guards")
        .description(
            "When projecting stored companion settings into the live lobby session state, agreed gear captures physical slot cells while any gear disagreement, invalid/pending origin, or out-of-range explicit level must refuse at the right pipeline stage.\n\n"
            "This test verifies that:\n\n"
            "1. agreed `selected_gear` and per-hero gear capture physical cells (`RKHCK`) and mark `LSS_SNAPSHOT_CUSTOM_COMPLETE`;\n"
            "2. disagreeing gear, invalid `selected_gear` origin, and pending per-hero paint refuse before cell capture (`RKHK`);\n"
            "3. absent `selected_gear` falls back cleanly to per-hero gear (`RKHCK`);\n"
            "4. invalid `active_level` origin refuses before identity (`RKK`), while `explicitLevels = true` bypasses origin only and still checks range 1..20.\n\n"
            "**Technical terms:**\n\n"
            "1. `ProjectCompanionSettingsToSession` — pipeline projecting INI companion settings into `LssSessionStateV1`.\n"
            "2. `RKHCK` — port event sequence (Retire cells, Kind, CopyHero, Capture cells, second Kind).")
        .epic("Lobby & Session Rules")
        .feature("Companion Settings Projection & Normalization")
        .story("Session Projection & Native Fallback Routing")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    lss::LastStandSettings settings = {};
    lss::LastStandSettingsOrigins origins = lss::test::AbsentSettingsOrigins();
    ValidProfile(settings, origins);

    Fake f = {};
    const char* kinds[2] = { "custom", "empty" };
    LssSessionStateV1 session = {};
    session.validity = LSS_SNAPSHOT_SELECTION_VALID;

    allure::step("Project agreed selected and per-hero gear to capture physical cells", [&]() {
        Reset(f);
        const bool ok = lss::ui::ProjectCompanionSettingsToSession(kinds, &session, settings, origins, Ports(f));
        lss::test::AttachJson("Agreed gear session projection", SessionProjectionJson(f, ok, session));
        lss::test::CheckTrue("Projection succeeds", ok);
        lss::test::CheckEq("Port trace is RKHCK", std::string(f.events), std::string("RKHCK"));
        lss::test::CheckTrue("Port arguments matched", f.argumentsOk);
        lss::test::CheckEq("Captured slot is 0", f.captureSlot, 0u);
        lss::test::CheckEq("Captured hero is 2", f.captureHero, 2u);
        lss::test::CheckEq("Captured cell is 6", f.captureCell, 6u);
        lss::test::CheckEq("Session slot 0 gear[1] is 12", session.slots[0].gear[1], 12u);
        lss::test::CheckTrue("Custom complete validity flag set",
            (session.validity & LSS_SNAPSHOT_CUSTOM_COMPLETE) != 0u);
    });

    allure::step("Verify refusals for disagreeing gear, invalid selected_gear origin, and pending paint", [&]() {
        settings.companions[0].selected_gear.ordinal[1] = 99u;
        Reset(f);
        const bool disagreeOk = lss::ui::ProjectCompanionSettingsToSession(kinds, &session, settings, origins, Ports(f));
        lss::test::CheckFalse("Disagreeing gear refuses", disagreeOk);
        lss::test::CheckEq("Disagreeing gear trace is RKHK", std::string(f.events), std::string("RKHK"));
        lss::test::CheckFalse("Slot gear field cleared on refusal",
            (session.slots[0].fields & LSS_SLOT_HAS_GEAR) != 0u);

        settings.companions[0].selected_gear.ordinal[1] = 12u;
        origins.companions[0].selected_gear = lss::CONFIG_ORIGIN_INVALID;
        Reset(f);
        const bool invalidGearOriginOk = lss::ui::ProjectCompanionSettingsToSession(kinds, &session, settings, origins, Ports(f));
        lss::test::CheckFalse("Invalid selected_gear origin refuses", invalidGearOriginOk);
        lss::test::CheckEq("Invalid selected_gear trace is RKHK", std::string(f.events), std::string("RKHK"));

        origins.companions[0].selected_gear = lss::CONFIG_ORIGIN_VALID;
        origins.companions[0].hero_profiles[2].paint = lss::CONFIG_ORIGIN_PENDING;
        Reset(f);
        const bool pendingPaintOk = lss::ui::ProjectCompanionSettingsToSession(kinds, &session, settings, origins, Ports(f));
        lss::test::CheckFalse("Pending paint refuses before capture", pendingPaintOk);
        lss::test::CheckEq("Pending paint trace is RKHK", std::string(f.events), std::string("RKHK"));
    });

    allure::step("Verify absent selected_gear fallback and active_level / explicitLevels rules", [&]() {
        origins.companions[0].hero_profiles[2].paint = lss::CONFIG_ORIGIN_VALID;
        settings.companions[0].selected_gear.present = false;
        origins.companions[0].selected_gear = lss::CONFIG_ORIGIN_ABSENT;
        Reset(f);
        const bool fallbackOk = lss::ui::ProjectCompanionSettingsToSession(kinds, &session, settings, origins, Ports(f));
        lss::test::CheckTrue("Per-hero gear supplies absent selected group", fallbackOk);
        lss::test::CheckEq("Fallback trace is RKHCK", std::string(f.events), std::string("RKHCK"));

        settings.companions[0].selected_gear.present = true;
        origins.companions[0].selected_gear = lss::CONFIG_ORIGIN_VALID;
        origins.companions[0].active_level = lss::CONFIG_ORIGIN_INVALID;
        Reset(f);
        const bool invalidLevelOriginOk = lss::ui::ProjectCompanionSettingsToSession(kinds, &session, settings, origins, Ports(f));
        lss::test::CheckFalse("Invalid active level refuses before identity", invalidLevelOriginOk);
        lss::test::CheckEq("Invalid active level trace is RKK", std::string(f.events), std::string("RKK"));

        Reset(f);
        const bool explicitOk = lss::ui::ProjectCompanionSettingsToSession(kinds, &session, settings, origins, Ports(f), true);
        lss::test::CheckTrue("Explicit Start level bypasses origin check", explicitOk);
        lss::test::CheckEq("Explicit level trace is RKHCK", std::string(f.events), std::string("RKHCK"));
        lss::test::CheckEq("Session slot 0 level is 15", session.slots[0].level, 15u);

        settings.companions[0].level = 21u;
        Reset(f);
        const bool explicitOutOfRangeOk = lss::ui::ProjectCompanionSettingsToSession(kinds, &session, settings, origins, Ports(f), true);
        lss::test::AttachJson("Explicit out-of-range refusal", SessionProjectionJson(f, explicitOutOfRangeOk, session));
        lss::test::CheckFalse("Explicit level still enforces 1..20 range", explicitOutOfRangeOk);
        lss::test::CheckEq("Out-of-range trace is RKK", std::string(f.events), std::string("RKK"));
    });
}

TEST(CompanionSettingsProjectionTest, RoutesFreshNativeDefaultIdentityFallbackAndNullGuards) {
    allure::test()
        .name("Session projection routes fresh native defaults, identity-only fallback, and defensive null guards")
        .description(
            "When stored companion gear is absent, session projection must prefer native defaults before falling back to identity-only tuples, honor saved identity when requesting defaults, and retire physical cells cleanly before any argument-level refusal.\n\n"
            "This test verifies that:\n\n"
            "1. a fresh companion uses `effectiveDefault` first (`RKDrcK`, gear 77);\n"
            "2. when `effectiveDefault` fails, `freshIdentityOnly` populates hero `fresh` and level 15 while staying incomplete (`RKDrIrK`);\n"
            "3. a saved identity with absent gear requests native default (`RKdrcK`);\n"
            "4. an unknown first kind stops before slot 2 (`RK`), and null `session` or `kinds` retire cells (`R`) before refusing.\n\n"
            "**Technical terms:**\n\n"
            "1. `effectiveDefault` / `freshIdentityOnly` — native fallback port callbacks on `CompanionSettingsProjectionPorts`.\n"
            "2. `retireCells` — port invoked unconditionally at entry to release stale physical gear cell state.")
        .epic("Lobby & Session Rules")
        .feature("Companion Settings Projection & Normalization")
        .story("Session Projection & Native Fallback Routing")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    lss::LastStandSettings settings = {};
    lss::LastStandSettingsOrigins origins = lss::test::AbsentSettingsOrigins();
    settings.companions[0].level = 15u;

    Fake f = {};
    const char* kinds[2] = { "custom", "empty" };
    LssSessionStateV1 session = {};
    session.validity = LSS_SNAPSHOT_SELECTION_VALID;

    allure::step("Verify fresh native default precedes identity-only fallback", [&]() {
        Reset(f);
        f.defaultAvailable = true;
        const bool ok = lss::ui::ProjectCompanionSettingsToSession(kinds, &session, settings, origins, Ports(f));
        lss::test::AttachJson("Fresh native default session state", SessionProjectionJson(f, ok, session));
        lss::test::CheckTrue("Fresh native default projection succeeds", ok);
        lss::test::CheckEq("Port trace is RKDrcK", std::string(f.events), std::string("RKDrcK"));
        lss::test::CheckTrue("Port arguments matched", f.argumentsOk);
        lss::test::CheckEq("Default gear[0] is 77", session.slots[0].gear[0], 77u);
    });

    allure::step("Verify identity-only fallback when native default is unavailable", [&]() {
        Reset(f);
        f.identityAvailable = true;
        const bool ok = lss::ui::ProjectCompanionSettingsToSession(kinds, &session, settings, origins, Ports(f));
        lss::test::AttachJson("Identity-only fallback session state", SessionProjectionJson(f, ok, session));
        lss::test::CheckFalse("Identity-only fallback remains incomplete (false)", ok);
        lss::test::CheckEq("Port trace is RKDrIrK", std::string(f.events), std::string("RKDrIrK"));
        lss::test::CheckTrue("Port arguments matched", f.argumentsOk);
        lss::test::CheckEq("Fallback hero token is fresh", std::string(session.slots[0].hero), std::string("fresh"));
        lss::test::CheckEq("Selected level 15 retained", session.slots[0].level, 15u);
        lss::test::CheckFalse("Slot remains without LSS_SLOT_HAS_GEAR",
            (session.slots[0].fields & LSS_SLOT_HAS_GEAR) != 0u);
    });

    allure::step("Verify saved identity requests native default when gear is absent", [&]() {
        origins.companions[0].hero_identity = lss::CONFIG_ORIGIN_VALID;
        settings.companions[0].has_hero = true;
        settings.companions[0].hero = 2u;
        Reset(f);
        f.defaultAvailable = true;
        const bool ok = lss::ui::ProjectCompanionSettingsToSession(kinds, &session, settings, origins, Ports(f));
        lss::test::CheckTrue("Saved identity native default succeeds", ok);
        lss::test::CheckEq("Port trace is RKdrcK", std::string(f.events), std::string("RKdrcK"));
        lss::test::CheckTrue("Port arguments matched", f.argumentsOk);
    });

    allure::step("Verify unknown kind early stop and cell retirement before null pointer refusals", [&]() {
        const char* invalid[2] = { "bad", "custom" };
        Reset(f);
        const bool unknownOk = lss::ui::ProjectCompanionSettingsToSession(invalid, &session, settings, origins, Ports(f));
        lss::test::CheckFalse("Unknown first kind refuses", unknownOk);
        lss::test::CheckEq("Unknown kind stops after first Kind lookup (RK)", std::string(f.events), std::string("RK"));

        Reset(f);
        const bool nullSessionOk = lss::ui::ProjectCompanionSettingsToSession(kinds, nullptr, settings, origins, Ports(f));
        lss::test::CheckFalse("Null session pointer refuses", nullSessionOk);
        lss::test::CheckEq("Cell retirement precedes null-session refusal (R)", std::string(f.events), std::string("R"));

        Reset(f);
        const bool nullKindsOk = lss::ui::ProjectCompanionSettingsToSession(nullptr, &session, settings, origins, Ports(f));
        lss::test::CheckFalse("Null kinds pointer refuses", nullKindsOk);
        lss::test::CheckEq("Cell retirement precedes null-kinds refusal (R)", std::string(f.events), std::string("R"));
    });
}

}  // namespace
