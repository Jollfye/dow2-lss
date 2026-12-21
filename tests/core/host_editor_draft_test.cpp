#include "tests/support/allure_test_helpers.h"
#include "tests/support/settings_test_helpers.h"
#include "src/core/editor/host_editor_draft.h"
#include "src/core/model/rules/settings_values.h"
#include "src/core/session/profiles/host_profile_projection.h"

#include <cstdio>
#include <cstring>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

lss::HostHeroProfile Profile(unsigned level, unsigned mainOrdinal) {
    lss::HostHeroProfile value = {};
    value.has_loadout = true;
    value.level = level;
    value.gear.present = true;
    value.gear.validation = lss::CONFIG_VALID;
    value.gear.count = 2u;
    value.gear.ordinal[0] = mainOrdinal;
    value.gear.ordinal[1] = 20u;
    value.gear.has_cells = true;
    value.gear.cells[0] = 3u;
    value.gear.cells[1] = 5u;
    return value;
}

struct Fake {
    lss::LastStandSettings settings;
    lss::LastStandSettingsOrigins origins;
    unsigned revision;
    unsigned copies;
    unsigned commits;
    unsigned baselines;
    unsigned normalizations;
    bool baselineRefused;
    bool sourceRefused;
    bool normalizeRefused;
    bool normalizedInvalid;
    bool commitRefused;
    bool mutateFailedCommit;
    bool corruptReadback;
    bool corruptReadbackOrigin;
    lss::ui::HostEditorDraft* reenterDraft;
    lss::ui::HostEditorContext reenterContext;
    bool reenterAccepted;
};

void Init(Fake* f) {
    *f = Fake();
    f->revision = 4u;
    f->settings.game_mode = LSS_MODE_SOLO;
    f->settings.companions[0].level = 8u;
    f->settings.companions[1].level = 19u;
    f->origins = lss::test::AbsentSettingsOrigins();
    f->settings.host_profiles.ai[lss::HERO_SHAS_O_COMMANDER] = Profile(9u, 41u);
    f->origins.host_profiles.ai[lss::HERO_SHAS_O_COMMANDER] = lss::CONFIG_ORIGIN_VALID;
}

bool Copy(void* raw, lss::LastStandSettings* settings, unsigned* revision,
          lss::LastStandSettingsOrigins* origins) {
    Fake& f = *static_cast<Fake*>(raw);
    ++f.copies;
    *settings = f.settings;
    *revision = f.revision;
    *origins = f.origins;
    if (f.corruptReadback && f.commits) {
        settings->host_profiles.ai[lss::HERO_SHAS_O_COMMANDER].level = 3u;
    }
    if (f.corruptReadbackOrigin && f.commits) {
        origins->host_profiles.ai[lss::HERO_SHAS_O_COMMANDER] = lss::CONFIG_ORIGIN_INVALID;
    }
    return true;
}

bool Commit(void* raw, const lss::LastStandSettings& candidate, unsigned revision, const char** why) {
    Fake& f = *static_cast<Fake*>(raw);
    ++f.commits;
    if (f.commitRefused || revision != f.revision) {
        if (f.mutateFailedCommit) {
            f.settings.host_profiles.ai[lss::HERO_SHAS_O_COMMANDER].level = 4u;
            ++f.revision;
        }
        if (why) {
            *why = "conflict";
        }
        return false;
    }
    for (unsigned h = 0u; h < lss::kHeroCount; ++h) {
        if (!lss::SameHostProfileValues(f.settings.host_profiles.solo[h], candidate.host_profiles.solo[h])) {
            f.origins.host_profiles.solo[h] = lss::CONFIG_ORIGIN_VALID;
        }
        if (!lss::SameHostProfileValues(f.settings.host_profiles.ai[h], candidate.host_profiles.ai[h])) {
            f.origins.host_profiles.ai[h] = lss::CONFIG_ORIGIN_VALID;
        }
    }
    f.settings = candidate;
    ++f.revision;
    return true;
}

bool Baseline(void* raw, const lss::ui::HostEditorContext& context,
              lss::HostHeroProfile* profile, const char** why) {
    Fake& f = *static_cast<Fake*>(raw);
    ++f.baselines;
    if (f.baselineRefused || context.hero >= lss::kHeroCount) {
        if (why) {
            *why = "baseline_unavailable";
        }
        return false;
    }
    *profile = Profile(12u, 90u);
    return true;
}

bool Gear(void* raw, unsigned hero, unsigned level, const lss::HeroGear& gear, const char** why) {
    Fake& f = *static_cast<Fake*>(raw);
    if (f.reenterDraft) {
        lss::ui::HostEditorDraft* const draft = f.reenterDraft;
        f.reenterDraft = nullptr;
        const char* ignored = nullptr;
        f.reenterAccepted = draft->SetLevel(f.reenterContext, 19u, &ignored);
    }
    if (f.sourceRefused || hero >= lss::kHeroCount || !gear.present || gear.count != 2u ||
        gear.ordinal[0] == 999u) {
        if (why) {
            *why = "gear_unproved";
        }
        return false;
    }
    if (gear.ordinal[0] == 90u && level < 10u) {
        if (why) {
            *why = "gear_level_locked";
        }
        return false;
    }
    return true;
}

bool Normalize(void* raw, unsigned, unsigned source, unsigned target, const lss::HeroGear& gear,
               lss::HeroGear* out, const char** why) {
    Fake& f = *static_cast<Fake*>(raw);
    ++f.normalizations;
    if (f.normalizeRefused || source <= target) {
        if (why) {
            *why = "normalization_unavailable";
        }
        return false;
    }
    *out = gear;
    out->ordinal[0] = f.normalizedInvalid ? 999u : 10u;
    return true;
}

lss::ui::HostEditorPorts Ports(Fake* f) {
    const lss::ui::HostEditorPorts ports = { f, Copy, Commit, Baseline, Gear, Normalize };
    return ports;
}

lss::ui::HostEditorContext Context(LssGlobalModeV1 mode, unsigned generation, unsigned hero) {
    const lss::ui::HostEditorContext context = { mode, generation, hero };
    return context;
}

std::string HostProfileJson(const lss::HostHeroProfile& profile) {
    std::ostringstream oss;
    oss << "{"
        << "\"has_loadout\":" << (profile.has_loadout ? "true" : "false") << ","
        << "\"level\":" << profile.level << ","
        << "\"gear_present\":" << (profile.gear.present ? "true" : "false") << ","
        << "\"gear_count\":" << profile.gear.count << ","
        << "\"gear_validation\":" << static_cast<unsigned>(profile.gear.validation) << ","
        << "\"gear_ordinals\":[";
    const unsigned count = profile.gear.count <= static_cast<unsigned>(lss::kHeroGearMax)
        ? profile.gear.count
        : static_cast<unsigned>(lss::kHeroGearMax);
    for (unsigned i = 0u; i < count; ++i) {
        if (i > 0u) {
            oss << ",";
        }
        oss << profile.gear.ordinal[i];
    }
    oss << "],\"gear_cells\":[";
    for (unsigned i = 0u; i < count; ++i) {
        if (i > 0u) {
            oss << ",";
        }
        oss << profile.gear.cells[i];
    }
    oss << "]}";
    return oss.str();
}

std::string FakeDraftStateJson(const Fake& f, const lss::ui::HostEditorDraft& draft) {
    std::ostringstream oss;
    oss << "{"
        << "\"draft_active\":" << (draft.active() ? "true" : "false") << ","
        << "\"draft_blocked\":" << (draft.blocked() ? "true" : "false") << ","
        << "\"draft_stage\":" << static_cast<unsigned>(draft.stage()) << ","
        << "\"revision\":" << f.revision << ","
        << "\"copies\":" << f.copies << ","
        << "\"commits\":" << f.commits << ","
        << "\"baselines\":" << f.baselines << ","
        << "\"normalizations\":" << f.normalizations << ","
        << "\"solo_farseer\":" << HostProfileJson(f.settings.host_profiles.solo[lss::HERO_FARSEER]) << ","
        << "\"solo_captain\":" << HostProfileJson(f.settings.host_profiles.solo[lss::HERO_CAPTAIN]) << ","
        << "\"ai_mekboy\":" << HostProfileJson(f.settings.host_profiles.ai[lss::HERO_MEKBOY]) << ","
        << "\"ai_captain\":" << HostProfileJson(f.settings.host_profiles.ai[lss::HERO_CAPTAIN])
        << "}";
    return oss.str();
}

