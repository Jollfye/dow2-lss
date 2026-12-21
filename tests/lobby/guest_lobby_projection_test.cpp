#include "tests/support/allure_test_helpers.h"
#include "../../src/ui/lobby/guest_lobby_projection.h"

#include <cstring>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckTrue;
using lss::test::JsonEscape;
using lss::ui::ComputePartySlotLayout;
using lss::ui::GuestLobbyViewInput;
using lss::ui::GuestLobbyViewProjection;
using lss::ui::GuestMirrorRepaintState;
using lss::ui::MirroredCellsChanged;
using lss::ui::PartySlotLayoutProjection;
using lss::ui::ProjectGuestLobbyView;
using lss::ui::ShouldRepaintGuestMirror;

std::string FormatProjectionJson(const GuestLobbyViewProjection& p) {
    std::ostringstream oss;
    oss << "{"
        << "\"guest_read_only\":" << (p.guestReadOnly ? "true" : "false") << ","
        << "\"ai_composition_blocked\":" << (p.aiCompositionBlocked ? "true" : "false") << ","
        << "\"hide_row1\":" << (p.hideRow1 ? "true" : "false") << ","
        << "\"swap_rows\":" << (p.swapRows ? "true" : "false") << ","
        << "\"hide_open_arrows\":[" << (p.hideOpenArrows[0] ? "true" : "false")
        << "," << (p.hideOpenArrows[1] ? "true" : "false") << "],"
        << "\"show_level_dropdowns\":" << (p.showLevelDropdowns ? "true" : "false") << ","
        << "\"party_invite_allowed\":" << (p.partyInviteAllowed ? "true" : "false") << ","
        << "\"desired_mode\":" << p.desiredMode << ","
        << "\"mode_item\":" << p.modeItem << ","
        << "\"slot_items\":[" << p.slotItems[0] << "," << p.slotItems[1] << "],"
        << "\"slot_levels\":[" << p.slotLevels[0] << "," << p.slotLevels[1] << "],"
        << "\"mirrored_hero_idx\":[" << p.mirroredHeroIdx[0] << "," << p.mirroredHeroIdx[1] << "],"
        << "\"mirrored_custom_ready\":[" << (p.mirroredCustomReady[0] ? "true" : "false")
        << "," << (p.mirroredCustomReady[1] ? "true" : "false") << "],"
        << "\"validity\":" << p.mirroredSession.validity
        << "}";
    return oss.str();
}

