#include "tests/support/allure_test_helpers.h"
#include "tests/support/settings_test_helpers.h"
#include "src/core/editor/companion_ready_settings.h"

#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>

namespace {

struct FakePorts {
    lss::LastStandSettings stored;
    lss::LastStandSettingsOrigins origins;
    lss::LastStandSettings attempted;
    unsigned revision;
    unsigned expectedRevision;
    char events[32];
    unsigned eventCount;
    bool argumentsOk;
    bool paintAllowed;
    bool commitAllowed;
    bool nativeScenario;
};

void Event(FakePorts& fake, char event) {
    if (fake.eventCount + 1u < sizeof(fake.events)) {
        fake.events[fake.eventCount++] = event;
        fake.events[fake.eventCount] = '\0';
    } else {
        fake.argumentsOk = false;
    }
}

bool Copy(void* context, lss::LastStandSettings* settings, unsigned* revision,
          lss::LastStandSettingsOrigins* origins) {
    FakePorts& fake = *static_cast<FakePorts*>(context);
    Event(fake, 'C');
    *settings = fake.stored;
    *revision = fake.revision;
    *origins = fake.origins;
    return true;
}

bool Commit(void* context, const lss::LastStandSettings& candidate, unsigned revision,
            const char** why) {
    FakePorts& fake = *static_cast<FakePorts*>(context);
    Event(fake, 'K');
    fake.expectedRevision = revision;
    fake.attempted = candidate;
    if (!fake.commitAllowed) {
        if (why) {
            *why = "configuration_conflict";
        }
        return false;
    }
    fake.stored = candidate;
    return true;
}

int HeroIndex(void* context, const char* token) {
    FakePorts& fake = *static_cast<FakePorts*>(context);
    Event(fake, 'H');
    fake.argumentsOk = fake.argumentsOk && token &&
        std::strcmp(token, fake.nativeScenario ? "farseer" : "source") == 0;
    return 0;
}

bool Gear(void* context, unsigned hero, unsigned level, const unsigned* gear,
          unsigned count, const char** why, const unsigned* cells) {
    FakePorts& fake = *static_cast<FakePorts*>(context);
    if (fake.nativeScenario) {
        const bool source = hero == 0u;
        const bool target = hero == 2u;
        Event(fake, source ? 'S' : (target ? 'D' : '?'));
        fake.argumentsOk = fake.argumentsOk && gear && level == 20u && count == 3u &&
            ((source && gear[0] == 0u && gear[1] == 1u && gear[2] == 2u && !cells) ||
             (target && gear[0] == 63u && gear[1] == 69u && gear[2] == 64u && cells &&
              cells[0] == 3u && cells[1] == 5u && cells[2] == 6u));
        if (why) {
            *why = "valid";
        }
        return source || target;
    }
    if (hero == 0u) {
        Event(fake, 'S');
        fake.argumentsOk = fake.argumentsOk && level == 12u && count == 2u &&
                           gear[0] == 10u && gear[1] == 11u && !cells;
    } else if (hero == 2u) {
        Event(fake, 'D');
        fake.argumentsOk = fake.argumentsOk && level == 19u && count == 2u &&
                           gear[0] == 20u && gear[1] == 21u && cells &&
                           cells[0] == 3u && cells[1] == 5u;
    } else if (hero == 1u) {
        Event(fake, 'T');
        fake.argumentsOk = fake.argumentsOk && level == 17u && count == 1u &&
                           gear[0] == 30u && cells && cells[0] == 6u;
    } else {
        Event(fake, '?');
        fake.argumentsOk = false;
    }
    return true;
}

#if defined(LSS_READY_OLD_POLICY_COMPARE)
bool Paint(void* context, unsigned hero, const unsigned& race, const unsigned& ordinal,
           const unsigned& definition) {
#else
bool Paint(void* context, unsigned hero, const lss::HeroPaint& paint) {
    const unsigned race = paint.race;
    const unsigned ordinal = paint.ordinal;
    const unsigned definition = paint.definition;
#endif
    FakePorts& fake = *static_cast<FakePorts*>(context);
    Event(fake, 'P');
    if (fake.nativeScenario) {
        fake.argumentsOk = fake.argumentsOk && hero == 0u && race == 7u &&
                           ordinal == 4u && definition == 11u;
    } else {
        fake.argumentsOk = fake.argumentsOk && hero == 1u && race == 4u &&
                           ordinal == 5u && definition == 6u;
    }
    return fake.paintAllowed;
}

#if !defined(LSS_READY_OLD_POLICY_COMPARE)
bool ProfileWhollyAbsent(void* context, const lss::CompanionSettingsOrigins& origin) {
    FakePorts& fake = *static_cast<FakePorts*>(context);
    Event(fake, 'A');
    fake.argumentsOk = fake.argumentsOk &&
        origin.hero_identity == lss::CONFIG_ORIGIN_ABSENT &&
        origin.selected_gear == lss::CONFIG_ORIGIN_ABSENT &&
        origin.hero_profiles[0].loadout == lss::CONFIG_ORIGIN_ABSENT &&
        origin.hero_profiles[0].paint == lss::CONFIG_ORIGIN_ABSENT;
    return true;
}
#endif

lss::ui::CompanionReadySettingsPorts Ports(FakePorts& fake) {
#if defined(LSS_READY_OLD_POLICY_COMPARE)
    const lss::ui::CompanionReadySettingsPorts ports = { &fake, Copy, Commit, HeroIndex, Gear, Paint };
#else
    const lss::ui::CompanionReadySettingsPorts ports = {
        &fake, Copy, Commit, HeroIndex, Gear, Paint, ProfileWhollyAbsent
    };
#endif
    return ports;
}

void ResetCalls(FakePorts& fake) {
    fake.events[0] = '\0';
    fake.eventCount = 0u;
    fake.argumentsOk = true;
    fake.expectedRevision = 0u;
}

void SeedStoredEditScenario(FakePorts& fake, LssSessionStateV1& current,
                            lss::ui::DetachedAiCustomDraft& draft) {
    fake = FakePorts();
    current = LssSessionStateV1();
    draft = lss::ui::DetachedAiCustomDraft();
    fake.revision = 37u;
    fake.paintAllowed = true;
    fake.commitAllowed = true;
    fake.argumentsOk = true;
    lss::test::SetAllCompanionOriginsAbsent(&fake.origins);
    fake.stored.game_mode = LSS_MODE_AI;
    fake.stored.diagnostics.logs = true;

    lss::CompanionSettings& selected = fake.stored.companions[0];
    selected.kind = LSS_SLOT_AI_CUSTOM;
    selected.hero = 0u;
    selected.has_hero = true;
    selected.level = 12u;

    lss::HeroLoadout& active = selected.hero_loadouts[2];
    active.has_loadout = true;
    active.gear.present = true;
    active.gear.has_cells = true;
    active.gear.cells[0] = 7u;
    active.paint.present = true;
    active.paint.race = 8u;
    active.paint.ordinal = 9u;
    active.paint.definition = 10u;
    fake.origins.companions[0].hero_profiles[2].loadout = lss::CONFIG_ORIGIN_VALID;
    fake.origins.companions[0].hero_profiles[2].paint = lss::CONFIG_ORIGIN_VALID;

    lss::HeroLoadout& unchanged = selected.hero_loadouts[3];
    unchanged.has_loadout = true;
    unchanged.level = 14u;
    unchanged.gear.present = true;
    unchanged.gear.count = 1u;
    unchanged.gear.ordinal[0] = 40u;
    unchanged.gear.has_cells = true;
    unchanged.gear.cells[0] = 2u;
    unchanged.paint.present = true;
    unchanged.paint.race = 11u;
    unchanged.paint.ordinal = 12u;
    unchanged.paint.definition = 13u;
    fake.origins.companions[0].hero_profiles[3].loadout = lss::CONFIG_ORIGIN_VALID;
    fake.origins.companions[0].hero_profiles[3].paint = lss::CONFIG_ORIGIN_VALID;

    selected.hero_loadouts[4].level = 18u;
    fake.stored.companions[1].kind = LSS_SLOT_AI_RANDOM;
    fake.stored.companions[1].level = 16u;

    current.generation = 11u;
    current.slots[0].fields = LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_GEAR;
    current.slots[0].level = 12u;
    current.slots[0].gear_count = 2u;
    std::strcpy(current.slots[0].hero, "source");
    current.slots[0].gear[0] = 10u;
    current.slots[0].gear[1] = 11u;

    draft.active = true;
    draft.slot = 0u;
    draft.generation = current.generation;
    draft.revision = 1u;
    draft.sourceLevel = 12u;
    draft.heroIndex = 2u;
    draft.level = 19u;
    draft.hasGear = true;
    draft.gearCount = 2u;
    draft.gear[0] = 20u;
    draft.gear[1] = 21u;
    draft.hasGearCells = true;
    draft.gearCells[0] = 3u;
    draft.gearCells[1] = 5u;

    draft.stagedProfileValid[1] = true;
    draft.stagedProfileHasGear[1] = true;
    draft.stagedProfileLevel[1] = 17u;
    draft.stagedProfileGearCount[1] = 1u;
    draft.stagedProfileGear[1][0] = 30u;
    draft.stagedProfileHasGearCells[1] = true;
    draft.stagedProfileGearCells[1][0] = 6u;
    draft.stagedProfileHasPaint[1] = true;
    draft.stagedProfilePaintRace[1] = 4u;
    draft.stagedProfilePaintOrdinal[1] = 5u;
    draft.stagedProfilePaintDefinition[1] = 6u;

    draft.stagedProfileValid[3] = true;
    draft.stagedProfileHasGear[3] = true;
    draft.stagedProfileLevel[3] = 14u;
    draft.stagedProfileGearCount[3] = 1u;
    draft.stagedProfileGear[3][0] = 40u;
    draft.stagedProfileHasGearCells[3] = true;
    draft.stagedProfileGearCells[3][0] = 2u;
    draft.stagedProfileHasPaint[3] = true;
    draft.stagedProfilePaintRace[3] = 11u;
    draft.stagedProfilePaintOrdinal[3] = 12u;
    draft.stagedProfilePaintDefinition[3] = 13u;
}

void SeedFreshNativeCase(FakePorts& fake, LssSessionStateV1& current,
                         lss::ui::DetachedAiCustomDraft& draft) {
    fake = FakePorts();
    current = LssSessionStateV1();
    draft = lss::ui::DetachedAiCustomDraft();
    fake.nativeScenario = true;
    fake.revision = 37u;
    fake.paintAllowed = true;
    fake.commitAllowed = true;
    fake.argumentsOk = true;
    lss::test::SetAllCompanionOriginsAbsent(&fake.origins);
    fake.origins.companions[1].active_level = lss::CONFIG_ORIGIN_VALID;
    fake.stored.game_mode = LSS_MODE_AI;
    fake.stored.companions[0].kind = LSS_SLOT_AI_RANDOM;
    fake.stored.companions[0].level = 17u;
    fake.stored.companions[1].kind = LSS_SLOT_AI_RANDOM;
    fake.stored.companions[1].level = 20u;

    current.generation = 11u;
    LssSessionSlotV1& source = current.slots[1];
    source.kind = LSS_SLOT_AI_CUSTOM;
    source.fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_GEAR;
    source.level = 20u;
    source.gear_count = 3u;
    std::strcpy(source.hero, "farseer");
    source.gear[0] = 0u;
    source.gear[1] = 1u;
    source.gear[2] = 2u;

    draft.active = true;
    draft.slot = 1u;
    draft.stage = 2u;
    draft.generation = 11u;
    draft.revision = 6u;
    draft.heroIndex = 2u;
    draft.sourceHeroIndex = 0u;
    draft.sourceLevel = 20u;
    draft.level = 20u;
    draft.hasGear = true;
    draft.gearCount = 3u;
    draft.gear[0] = 63u;
    draft.gear[1] = 69u;
    draft.gear[2] = 64u;
    draft.hasGearCells = true;
    draft.gearCells[0] = 3u;
    draft.gearCells[1] = 5u;
    draft.gearCells[2] = 6u;
    draft.stagedProfileValid[0] = true;
    draft.stagedProfileLevel[0] = 20u;
}

bool TargetCommitted(const lss::CompanionSettings& result) {
    const lss::HeroLoadout& target = result.hero_loadouts[2];
    return result.has_hero && result.hero == 2u && result.level == 20u &&
        result.selected_gear.present && result.selected_gear.count == 3u &&
        result.selected_gear.ordinal[0] == 63u && result.selected_gear.ordinal[1] == 69u &&
        result.selected_gear.ordinal[2] == 64u && target.has_loadout && target.level == 20u &&
        target.gear.present && target.gear.count == 3u && target.gear.has_cells &&
        target.gear.ordinal[0] == 63u && target.gear.ordinal[1] == 69u && target.gear.ordinal[2] == 64u &&
        target.gear.cells[0] == 3u && target.gear.cells[1] == 5u && target.gear.cells[2] == 6u;
}

bool SourceBacked(const lss::HeroLoadout& source) {
    return source.has_loadout && source.level == 20u && source.gear.present &&
        source.gear.count == 3u && source.gear.ordinal[0] == 0u &&
        source.gear.ordinal[1] == 1u && source.gear.ordinal[2] == 2u && !source.gear.has_cells;
}

bool SameDetachedDraft(const lss::ui::DetachedAiCustomDraft& a, const lss::ui::DetachedAiCustomDraft& b) {
    if (a.active != b.active || a.slot != b.slot || a.stage != b.stage ||
        a.generation != b.generation || a.heroIndex != b.heroIndex ||
        a.sourceHeroIndex != b.sourceHeroIndex || a.sourceLevel != b.sourceLevel ||
        a.level != b.level || a.hasGear != b.hasGear || a.gearCount != b.gearCount ||
        a.hasPaint != b.hasPaint || a.paintRace != b.paintRace ||
        a.paintOrdinal != b.paintOrdinal || a.paintDefinition != b.paintDefinition ||
        std::memcmp(a.paintPreview, b.paintPreview, sizeof(a.paintPreview)) != 0 ||
        a.revision != b.revision || a.hasGearCells != b.hasGearCells ||
        a.paintScheme.kind != b.paintScheme.kind ||
        std::memcmp(a.paintScheme.key, b.paintScheme.key, sizeof(a.paintScheme.key)) != 0) {
        return false;
    }
    for (unsigned g = 0u; g < 7u; ++g) {
        if (a.gear[g] != b.gear[g] || a.gearCells[g] != b.gearCells[g]) {
            return false;
        }
    }
    for (unsigned h = 0u; h < lss::kHeroCount; ++h) {
        if (a.stagedProfileValid[h] != b.stagedProfileValid[h] ||
            a.stagedProfileHasGear[h] != b.stagedProfileHasGear[h] ||
            a.stagedProfileLevel[h] != b.stagedProfileLevel[h] ||
            a.stagedProfileGearCount[h] != b.stagedProfileGearCount[h] ||
            a.stagedProfileHasPaint[h] != b.stagedProfileHasPaint[h] ||
            a.stagedProfilePaintRace[h] != b.stagedProfilePaintRace[h] ||
            a.stagedProfilePaintOrdinal[h] != b.stagedProfilePaintOrdinal[h] ||
            a.stagedProfilePaintDefinition[h] != b.stagedProfilePaintDefinition[h] ||
            a.stagedProfileHasGearCells[h] != b.stagedProfileHasGearCells[h] ||
            a.stagedProfilePaintScheme[h].kind != b.stagedProfilePaintScheme[h].kind ||
            std::memcmp(a.stagedProfilePaintScheme[h].key, b.stagedProfilePaintScheme[h].key,
                        sizeof(a.stagedProfilePaintScheme[h].key)) != 0) {
            return false;
        }
        for (unsigned g = 0u; g < 7u; ++g) {
            if (a.stagedProfileGear[h][g] != b.stagedProfileGear[h][g] ||
                a.stagedProfileGearCells[h][g] != b.stagedProfileGearCells[h][g]) {
                return false;
            }
        }
    }
    return true;
}

std::string TransactionSummaryJson(bool wrote, const char* why, const FakePorts& fake, unsigned slot) {
    const lss::CompanionSettings& c = fake.stored.companions[slot];
    std::ostringstream oss;
    oss << "{"
        << "\"wrote\":" << (wrote ? "true" : "false") << ","
        << "\"why\":\"" << lss::test::JsonEscape(why ? why : "") << "\","
        << "\"events\":\"" << lss::test::JsonEscape(fake.events) << "\","
        << "\"arguments_ok\":" << (fake.argumentsOk ? "true" : "false") << ","
        << "\"expected_revision\":" << fake.expectedRevision << ","
        << "\"slot\":" << slot << ","
        << "\"kind\":" << static_cast<unsigned>(c.kind) << ","
        << "\"level\":" << c.level << ","
        << "\"has_hero\":" << (c.has_hero ? "true" : "false") << ","
        << "\"hero\":" << c.hero << ","
        << "\"selected_gear_count\":" << c.selected_gear.count
        << "}";
    return oss.str();
}

class CompanionReadySettingsTest : public ::testing::Test {};

TEST_F(CompanionReadySettingsTest, RefusesUnprovedStagedPaintBeforeCommit) {
    allure::test()
        .name("Staged paint validation refusal blocks Ready commit without mutating settings")
        .description(
            "When a player paints an alternative hero inside the AI companion custom editor and presses Ready, unverified paint metadata must abort the transaction before committing any changes.\n\n"
            "This test verifies that:\n\n"
            "1. WriteCompanionReadySettings returns false with reason `configuration_staged_paint_unproved`;\n"
            "2. the port trace stops at paint verification (`CHSDTP`) without invoking commit (`K`);\n"
            "3. stored settings remain byte-for-byte identical.\n\n"
            "**Technical terms:**\n\n"
            "1. `WriteCompanionReadySettings` — transactional ready-commit policy for `DetachedAiCustomDraft`.\n"
            "2. `CHSDTP` — ordered port call trace (Copy, HeroIndex, Source gear, Target gear, Staged gear, Paint).")
        .epic("Hero Editor & Wargear")
        .feature("Companion Ready Settings Transactions")
        .story("Validation & Commit Refusal Guards")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    FakePorts fake;
    LssSessionStateV1 current;
    lss::ui::DetachedAiCustomDraft draft;
    SeedStoredEditScenario(fake, current, draft);
    const lss::LastStandSettings initial = fake.stored;
    const char* why = nullptr;

    allure::step("Disable paint validation and attempt Ready commit on companion slot 0", [&]() {
        ResetCalls(fake);
        fake.paintAllowed = false;
        const bool wrote = lss::ui::WriteCompanionReadySettings(current, 0u, draft, Ports(fake), &why);
        lss::test::AttachJson("Paint refusal transaction trace", TransactionSummaryJson(wrote, why, fake, 0u));
        allure::step("Verify pre-commit paint refusal and settings immutability", [&]() {
            lss::test::CheckFalse("WriteCompanionReadySettings returns false", wrote);
            lss::test::CheckTrue("Reason is non-null", why != nullptr);
            lss::test::CheckEq("Reason is configuration_staged_paint_unproved",
                std::string(why ? why : ""), std::string("configuration_staged_paint_unproved"));
            lss::test::CheckEq("Port event trace is CHSDTP", std::string(fake.events), std::string("CHSDTP"));
            lss::test::CheckTrue("All port arguments matched expectations", fake.argumentsOk);
            lss::test::CheckTrue("Stored settings remained byte-identical",
                std::memcmp(&fake.stored, &initial, sizeof(initial)) == 0);
        });
    });
}

TEST_F(CompanionReadySettingsTest, RefusesExpectedRevisionConflictAfterValidation) {
    allure::test()
        .name("Expected-revision commit conflict refuses Ready after validation without altering settings")
        .description(
            "If configuration changes concurrently before the Ready commit completes, the revision check must reject the write after validation and leave stored companion settings untouched.\n\n"
            "This test verifies that:\n\n"
            "1. WriteCompanionReadySettings validates source, target, staged gear, and paint before calling commit (`CHSDTPK`);\n"
            "2. commit receives expected revision 37 and returns `configuration_conflict`;\n"
            "3. stored settings remain byte-for-byte unchanged.\n\n"
            "**Technical terms:**\n\n"
            "1. `expectedRevision` — optimistic concurrency revision token passed to the commit port.\n"
            "2. `CHSDTPK` — full validation + commit attempt port event trace.")
        .epic("Hero Editor & Wargear")
        .feature("Companion Ready Settings Transactions")
        .story("Validation & Commit Refusal Guards")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    FakePorts fake;
    LssSessionStateV1 current;
    lss::ui::DetachedAiCustomDraft draft;
    SeedStoredEditScenario(fake, current, draft);
    const lss::LastStandSettings initial = fake.stored;
    const char* why = nullptr;

    allure::step("Allow validation, reject commit, and attempt Ready on companion slot 0", [&]() {
        ResetCalls(fake);
        fake.paintAllowed = true;
        fake.commitAllowed = false;
        const bool wrote = lss::ui::WriteCompanionReadySettings(current, 0u, draft, Ports(fake), &why);
        lss::test::AttachJson("Revision conflict transaction trace", TransactionSummaryJson(wrote, why, fake, 0u));
        allure::step("Verify commit conflict refusal and preserved settings", [&]() {
            lss::test::CheckFalse("WriteCompanionReadySettings returns false", wrote);
            lss::test::CheckTrue("Reason is non-null", why != nullptr);
            lss::test::CheckEq("Reason is configuration_conflict",
                std::string(why ? why : ""), std::string("configuration_conflict"));
            lss::test::CheckEq("Port event trace is CHSDTPK", std::string(fake.events), std::string("CHSDTPK"));
            lss::test::CheckTrue("All port arguments matched expectations", fake.argumentsOk);
            lss::test::CheckEq("Commit received expected revision 37", fake.expectedRevision, 37u);
            lss::test::CheckTrue("Stored settings remained byte-identical",
                std::memcmp(&fake.stored, &initial, sizeof(initial)) == 0);
        });
    });
}

TEST_F(CompanionReadySettingsTest, MergesSourceStagedAndActiveHeroWithoutCorruptingSiblings) {
    allure::test()
        .name("Successful Ready commit merges source, staged, and active hero loadouts with cells and paint")
        .description(
            "When a player confirms Ready in the companion custom editor after editing multiple heroes, the transaction must merge the source hero, staged hero edits, and active hero selection while leaving unchanged profiles, sibling slots, and borrowed inputs intact.\n\n"
            "This test verifies that:\n\n"
            "1. validation and commit run in sequence (`CHSDTPK`) at revision 37;\n"
            "2. active slot level, hero, selected gear, cells, and preserved paint are saved accurately;\n"
            "3. staged hero 1 receives its edited gear, cells, and paint, while source hero 0 preserves its session loadout;\n"
            "4. unchanged hero 3, unrelated hero 4, sibling companion 1, diagnostics flags, session state, and input draft remain untouched.\n\n"
            "**Technical terms:**\n\n"
            "1. `hero_loadouts[i]` — per-hero persistent loadout slots inside `CompanionSettings`.\n"
            "2. `selected_gear` — top-level active gear summary mirrored alongside the chosen hero loadout.")
        .epic("Hero Editor & Wargear")
        .feature("Companion Ready Settings Transactions")
        .story("Multi-Hero Merge & Starter Paint Transactions")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("blocker")
        .tag("cpp");

    FakePorts fake;
    LssSessionStateV1 current;
    lss::ui::DetachedAiCustomDraft draft;
    SeedStoredEditScenario(fake, current, draft);
    const lss::LastStandSettings initial = fake.stored;
    const LssSessionStateV1 initialCurrent = current;
    const lss::ui::DetachedAiCustomDraft initialDraft = draft;
    const char* why = nullptr;

    allure::step("Execute Ready commit on companion slot 0", [&]() {
        ResetCalls(fake);
        const bool wrote = lss::ui::WriteCompanionReadySettings(current, 0u, draft, Ports(fake), &why);
        lss::test::AttachJson("Committed companion 0 summary", TransactionSummaryJson(wrote, why, fake, 0u));

        const lss::CompanionSettings& result = fake.stored.companions[0];
        const lss::HeroLoadout& source = result.hero_loadouts[0];
        const lss::HeroLoadout& staged = result.hero_loadouts[1];
        const lss::HeroLoadout& chosen = result.hero_loadouts[2];

        allure::step("Verify merged companion, source, staged, and chosen hero loadouts", [&]() {
            lss::test::CheckTrue("WriteCompanionReadySettings succeeds", wrote);
            lss::test::CheckEq("Port event trace is CHSDTPK", std::string(fake.events), std::string("CHSDTPK"));
            lss::test::CheckTrue("All port arguments matched expectations", fake.argumentsOk);
            lss::test::CheckEq("Commit received expected revision 37", fake.expectedRevision, 37u);
            lss::test::CheckEq("Companion kind preserved", static_cast<unsigned>(result.kind),
                static_cast<unsigned>(initial.companions[0].kind));
            lss::test::CheckEq("Companion level updated to 19", result.level, 19u);
            lss::test::CheckTrue("Companion has_hero is true", result.has_hero);
            lss::test::CheckEq("Companion hero is 2", result.hero, 2u);
            lss::test::CheckEq("Selected gear count is 2", result.selected_gear.count, 2u);
            lss::test::CheckEq("Selected gear[0] is 20", result.selected_gear.ordinal[0], 20u);
            lss::test::CheckEq("Selected gear[1] is 21", result.selected_gear.ordinal[1], 21u);

            lss::test::CheckTrue("Source hero 0 has_loadout", source.has_loadout);
            lss::test::CheckEq("Source hero 0 level is 12", source.level, 12u);
            lss::test::CheckEq("Source hero 0 gear count is 2", source.gear.count, 2u);
            lss::test::CheckEq("Source hero 0 gear[0] is 10", source.gear.ordinal[0], 10u);
            lss::test::CheckEq("Source hero 0 gear[1] is 11", source.gear.ordinal[1], 11u);
            lss::test::CheckTrue("Source hero 0 gear matches session slot",
                std::memcmp(source.gear.ordinal, current.slots[0].gear, sizeof(source.gear.ordinal)) == 0);
            lss::test::CheckFalse("Source hero 0 has_cells remains false", source.gear.has_cells);

            lss::test::CheckTrue("Staged hero 1 has_loadout", staged.has_loadout);
            lss::test::CheckEq("Staged hero 1 level is 17", staged.level, 17u);
            lss::test::CheckEq("Staged hero 1 gear count is 1", staged.gear.count, 1u);
            lss::test::CheckEq("Staged hero 1 gear[0] is 30", staged.gear.ordinal[0], 30u);
            lss::test::CheckTrue("Staged hero 1 has_cells is true", staged.gear.has_cells);
            lss::test::CheckEq("Staged hero 1 cell[0] is 6", staged.gear.cells[0], 6u);
            lss::test::CheckTrue("Staged hero 1 gear matches draft",
                std::memcmp(staged.gear.ordinal, draft.stagedProfileGear[1], sizeof(staged.gear.ordinal)) == 0);
            lss::test::CheckTrue("Staged hero 1 cells match draft",
                std::memcmp(staged.gear.cells, draft.stagedProfileGearCells[1], sizeof(staged.gear.cells)) == 0);
            lss::test::CheckTrue("Staged hero 1 paint present", staged.paint.present);
            lss::test::CheckEq("Staged hero 1 paint race is 4", staged.paint.race, 4u);
            lss::test::CheckEq("Staged hero 1 paint ordinal is 5", staged.paint.ordinal, 5u);
            lss::test::CheckEq("Staged hero 1 paint definition is 6", staged.paint.definition, 6u);

            lss::test::CheckTrue("Chosen hero 2 has_loadout", chosen.has_loadout);
            lss::test::CheckEq("Chosen hero 2 level is 19", chosen.level, 19u);
            lss::test::CheckEq("Chosen hero 2 gear count is 2", chosen.gear.count, 2u);
            lss::test::CheckEq("Chosen hero 2 gear[0] is 20", chosen.gear.ordinal[0], 20u);
            lss::test::CheckEq("Chosen hero 2 gear[1] is 21", chosen.gear.ordinal[1], 21u);
            lss::test::CheckTrue("Chosen hero 2 has_cells is true", chosen.gear.has_cells);
            lss::test::CheckEq("Chosen hero 2 cell[0] is 3", chosen.gear.cells[0], 3u);
            lss::test::CheckEq("Chosen hero 2 cell[1] is 5", chosen.gear.cells[1], 5u);
            lss::test::CheckTrue("Chosen hero 2 gear matches draft",
                std::memcmp(chosen.gear.ordinal, draft.gear, sizeof(chosen.gear.ordinal)) == 0);
            lss::test::CheckTrue("Chosen hero 2 cells match draft",
                std::memcmp(chosen.gear.cells, draft.gearCells, sizeof(chosen.gear.cells)) == 0);
            lss::test::CheckTrue("Chosen hero 2 paint present", chosen.paint.present);
            lss::test::CheckEq("Chosen hero 2 paint race is 8", chosen.paint.race, 8u);
            lss::test::CheckEq("Chosen hero 2 paint ordinal is 9", chosen.paint.ordinal, 9u);
            lss::test::CheckEq("Chosen hero 2 paint definition is 10", chosen.paint.definition, 10u);
        });

        allure::step("Verify unchanged heroes, sibling companion, diagnostics, and borrowed inputs", [&]() {
            lss::test::CheckTrue("Unchanged hero 3 loadout preserved",
                lss::test::SameHeroLoadout(result.hero_loadouts[3], initial.companions[0].hero_loadouts[3]));
            lss::test::CheckTrue("Unrelated hero 4 loadout preserved",
                lss::test::SameHeroLoadout(result.hero_loadouts[4], initial.companions[0].hero_loadouts[4]));
            lss::test::CheckTrue("Sibling companion 1 preserved",
                lss::test::SameCompanionSettings(fake.stored.companions[1], initial.companions[1]));
            lss::test::CheckEq("Diagnostics logs flag preserved",
                fake.stored.diagnostics.logs, initial.diagnostics.logs);
            lss::test::CheckTrue("Session state input unmodified",
                std::memcmp(&current, &initialCurrent, sizeof(current)) == 0);
            lss::test::CheckTrue("Draft input unmodified", SameDetachedDraft(draft, initialDraft));
        });
    });
}

#if !defined(LSS_READY_OLD_POLICY_COMPARE)
TEST_F(CompanionReadySettingsTest, PaintOnlyNewHeroHydratesStarterGearAndAuthoredScheme) {
    allure::test()
        .name("Painting a new hero without custom gear hydrates starter equipment and authored paint")
        .description(
            "When a player customizes only the chapter paint on a hero before switching to another hero and pressing Ready, the transaction must obtain that hero's starter gear via the starterGear port rather than saving a gearless loadout.\n\n"
            "This test verifies that:\n\n"
            "1. staging authored paint without gear on hero 1 triggers `starterGear` hydration at level 17;\n"
            "2. committed hero 1 stores both the authored paint scheme (`Red Guard`) and the hydrated starter gear with cells.\n\n"
            "**Technical terms:**\n\n"
            "1. `starterGear` — port callback providing valid default equipment for paint-only staged heroes.\n"
            "2. `HeroPaintKind::Authored` — player-authored army painter scheme identifier.")
        .epic("Hero Editor & Wargear")
        .feature("Companion Ready Settings Transactions")
        .story("Multi-Hero Merge & Starter Paint Transactions")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    FakePorts fake;
    LssSessionStateV1 current;
    lss::ui::DetachedAiCustomDraft draft;
    SeedStoredEditScenario(fake, current, draft);
    const char* why = nullptr;

    allure::step("Clear staged gear on painted hero 1, supply starterGear port, and commit Ready", [&]() {
        ResetCalls(fake);
        draft.stagedProfileHasGear[1] = false;
        draft.stagedProfilePaintScheme[1] = { lss::HeroPaintKind::Authored, "Red Guard" };
        draft.stagedProfileGearCount[1] = 0u;
        draft.stagedProfileGear[1][0] = 0u;
        draft.stagedProfileHasGearCells[1] = false;
        draft.stagedProfileGearCells[1][0] = 0u;

        auto paintOnly = Ports(fake);
        paintOnly.starterGear = [](void*, unsigned hero, unsigned level, lss::HeroGear* out, const char**) {
            if (hero != 1u || level != 17u) {
                return false;
            }
            *out = {};
            out->present = true;
            out->has_cells = true;
            out->count = 2u;
            out->ordinal[0] = 30u;
            out->cells[0] = 3u;
            out->ordinal[1] = 31u;
            out->cells[1] = 5u;
            out->validation = lss::CONFIG_VALID;
            return true;
        };

        const bool wrote = lss::ui::WriteCompanionReadySettings(current, 0u, draft, paintOnly, &why);
        const lss::HeroLoadout& staged = fake.stored.companions[0].hero_loadouts[1];
        lss::test::AttachJson("Paint-only hero commit summary", TransactionSummaryJson(wrote, why, fake, 0u));

        allure::step("Verify hydrated starter gear and authored paint on hero 1", [&]() {
            lss::test::CheckTrue("WriteCompanionReadySettings succeeds", wrote);
            lss::test::CheckTrue("All port arguments matched expectations", fake.argumentsOk);
            lss::test::CheckTrue("Staged hero 1 paint present", staged.paint.present);
            lss::test::CheckEq("Staged hero 1 paint definition is 6", staged.paint.definition, 6u);
            lss::test::CheckTrue("Authored paint scheme preserved",
                lss::SameHeroPaintScheme(staged.paint.scheme, draft.stagedProfilePaintScheme[1]));
            lss::test::CheckTrue("Staged hero 1 has_loadout is true", staged.has_loadout);
            lss::test::CheckEq("Staged hero 1 level is 17", staged.level, 17u);
            lss::test::CheckEq("Starter gear count is 2", staged.gear.count, 2u);
            lss::test::CheckTrue("Starter gear has_cells is true", staged.gear.has_cells);
            lss::test::CheckEq("Starter gear[0] is 30", staged.gear.ordinal[0], 30u);
            lss::test::CheckEq("Starter cell[0] is 3", staged.gear.cells[0], 3u);
            lss::test::CheckEq("Starter gear[1] is 31", staged.gear.ordinal[1], 31u);
            lss::test::CheckEq("Starter cell[1] is 5", staged.gear.cells[1], 5u);
        });
    });
}
#endif

TEST_F(CompanionReadySettingsTest, FreshImplicitSourceNoOpCommitsTargetWithoutSavingUntouchedSource) {
    allure::test()
        .name("Fresh implicit source no-op commits target hero without saving untouched Farseer profile")
        .description(
            "When opening the editor on a fresh AI companion slot whose default hero is Farseer and switching immediately to Captain without modifying Farseer, Ready commits Captain while keeping Farseer's stored profile absent.\n\n"
            "This test verifies that:\n\n"
            "1. the port trace verifies wholly absent profile origins (`CHSADK`) at revision 37;\n"
            "2. Captain (`hero 2`) is persisted as the active companion selection;\n"
            "3. untouched Farseer (`hero 0`) loadout and paint remain absent;\n"
            "4. sibling companion 0 and input draft remain unchanged.\n\n"
            "**Technical terms:**\n\n"
            "1. `profileWhollyAbsent` — port predicate verifying no pre-existing custom profile exists for the slot.\n"
            "2. `CHSADK` — port call sequence for fresh native target commit without paint checks.")
        .epic("Hero Editor & Wargear")
        .feature("Companion Ready Settings Transactions")
        .story("Fresh Native Implicit-Source Transactions")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("blocker")
        .tag("cpp");

    FakePorts fake;
    LssSessionStateV1 current;
    lss::ui::DetachedAiCustomDraft draft;
    SeedFreshNativeCase(fake, current, draft);
    const lss::LastStandSettings initial = fake.stored;
    const lss::ui::DetachedAiCustomDraft initialDraft = draft;
    const char* why = nullptr;

    allure::step("Execute Ready commit for fresh slot 1 switched from Farseer to Captain", [&]() {
        const bool wrote = lss::ui::WriteCompanionReadySettings(current, 1u, draft, Ports(fake), &why);
        lss::test::AttachJson("Fresh implicit-source commit summary", TransactionSummaryJson(wrote, why, fake, 1u));

        allure::step("Verify target Captain persisted while untouched Farseer stayed absent", [&]() {
            lss::test::CheckTrue("WriteCompanionReadySettings succeeds", wrote);
            lss::test::CheckEq("Port event trace is CHSADK", std::string(fake.events), std::string("CHSADK"));
            lss::test::CheckTrue("All port arguments matched expectations", fake.argumentsOk);
            lss::test::CheckEq("Commit received expected revision 37", fake.expectedRevision, 37u);
            lss::test::CheckTrue("Target Captain loadout committed", TargetCommitted(fake.stored.companions[1]));
            lss::test::CheckFalse("Untouched Farseer loadout stays absent",
                fake.stored.companions[1].hero_loadouts[0].has_loadout);
            lss::test::CheckFalse("Untouched Farseer paint stays absent",
                fake.stored.companions[1].hero_loadouts[0].paint.present);
            lss::test::CheckTrue("Sibling companion 0 unchanged",
                lss::test::SameCompanionSettings(fake.stored.companions[0], initial.companions[0]));
            lss::test::CheckTrue("Input draft unchanged", SameDetachedDraft(draft, initialDraft));
        });
    });
}

TEST_F(CompanionReadySettingsTest, RetainsIndependentlySelectedCustomKindOnReady) {
    allure::test()
        .name("Ready retains independently saved CUSTOM kind on slot without saving implicit source")
        .description(
            "Because the lobby slot selector persists `LSS_SLOT_AI_CUSTOM` independently before the editor's Ready transaction runs, Ready must preserve that kind while committing the new target hero.\n\n"
            "This test verifies that:\n\n"
            "1. slot 1 retains `LSS_SLOT_AI_CUSTOM` across the Ready commit;\n"
            "2. Captain (`hero 2`) is committed without saving untouched Farseer (`hero 0`);\n"
            "3. sibling companion 0 remains untouched.\n\n"
            "**Technical terms:**\n\n"
            "1. `LSS_SLOT_AI_CUSTOM` — companion slot mode indicating a player-configured AI companion.")
        .epic("Hero Editor & Wargear")
        .feature("Companion Ready Settings Transactions")
        .story("Fresh Native Implicit-Source Transactions")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    FakePorts fake;
    LssSessionStateV1 current;
    lss::ui::DetachedAiCustomDraft draft;
    SeedFreshNativeCase(fake, current, draft);
    fake.stored.companions[1].kind = LSS_SLOT_AI_CUSTOM;
    const lss::CompanionSettings siblingBefore = fake.stored.companions[0];
    const char* why = nullptr;

    allure::step("Execute Ready commit when slot 1 kind is already CUSTOM", [&]() {
        const bool wrote = lss::ui::WriteCompanionReadySettings(current, 1u, draft, Ports(fake), &why);
        lss::test::AttachJson("Pre-selected CUSTOM kind commit summary", TransactionSummaryJson(wrote, why, fake, 1u));

        allure::step("Verify CUSTOM kind retention and target-only persistence", [&]() {
            lss::test::CheckTrue("WriteCompanionReadySettings succeeds", wrote);
            lss::test::CheckEq("Slot 1 kind remains LSS_SLOT_AI_CUSTOM",
                static_cast<unsigned>(fake.stored.companions[1].kind),
                static_cast<unsigned>(LSS_SLOT_AI_CUSTOM));
            lss::test::CheckTrue("Target Captain loadout committed", TargetCommitted(fake.stored.companions[1]));
            lss::test::CheckFalse("Untouched Farseer loadout stays absent",
                fake.stored.companions[1].hero_loadouts[0].has_loadout);
            lss::test::CheckFalse("Untouched Farseer paint stays absent",
                fake.stored.companions[1].hero_loadouts[0].paint.present);
            lss::test::CheckTrue("Sibling companion 0 unchanged",
                lss::test::SameCompanionSettings(fake.stored.companions[0], siblingBefore));
        });
    });
}

TEST_F(CompanionReadySettingsTest, StagedSourcePaintPersistsImplicitSourceLoadout) {
    allure::test()
        .name("Staged source paint persists using validated implicit source loadout backing")
        .description(
            "If the player paints the implicit starting hero (Farseer) before switching to Captain and confirming Ready, Farseer's painted profile must be saved using its validated session source gear.\n\n"
            "This test verifies that:\n\n"
            "1. validation and commit run in sequence (`CHSADPK`);\n"
            "2. target Captain commits completely;\n"
            "3. source Farseer (`hero 0`) saves its validated implicit gear alongside race 7, ordinal 4, definition 11 paint.\n\n"
            "**Technical terms:**\n\n"
            "1. `stagedProfileHasPaint[0]` — draft flag indicating paint customization on the implicit source hero.\n"
            "2. `CHSADPK` — port call trace including paint validation (`P`) before commit (`K`).")
        .epic("Hero Editor & Wargear")
        .feature("Companion Ready Settings Transactions")
        .story("Fresh Native Implicit-Source Transactions")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    FakePorts fake;
    LssSessionStateV1 current;
    lss::ui::DetachedAiCustomDraft draft;
    SeedFreshNativeCase(fake, current, draft);
    draft.stagedProfileHasPaint[0] = true;
    draft.stagedProfilePaintRace[0] = 7u;
    draft.stagedProfilePaintOrdinal[0] = 4u;
    draft.stagedProfilePaintDefinition[0] = 11u;
    const char* why = nullptr;

    allure::step("Commit Ready with staged paint on implicit source Farseer", [&]() {
        const bool wrote = lss::ui::WriteCompanionReadySettings(current, 1u, draft, Ports(fake), &why);
        lss::test::AttachJson("Painted implicit-source commit summary", TransactionSummaryJson(wrote, why, fake, 1u));
        const lss::HeroLoadout& painted = fake.stored.companions[1].hero_loadouts[0];

        allure::step("Verify target commit and implicit source gear + paint persistence", [&]() {
            lss::test::CheckTrue("WriteCompanionReadySettings succeeds", wrote);
            lss::test::CheckEq("Port event trace is CHSADPK", std::string(fake.events), std::string("CHSADPK"));
            lss::test::CheckTrue("All port arguments matched expectations", fake.argumentsOk);
            lss::test::CheckTrue("Target Captain loadout committed", TargetCommitted(fake.stored.companions[1]));
            lss::test::CheckTrue("Source Farseer loadout backed from session", SourceBacked(painted));
            lss::test::CheckTrue("Source Farseer paint present", painted.paint.present);
            lss::test::CheckEq("Paint race is 7", painted.paint.race, 7u);
            lss::test::CheckEq("Paint ordinal is 4", painted.paint.ordinal, 4u);
            lss::test::CheckEq("Paint definition is 11", painted.paint.definition, 11u);
        });
    });
}

TEST_F(CompanionReadySettingsTest, FreshUnprovedSourcePaintRefusesWithoutDroppingDraft) {
    allure::test()
        .name("Unproved staged source paint refuses Ready before commit without dropping draft")
        .description(
            "When staged paint on the implicit source hero fails validation, Ready must refuse before committing while preserving both stored settings and the player's draft.\n\n"
            "This test verifies that:\n\n"
            "1. WriteCompanionReadySettings returns false with `configuration_staged_paint_unproved`;\n"
            "2. the trace stops at `CHSADP` without committing;\n"
            "3. stored settings and the staged draft remain completely unchanged.\n\n"
            "**Technical terms:**\n\n"
            "1. `configuration_staged_paint_unproved` — refusal code returned when staged hero paint fails native proof.")
        .epic("Hero Editor & Wargear")
        .feature("Companion Ready Settings Transactions")
        .story("Fresh Native Implicit-Source Transactions")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    FakePorts fake;
    LssSessionStateV1 current;
    lss::ui::DetachedAiCustomDraft draft;
    SeedFreshNativeCase(fake, current, draft);
    draft.stagedProfileHasPaint[0] = true;
    draft.stagedProfilePaintRace[0] = 7u;
    draft.stagedProfilePaintOrdinal[0] = 4u;
    draft.stagedProfilePaintDefinition[0] = 11u;
    fake.paintAllowed = false;
    const lss::LastStandSettings beforeRefusal = fake.stored;
    const lss::ui::DetachedAiCustomDraft paintDraft = draft;
    const char* why = nullptr;

    allure::step("Reject unproved staged paint on implicit source hero", [&]() {
        const bool wrote = lss::ui::WriteCompanionReadySettings(current, 1u, draft, Ports(fake), &why);
        lss::test::AttachJson("Fresh paint refusal summary", TransactionSummaryJson(wrote, why, fake, 1u));

        allure::step("Verify refusal reason, trace, and untouched settings/draft", [&]() {
            lss::test::CheckFalse("WriteCompanionReadySettings returns false", wrote);
            lss::test::CheckTrue("Reason is non-null", why != nullptr);
            lss::test::CheckEq("Reason is configuration_staged_paint_unproved",
                std::string(why ? why : ""), std::string("configuration_staged_paint_unproved"));
            lss::test::CheckEq("Port event trace is CHSADP", std::string(fake.events), std::string("CHSADP"));
            lss::test::CheckTrue("All port arguments matched expectations", fake.argumentsOk);
            lss::test::CheckTrue("Stored settings remained byte-identical",
                std::memcmp(&fake.stored, &beforeRefusal, sizeof(beforeRefusal)) == 0);
            lss::test::CheckTrue("Staged draft preserved intact", SameDetachedDraft(draft, paintDraft));
        });
    });
}

TEST_F(CompanionReadySettingsTest, FreshChangedSourceLevelWithoutProvenGearRefusesSafely) {
    allure::test()
        .name("Changed staged source level without proven gear refuses Ready without losing draft")
        .description(
            "If the implicit source hero's staged level is altered without proving compatible gear at that level, Ready must refuse safely without committing or discarding the draft.\n\n"
            "This test verifies that:\n\n"
            "1. setting `stagedProfileLevel[0]` to 19 without proven gear fails with `configuration_staged_gear_unproved`;\n"
            "2. the trace stops at `CHSD` before commit;\n"
            "3. stored settings and the draft remain unchanged.\n\n"
            "**Technical terms:**\n\n"
            "1. `configuration_staged_gear_unproved` — refusal code when a staged hero's gear fails validation at its staged level.\n"
            "2. `CHSD` — trace ending at target gear validation (`D`) without commit.")
        .epic("Hero Editor & Wargear")
        .feature("Companion Ready Settings Transactions")
        .story("Fresh Native Implicit-Source Transactions")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    FakePorts fake;
    LssSessionStateV1 current;
    lss::ui::DetachedAiCustomDraft draft;
    SeedFreshNativeCase(fake, current, draft);
    draft.stagedProfileLevel[0] = 19u;
    const lss::LastStandSettings beforeRefusal = fake.stored;
    const lss::ui::DetachedAiCustomDraft changedLevel = draft;
    const char* why = nullptr;

    allure::step("Attempt Ready with changed source level 19 and unproved gear", [&]() {
        const bool wrote = lss::ui::WriteCompanionReadySettings(current, 1u, draft, Ports(fake), &why);
        lss::test::AttachJson("Changed source level refusal summary", TransactionSummaryJson(wrote, why, fake, 1u));

        allure::step("Verify gear-unproved refusal and preserved state", [&]() {
            lss::test::CheckFalse("WriteCompanionReadySettings returns false", wrote);
            lss::test::CheckTrue("Reason is non-null", why != nullptr);
            lss::test::CheckEq("Reason is configuration_staged_gear_unproved",
                std::string(why ? why : ""), std::string("configuration_staged_gear_unproved"));
            lss::test::CheckEq("Port event trace is CHSD", std::string(fake.events), std::string("CHSD"));
            lss::test::CheckTrue("All port arguments matched expectations", fake.argumentsOk);
            lss::test::CheckTrue("Stored settings remained byte-identical",
                std::memcmp(&fake.stored, &beforeRefusal, sizeof(beforeRefusal)) == 0);
            lss::test::CheckTrue("Staged draft preserved intact", SameDetachedDraft(draft, changedLevel));
        });
    });
}

}  // namespace