std::string FrozenEntryJson(const LssFrozenHostProfileEntryV1& entry) {
    std::ostringstream oss;
    oss << "{"
        << "\"state\":" << entry.state << ","
        << "\"origin\":" << entry.origin << ","
        << "\"global_mode\":" << entry.profile.global_mode << ","
        << "\"hero_id\":" << entry.profile.hero_id << ","
        << "\"profile_present\":" << entry.profile.profile_present << ","
        << "\"level\":" << entry.profile.level << ","
        << "\"gear_count\":" << entry.profile.gear_count << ","
        << "\"has_cells\":" << entry.profile.has_cells << ","
        << "\"gear_0\":" << entry.profile.gear[0] << ","
        << "\"gear_6\":" << entry.profile.gear[6]
        << "}";
    return oss.str();
}

LssSessionStateV1 MakeSoloEditableSession(unsigned generation) {
    LssSessionStateV1 editable = {};
    editable.abi_version = LSS_SESSION_STATE_ABI_V1;
    editable.struct_size = sizeof(editable);
    editable.phase = LSS_SESSION_EDITABLE;
    editable.generation = generation;
    editable.global_mode = LSS_MODE_SOLO;
    return editable;
}

LssSessionStateV1 MakeSoloFreezeCandidate(unsigned generation) {
    LssSessionStateV1 candidate = MakeSoloEditableSession(generation);
    candidate.start_kind = LSS_START_LOCAL;
    candidate.generation = generation + 1u;
    candidate.validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
    return candidate;
}

lss::HostHeroProfile MakeCaptainFrozenProfile() {
    lss::HostHeroProfile captain = {};
    captain.has_loadout = true;
    captain.level = 20u;
    captain.gear.present = true;
    captain.gear.validation = lss::CONFIG_VALID;
    captain.gear.count = 4u;
    captain.gear.has_cells = true;
    captain.gear.ordinal[0] = 76u;
    captain.gear.cells[0] = 0u;
    captain.gear.ordinal[1] = 91u;
    captain.gear.cells[1] = 3u;
    captain.gear.ordinal[2] = 65u;
    captain.gear.cells[2] = 5u;
    captain.gear.ordinal[3] = 64u;
    captain.gear.cells[3] = 6u;
    return captain;
}

TEST(HostEditorDraftTest, ContextGuardsDownlevelNormalizationAndCancel) {
    allure::test()
        .name("Host draft rejects VANILLA, guards context, normalizes downlevel gear, and cancels cleanly")
        .description(
            "When the host opens the Last Stand hero editor in SOLO or AI mode, unconfigured heroes borrow a native baseline without writing settings until Ready is confirmed.\n\n"
            "This test verifies that:\n\n"
            "1. VANILLA mode cannot open a mod host draft;\n"
            "2. opening an unconfigured hero borrows its native baseline without committing;\n"
            "3. mismatched mode, generation, or hero context calls are rejected;\n"
            "4. downleveling retains coherent normalized gear in the staged draft;\n"
            "5. switching heroes hydrates a fresh baseline and Cancel discards all staged edits without writing.\n\n"
            "**Technical terms:**\n\n"
            "1. `HostEditorDraft` — transactional in-memory staging buffer for host hero edits.\n"
            "2. `HostEditorContext` — immutable tuple of global mode, session generation, and active hero ID.\n"
            "3. `normalizeDownlevel` — callback port adapting gear to a lower hero level.\n"
            "4. `Cancel` — draft rollback operation clearing staged edits without calling commit.")
        .epic("Hero Editor & Wargear")
        .feature("Host Standalone & AI Hero Draft")
        .story("Draft Lifecycle, Context Guard & Cancel")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    Fake f;
    Init(&f);
    lss::ui::HostEditorDraft draft;
    const char* why = nullptr;
    lss::HostHeroProfile view = {};

    allure::step("Reject draft opening in VANILLA mode", [&]() {
        const lss::ui::HostEditorContext vanilla = Context(LSS_MODE_VANILLA, 7u, lss::HERO_MEKBOY);
        const bool began = draft.Begin(vanilla, Ports(&f), &why);
        allure::step("Verify VANILLA draft refusal", [&]() {
            lss::test::CheckFalse("Begin returns false", began);
            lss::test::CheckFalse("Draft stays inactive", draft.active());
            lss::test::CheckEq("Settings copy count remains 0", f.copies, 0u);
        });
    });

    const lss::ui::HostEditorContext one = Context(LSS_MODE_AI, 7u, lss::HERO_MEKBOY);
    allure::step("Open AI mode draft for absent Mekboy and inspect native baseline", [&]() {
        const bool began = draft.Begin(one, Ports(&f), &why);
        const bool copied = draft.CopyCurrent(one, &view);
        lss::test::AttachJson("Mekboy native baseline draft", HostProfileJson(view));
        allure::step("Verify native baseline hydration without commit", [&]() {
            lss::test::CheckTrue("Begin succeeds", began);
            lss::test::CheckEq("Baseline port called once", f.baselines, 1u);
            lss::test::CheckEq("Commit count remains 0", f.commits, 0u);
            lss::test::CheckTrue("CopyCurrent succeeds", copied);
            lss::test::CheckEq("Visible baseline level is 12", view.level, 12u);
        });
    });

    allure::step("Reject SetLevel calls with mismatched mode, generation, or hero", [&]() {
        const bool wrongMode = draft.SetLevel(Context(LSS_MODE_SOLO, 7u, lss::HERO_MEKBOY), 3u, &why);
        const bool wrongGen = draft.SetLevel(Context(LSS_MODE_AI, 8u, lss::HERO_MEKBOY), 3u, &why);
        const bool wrongHero = draft.SetLevel(Context(LSS_MODE_AI, 7u, lss::HERO_CAPTAIN), 3u, &why);
        allure::step("Verify context guard rejections", [&]() {
            lss::test::CheckFalse("Wrong mode rejected", wrongMode);
            lss::test::CheckFalse("Wrong generation rejected", wrongGen);
            lss::test::CheckFalse("Wrong hero rejected", wrongHero);
        });
    });

    allure::step("Downlevel Mekboy from 12 to 1 and verify normalized gear in draft", [&]() {
        const bool leveled = draft.SetLevel(one, 1u, &why);
        const bool copied = draft.CopyCurrent(one, &view);
        lss::test::AttachJson("Mekboy downleveled draft", HostProfileJson(view));
        allure::step("Verify normalized downlevel state", [&]() {
            lss::test::CheckTrue("SetLevel succeeds", leveled);
            lss::test::CheckEq("Normalization port called once", f.normalizations, 1u);
            lss::test::CheckTrue("CopyCurrent succeeds", copied);
            lss::test::CheckEq("Draft level updated to 1", view.level, 1u);
            lss::test::CheckEq("Normalized slot 0 ordinal is 10", view.gear.ordinal[0], 10u);
            lss::test::CheckEq("Slot 1 ordinal 20 preserved", view.gear.ordinal[1], 20u);
            lss::test::CheckEq("Slot 1 cell 5 preserved", view.gear.cells[1], 5u);
        });
    });

    const lss::ui::HostEditorContext two = Context(LSS_MODE_AI, 7u, lss::HERO_CAPTAIN);
    allure::step("Switch hero to Captain, enter gear, and cancel draft", [&]() {
        const bool selected = draft.SelectHero(two, &why);
        const bool copied = draft.CopyCurrent(two, &view);
        const bool enteredGear = draft.EnterGear(two, &why);
        const bool staleCancel = draft.Cancel(one, &why);
        const bool activeCancel = draft.Cancel(two, &why);
        lss::test::AttachJson("Post-cancel draft and stored settings", FakeDraftStateJson(f, draft));
        allure::step("Verify hero switch and full rollback on Cancel", [&]() {
            lss::test::CheckTrue("SelectHero succeeds", selected);
            lss::test::CheckTrue("Captain CopyCurrent succeeds", copied);
            lss::test::CheckEq("Captain hydrated baseline level is 12", view.level, 12u);
            lss::test::CheckTrue("EnterGear succeeds", enteredGear);
            lss::test::CheckFalse("Cancel with stale hero context rejected", staleCancel);
            lss::test::CheckTrue("Cancel with active hero context succeeds", activeCancel);
            lss::test::CheckFalse("Draft inactive after Cancel", draft.active());
            lss::test::CheckEq("Zero commits performed", f.commits, 0u);
            lss::test::CheckFalse("AI Mekboy profile remains absent", f.settings.host_profiles.ai[lss::HERO_MEKBOY].has_loadout);
            lss::test::CheckFalse("AI Captain profile remains absent", f.settings.host_profiles.ai[lss::HERO_CAPTAIN].has_loadout);
        });
    });
}