TEST(GuestLobbyProjectionTest, NonGuestAndNonAiGuestFallbackModes) {
    allure::test()
        .name("Host remains interactive while guest in VANILLA, SOLO, or incompatible host mirrors VANILLA")
        .description(
            "In multiplayer lobbies, only the host edits the mode and AI companion lineup; guests see a read-only mirror of the host's configuration and fall back to VANILLA if the host is in VANILLA/SOLO or lacks compatible LSS sync.\n\n"
            "This test verifies that:\n\n"
            "1. when `isGuest == false`, the lobby remains interactive with level dropdowns enabled;\n"
            "2. a guest joined to a compatible `VANILLA` host mirrors `LSS_MODE_VANILLA` (`modeItem = 0`), enables party invites, and hides custom edit hints;\n"
            "3. a guest joined to an incompatible (`hostCompat == false`) or `SOLO` host safely falls back to read-only `VANILLA`.\n\n"
            "**Technical terms:**\n\n"
            "1. `ProjectGuestLobbyView` — pure projection computing read-only guest UI flags and mirrored `LssSessionStateV1`.\n"
            "2. `hostCompat` — boolean indicating whether the remote host advertised a compatible mod handshake.\n"
            "3. `partyInviteAllowed` — enabled only when the host is in `VANILLA` mode.")
        .epic("Lobby & Session Rules")
        .feature("Guest Read-Only Lobby Projection")
        .story("Host interactivity and VANILLA/incompatible fallback")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp");

    allure::step("Verify non-guest input preserves interactive lobby controls", [&]() {
        GuestLobbyViewInput hostIn = {};
        hostIn.isGuest = false;
        hostIn.memberCount = 2u;
        const GuestLobbyViewProjection hostProj = ProjectGuestLobbyView(hostIn);
        AttachJson("Non-guest projection", FormatProjectionJson(hostProj));

        CheckFalse("guestReadOnly is false for host", hostProj.guestReadOnly);
        CheckTrue("showLevelDropdowns is true for host", hostProj.showLevelDropdowns);
        CheckFalse("hideCustomEditHint is false for host", hostProj.hideCustomEditHint);
    });

    allure::step("Verify compatible VANILLA guest projection", [&]() {
        GuestLobbyViewInput guestVanilla = {};
        guestVanilla.isGuest = true;
        guestVanilla.memberCount = 2u;
        guestVanilla.hostGlobalMode = LSS_MODE_VANILLA;
        guestVanilla.hostCompat = true;
        const GuestLobbyViewProjection proj = ProjectGuestLobbyView(guestVanilla);
        AttachJson("Compatible VANILLA guest projection", FormatProjectionJson(proj));

        CheckTrue("guestReadOnly is true", proj.guestReadOnly);
        CheckFalse("aiCompositionBlocked is false", proj.aiCompositionBlocked);
        CheckFalse("showLevelDropdowns is false", proj.showLevelDropdowns);
        CheckTrue("hideCustomEditHint is true", proj.hideCustomEditHint);
        CheckTrue("partyInviteAllowed is true", proj.partyInviteAllowed);
        CheckEq("desiredMode is LSS_MODE_VANILLA", proj.desiredMode, static_cast<unsigned>(LSS_MODE_VANILLA));
        CheckEq("modeItem is 0", proj.modeItem, 0u);
        CheckFalse("hideRow1 is false", proj.hideRow1);
        CheckFalse("swapRows is false", proj.swapRows);
        CheckEq("mirroredSession.global_mode is LSS_MODE_VANILLA",
                proj.mirroredSession.global_mode, static_cast<unsigned>(LSS_MODE_VANILLA));
    });

    allure::step("Verify incompatible AI host and SOLO host fall back to read-only VANILLA", [&]() {
        GuestLobbyViewInput incompatAi = {};
        incompatAi.isGuest = true;
        incompatAi.memberCount = 2u;
        incompatAi.hostGlobalMode = LSS_MODE_AI;
        incompatAi.hostCompat = false;
        const GuestLobbyViewProjection incompatProj = ProjectGuestLobbyView(incompatAi);
        AttachJson("Incompatible host fallback projection", FormatProjectionJson(incompatProj));

        CheckTrue("Incompatible guest stays read-only", incompatProj.guestReadOnly);
        CheckEq("Incompatible host falls back to VANILLA",
                incompatProj.desiredMode, static_cast<unsigned>(LSS_MODE_VANILLA));
        CheckFalse("aiCompositionBlocked is false on fallback", incompatProj.aiCompositionBlocked);

        GuestLobbyViewInput soloHost = incompatAi;
        soloHost.hostCompat = true;
        soloHost.hostGlobalMode = LSS_MODE_SOLO;
        const GuestLobbyViewProjection soloProj = ProjectGuestLobbyView(soloHost);
        CheckEq("SOLO host falls back to VANILLA for guest",
                soloProj.desiredMode, static_cast<unsigned>(LSS_MODE_VANILLA));
    });
}