TEST(HostEditorDraftTest, ReadyCommitsDirtyHeroesAndIsolatesModesAndCompanions) {
    allure::test()
        .name("Ready commits dirty staged heroes while isolating other modes and companions")
        .description(
            "When editing multiple heroes in SOLO mode, switching between heroes retains each hero's staged level and gear, and pressing Ready saves only the edited SOLO heroes without altering AI mode or companion settings.\n\n"
            "This test verifies that:\n\n"
            "1. switching between Farseer and Captain preserves each staged level;\n"
            "2. navigating between hero and gear screens defers all persistence until Ready;\n"
            "3. Ready writes edited SOLO profiles without touching AI profiles or companions;\n"
            "4. reopening in AI and SOLO modes recalls each mode's profiles independently.\n\n"
            "**Technical terms:**\n\n"
            "1. `EnterGear` / `BackToHero` — stage transitions between hero summary and wargear screens.\n"
            "2. `Ready` — final commit action persisting all dirty hero stages atomically.\n"
            "3. `SameHostProfileValues` — value equality helper comparing hero loadouts.")
        .epic("Hero Editor & Wargear")
        .feature("Host Standalone & AI Hero Draft")
        .story("Ready Commit & Mode/Hero Isolation")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("blocker")
        .tag("cpp");

    Fake f;
    Init(&f);
    f.settings.host_profiles.solo[lss::HERO_CAPTAIN] = Profile(6u, 30u);
    f.origins.host_profiles.solo[lss::HERO_CAPTAIN] = lss::CONFIG_ORIGIN_VALID;
    const lss::LastStandSettings original = f.settings;

    lss::ui::HostEditorDraft draft;
    const char* why = nullptr;
    const lss::ui::HostEditorContext first = Context(LSS_MODE_SOLO, 11u, lss::HERO_FARSEER);
    const lss::ui::HostEditorContext second = Context(LSS_MODE_SOLO, 11u, lss::HERO_CAPTAIN);
    lss::HostHeroProfile view = {};

    allure::step("Stage level edits across Farseer and Captain in SOLO mode", [&]() {
        const bool began = draft.Begin(first, Ports(&f), &why);
        const bool setFarseer = draft.SetLevel(first, 1u, &why);
        const bool toCaptain = draft.SelectHero(second, &why);
        const bool readCaptain = draft.CopyCurrent(second, &view);
        const unsigned captainInitialLevel = view.level;
        const bool setCaptain = draft.SetLevel(second, 20u, &why);
        const bool backToFarseer = draft.SelectHero(first, &why);
        const bool readFarseer = draft.CopyCurrent(first, &view);
        allure::step("Verify multi-hero staging retention", [&]() {
            lss::test::CheckTrue("Begin SOLO draft succeeds", began);
            lss::test::CheckTrue("Set Farseer level 1 succeeds", setFarseer);
            lss::test::CheckTrue("Select Captain succeeds", toCaptain);
            lss::test::CheckTrue("Copy Captain stored profile succeeds", readCaptain);
            lss::test::CheckEq("Captain hydrated level is 6", captainInitialLevel, 6u);
            lss::test::CheckTrue("Set Captain level 20 succeeds", setCaptain);
            lss::test::CheckTrue("Return to Farseer succeeds", backToFarseer);
            lss::test::CheckTrue("Copy Farseer staged profile succeeds", readFarseer);
            lss::test::CheckEq("Farseer retained staged level 1", view.level, 1u);
        });
    });

    allure::step("Update Farseer gear, navigate stages, and commit via Ready", [&]() {
        const lss::HeroGear finalGear = Profile(1u, 40u).gear;
        const bool entered = draft.EnterGear(first, &why);
        const bool setGear = draft.SetGear(first, finalGear, &why);
        const bool back = draft.BackToHero(first, &why);
        const bool reentered = draft.EnterGear(first, &why);
        const unsigned commitsBeforeReady = f.commits;
        const bool readyOk = draft.Ready(first, &why);
        lss::test::AttachJson("Committed SOLO settings state", FakeDraftStateJson(f, draft));
        allure::step("Verify single atomic commit on Ready", [&]() {
            lss::test::CheckTrue("EnterGear succeeds", entered);
            lss::test::CheckTrue("SetGear succeeds", setGear);
            lss::test::CheckTrue("BackToHero succeeds", back);
            lss::test::CheckTrue("Re-enter gear succeeds", reentered);
            lss::test::CheckEq("Zero commits before Ready", commitsBeforeReady, 0u);
            lss::test::CheckTrue("Ready succeeds", readyOk);
            lss::test::CheckFalse("Draft inactive after Ready", draft.active());
            lss::test::CheckEq("Exactly 1 commit performed", f.commits, 1u);
        });
    });

    allure::step("Verify persisted SOLO profiles and untouched AI/companion settings", [&]() {
        lss::test::CheckTrue("SOLO Farseer has_loadout is true", f.settings.host_profiles.solo[lss::HERO_FARSEER].has_loadout);
        lss::test::CheckEq("SOLO Farseer level is 1", f.settings.host_profiles.solo[lss::HERO_FARSEER].level, 1u);
        lss::test::CheckEq("SOLO Farseer gear ordinal 0 is 40", f.settings.host_profiles.solo[lss::HERO_FARSEER].gear.ordinal[0], 40u);
        lss::test::CheckEq("SOLO Captain level is 20", f.settings.host_profiles.solo[lss::HERO_CAPTAIN].level, 20u);
        lss::test::CheckTrue("AI Shas'o Commander profile unchanged",
            lss::SameHostProfileValues(f.settings.host_profiles.ai[lss::HERO_SHAS_O_COMMANDER],
                                       original.host_profiles.ai[lss::HERO_SHAS_O_COMMANDER]));
        lss::test::CheckEq("Companion 0 level remains 8", f.settings.companions[0].level, 8u);
        lss::test::CheckEq("Companion 1 level remains 19", f.settings.companions[1].level, 19u);
    });

    allure::step("Reopen AI and SOLO drafts to verify mode isolation", [&]() {
        const lss::ui::HostEditorContext aiFirst = Context(LSS_MODE_AI, 12u, lss::HERO_FARSEER);
        const lss::ui::HostEditorContext soloAgain = Context(LSS_MODE_SOLO, 13u, lss::HERO_FARSEER);
        const bool aiBegan = draft.Begin(aiFirst, Ports(&f), &why);
        const bool aiRead = draft.CopyCurrent(aiFirst, &view);
        const unsigned aiLevel = view.level;
        const bool aiCancelled = draft.Cancel(aiFirst, &why);
        const bool soloBegan = draft.Begin(soloAgain, Ports(&f), &why);
        const bool soloRead = draft.CopyCurrent(soloAgain, &view);
        const unsigned soloLevel = view.level;
        const unsigned soloOrdinal0 = view.gear.ordinal[0];
        const bool soloCancelled = draft.Cancel(soloAgain, &why);
        allure::step("Verify independent mode recall", [&]() {
            lss::test::CheckTrue("AI draft opens", aiBegan);
            lss::test::CheckTrue("AI CopyCurrent succeeds", aiRead);
            lss::test::CheckEq("AI Farseer recalls native baseline level 12", aiLevel, 12u);
            lss::test::CheckTrue("AI Cancel succeeds", aiCancelled);
            lss::test::CheckTrue("SOLO draft reopens", soloBegan);
            lss::test::CheckTrue("SOLO CopyCurrent succeeds", soloRead);
            lss::test::CheckEq("SOLO Farseer recalls saved level 1", soloLevel, 1u);
            lss::test::CheckEq("SOLO Farseer recalls saved gear ordinal 40", soloOrdinal0, 40u);
            lss::test::CheckTrue("SOLO Cancel succeeds", soloCancelled);
        });
    });
}