TEST(GuestLobbyProjectionTest, MirrorsZeroItemCustomAndSwappedOpenSlot) {
    allure::test()
        .name("Guest mirrors zero-item custom companion and swapped OPEN slot ordering")
        .description(
            "When a host configures a custom AI companion with zero wargear items or places the OPEN human seat in slot 1, the guest view must mirror the exact slot kinds, levels, custom readiness, and row-swap layout.\n\n"
            "This test verifies that:\n\n"
            "1. `[OPEN, AI_CUSTOM(0-item Farseer, level 14, customReady=true)]` sets `aiCompositionBlocked`, blocks party invites, keeps `swapRows == false`, and sets `LSS_SNAPSHOT_CUSTOM_COMPLETE`;\n"
            "2. `[AI_RANDOM(level 11), OPEN]` sets `hideRow1 = true` and `swapRows = true` with `slotItems = {1, 4}` and `slotLevels[0] = 11`.\n\n"
            "**Technical terms:**\n\n"
            "1. `LSS_SNAPSHOT_CUSTOM_COMPLETE` — session validity flag set when all custom AI slots are ready.\n"
            "2. `swapRows` — UI flag swapping companion rows 1 and 2 when the OPEN seat occupies slot 1.\n"
            "3. `slotItems` — dropdown indices (`1 = RANDOM`, `2 = CUSTOM`, `3 = EMPTY`, `4 = OPEN`).")
        .epic("Lobby & Session Rules")
        .feature("Guest Read-Only Lobby Projection")
        .story("AI slot mirroring and OPEN-slot row swapping")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp");

    allure::step("Mirror [OPEN, 0-item AI_CUSTOM Farseer level 14]", [&]() {
        GuestLobbyViewInput in = {};
        in.isGuest = true;
        in.memberCount = 2u;
        in.hostGlobalMode = LSS_MODE_AI;
        in.hostCompat = true;
        in.hostSlotsValid = true;
        in.hostSlots[0].kind = LSS_SLOT_OPEN;
        in.hostSlots[1].kind = LSS_SLOT_AI_CUSTOM;
        in.hostSlots[1].level = 14u;
        in.hostSlots[1].heroIndex = lss::HERO_FARSEER;
        in.hostSlots[1].customReady = true;
        in.hostSlots[1].gearCount = 0u;
        in.hostSlots[1].hasCells = true;

        const GuestLobbyViewProjection proj = ProjectGuestLobbyView(in);
        AttachJson("Zero-item custom projection", FormatProjectionJson(proj));

        CheckTrue("guestReadOnly is true", proj.guestReadOnly);
        CheckTrue("aiCompositionBlocked is true", proj.aiCompositionBlocked);
        CheckTrue("hideCustomEditHint is true", proj.hideCustomEditHint);
        CheckFalse("showLevelDropdowns is false", proj.showLevelDropdowns);
        CheckFalse("partyInviteAllowed is false", proj.partyInviteAllowed);
        CheckEq("desiredMode is LSS_MODE_AI", proj.desiredMode, static_cast<unsigned>(LSS_MODE_AI));
        CheckEq("modeItem is 2", proj.modeItem, 2u);
        CheckTrue("hideRow1 is true", proj.hideRow1);
        CheckFalse("swapRows is false", proj.swapRows);
        CheckEq("slotItems[0] is 4 (OPEN)", proj.slotItems[0], 4u);
        CheckEq("slotItems[1] is 2 (AI_CUSTOM)", proj.slotItems[1], 2u);
        CheckEq("slotLevels[1] is 14", proj.slotLevels[1], 14u);
        CheckTrue("mirroredCustomReady[1] is true", proj.mirroredCustomReady[1]);
        CheckEq("mirroredHeroIdx[1] is HERO_FARSEER",
                proj.mirroredHeroIdx[1], static_cast<unsigned>(lss::HERO_FARSEER));
        CheckTrue("LSS_SNAPSHOT_CUSTOM_COMPLETE flag is set",
                  (proj.mirroredSession.validity & LSS_SNAPSHOT_CUSTOM_COMPLETE) != 0u);
        CheckEq("mirrored slot 1 kind is LSS_SLOT_AI_CUSTOM",
                static_cast<unsigned>(proj.mirroredSession.slots[1].kind),
                static_cast<unsigned>(LSS_SLOT_AI_CUSTOM));
        CheckEq("mirrored slot 1 gear_count is 0", proj.mirroredSession.slots[1].gear_count, 0u);
        CheckEq("mirrored slot 1 hero token is farseer",
                std::string(proj.mirroredSession.slots[1].hero), std::string("farseer"));
    });

    allure::step("Mirror [AI_RANDOM level 11, OPEN] with row swap", [&]() {
        GuestLobbyViewInput swapped = {};
        swapped.isGuest = true;
        swapped.memberCount = 2u;
        swapped.hostGlobalMode = LSS_MODE_AI;
        swapped.hostCompat = true;
        swapped.hostSlotsValid = true;
        swapped.hostSlots[0].kind = LSS_SLOT_AI_RANDOM;
        swapped.hostSlots[0].level = 11u;
        swapped.hostSlots[1].kind = LSS_SLOT_OPEN;

        const GuestLobbyViewProjection proj = ProjectGuestLobbyView(swapped);
        AttachJson("Swapped [AI_RANDOM, OPEN] projection", FormatProjectionJson(proj));

        CheckTrue("hideRow1 is true", proj.hideRow1);
        CheckTrue("swapRows is true", proj.swapRows);
        CheckEq("slotItems[0] is 1 (AI_RANDOM)", proj.slotItems[0], 1u);
        CheckEq("slotItems[1] is 4 (OPEN)", proj.slotItems[1], 4u);
        CheckEq("slotLevels[0] is 11", proj.slotLevels[0], 11u);
    });
}

struct PartyLayoutCase {
    const char* caseId;
    const char* title;
    unsigned memberCount;
    bool localIsHost;
    unsigned slot0Item;
    unsigned slot1Item;
    bool hostSlotsValid;
    bool expectHideRow1;
    bool expectSwapRows;
    bool expectHideArrow0;
    bool expectHideArrow1;
};

inline void PrintTo(const PartyLayoutCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

struct PartyLayoutParamName {
    std::string operator()(const ::testing::TestParamInfo<PartyLayoutCase>& info) const {
        return info.param.caseId;
    }
};

std::vector<PartyLayoutCase> BuildPartyLayoutCases() {
    return {
        {
            "TwoHumans_Host_OpenOpen",
            "2-human host OPEN+OPEN hides occupied slot 0 arrows while keeping slot 1 editable",
            2u, true, 4u, 4u, true, true, false, true, false
        },
        {
            "TwoHumans_Guest_OpenOpen",
            "2-human guest OPEN+OPEN hides slot 0 arrows without locking slot 1 arrows",
            2u, false, 4u, 4u, true, true, false, true, false
        },
        {
            "TwoHumans_Guest_RandomOpen",
            "2-human guest AI_RANDOM+OPEN swaps rows and hides slot 1 arrows",
            2u, false, 1u, 4u, true, true, true, false, true
        },
        {
            "ThreeHumans_Host_OpenOpen",
            "3-human host OPEN+OPEN keeps both human rows visible and hides both arrow pairs",
            3u, true, 4u, 4u, true, false, false, true, true
        },
        {
            "ThreeHumans_Guest_ExplicitOpenOpen",
            "3-human guest explicit OPEN+OPEN keeps both rows visible and hides both arrow pairs",
            3u, false, 4u, 4u, true, false, false, true, true
        },
        {
            "ThreeHumans_Guest_InvalidFallbackOpenOpen",
            "3-human guest invalid-slots fallback defaults to OPEN+OPEN without hiding row 1",
            3u, false, 4u, 4u, false, false, false, true, true
        },
        {
            "OneHuman_Host_OpenOpen",
            "1-human host OPEN+OPEN keeps both rows visible and both arrow pairs editable",
            1u, true, 4u, 4u, true, false, false, false, false
        },
    };
}

class PartySlotLayoutSuite : public ::testing::TestWithParam<PartyLayoutCase> {};

TEST_P(PartySlotLayoutSuite, ComputesRowVisibilityAndOpenArrowSuppression) {
    const PartyLayoutCase& tc = GetParam();
    allure::test()
        .name(tc.title)
        .description(
            "In a 2- or 3-human lobby, OPEN slots occupied by joining players hide their companion selector arrows and collapse the extra row when only one human companion slot is filled.\n\n"
            "This test verifies that:\n\n"
            "1. `ComputePartySlotLayout` computes the exact `hideRow1`, `swapRows`, and `hideOpenArrows` flags for the party size and slot items;\n"
            "2. when `localIsHost == false`, `ProjectGuestLobbyView` produces matching layout visibility and fallback `OPEN+OPEN` slot items when `hostSlotsValid == false`.\n\n"
            "**Technical terms:**\n\n"
            "1. `ComputePartySlotLayout` — pure layout function mapping party size and slot items to row visibility and arrow suppression.\n"
            "2. `hideRow1` — collapses the extra companion row when an OPEN slot hosts the second human player.\n"
            "3. `hideOpenArrows[2]` — suppresses dropdown arrows on OPEN slots occupied by connected humans.")
        .epic("Lobby & Session Rules")
        .feature("Guest Read-Only Lobby Projection")
        .story("Party slot layout and OPEN-arrow suppression")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("normal")
        .tag("cpp")
        .parameter("scenario", tc.caseId)
        .parameter("members", std::to_string(tc.memberCount))
        .parameter("role", tc.localIsHost ? "host" : "guest")
        .hiddenParameter("value", tc.caseId);

    allure::step("Evaluate ComputePartySlotLayout", [&]() {
        const PartySlotLayoutProjection layout =
            ComputePartySlotLayout(tc.memberCount, tc.localIsHost, tc.slot0Item, tc.slot1Item);

        std::ostringstream oss;
        oss << "{"
            << "\"members\":" << tc.memberCount << ","
            << "\"local_is_host\":" << (tc.localIsHost ? "true" : "false") << ","
            << "\"slot_items\":[" << tc.slot0Item << "," << tc.slot1Item << "],"
            << "\"hide_row1\":" << (layout.hideRow1 ? "true" : "false") << ","
            << "\"swap_rows\":" << (layout.swapRows ? "true" : "false") << ","
            << "\"hide_open_arrows\":[" << (layout.hideOpenArrows[0] ? "true" : "false")
            << "," << (layout.hideOpenArrows[1] ? "true" : "false") << "]"
            << "}";
        AttachJson("Party slot layout projection", oss.str());

        CheckEq("hideRow1 equals expected", layout.hideRow1, tc.expectHideRow1);
        CheckEq("swapRows equals expected", layout.swapRows, tc.expectSwapRows);
        CheckEq("hideOpenArrows[0] equals expected", layout.hideOpenArrows[0], tc.expectHideArrow0);
        CheckEq("hideOpenArrows[1] equals expected", layout.hideOpenArrows[1], tc.expectHideArrow1);
    });

    if (!tc.localIsHost) {
        allure::step("Verify ProjectGuestLobbyView matches layout for guest", [&]() {
            GuestLobbyViewInput input = {};
            input.isGuest = true;
            input.memberCount = tc.memberCount;
            input.hostGlobalMode = LSS_MODE_AI;
            input.hostCompat = true;
            input.hostSlotsValid = tc.hostSlotsValid;
            if (tc.hostSlotsValid) {
                input.hostSlots[0].kind = lss::ui::SlotKindFromItem(tc.slot0Item);
                input.hostSlots[1].kind = lss::ui::SlotKindFromItem(tc.slot1Item);
            }
            const GuestLobbyViewProjection proj = ProjectGuestLobbyView(input);
            AttachJson("Guest projection layout", FormatProjectionJson(proj));

            CheckEq("Guest hideRow1 matches expected", proj.hideRow1, tc.expectHideRow1);
            CheckEq("Guest swapRows matches expected", proj.swapRows, tc.expectSwapRows);
            CheckEq("Guest hideOpenArrows[0] matches expected", proj.hideOpenArrows[0], tc.expectHideArrow0);
            CheckEq("Guest hideOpenArrows[1] matches expected", proj.hideOpenArrows[1], tc.expectHideArrow1);
            if (!tc.hostSlotsValid) {
                CheckEq("Fallback slotItems[0] is 4 (OPEN)", proj.slotItems[0], 4u);
                CheckEq("Fallback slotItems[1] is 4 (OPEN)", proj.slotItems[1], 4u);
            }
        });
    }
}

INSTANTIATE_TEST_SUITE_P(
    PartyLayouts,
    PartySlotLayoutSuite,
    ::testing::ValuesIn(BuildPartyLayoutCases()),
    PartyLayoutParamName());

TEST(GuestLobbyProjectionTest, RepaintAndMirroredCellDirtyDetection) {
    allure::test()
        .name("Guest mirror repaint and cell-sync checks avoid redundant UI updates")
        .description(
            "Polling the guest lobby mirror every frame must only trigger a UI repaint or cell-icon sync when the form, mode, slot items, levels, row flags, or mirrored wargear cells actually change.\n\n"
            "This test verifies that:\n\n"
            "1. `ShouldRepaintGuestMirror` returns `true` on initial uninitialized state, `false` when all synced fields match, and `true` when `lockBothOpen` or a companion level changes;\n"
            "2. `MirroredCellsChanged` returns `false` when cell state matches and `true` when `mirroredCustomReady` transitions.\n\n"
            "**Technical terms:**\n\n"
            "1. `ShouldRepaintGuestMirror` — dirty-check predicate gating UI dropdown repaints.\n"
            "2. `MirroredCellsChanged` — dirty-check predicate gating companion wargear cell icon refreshes.")
        .epic("Lobby & Session Rules")
        .feature("Guest Read-Only Lobby Projection")
        .story("Repaint and mirrored cell dirty detection")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("normal")
        .tag("cpp");

    GuestLobbyViewInput threeGuest = {};
    threeGuest.isGuest = true;
    threeGuest.memberCount = 3u;
    threeGuest.hostGlobalMode = LSS_MODE_AI;
    threeGuest.hostCompat = true;
    threeGuest.hostSlotsValid = false;
    const GuestLobbyViewProjection threeProj = ProjectGuestLobbyView(threeGuest);

    GuestMirrorRepaintState state = {};
    constexpr unsigned kAllCompanionControls = 7u;

    allure::step("Verify ShouldRepaintGuestMirror transitions", [&]() {
        CheckTrue("Initial inactive mirror requires repaint",
                  ShouldRepaintGuestMirror(state, 0x10u, 0x20u, 1u, threeProj, kAllCompanionControls));

        state.active = true;
        state.form = 0x10u;
        state.movie = 0x20u;
        state.selectCount = 1u;
        state.syncedMode = threeProj.desiredMode;
        state.syncedSlotItems[0] = threeProj.slotItems[0];
        state.syncedSlotItems[1] = threeProj.slotItems[1];
        state.syncedSlotLevels[0] = threeProj.slotLevels[0];
        state.syncedSlotLevels[1] = threeProj.slotLevels[1];
        state.syncedHideRow1 = threeProj.hideRow1;
        state.syncedSwapRows = threeProj.swapRows;
        state.syncedLockBothOpen = threeProj.hideOpenArrows[0] && threeProj.hideOpenArrows[1];
        state.syncedCompanionControls = kAllCompanionControls;

        CheckFalse("Unchanged state suppresses redundant repaint",
                   ShouldRepaintGuestMirror(state, 0x10u, 0x20u, 1u, threeProj, kAllCompanionControls));

        GuestLobbyViewProjection lockChanged = threeProj;
        lockChanged.hideOpenArrows[1] = false;
        CheckTrue("lockBothOpen transition triggers repaint",
                  ShouldRepaintGuestMirror(state, 0x10u, 0x20u, 1u, lockChanged, kAllCompanionControls));

        GuestLobbyViewProjection levelChanged = threeProj;
        levelChanged.slotLevels[0] = 17u;
        CheckTrue("Level change triggers repaint",
                  ShouldRepaintGuestMirror(state, 0x10u, 0x20u, 1u, levelChanged, kAllCompanionControls));
    });

    allure::step("Verify MirroredCellsChanged transitions", [&]() {
        const bool prevHasCells[2] = {false, false};
        const bool prevReady[2] = {false, false};
        const unsigned prevCells[2][LSS_FROZEN_HOST_GEAR_MAX] = {};

        CheckTrue("Uninitialized cells report changed",
                  MirroredCellsChanged(false, prevHasCells, prevReady, prevCells, threeProj));
        CheckFalse("Identical cell arrays report unchanged",
                   MirroredCellsChanged(true, prevHasCells, prevReady, prevCells, threeProj));

        GuestLobbyViewProjection readyChanged = threeProj;
        readyChanged.mirroredCustomReady[0] = true;
        CheckTrue("customReady transition triggers cell sync",
                  MirroredCellsChanged(true, prevHasCells, prevReady, prevCells, readyChanged));
    });
}

struct SlotParam {
    const char* caseId;
    unsigned slot;
};

inline void PrintTo(const SlotParam& p, std::ostream* os) {
    *os << p.caseId;
}

struct SlotParamName {
    std::string operator()(const ::testing::TestParamInfo<SlotParam>& info) const {
        return info.param.caseId;
    }
};

class GuestCustomEditingSuite : public ::testing::TestWithParam<SlotParam> {};

TEST_P(GuestCustomEditingSuite, MirrorsTentativeGearCellsAndCancelLifecycle) {
    const SlotParam& p = GetParam();
    const unsigned slot = p.slot;

    allure::test()
        .name(std::string("Guest mirrors tentative wargear edits and cancel state on slot ") +
              std::to_string(slot))
        .description(
            "While the host edits a custom AI companion's wargear in the hero editor, the guest lobby mirrors tentative cell assignments without falsely marking the companion Ready.\n\n"
            "This test verifies that:\n\n"
            "1. selecting a hero alone (`hasCells == false`) does not set `LSS_SLOT_HAS_GEAR`;\n"
            "2. drafting two items in explicit cells (`3`, `5`) sets `LSS_SLOT_HAS_GEAR` and `mirroredCells` while keeping `mirroredCustomReady` and `LSS_SNAPSHOT_CUSTOM_COMPLETE` false;\n"
            "3. clearing the last tentative item keeps `hasCells == true` with `gear_count == 0`, and cancelling (`hasCells == false`) restores the hero-only card.\n\n"
            "**Technical terms:**\n\n"
            "1. `LSS_SLOT_HAS_GEAR` — slot field bit indicating an active gear/cell payload.\n"
            "2. `mirroredHasCells` — boolean tracking whether tentative or ready cell coordinates are present.\n"
            "3. `mirroredCustomReady` — boolean indicating host confirmation via Ready.")
        .epic("Lobby & Session Rules")
        .feature("Guest Read-Only Lobby Projection")
        .story("Live tentative custom wargear mirroring")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp")
        .parameter("slot", std::to_string(slot))
        .hiddenParameter("value", p.caseId);

    GuestLobbyViewInput input = {};
    input.isGuest = true;
    input.hostCompat = true;
    input.hostSlotsValid = true;
    input.memberCount = 2u;
    input.hostGlobalMode = LSS_MODE_AI;
    input.hostSlots[1u - slot].kind = LSS_SLOT_OPEN;

    auto& card = input.hostSlots[slot];
    card.kind = LSS_SLOT_AI_CUSTOM;
    card.heroIndex = lss::HERO_FARSEER;
    card.level = 12u;

    allure::step("Verify hero-only selection leaves LSS_SLOT_HAS_GEAR unset", [&]() {
        const GuestLobbyViewProjection fresh = ProjectGuestLobbyView(input);
        AttachJson("Hero-only projection", FormatProjectionJson(fresh));
        CheckFalse("LSS_SLOT_HAS_GEAR is unset without cells",
                   (fresh.mirroredSession.slots[slot].fields & LSS_SLOT_HAS_GEAR) != 0u);
    });

    allure::step("Verify tentative draft gear in cells 3 and 5 stays unconfirmed", [&]() {
        card.hasCells = true;
        card.gearCount = 2u;
        card.gear[0] = 0u;
        card.cells[0] = 3u;
        card.gear[1] = 1u;
        card.cells[1] = 5u;
        const GuestLobbyViewProjection draft = ProjectGuestLobbyView(input);
        const auto& equipment = draft.mirroredSession.slots[slot];
        AttachJson("Draft gear projection", FormatProjectionJson(draft));

        CheckTrue("LSS_SLOT_HAS_GEAR is set", (equipment.fields & LSS_SLOT_HAS_GEAR) != 0u);
        CheckEq("gear_count equals 2", equipment.gear_count, 2u);
        CheckEq("gear[0] equals 0", equipment.gear[0], 0u);
        CheckEq("gear[1] equals 1", equipment.gear[1], 1u);
        CheckTrue("mirroredHasCells is true", draft.mirroredHasCells[slot]);
        CheckEq("mirroredCells[0] equals 3", draft.mirroredCells[slot][0], 3u);
        CheckEq("mirroredCells[1] equals 5", draft.mirroredCells[slot][1], 5u);
        CheckTrue("guestReadOnly stays true", draft.guestReadOnly);
        CheckFalse("mirroredCustomReady stays false", draft.mirroredCustomReady[slot]);
        CheckFalse("LSS_SNAPSHOT_CUSTOM_COMPLETE remains unset",
                   (draft.mirroredSession.validity & LSS_SNAPSHOT_CUSTOM_COMPLETE) != 0u);
    });

    allure::step("Verify clearing last item and cancelling draft", [&]() {
        card.gearCount = 0u;
        const GuestLobbyViewProjection empty = ProjectGuestLobbyView(input);
        CheckTrue("Empty gear keeps LSS_SLOT_HAS_GEAR with hasCells",
                  (empty.mirroredSession.slots[slot].fields & LSS_SLOT_HAS_GEAR) != 0u);
        CheckEq("Empty gear_count equals 0", empty.mirroredSession.slots[slot].gear_count, 0u);
        CheckTrue("mirroredHasCells remains true", empty.mirroredHasCells[slot]);
        CheckFalse("mirroredCustomReady stays false", empty.mirroredCustomReady[slot]);

        card.hasCells = false;
        const GuestLobbyViewProjection cancelled = ProjectGuestLobbyView(input);
        CheckFalse("Cancel clears LSS_SLOT_HAS_GEAR",
                   (cancelled.mirroredSession.slots[slot].fields & LSS_SLOT_HAS_GEAR) != 0u);
        CheckFalse("Cancel clears mirroredHasCells", cancelled.mirroredHasCells[slot]);
    });
}

INSTANTIATE_TEST_SUITE_P(
    BothCompanionSlots,
    GuestCustomEditingSuite,
    ::testing::Values(
        SlotParam{"Slot0", 0u},
        SlotParam{"Slot1", 1u}),
    SlotParamName());

TEST(GuestLobbyProjectionTest, ExtendedHeroIndexAndBoundsValidation) {
    allure::test()
        .name("Extended Final Stand hero indices mirror cleanly while out-of-bounds gear or levels are bounded")
        .description(
            "Final Stand introduces additional hero indices beyond the 8 stock heroes (`heroIndex >= 8`), while network inputs may also carry invalid gear counts or uninitialized levels.\n\n"
            "This test verifies that:\n\n"
            "1. an extended `heroIndex = 11` `AI_CUSTOM` slot mirrors `mirroredHeroIdx`, gear ordinals, cell coordinates, `CUSTOM_COMPLETE`, and slot level `18` without crashing on a null stock `HeroToken`;\n"
            "2. an out-of-bounds `gearCount > LSS_FROZEN_HOST_GEAR_MAX` (`8`) is safely rejected without copying gear or setting `LSS_SLOT_HAS_GEAR`;\n"
            "3. out-of-range levels (`0`, `25`) clamp safely to `20`.\n\n"
            "**Technical terms:**\n\n"
            "1. `kMaxSyncedHeroCount` — upper bound (`16`) for synced hero indices across LSS and LSSFS.\n"
            "2. `LSS_FROZEN_HOST_GEAR_MAX` — fixed capacity (`7`) of slot gear and cell arrays.")
        .epic("Lobby & Session Rules")
        .feature("Guest Read-Only Lobby Projection")
        .story("Extended hero indices and defensive bounds checks")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp");

    allure::step("Mirror extended heroIndex 11 AI_CUSTOM slot", [&]() {
        GuestLobbyViewInput extCustom = {};
        extCustom.isGuest = true;
        extCustom.memberCount = 2u;
        extCustom.hostGlobalMode = LSS_MODE_AI;
        extCustom.hostCompat = true;
        extCustom.hostSlotsValid = true;
        extCustom.hostSlots[0].kind = LSS_SLOT_OPEN;
        extCustom.hostSlots[1].kind = LSS_SLOT_AI_CUSTOM;
        extCustom.hostSlots[1].heroIndex = 11u;
        extCustom.hostSlots[1].level = 18u;
        extCustom.hostSlots[1].customReady = true;
        extCustom.hostSlots[1].gearCount = 2u;
        extCustom.hostSlots[1].hasCells = true;
        extCustom.hostSlots[1].gear[0] = 411u;
        extCustom.hostSlots[1].gear[1] = 421u;
        extCustom.hostSlots[1].cells[0] = 0u;
        extCustom.hostSlots[1].cells[1] = 3u;

        const GuestLobbyViewProjection proj = ProjectGuestLobbyView(extCustom);
        AttachJson("Extended heroIndex 11 projection", FormatProjectionJson(proj));

        CheckTrue("guestReadOnly is true", proj.guestReadOnly);
        CheckTrue("hideCustomEditHint is true", proj.hideCustomEditHint);
        CheckFalse("showLevelDropdowns is false", proj.showLevelDropdowns);
        CheckTrue("hideRow1 is true", proj.hideRow1);
        CheckFalse("swapRows is false", proj.swapRows);
        CheckEq("mirroredHeroIdx[1] equals 11", proj.mirroredHeroIdx[1], 11u);
        CheckTrue("mirroredCustomReady[1] is true", proj.mirroredCustomReady[1]);
        CheckTrue("mirroredHasCells[1] is true", proj.mirroredHasCells[1]);
        CheckEq("slotLevels[1] equals 18", proj.slotLevels[1], 18u);
        CheckTrue("LSS_SNAPSHOT_CUSTOM_COMPLETE is set",
                  (proj.mirroredSession.validity & LSS_SNAPSHOT_CUSTOM_COMPLETE) != 0u);
        CheckEq("gear[1] equals 421", proj.mirroredSession.slots[1].gear[1], 421u);
        CheckEq("mirroredCells[1][1] equals 3", proj.mirroredCells[1][1], 3u);
        CheckFalse("Stock LSS_SLOT_HAS_HERO stays unset for extended index 11",
                   (proj.mirroredSession.slots[1].fields & LSS_SLOT_HAS_HERO) != 0u);
    });

    allure::step("Reject out-of-bounds gearCount = 8 and clamp out-of-range levels to 20", [&]() {
        GuestLobbyViewInput badBounds = {};
        badBounds.isGuest = true;
        badBounds.memberCount = 2u;
        badBounds.hostGlobalMode = LSS_MODE_AI;
        badBounds.hostCompat = true;
        badBounds.hostSlotsValid = true;
        badBounds.hostSlots[0].kind = LSS_SLOT_AI_RANDOM;
        badBounds.hostSlots[0].level = 0u;
        badBounds.hostSlots[1].kind = LSS_SLOT_AI_CUSTOM;
        badBounds.hostSlots[1].heroIndex = lss::HERO_FARSEER;
        badBounds.hostSlots[1].level = 25u;
        badBounds.hostSlots[1].hasCells = true;
        badBounds.hostSlots[1].customReady = true;
        badBounds.hostSlots[1].gearCount = LSS_FROZEN_HOST_GEAR_MAX + 1u;

        const GuestLobbyViewProjection proj = ProjectGuestLobbyView(badBounds);
        AttachJson("Bounded invalid input projection", FormatProjectionJson(proj));

        CheckEq("Level 0 clamps to 20", proj.slotLevels[0], 20u);
        CheckEq("Level 25 clamps to 20", proj.slotLevels[1], 20u);
        CheckFalse("gearCount > 7 rejects LSS_SLOT_HAS_GEAR",
                   (proj.mirroredSession.slots[1].fields & LSS_SLOT_HAS_GEAR) != 0u);
        CheckFalse("gearCount > 7 keeps mirroredHasCells false", proj.mirroredHasCells[1]);
        CheckFalse("gearCount > 7 keeps mirroredCustomReady false", proj.mirroredCustomReady[1]);
    });
}

} // namespace