TEST(HostEditorDraftTest, UntouchedVisitedBaselineStaysEphemeralWhileCurrentPersists) {
    allure::test()
        .name("Untouched visited hero baseline stays ephemeral while active baseline persists on Ready")
        .description(
            "When a player cycles through multiple heroes in the editor without changing one of them, only the active hero at Ready (plus any modified heroes) is saved to configuration.\n\n"
            "This test verifies that:\n\n"
            "1. visiting an unconfigured Hive Tyrant without making edits does not mark it dirty;\n"
            "2. returning to Farseer and confirming Ready saves Farseer while leaving Hive Tyrant absent.\n\n"
            "**Technical terms:**\n\n"
            "1. `HeroStage::dirty` — internal flag distinguishing edited heroes from merely previewed baselines.\n"
            "2. `Ready` — commit trigger persisting dirty heroes and the active hero.")
        .epic("Hero Editor & Wargear")
        .feature("Host Standalone & AI Hero Draft")
        .story("Ready Commit & Mode/Hero Isolation")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("normal")
        .tag("cpp");

    Fake untouched;
    Init(&untouched);
    lss::ui::HostEditorDraft draft;
    const char* why = nullptr;
    const lss::ui::HostEditorContext a = Context(LSS_MODE_SOLO, 3u, lss::HERO_FARSEER);
    const lss::ui::HostEditorContext b = Context(LSS_MODE_SOLO, 3u, lss::HERO_HIVE_TYRANT);

    allure::step("Preview Hive Tyrant without changes, return to Farseer, and confirm Ready", [&]() {
        const bool began = draft.Begin(a, Ports(&untouched), &why);
        const bool visitedB = draft.SelectHero(b, &why);
        const bool backToA = draft.SelectHero(a, &why);
        const bool entered = draft.EnterGear(a, &why);
        const bool ready = draft.Ready(a, &why);
        lss::test::AttachJson("Persisted profile flags after Ready", FakeDraftStateJson(untouched, draft));
        allure::step("Verify persistence selectivity", [&]() {
            lss::test::CheckTrue("Begin succeeds", began);
            lss::test::CheckTrue("Visit Hive Tyrant succeeds", visitedB);
            lss::test::CheckTrue("Return to Farseer succeeds", backToA);
            lss::test::CheckTrue("EnterGear succeeds", entered);
            lss::test::CheckTrue("Ready succeeds", ready);
            lss::test::CheckTrue("Active Farseer baseline persisted",
                untouched.settings.host_profiles.solo[lss::HERO_FARSEER].has_loadout);
            lss::test::CheckFalse("Untouched Hive Tyrant stayed ephemeral",
                untouched.settings.host_profiles.solo[lss::HERO_HIVE_TYRANT].has_loadout);
        });
    });
}

TEST(HostEditorDraftTest, RejectsPendingInvalidAndUnverifiedNativeSources) {
    allure::test()
        .name("Host draft rejects pending, invalid, and unverified native baseline sources on Begin")
        .description(
            "Before opening the hero editor, the draft must prove that stored configuration origins and gear validation states are trustworthy or obtain a verified native baseline.\n\n"
            "This test verifies that:\n\n"
            "1. a PENDING stored origin refuses Begin without falling back to a native baseline;\n"
            "2. an INVALID stored origin refuses Begin without calling baseline;\n"
            "3. PENDING gear validation refuses Begin even when the profile origin is VALID;\n"
            "4. an ABSENT origin refuses Begin when the native baseline port declines.\n\n"
            "**Technical terms:**\n\n"
            "1. `CONFIG_ORIGIN_PENDING` / `CONFIG_ORIGIN_INVALID` — unverified or malformed INI origin states.\n"
            "2. `CONFIG_PENDING` — unverified gear validation state.\n"
            "3. `baseline` — port supplying native game defaults for absent profiles.")
        .epic("Hero Editor & Wargear")
        .feature("Host Standalone & AI Hero Draft")
        .story("Source Validation, Refusal & Readback Integrity")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    Fake f;
    Init(&f);
    lss::ui::HostEditorDraft draft;
    const char* why = nullptr;
    const lss::ui::HostEditorContext c = Context(LSS_MODE_SOLO, 12u, lss::HERO_FARSEER);

    allure::step("Refuse Begin for PENDING stored profile origin", [&]() {
        f.origins.host_profiles.solo[lss::HERO_FARSEER] = lss::CONFIG_ORIGIN_PENDING;
        const bool began = draft.Begin(c, Ports(&f), &why);
        lss::test::CheckFalse("Begin returns false", began);
        lss::test::CheckEq("Baseline port not invoked", f.baselines, 0u);
        lss::test::CheckFalse("Draft stays inactive", draft.active());
    });

    allure::step("Refuse Begin for INVALID stored profile origin", [&]() {
        f.origins.host_profiles.solo[lss::HERO_FARSEER] = lss::CONFIG_ORIGIN_INVALID;
        const bool began = draft.Begin(c, Ports(&f), &why);
        lss::test::CheckFalse("Begin returns false", began);
        lss::test::CheckEq("Baseline port not invoked", f.baselines, 0u);
    });

    allure::step("Refuse Begin for PENDING gear despite VALID origin", [&]() {
        f.settings.host_profiles.solo[lss::HERO_FARSEER] = Profile(9u, 30u);
        f.settings.host_profiles.solo[lss::HERO_FARSEER].gear.validation = lss::CONFIG_PENDING;
        f.origins.host_profiles.solo[lss::HERO_FARSEER] = lss::CONFIG_ORIGIN_VALID;
        const bool began = draft.Begin(c, Ports(&f), &why);
        lss::test::CheckFalse("Begin returns false", began);
        lss::test::CheckFalse("Draft stays inactive", draft.active());
        lss::test::CheckEq("Baseline port not invoked", f.baselines, 0u);
    });

    allure::step("Refuse Begin when ABSENT origin fails native baseline verification", [&]() {
        f.settings.host_profiles.solo[lss::HERO_FARSEER] = lss::HostHeroProfile();
        f.origins.host_profiles.solo[lss::HERO_FARSEER] = lss::CONFIG_ORIGIN_ABSENT;
        f.baselineRefused = true;
        const bool began = draft.Begin(c, Ports(&f), &why);
        lss::test::AttachJson("Final state after Begin refusals", FakeDraftStateJson(f, draft));
        lss::test::CheckFalse("Begin returns false", began);
        lss::test::CheckFalse("Draft stays inactive", draft.active());
    });
}

TEST(HostEditorDraftTest, BlocksReentrancyAndInvalidNormalizationWithoutCorruptingDraft) {
    allure::test()
        .name("Host draft blocks callback reentrancy and preserves draft on invalid normalization")
        .description(
            "Port callbacks invoked during hero validation must not re-enter draft mutation, and invalid source or normalized gear must leave the staged draft intact.\n\n"
            "This test verifies that:\n\n"
            "1. re-entering SetLevel from inside the gear validation port is rejected;\n"
            "2. a source gear validation refusal blocks downleveling before calling normalize;\n"
            "3. an invalid normalized loadout is rejected and leaves the prior level and gear intact.\n\n"
            "**Technical terms:**\n\n"
            "1. `busy_` — reentrancy guard inside `HostEditorDraft`.\n"
            "2. `gear` port — callback validating source or normalized gear against native rules.")
        .epic("Hero Editor & Wargear")
        .feature("Host Standalone & AI Hero Draft")
        .story("Source Validation, Refusal & Readback Integrity")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    Fake f;
    Init(&f);
    lss::ui::HostEditorDraft draft;
    const char* why = nullptr;
    const lss::ui::HostEditorContext c = Context(LSS_MODE_SOLO, 12u, lss::HERO_FARSEER);

    allure::step("Open valid SOLO Farseer draft", [&]() {
        lss::test::CheckTrue("Begin succeeds", draft.Begin(c, Ports(&f), &why));
    });

    allure::step("Reject reentrant SetLevel inside borrowed gear port callback", [&]() {
        f.reenterDraft = &draft;
        f.reenterContext = c;
        const bool outerOk = draft.SetLevel(c, 12u, &why);
        lss::test::CheckTrue("Outer SetLevel succeeds", outerOk);
        lss::test::CheckFalse("Reentrant SetLevel rejected", f.reenterAccepted);
    });

    allure::step("Reject downlevel when source gear validation fails without calling normalize", [&]() {
        f.sourceRefused = true;
        const bool leveled = draft.SetLevel(c, 1u, &why);
        lss::test::CheckFalse("SetLevel returns false", leveled);
        lss::test::CheckEq("Normalization port not called", f.normalizations, 0u);
    });

    allure::step("Reject invalid normalized gear and preserve existing draft", [&]() {
        f.sourceRefused = false;
        f.normalizedInvalid = true;
        lss::HostHeroProfile view = {};
        const bool leveled = draft.SetLevel(c, 1u, &why);
        const bool copied = draft.CopyCurrent(c, &view);
        lss::test::AttachJson("Draft preserved after normalization failure", HostProfileJson(view));
        lss::test::CheckFalse("SetLevel returns false", leveled);
        lss::test::CheckTrue("CopyCurrent succeeds", copied);
        lss::test::CheckEq("Draft level remains 12", view.level, 12u);
        lss::test::CheckEq("Draft gear ordinal 0 remains 90", view.gear.ordinal[0], 90u);
    });
}

TEST(HostEditorDraftTest, FailedCommitWithoutSideEffectsRemainsCancellable) {
    allure::test()
        .name("Unchanged failed commit keeps draft active, unblocked, and cancellable")
        .description(
            "If saving on Ready fails cleanly without altering stored configuration, the player can safely cancel out of the editor without leaving an unverified owner.\n\n"
            "This test verifies that:\n\n"
            "1. a clean commit refusal fails Ready while keeping the draft active and unblocked;\n"
            "2. Cancel still succeeds afterwards and closes the draft.\n\n"
            "**Technical terms:**\n\n"
            "1. `blocked()` — draft lock state engaged only when post-commit configuration integrity is compromised.\n"
            "2. `Ready` / `Cancel` — commit and rollback entry points on `HostEditorDraft`.")
        .epic("Hero Editor & Wargear")
        .feature("Host Standalone & AI Hero Draft")
        .story("Source Validation, Refusal & Readback Integrity")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    Fake f;
    Init(&f);
    lss::ui::HostEditorDraft draft;
    const char* why = nullptr;
    const lss::ui::HostEditorContext c = Context(LSS_MODE_SOLO, 12u, lss::HERO_FARSEER);

    allure::step("Open draft, enter gear, and trigger clean commit refusal", [&]() {
        lss::test::CheckTrue("Begin succeeds", draft.Begin(c, Ports(&f), &why));
        lss::test::CheckTrue("EnterGear succeeds", draft.EnterGear(c, &why));
        f.commitRefused = true;
        const bool ready = draft.Ready(c, &why);
        allure::step("Verify unblocked failed-commit state and successful Cancel", [&]() {
            lss::test::CheckFalse("Ready fails", ready);
            lss::test::CheckTrue("Draft remains active", draft.active());
            lss::test::CheckFalse("Draft is not blocked", draft.blocked());
            lss::test::CheckTrue("Cancel succeeds", draft.Cancel(c, &why));
            lss::test::AttachJson("State after Cancel", FakeDraftStateJson(f, draft));
            lss::test::CheckFalse("Draft inactive after Cancel", draft.active());
        });
    });
}

enum class CommitFaultKind {
    MutatedFailedCommit,
    CorruptValueReadback,
    CorruptOriginReadback,
};

struct CommitFaultCase {
    const char* caseId;
    const char* label;
    CommitFaultKind fault;
};

[[maybe_unused]] void PrintTo(const CommitFaultCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

class HostDraftCommitIntegrityTest : public ::testing::TestWithParam<CommitFaultCase> {};

TEST_P(HostDraftCommitIntegrityTest, BlockingCommitOrReadbackFaultLocksDraftUntilAbandoned) {
    const CommitFaultCase& tc = GetParam();
    allure::test()
        .name(std::string("Failed or corrupt readback locks draft until Abandon: ") + tc.label)
        .description(
            "If a commit fails while mutating unrelated host data, or if post-commit readback reveals corrupted host settings or lost origins, the draft must refuse Ready and lock itself against silent Cancel.\n\n"
            "This test verifies that:\n\n"
            "1. Ready fails and sets the draft into the blocked state;\n"
            "2. Cancel is rejected while the draft is blocked;\n"
            "3. Abandon releases the in-memory draft owner.\n\n"
            "**Technical terms:**\n\n"
            "1. `blocked()` — latched integrity fault state on `HostEditorDraft`.\n"
            "2. `Abandon()` — explicit in-memory retirement after native owner cleanup.")
        .epic("Hero Editor & Wargear")
        .feature("Host Standalone & AI Hero Draft")
        .story("Source Validation, Refusal & Readback Integrity")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("blocker")
        .tag("cpp")
        .hiddenParameter("value", tc.caseId)
        .parameter("fault_mode", tc.label);

    Fake f;
    Init(&f);
    lss::ui::HostEditorDraft draft;
    const char* why = nullptr;
    const lss::ui::HostEditorContext c = Context(LSS_MODE_SOLO, 12u, lss::HERO_FARSEER);

    allure::step("Open draft and inject commit/readback integrity fault", [&]() {
        lss::test::CheckTrue("Begin succeeds", draft.Begin(c, Ports(&f), &why));
        lss::test::CheckTrue("EnterGear succeeds", draft.EnterGear(c, &why));
        switch (tc.fault) {
        case CommitFaultKind::MutatedFailedCommit:
            f.commitRefused = true;
            f.mutateFailedCommit = true;
            break;
        case CommitFaultKind::CorruptValueReadback:
            f.corruptReadback = true;
            break;
        case CommitFaultKind::CorruptOriginReadback:
            f.corruptReadbackOrigin = true;
            break;
        }
    });

    allure::step("Attempt Ready and verify blocked state until Abandon", [&]() {
        const bool ready = draft.Ready(c, &why);
        lss::test::AttachJson("Blocked draft state", FakeDraftStateJson(f, draft));
        lss::test::CheckFalse("Ready fails on integrity fault", ready);
        lss::test::CheckTrue("Draft enters blocked state", draft.blocked());
        lss::test::CheckFalse("Cancel refused while blocked", draft.Cancel(c, &why));
        draft.Abandon();
        lss::test::CheckFalse("Abandon releases active draft owner", draft.active());
    });
}

const std::vector<CommitFaultCase>& CommitFaultCases() {
    static const std::vector<CommitFaultCase> kCases = {
        { "mutated_failed_commit", "Failed commit mutates unrelated AI host profile", CommitFaultKind::MutatedFailedCommit },
        { "corrupt_value_readback", "Post-commit readback corrupts unrelated AI host level", CommitFaultKind::CorruptValueReadback },
        { "corrupt_origin_readback", "Post-commit readback loses unrelated AI host origin", CommitFaultKind::CorruptOriginReadback },
    };
    return kCases;
}

INSTANTIATE_TEST_SUITE_P(
    CommitIntegrityFaults,
    HostDraftCommitIntegrityTest,
    ::testing::ValuesIn(CommitFaultCases()),
    ::testing::PrintToStringParamName());

TEST(HostEditorDraftTest, StaleConfigurationRevisionRejectsEditsWithoutCommit) {
    allure::test()
        .name("External configuration revision change rejects edits without committing")
        .description(
            "If configuration changes behind the editor's back, any subsequent level edit is refused without committing stale data, and the draft can still be cancelled.\n\n"
            "This test verifies that:\n\n"
            "1. advancing the configuration revision externally causes SetLevel to fail;\n"
            "2. zero commits occur and Cancel cleans up the draft.\n\n"
            "**Technical terms:**\n\n"
            "1. `revision` — monotonic configuration version counter checked on edits and commits.")
        .epic("Hero Editor & Wargear")
        .feature("Host Standalone & AI Hero Draft")
        .story("Source Validation, Refusal & Readback Integrity")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    Fake stale;
    Init(&stale);
    lss::ui::HostEditorDraft draft;
    const char* why = nullptr;
    const lss::ui::HostEditorContext c = Context(LSS_MODE_SOLO, 12u, lss::HERO_FARSEER);

    allure::step("Open draft, bump stored revision, and verify SetLevel refusal + Cancel", [&]() {
        lss::test::CheckTrue("Begin succeeds", draft.Begin(c, Ports(&stale), &why));
        ++stale.revision;
        const bool setOk = draft.SetLevel(c, 5u, &why);
        const bool cancelOk = draft.Cancel(c, &why);
        lss::test::AttachJson("Stale revision draft state", FakeDraftStateJson(stale, draft));
        lss::test::CheckFalse("SetLevel fails on stale revision", setOk);
        lss::test::CheckEq("Zero commits performed", stale.commits, 0u);
        lss::test::CheckTrue("Cancel succeeds", cancelOk);
    });
}

TEST(HostEditorDraftTest, ProjectsValidSoloAndAiHostProfilesIntoIndependentFrozenBank) {
    allure::test()
        .name("Freeze projects valid SOLO and AI host profiles into an independent bank")
        .description(
            "When launching a local SOLO or AI match, the frozen host profile bank captures every hero's verified loadout for both modes as an immutable snapshot.\n\n"
            "This test verifies that:\n\n"
            "1. valid SOLO and AI Captain profiles project with complete ABI, mode, target, gear, and cell metadata;\n"
            "2. unconfigured heroes project strictly as ABSENT;\n"
            "3. subsequent edits to live settings do not mutate the frozen snapshot;\n"
            "4. freezing in AI mode retains the SOLO row cleanly.\n\n"
            "**Technical terms:**\n\n"
            "1. `LssFrozenHostProfileBankV1` — match-start frozen snapshot of SOLO and AI host profiles.\n"
            "2. `ProjectFrozenHostBank` — projection builder populating the frozen host bank.\n"
            "3. `LSS_FROZEN_HOST_ENTRY_VALID` / `LSS_FROZEN_HOST_ENTRY_ABSENT` — frozen slot validity states.")
        .epic("Hero Editor & Wargear")
        .feature("Host Standalone & AI Hero Draft")
        .story("Frozen Host Bank Projection & Snapshot Freshness")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("blocker")
        .tag("cpp");

    Fake f;
    Init(&f);
    const lss::HostHeroProfile captain = MakeCaptainFrozenProfile();
    f.settings.host_profiles.solo[lss::HERO_CAPTAIN] = captain;
    f.origins.host_profiles.solo[lss::HERO_CAPTAIN] = lss::CONFIG_ORIGIN_VALID;
    f.settings.host_profiles.ai[lss::HERO_CAPTAIN] = captain;
    f.settings.host_profiles.ai[lss::HERO_CAPTAIN].level = 18u;
    f.origins.host_profiles.ai[lss::HERO_CAPTAIN] = lss::CONFIG_ORIGIN_VALID;

    LssSessionStateV1 editable = MakeSoloEditableSession(12u);
    LssSessionStateV1 candidate = MakeSoloFreezeCandidate(12u);
    lss::ui::HostProfileFreezeInput input = {};
    input.mode = LSS_MODE_SOLO;
    input.editable_generation = 12u;
    input.configuration_revision = 5u;
    input.settings = &f.settings;
    input.origins = &f.origins;
    LssFrozenHostProfileBankV1 bank = {};

    allure::step("Project frozen host bank in SOLO mode and verify metadata", [&]() {
        const bool ok = lss::ui::ProjectFrozenHostBank(editable, candidate, input, &bank);
        const LssFrozenHostProfileV1& value = bank.profiles[0][lss::HERO_CAPTAIN].profile;
        lss::test::AttachJson("SOLO Captain frozen entry", FrozenEntryJson(bank.profiles[0][lss::HERO_CAPTAIN]));

        lss::test::CheckTrue("ProjectFrozenHostBank succeeds", ok);
        lss::test::CheckEq("Bank ABI version matches", bank.abi_version, LSS_FROZEN_HOST_BANK_ABI_V1);
        lss::test::CheckEq("Bank struct size matches", bank.struct_size, sizeof(bank));
        lss::test::CheckEq("Bank generation is 13", bank.generation, 13u);
        lss::test::CheckEq("Bank freeze_generation is 13", bank.freeze_generation, 13u);
        lss::test::CheckEq("Bank global_mode is SOLO", bank.global_mode, static_cast<unsigned>(LSS_MODE_SOLO));
        lss::test::CheckEq("Bank revision is 5", bank.configuration_revision, 5u);
        lss::test::CheckEq("SOLO Captain entry state is VALID", bank.profiles[0][lss::HERO_CAPTAIN].state, LSS_FROZEN_HOST_ENTRY_VALID);
        lss::test::CheckEq("Profile generation is 13", value.generation, 13u);
        lss::test::CheckEq("Profile freeze_generation is 13", value.freeze_generation, 13u);
        lss::test::CheckEq("Profile global_mode is SOLO", value.global_mode, static_cast<unsigned>(LSS_MODE_SOLO));
        lss::test::CheckEq("Profile target is local host human", value.target, LSS_HOST_TARGET_LOCAL_HOST_HUMAN_V1);
        lss::test::CheckEq("Profile hero_id is Captain", value.hero_id, static_cast<unsigned>(lss::HERO_CAPTAIN));
        lss::test::CheckEq("Profile present flag is 1", value.profile_present, 1u);
        lss::test::CheckEq("Profile level is 20", value.level, 20u);
        lss::test::CheckEq("Profile revision is 5", value.configuration_revision, 5u);
        lss::test::CheckEq("Gear count is 4", value.gear_count, 4u);
        lss::test::CheckEq("has_cells is 1", value.has_cells, 1u);
        lss::test::CheckEq("Gear 0 is 76", value.gear[0], 76u);
        lss::test::CheckEq("Gear 1 is 91", value.gear[1], 91u);
        lss::test::CheckEq("Gear 2 is 65", value.gear[2], 65u);
        lss::test::CheckEq("Gear 3 is 64", value.gear[3], 64u);
        lss::test::CheckEq("Cell 0 is 0", value.cells[0], 0u);
        lss::test::CheckEq("Cell 1 is 3", value.cells[1], 3u);
        lss::test::CheckEq("Cell 2 is 5", value.cells[2], 5u);
        lss::test::CheckEq("Cell 3 is 6", value.cells[3], 6u);
        lss::test::CheckEq("Unused gear[4] zero-padded", value.gear[4], 0u);
        lss::test::CheckEq("Unused cells[4] zero-padded", value.cells[4], 0u);
        lss::test::CheckEq("AI Captain entry state is VALID", bank.profiles[1][lss::HERO_CAPTAIN].state, LSS_FROZEN_HOST_ENTRY_VALID);
        lss::test::CheckEq("AI Captain level is 18", bank.profiles[1][lss::HERO_CAPTAIN].profile.level, 18u);
        lss::test::CheckEq("AI Captain mode is AI", bank.profiles[1][lss::HERO_CAPTAIN].profile.global_mode, static_cast<unsigned>(LSS_MODE_AI));
        lss::test::CheckEq("SOLO Farseer entry state is ABSENT", bank.profiles[0][lss::HERO_FARSEER].state, LSS_FROZEN_HOST_ENTRY_ABSENT);
        lss::test::CheckEq("SOLO Farseer origin is ABSENT", bank.profiles[0][lss::HERO_FARSEER].origin, static_cast<unsigned>(lss::CONFIG_ORIGIN_ABSENT));
    });

    allure::step("Verify frozen snapshot independence and AI mode projection", [&]() {
        const LssFrozenHostProfileV1& value = bank.profiles[0][lss::HERO_CAPTAIN].profile;
        f.settings.host_profiles.solo[lss::HERO_CAPTAIN].gear.ordinal[0] = 63u;
        lss::test::CheckEq("Frozen gear[0] remains 76 after settings mutation", value.gear[0], 76u);

        f.settings.host_profiles.solo[lss::HERO_CAPTAIN] = captain;
        candidate.global_mode = editable.global_mode = LSS_MODE_AI;
        input.mode = LSS_MODE_AI;
        f.settings.game_mode = LSS_MODE_AI;
        const bool aiOk = lss::ui::ProjectFrozenHostBank(editable, candidate, input, &bank);
        lss::test::AttachJson("AI Captain frozen entry", FrozenEntryJson(bank.profiles[1][lss::HERO_CAPTAIN]));
        lss::test::CheckTrue("AI mode freeze succeeds", aiOk);
        lss::test::CheckEq("Bank global_mode is AI", bank.global_mode, static_cast<unsigned>(LSS_MODE_AI));
        lss::test::CheckEq("AI Captain level is 18", bank.profiles[1][lss::HERO_CAPTAIN].profile.level, 18u);
        lss::test::CheckEq("SOLO Captain remains VALID", bank.profiles[0][lss::HERO_CAPTAIN].state, LSS_FROZEN_HOST_ENTRY_VALID);
    });
}

enum class FrozenEntryFaultKind {
    PendingOrigin,
    InvalidOrigin,
    PendingGearWithValidOrigin,
    AbsentOriginWithPresentData,
    DuplicateGearOrdinals,
    DuplicateGearCells,
    ZeroHeroLevel,
    MalformedGearCount,
};

struct FrozenEntryFaultCase {
    const char* caseId;
    const char* label;
    FrozenEntryFaultKind fault;
    unsigned expectedOrigin;
};

[[maybe_unused]] void PrintTo(const FrozenEntryFaultCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

class FrozenHostEntryRefusalTest : public ::testing::TestWithParam<FrozenEntryFaultCase> {};

TEST_P(FrozenHostEntryRefusalTest, IsolatesMalformedOrUnverifiedHostEntryWithoutRefusingBank) {
    const FrozenEntryFaultCase& tc = GetParam();
    allure::test()
        .name(std::string("Freeze isolates faulty AI host entry without failing bank: ") + tc.label)
        .description(
            "A single corrupted or unverified hero entry in configuration must be marked refused in the frozen bank without discarding valid entries for other heroes or modes.\n\n"
            "This test verifies that:\n\n"
            "1. ProjectFrozenHostBank succeeds overall when only the AI Captain entry is faulty;\n"
            "2. the faulty AI Captain entry is marked LSS_FROZEN_HOST_ENTRY_REFUSED with its raw origin preserved;\n"
            "3. the valid SOLO Captain entry remains LSS_FROZEN_HOST_ENTRY_VALID;\n"
            "4. malformed oversized gear counts only copy fixed-array entries safely.\n\n"
            "**Technical terms:**\n\n"
            "1. `LSS_FROZEN_HOST_ENTRY_REFUSED` — entry-level rejection state inside `LssFrozenHostProfileBankV1`.\n"
            "2. `gear_count` — raw stored gear count field bounded during fixed-array projection.")
        .epic("Hero Editor & Wargear")
        .feature("Host Standalone & AI Hero Draft")
        .story("Frozen Host Bank Projection & Snapshot Freshness")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp")
        .hiddenParameter("value", tc.caseId)
        .parameter("fault", tc.label);

    Fake f;
    Init(&f);
    const lss::HostHeroProfile captain = MakeCaptainFrozenProfile();
    f.settings.game_mode = LSS_MODE_AI;
    f.settings.host_profiles.solo[lss::HERO_CAPTAIN] = captain;
    f.origins.host_profiles.solo[lss::HERO_CAPTAIN] = lss::CONFIG_ORIGIN_VALID;
    f.settings.host_profiles.ai[lss::HERO_CAPTAIN] = captain;
    f.origins.host_profiles.ai[lss::HERO_CAPTAIN] = lss::CONFIG_ORIGIN_VALID;

    allure::step("Apply entry-level configuration fault to AI Captain", [&]() {
        switch (tc.fault) {
        case FrozenEntryFaultKind::PendingOrigin:
            f.origins.host_profiles.ai[lss::HERO_CAPTAIN] = lss::CONFIG_ORIGIN_PENDING;
            break;
        case FrozenEntryFaultKind::InvalidOrigin:
            f.origins.host_profiles.ai[lss::HERO_CAPTAIN] = lss::CONFIG_ORIGIN_INVALID;
            break;
        case FrozenEntryFaultKind::PendingGearWithValidOrigin:
            f.settings.host_profiles.ai[lss::HERO_CAPTAIN].gear.validation = lss::CONFIG_PENDING;
            break;
        case FrozenEntryFaultKind::AbsentOriginWithPresentData:
            f.origins.host_profiles.ai[lss::HERO_CAPTAIN] = lss::CONFIG_ORIGIN_ABSENT;
            break;
        case FrozenEntryFaultKind::DuplicateGearOrdinals:
            f.settings.host_profiles.ai[lss::HERO_CAPTAIN].gear.ordinal[1] = captain.gear.ordinal[0];
            break;
        case FrozenEntryFaultKind::DuplicateGearCells:
            f.settings.host_profiles.ai[lss::HERO_CAPTAIN].gear.cells[1] = captain.gear.cells[0];
            break;
        case FrozenEntryFaultKind::ZeroHeroLevel:
            f.settings.host_profiles.ai[lss::HERO_CAPTAIN].level = 0u;
            break;
        case FrozenEntryFaultKind::MalformedGearCount:
            f.settings.host_profiles.ai[lss::HERO_CAPTAIN].gear.count = 0xFFFFFFFFu;
            f.settings.host_profiles.ai[lss::HERO_CAPTAIN].gear.ordinal[6] = 123456u;
            break;
        }
    });

    LssSessionStateV1 editable = MakeSoloEditableSession(12u);
    editable.global_mode = LSS_MODE_AI;
    LssSessionStateV1 candidate = MakeSoloFreezeCandidate(12u);
    candidate.global_mode = LSS_MODE_AI;
    lss::ui::HostProfileFreezeInput input = {};
    input.mode = LSS_MODE_AI;
    input.editable_generation = 12u;
    input.configuration_revision = 5u;
    input.settings = &f.settings;
    input.origins = &f.origins;
    LssFrozenHostProfileBankV1 bank = {};

    allure::step("Project frozen bank and verify isolated entry refusal", [&]() {
        const bool ok = lss::ui::ProjectFrozenHostBank(editable, candidate, input, &bank);
        lss::test::AttachJson("Faulty AI Captain frozen entry", FrozenEntryJson(bank.profiles[1][lss::HERO_CAPTAIN]));

        lss::test::CheckTrue("Bank projection succeeds overall", ok);
        lss::test::CheckEq("AI Captain entry is REFUSED", bank.profiles[1][lss::HERO_CAPTAIN].state, LSS_FROZEN_HOST_ENTRY_REFUSED);
        lss::test::CheckEq("Raw origin preserved", bank.profiles[1][lss::HERO_CAPTAIN].origin, tc.expectedOrigin);
        lss::test::CheckEq("Valid SOLO Captain entry unaffected", bank.profiles[0][lss::HERO_CAPTAIN].state, LSS_FROZEN_HOST_ENTRY_VALID);
        if (tc.fault == FrozenEntryFaultKind::MalformedGearCount) {
            lss::test::CheckEq("Malformed gear_count preserved", bank.profiles[1][lss::HERO_CAPTAIN].profile.gear_count, 0xFFFFFFFFu);
            lss::test::CheckEq("Fixed gear array element 6 copied", bank.profiles[1][lss::HERO_CAPTAIN].profile.gear[6], 123456u);
        }
    });
}

const std::vector<FrozenEntryFaultCase>& FrozenEntryFaultCases() {
    static const std::vector<FrozenEntryFaultCase> kCases = {
        { "pending_origin", "Pending profile origin", FrozenEntryFaultKind::PendingOrigin, lss::CONFIG_ORIGIN_PENDING },
        { "invalid_origin", "Invalid profile origin", FrozenEntryFaultKind::InvalidOrigin, lss::CONFIG_ORIGIN_INVALID },
        { "pending_gear", "Pending gear validation with valid origin", FrozenEntryFaultKind::PendingGearWithValidOrigin, lss::CONFIG_ORIGIN_VALID },
        { "absent_origin_present_data", "Absent origin with present profile data", FrozenEntryFaultKind::AbsentOriginWithPresentData, lss::CONFIG_ORIGIN_ABSENT },
        { "duplicate_gear_ordinals", "Duplicate gear item ordinals", FrozenEntryFaultKind::DuplicateGearOrdinals, lss::CONFIG_ORIGIN_VALID },
        { "duplicate_gear_cells", "Duplicate gear slot cells", FrozenEntryFaultKind::DuplicateGearCells, lss::CONFIG_ORIGIN_VALID },
        { "zero_hero_level", "Hero level zero out of range", FrozenEntryFaultKind::ZeroHeroLevel, lss::CONFIG_ORIGIN_VALID },
        { "malformed_gear_count", "Malformed oversized gear count 0xFFFFFFFF", FrozenEntryFaultKind::MalformedGearCount, lss::CONFIG_ORIGIN_VALID },
    };
    return kCases;
}

INSTANTIATE_TEST_SUITE_P(
    FrozenHostEntryRefusals,
    FrozenHostEntryRefusalTest,
    ::testing::ValuesIn(FrozenEntryFaultCases()),
    ::testing::PrintToStringParamName());

TEST(HostEditorDraftTest, FreezeFreshnessComparisonAndBankLevelRefusals) {
    allure::test()
        .name("Freeze freshness comparison handles malformed counts and bank-level guards refuse stale or VANILLA freezes")
        .description(
            "Snapshot freshness helpers must safely compare even malformed snapshots without relying on unbounded counts, and bank projection must refuse stale generations, mode mismatches, or VANILLA launches.\n\n"
            "This test verifies that:\n\n"
            "1. SameFreezeSettings and SameFreezeOrigins compare equal on identical snapshots with gear.count = 0xFFFFFFFF;\n"
            "2. validation and origin changes are detected by freshness comparison;\n"
            "3. ProjectFrozenHostBank returns false on stale editable_generation, mode mismatch, and VANILLA mode.\n\n"
            "**Technical terms:**\n\n"
            "1. `SameFreezeSettings` / `SameFreezeOrigins` — fixed-layout snapshot equality helpers for freeze freshness.\n"
            "2. `LSS_START_VANILLA_SEARCH` — VANILLA matchmaking launch kind that must never project mod host gear.")
        .epic("Hero Editor & Wargear")
        .feature("Host Standalone & AI Hero Draft")
        .story("Frozen Host Bank Projection & Snapshot Freshness")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    Fake f;
    Init(&f);
    f.settings.game_mode = LSS_MODE_AI;
    f.settings.host_profiles.ai[lss::HERO_CAPTAIN] = MakeCaptainFrozenProfile();
    f.settings.host_profiles.ai[lss::HERO_CAPTAIN].gear.count = 0xFFFFFFFFu;
    f.settings.host_profiles.ai[lss::HERO_CAPTAIN].gear.ordinal[6] = 123456u;
    f.origins.host_profiles.ai[lss::HERO_CAPTAIN] = lss::CONFIG_ORIGIN_VALID;

    allure::step("Verify freshness equality and mutation detection on malformed snapshots", [&]() {
        const lss::LastStandSettings copy = f.settings;
        const lss::LastStandSettingsOrigins originCopy = f.origins;
        const bool sameSettingsBefore = lss::ui::SameFreezeSettings(copy, f.settings);
        const bool sameOriginsBefore = lss::ui::SameFreezeOrigins(originCopy, f.origins);

        f.settings.host_profiles.ai[lss::HERO_CAPTAIN].gear.validation = lss::CONFIG_REJECTED;
        f.origins.host_profiles.ai[lss::HERO_CAPTAIN] = lss::CONFIG_ORIGIN_PENDING;
        const bool sameSettingsAfter = lss::ui::SameFreezeSettings(copy, f.settings);
        const bool sameOriginsAfter = lss::ui::SameFreezeOrigins(originCopy, f.origins);

        lss::test::CheckTrue("Identical malformed settings compare equal", sameSettingsBefore);
        lss::test::CheckTrue("Identical origins compare equal", sameOriginsBefore);
        lss::test::CheckFalse("Validation change detected", sameSettingsAfter);
        lss::test::CheckFalse("Origin change detected", sameOriginsAfter);
    });

    allure::step("Verify bank-level refusals for stale generation, mode mismatch, and VANILLA", [&]() {
        LssSessionStateV1 editable = MakeSoloEditableSession(12u);
        editable.global_mode = LSS_MODE_AI;
        LssSessionStateV1 candidate = MakeSoloFreezeCandidate(12u);
        candidate.global_mode = LSS_MODE_AI;
        lss::ui::HostProfileFreezeInput input = {};
        input.mode = LSS_MODE_AI;
        input.editable_generation = 11u;
        input.configuration_revision = 5u;
        input.settings = &f.settings;
        input.origins = &f.origins;
        LssFrozenHostProfileBankV1 bank = {};

        const bool staleGenOk = lss::ui::ProjectFrozenHostBank(editable, candidate, input, &bank);
        input.editable_generation = 12u;
        input.mode = LSS_MODE_SOLO;
        const bool modeMismatchOk = lss::ui::ProjectFrozenHostBank(editable, candidate, input, &bank);
        candidate.start_kind = LSS_START_VANILLA_SEARCH;
        candidate.global_mode = LSS_MODE_VANILLA;
        input.mode = LSS_MODE_VANILLA;
        const bool vanillaOk = lss::ui::ProjectFrozenHostBank(editable, candidate, input, &bank);

        std::ostringstream oss;
        oss << "{\"stale_gen_ok\":" << (staleGenOk ? "true" : "false")
            << ",\"mode_mismatch_ok\":" << (modeMismatchOk ? "true" : "false")
            << ",\"vanilla_ok\":" << (vanillaOk ? "true" : "false") << "}";
        lss::test::AttachJson("Bank-level refusal outcomes", oss.str());

        lss::test::CheckFalse("Stale editable generation refused", staleGenOk);
        lss::test::CheckFalse("Mode mismatch refused", modeMismatchOk);
        lss::test::CheckFalse("VANILLA never projects mod host gear", vanillaOk);
    });
}

TEST(HostEditorDraftTest, ValidatesEditorSuppliedNativeGearRulesAndLayouts) {
    allure::test()
        .name("Native gear profile validation supports editor-supplied heroes, items, and slots")
        .description(
            "When an add-on roster such as Final Stand supplies additional hero IDs, item ordinals, and slot layouts at runtime, native gear validation enforces those supplied rules alongside uniqueness and cell checks.\n\n"
            "This test verifies that:\n\n"
            "1. editor-supplied hero ID 9, ordinals 70001/70002, and cells 8/12 pass at unlock level 17;\n"
            "2. insufficient unlock level (16) and wrong hero ID (8) are rejected;\n"
            "3. swapped slot cells and duplicate item ordinals are rejected.\n\n"
            "**Technical terms:**\n\n"
            "1. `NativeGearProfileRules` — callback-driven gear catalogue interface extending beyond standalone Retribution IDs.\n"
            "2. `NativeGearProfileValid` — validator verifying hero ownership, unlock level, slot class layout, and item uniqueness.")
        .epic("Hero Editor & Wargear")
        .feature("Host Standalone & AI Hero Draft")
        .story("Editor-Supplied Native Gear Catalogue Validation")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    constexpr unsigned hero = 9u;
    const lss::ui::NativeGearProfileRule supplied[] = {
        { 70001u, hero, 3u, lss::ui::NATIVE_GEAR_ARMOR },
        { 70002u, hero, 17u, lss::ui::NATIVE_GEAR_MAIN },
    };
    const lss::ui::NativeGearProfileRules rules = {
        supplied,
        [](const void* context, unsigned, unsigned ordinal, lss::ui::NativeGearProfileRule* rule) {
            const auto* catalogue = static_cast<const lss::ui::NativeGearProfileRule*>(context);
            for (unsigned index = 0u; index < 2u; ++index) {
                if (catalogue[index].ordinal != ordinal) {
                    continue;
                }
                *rule = catalogue[index];
                return true;
            }
            return false;
        },
        [](const void*, unsigned, unsigned cell, lss::ui::NativeGearCellClass slot) {
            return (cell == 8u && slot == lss::ui::NATIVE_GEAR_ARMOR) ||
                   (cell == 12u && slot == lss::ui::NATIVE_GEAR_MAIN);
        },
    };

    const unsigned gear[] = { 70001u, 70002u };
    const unsigned cells[] = { 8u, 12u };
    const unsigned wrongCells[] = { 12u, 8u };
    const unsigned duplicateGear[] = { 70001u, 70001u };

    allure::step("Validate supplied hero, unlock level, slot layout, and uniqueness rules", [&]() {
        const bool valid = lss::ui::NativeGearProfileValid(rules, hero, 17u, gear, cells, 2u);
        const bool lowLevel = lss::ui::NativeGearProfileValid(rules, hero, 16u, gear, cells, 2u);
        const bool wrongHero = lss::ui::NativeGearProfileValid(rules, hero - 1u, 17u, gear, cells, 2u);
        const bool badCells = lss::ui::NativeGearProfileValid(rules, hero, 17u, gear, wrongCells, 2u);
        const bool dupGear = lss::ui::NativeGearProfileValid(rules, hero, 17u, duplicateGear, nullptr, 2u);

        std::ostringstream oss;
        oss << "{\"valid\":" << (valid ? "true" : "false")
            << ",\"low_level\":" << (lowLevel ? "true" : "false")
            << ",\"wrong_hero\":" << (wrongHero ? "true" : "false")
            << ",\"bad_cells\":" << (badCells ? "true" : "false")
            << ",\"dup_gear\":" << (dupGear ? "true" : "false") << "}";
        lss::test::AttachJson("Editor-supplied native gear validation matrix", oss.str());

        lss::test::CheckTrue("Extended hero 9, items 70001/70002, and cells 8/12 pass", valid);
        lss::test::CheckFalse("Unlock level 16 < 17 rejected", lowLevel);
        lss::test::CheckFalse("Wrong hero 8 != 9 rejected", wrongHero);
        lss::test::CheckFalse("Swapped cells {12, 8} rejected", badCells);
        lss::test::CheckFalse("Duplicate item ordinal rejected", dupGear);
    });
}

}  // namespace
