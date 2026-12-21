#include "tests/support/allure_test_helpers.h"
#include "tests/support/session_state_helpers.h"
#include "../../src/core/model/rules/session_rules.h"

#include <climits>
#include <cstring>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using lss::AiStartBlockReason;
using lss::GuestModCompatStatus;
using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckTrue;
using lss::test::JsonEscape;
using lss::test::MakeEditableSession;
using lss::test::MakeFrozenSession;

const char* SlotKindName(unsigned kind) {
    switch (kind) {
    case LSS_SLOT_UNKNOWN: return "UNKNOWN";
    case LSS_SLOT_EMPTY: return "EMPTY";
    case LSS_SLOT_HUMAN: return "HUMAN";
    case LSS_SLOT_AI_RANDOM: return "AI_RANDOM";
    case LSS_SLOT_AI_CUSTOM: return "AI_CUSTOM";
    case LSS_SLOT_OPEN: return "OPEN";
    default: return "INVALID";
    }
}

const char* CompatStatusName(GuestModCompatStatus status) {
    switch (status) {
    case GuestModCompatStatus::None: return "None";
    case GuestModCompatStatus::Checking: return "Checking";
    case GuestModCompatStatus::MissingMod: return "MissingMod";
    case GuestModCompatStatus::VersionOlder: return "VersionOlder";
    case GuestModCompatStatus::VersionNewer: return "VersionNewer";
    case GuestModCompatStatus::DifferentMod: return "DifferentMod";
    case GuestModCompatStatus::Compatible: return "Compatible";
    default: return "Unknown";
    }
}

const char* BlockReasonName(AiStartBlockReason reason) {
    switch (reason) {
    case AiStartBlockReason::None: return "None";
    case AiStartBlockReason::OpenUnjoined: return "OpenUnjoined";
    case AiStartBlockReason::DualEmpty: return "DualEmpty";
    case AiStartBlockReason::NeedOpenSlotForTwoHumans: return "NeedOpenSlotForTwoHumans";
    case AiStartBlockReason::DualOpen: return "DualOpen";
    case AiStartBlockReason::GuestModChecking: return "GuestModChecking";
    case AiStartBlockReason::GuestMissingMod: return "GuestMissingMod";
    case AiStartBlockReason::GuestVersionOlder: return "GuestVersionOlder";
    case AiStartBlockReason::GuestVersionNewer: return "GuestVersionNewer";
    case AiStartBlockReason::GuestDifferentMod: return "GuestDifferentMod";
    case AiStartBlockReason::GuestEditing: return "GuestEditing";
    case AiStartBlockReason::TooManyHumans: return "TooManyHumans";
    case AiStartBlockReason::InvalidComposition: return "InvalidComposition";
    default: return "Unknown";
    }
}

struct CaseParamName {
    template <typename T>
    std::string operator()(const ::testing::TestParamInfo<T>& info) const {
        return info.param.caseId;
    }
};

LssSessionStateV1 EditableBaselineState() {
    LssSessionStateV1 state = MakeEditableSession(LSS_MODE_AI, 12u);
    state.legacy_mode = 0u;
    state.validity = LSS_SNAPSHOT_SELECTION_VALID;
    state.slots[0].kind = LSS_SLOT_AI_CUSTOM;
    state.slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
    state.slots[0].level = 13u;
    state.slots[0].gear_count = 0u;
    std::memset(state.slots[0].hero, 0, sizeof(state.slots[0].hero));
    std::memset(state.slots[0].gear, 0, sizeof(state.slots[0].gear));
    state.slots[1] = state.slots[0];
    return state;
}

lss::DraftGuardView EditableDraftBaseline() {
    lss::DraftGuardView draft = {};
    draft.active = true;
    draft.slot = 0u;
    draft.stage = 1u;
    draft.generation = 12u;
    draft.heroIndex = 0u;
    draft.sourceHeroIndex = 7u;
    draft.sourceLevel = 13u;
    draft.level = 19u;
    draft.gearCount = 0u;
    return draft;
}

std::string FormatCompositionJson(unsigned first, unsigned second, unsigned joinedHumans,
                                  bool actual, const char* reason) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"slot_2\": \"" << SlotKindName(first) << "\",\n"
        << "  \"slot_3\": \"" << SlotKindName(second) << "\",\n"
        << "  \"joined_humans\": " << joinedHumans << ",\n"
        << "  \"allowed\": " << (actual ? "true" : "false") << ",\n"
        << "  \"reason\": \"" << JsonEscape(reason ? reason : "<null>") << "\"\n"
        << "}";
    return oss.str();
}

// -----------------------------------------------------------------------------
// 1. Lobby companion composition matrix (4x4)
// -----------------------------------------------------------------------------

struct LobbyCompositionCase {
    const char* caseId;
    unsigned first;
    unsigned second;
    bool expectedValid;
    const char* expectedReason;
};

inline void PrintTo(const LobbyCompositionCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

std::vector<LobbyCompositionCase> BuildLobbyCompositionCases() {
    const unsigned kinds[] = {
        LSS_SLOT_AI_RANDOM, LSS_SLOT_AI_CUSTOM, LSS_SLOT_EMPTY, LSS_SLOT_OPEN
    };
    std::vector<LobbyCompositionCase> cases;
    for (unsigned first : kinds) {
        for (unsigned second : kinds) {
            const bool valid = !(first == LSS_SLOT_EMPTY && second == LSS_SLOT_EMPTY);
            LobbyCompositionCase tc = {};
            tc.caseId = nullptr;
            tc.first = first;
            tc.second = second;
            tc.expectedValid = valid;
            tc.expectedReason = valid ? "valid" : "at_least_one_ai_required";
            cases.push_back(tc);
        }
    }
    // Assign stable literal IDs for the 4x4 matrix.
    static const char* const kIds[16] = {
        "Random_Random", "Random_Custom", "Random_Empty", "Random_Open",
        "Custom_Random", "Custom_Custom", "Custom_Empty", "Custom_Open",
        "Empty_Random", "Empty_Custom", "Empty_Empty", "Empty_Open",
        "Open_Random", "Open_Custom", "Open_Empty", "Open_Open"
    };
    for (size_t i = 0; i < cases.size(); ++i) {
        cases[i].caseId = kIds[i];
    }
    return cases;
}

class AiLobbyCompositionSuite : public ::testing::TestWithParam<LobbyCompositionCase> {};

TEST_P(AiLobbyCompositionSuite, ValidatesEditableCompanionSlots) {
    const LobbyCompositionCase& tc = GetParam();
    const std::string title = std::string("Lobby composition: ") +
                              SlotKindName(tc.first) + " + " + SlotKindName(tc.second);
    allure::test()
        .name(title)
        .description(
            "In AI lobby mode, companion slots 2 and 3 can each be set to Random AI, Custom AI, Empty, or Open.\n\n"
            "This test verifies that:\n\n"
            "1. any combination with at least one AI or Open slot is valid in the editable lobby;\n"
            "2. leaving both companion slots Empty is rejected because AI mode requires at least one companion or open human slot.\n\n"
            "**Technical terms:**\n\n"
            "1. `AiLobbyCompositionValid` — constexpr predicate validating editable companion slot kinds.\n"
            "2. `AiCompositionValid` — validator returning both pass/fail status and a machine-readable reason token.\n"
            "3. `at_least_one_ai_required` — rejection reason when both companion seats are `LSS_SLOT_EMPTY`.")
        .epic("Lobby & Session Rules")
        .feature("AI Session & Start Readiness")
        .story("Lobby companion slot composition rules")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("normal")
        .tag("cpp")
        .parameter("slot_2", SlotKindName(tc.first))
        .parameter("slot_3", SlotKindName(tc.second))
        .hiddenParameter("value", tc.caseId);

    allure::step("Evaluate editable lobby composition rule", [&]() {
        const bool lobbyValid = lss::AiLobbyCompositionValid(tc.first, tc.second);
        const char* reason = "unset";
        const bool compValid = lss::AiCompositionValid(tc.first, tc.second, &reason);

        AttachJson("Lobby composition evaluation",
                   FormatCompositionJson(tc.first, tc.second, 1u, compValid, reason));

        allure::step("Verify composition validity and reason token", [&]() {
            CheckEq(tc.expectedValid ? "AiLobbyCompositionValid returns true"
                                     : "AiLobbyCompositionValid returns false",
                    lobbyValid, tc.expectedValid);
            CheckEq(tc.expectedValid ? "AiCompositionValid returns true"
                                     : "AiCompositionValid returns false",
                    compValid, tc.expectedValid);
            CheckTrue("Reason pointer is non-null", reason != nullptr);
            if (reason != nullptr) {
                CheckEq(std::string("Reason equals ") + tc.expectedReason,
                        std::string(reason), std::string(tc.expectedReason));
            }
        });
    });
}

INSTANTIATE_TEST_SUITE_P(
    LobbyMatrix,
    AiLobbyCompositionSuite,
    ::testing::ValuesIn(BuildLobbyCompositionCases()),
    CaseParamName{});

TEST(SessionRulesTest, RejectsInvalidLobbySlotKindsAndAllowsNullReasonOut) {
    allure::test()
        .name("Invalid companion slot kinds are rejected and null reason pointer is tolerated")
        .description(
            "When corrupt or unexpected slot-kind values appear in the lobby state, the session validator must reject them cleanly.\n\n"
            "This test verifies that:\n\n"
            "1. unknown, resolved-human, or out-of-range slot kinds fail validation in either companion seat;\n"
            "2. passing a null reason output pointer succeeds safely for both valid and invalid compositions.\n\n"
            "**Technical terms:**\n\n"
            "1. `LSS_SLOT_UNKNOWN` — uninitialized slot kind `0`.\n"
            "2. `LSS_SLOT_HUMAN` — frozen match-time human slot kind `2`, disallowed in editable lobby controls.\n"
            "3. `slot_kind_invalid` — rejection reason returned when either slot holds an unrecognized kind.")
        .epic("Lobby & Session Rules")
        .feature("AI Session & Start Readiness")
        .story("Lobby companion slot composition rules")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("normal")
        .tag("cpp");

    const unsigned invalidKinds[] = {LSS_SLOT_UNKNOWN, LSS_SLOT_HUMAN, 6u, UINT_MAX};

    allure::step("Verify invalid slot kinds are rejected in both companion positions", [&]() {
        std::ostringstream json;
        json << "{\n  \"tested_invalid_kinds\": [";
        for (size_t i = 0; i < sizeof(invalidKinds) / sizeof(invalidKinds[0]); ++i) {
            const unsigned kind = invalidKinds[i];
            if (i > 0) json << ", ";
            json << kind;

            const char* reasonFirst = "unset";
            const bool firstRes = lss::AiCompositionValid(kind, LSS_SLOT_EMPTY, &reasonFirst);
            const char* reasonSecond = "unset";
            const bool secondRes = lss::AiCompositionValid(LSS_SLOT_AI_RANDOM, kind, &reasonSecond);

            CheckFalse(std::string("AiCompositionValid rejects invalid slot 2 kind ") + std::to_string(kind),
                       firstRes);
            CheckTrue("Slot 2 failure sets non-null reason", reasonFirst != nullptr);
            if (reasonFirst != nullptr) {
                CheckEq("Slot 2 failure reason is slot_kind_invalid",
                        std::string(reasonFirst), std::string("slot_kind_invalid"));
            }
            CheckFalse(std::string("AiCompositionValid rejects invalid slot 3 kind ") + std::to_string(kind),
                       secondRes);
            CheckTrue("Slot 3 failure sets non-null reason", reasonSecond != nullptr);
            if (reasonSecond != nullptr) {
                CheckEq("Slot 3 failure reason is slot_kind_invalid",
                        std::string(reasonSecond), std::string("slot_kind_invalid"));
            }
            CheckFalse("AiLobbyCompositionValid rejects invalid slot 2",
                       lss::AiLobbyCompositionValid(kind, LSS_SLOT_OPEN));
            CheckFalse("AiLobbyCompositionValid rejects invalid slot 3",
                       lss::AiLobbyCompositionValid(LSS_SLOT_EMPTY, kind));
        }
        json << "]\n}";
        AttachJson("Invalid slot kinds swept", json.str());
    });

    allure::step("Verify null reason output pointer is handled safely", [&]() {
        CheckTrue("AiCompositionValid accepts valid composition with null reason pointer",
                  lss::AiCompositionValid(LSS_SLOT_EMPTY, LSS_SLOT_AI_CUSTOM, nullptr));
        CheckFalse("AiCompositionValid rejects dual empty with null reason pointer",
                   lss::AiCompositionValid(LSS_SLOT_EMPTY, LSS_SLOT_EMPTY, nullptr));
    });
}

// -----------------------------------------------------------------------------
// 2. AiStartCompositionValid matrix (1, 2, 3, and boundary human counts)
// -----------------------------------------------------------------------------

struct StartCompositionCase {
    const char* caseId;
    unsigned first;
    unsigned second;
    unsigned joinedHumans;
    bool expectedValid;
    const char* expectedReason;
};

inline void PrintTo(const StartCompositionCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

std::vector<StartCompositionCase> BuildStartCompositionCases() {
    std::vector<StartCompositionCase> cases;

    // 1-human start rules
    cases.push_back({"H1_Custom_Random", LSS_SLOT_AI_CUSTOM, LSS_SLOT_AI_RANDOM, 1u, true, "valid"});
    cases.push_back({"H1_Empty_Random", LSS_SLOT_EMPTY, LSS_SLOT_AI_RANDOM, 1u, true, "valid"});
    cases.push_back({"H1_Open_Custom", LSS_SLOT_OPEN, LSS_SLOT_AI_CUSTOM, 1u, false, "open_slot_unjoined"});
    cases.push_back({"H1_Open_Empty", LSS_SLOT_OPEN, LSS_SLOT_EMPTY, 1u, false, "open_slot_unjoined"});
    cases.push_back({"H1_Empty_Empty", LSS_SLOT_EMPTY, LSS_SLOT_EMPTY, 1u, false, "at_least_one_ai_required"});

    // Full 4x4 matrix for 2 joined humans (covers O2-E3, E2-O3, OPEN+OPEN, etc.)
    const unsigned kinds[] = {
        LSS_SLOT_AI_RANDOM, LSS_SLOT_AI_CUSTOM, LSS_SLOT_EMPTY, LSS_SLOT_OPEN
    };
    static const char* const kTwoHumanIds[16] = {
        "H2_Random_Random", "H2_Random_Custom", "H2_Random_Empty", "H2_Random_Open",
        "H2_Custom_Random", "H2_Custom_Custom", "H2_Custom_Empty", "H2_Custom_Open",
        "H2_Empty_Random", "H2_Empty_Custom", "H2_Empty_Empty", "H2_Empty_Open",
        "H2_Open_Random", "H2_Open_Custom", "H2_Open_Empty", "H2_Open_Open"
    };
    size_t idx = 0;
    for (unsigned first : kinds) {
        for (unsigned second : kinds) {
            const unsigned openCount =
                (first == LSS_SLOT_OPEN ? 1u : 0u) + (second == LSS_SLOT_OPEN ? 1u : 0u);
            const bool valid = (openCount == 1u);
            const char* reason =
                (first == LSS_SLOT_EMPTY && second == LSS_SLOT_EMPTY)
                    ? "at_least_one_ai_required"
                    : (openCount == 0u ? "open_slot_required"
                                       : (openCount == 1u ? "valid" : "open_slot_unjoined"));
            cases.push_back({kTwoHumanIds[idx++], first, second, 2u, valid, reason});
        }
    }

    // 3-human start rules
    cases.push_back({"H3_Open_Open", LSS_SLOT_OPEN, LSS_SLOT_OPEN, 3u, true, "valid"});
    cases.push_back({"H3_Open_Random", LSS_SLOT_OPEN, LSS_SLOT_AI_RANDOM, 3u, false, "open_slot_required"});
    cases.push_back({"H3_Empty_Open", LSS_SLOT_EMPTY, LSS_SLOT_OPEN, 3u, false, "open_slot_required"});

    // Boundary and invalid kind cases
    cases.push_back({"H0_Open_Random", LSS_SLOT_OPEN, LSS_SLOT_AI_RANDOM, 0u, false, "party_human_count_invalid"});
    cases.push_back({"H4_Open_Open", LSS_SLOT_OPEN, LSS_SLOT_OPEN, 4u, false, "party_human_count_invalid"});
    cases.push_back({"H2_Human_Random", LSS_SLOT_HUMAN, LSS_SLOT_AI_RANDOM, 2u, false, "slot_kind_invalid"});

    return cases;
}

class AiStartCompositionSuite : public ::testing::TestWithParam<StartCompositionCase> {};

TEST_P(AiStartCompositionSuite, ValidatesOpenSlotParityWithJoinedHumans) {
    const StartCompositionCase& tc = GetParam();
    const std::string title = std::string("Start composition (") +
                              std::to_string(tc.joinedHumans) + " humans): " +
                              SlotKindName(tc.first) + " + " + SlotKindName(tc.second);
    allure::test()
        .name(title)
        .description(
            "Before starting a local or co-op AI Last Stand match, every joined guest human must correspond to an Open slot, and no Open slot may remain unjoined.\n\n"
            "This test verifies that:\n\n"
            "1. a solo host (1 human) requires zero Open slots and at least one AI slot;\n"
            "2. a 2-human party requires exactly one Open slot alongside an AI or Empty slot (`O2-E3` / `E2-O3`);\n"
            "3. a 3-human party requires two Open slots (`OPEN + OPEN`), while 0 or 4 humans or unresolved `HUMAN` lobby kinds are rejected.\n\n"
            "**Technical terms:**\n\n"
            "1. `AiStartCompositionValid` — start-time composition gate assuming compatible ready guests.\n"
            "2. `open_slot_required` — block reason when `openCount < joinedHumans - 1`.\n"
            "3. `open_slot_unjoined` — block reason when `openCount > joinedHumans - 1`.\n"
            "4. `party_human_count_invalid` — block reason when `joinedHumans` is `0` or greater than `3`.")
        .epic("Lobby & Session Rules")
        .feature("AI Session & Start Readiness")
        .story("Start composition parity between Open slots and joined humans")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp")
        .parameter("slot_2", SlotKindName(tc.first))
        .parameter("slot_3", SlotKindName(tc.second))
        .parameter("joined_humans", std::to_string(tc.joinedHumans))
        .hiddenParameter("value", tc.caseId);

    allure::step("Evaluate start composition rule", [&]() {
        const char* reason = "unset";
        const bool result = lss::AiStartCompositionValid(tc.first, tc.second, tc.joinedHumans, &reason);
        const bool nullReasonResult =
            lss::AiStartCompositionValid(tc.first, tc.second, tc.joinedHumans, nullptr);

        AttachJson("Start composition evaluation",
                   FormatCompositionJson(tc.first, tc.second, tc.joinedHumans, result, reason));

        allure::step("Verify start decision and reason token", [&]() {
            CheckEq(tc.expectedValid ? "AiStartCompositionValid returns true"
                                     : "AiStartCompositionValid returns false",
                    result, tc.expectedValid);
            CheckEq("Null reason output yields identical result", nullReasonResult, result);
            CheckTrue("Reason pointer is non-null", reason != nullptr);
            if (reason != nullptr) {
                CheckEq(std::string("Reason equals ") + tc.expectedReason,
                        std::string(reason), std::string(tc.expectedReason));
            }
        });
    });
}

INSTANTIATE_TEST_SUITE_P(
    StartMatrix,
    AiStartCompositionSuite,
    ::testing::ValuesIn(BuildStartCompositionCases()),
    CaseParamName{});

// -----------------------------------------------------------------------------
// 3. ClassifyAiStartBlock decision table & multi-guest priority
// -----------------------------------------------------------------------------

struct StartBlockCase {
    const char* caseId;
    const char* title;
    unsigned first;
    unsigned second;
    unsigned joinedHumans;
    unsigned guestCount;
    GuestModCompatStatus compat0;
    GuestModCompatStatus compat1;
    bool editing0;
    bool editing1;
    bool useSingleGuestOverload;
    AiStartBlockReason expectedBlock;
    const char* expectedReason;
};

inline void PrintTo(const StartBlockCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

std::vector<StartBlockCase> BuildStartBlockCases() {
    using R = AiStartBlockReason;
    using C = GuestModCompatStatus;
    return {
        {"H1_Open_Random", "1 human with Open + Random AI blocks as OpenUnjoined",
         LSS_SLOT_OPEN, LSS_SLOT_AI_RANDOM, 1u, 1u, C::None, C::None, false, false, true,
         R::OpenUnjoined, "open_slot_unjoined"},
        {"H1_Open_Empty", "1 human with Open + Empty blocks as OpenUnjoined",
         LSS_SLOT_OPEN, LSS_SLOT_EMPTY, 1u, 1u, C::None, C::None, false, false, true,
         R::OpenUnjoined, "open_slot_unjoined"},
        {"H1_DualEmpty", "1 human with Dual Empty blocks as DualEmpty",
         LSS_SLOT_EMPTY, LSS_SLOT_EMPTY, 1u, 1u, C::None, C::None, false, false, true,
         R::DualEmpty, "at_least_one_ai_required"},
        {"H2_DualAi", "2 humans with Dual AI blocks as NeedOpenSlotForTwoHumans",
         LSS_SLOT_AI_RANDOM, LSS_SLOT_AI_CUSTOM, 2u, 1u, C::Compatible, C::None, false, false, true,
         R::NeedOpenSlotForTwoHumans, "open_slot_required"},
        {"H2_DualOpen", "2 humans with Dual Open blocks as OpenUnjoined",
         LSS_SLOT_OPEN, LSS_SLOT_OPEN, 2u, 1u, C::Compatible, C::None, false, false, true,
         R::OpenUnjoined, "open_slot_unjoined"},
        {"H2_CompatNone", "2 humans with guest compat None blocks as GuestModChecking",
         LSS_SLOT_OPEN, LSS_SLOT_EMPTY, 2u, 1u, C::None, C::None, false, false, true,
         R::GuestModChecking, "guest_mod_checking"},
        {"H2_CompatChecking", "2 humans with guest compat Checking blocks as GuestModChecking",
         LSS_SLOT_OPEN, LSS_SLOT_EMPTY, 2u, 1u, C::Checking, C::None, false, false, true,
         R::GuestModChecking, "guest_mod_checking"},
        {"H2_MissingMod", "2 humans with guest MissingMod blocks as GuestMissingMod",
         LSS_SLOT_OPEN, LSS_SLOT_EMPTY, 2u, 1u, C::MissingMod, C::None, false, false, true,
         R::GuestMissingMod, "guest_missing_mod"},
        {"H2_VersionOlder", "2 humans with guest VersionOlder blocks as GuestVersionOlder",
         LSS_SLOT_OPEN, LSS_SLOT_EMPTY, 2u, 1u, C::VersionOlder, C::None, false, false, true,
         R::GuestVersionOlder, "guest_version_older"},
        {"H2_VersionNewer", "2 humans with guest VersionNewer blocks as GuestVersionNewer",
         LSS_SLOT_OPEN, LSS_SLOT_EMPTY, 2u, 1u, C::VersionNewer, C::None, false, false, true,
         R::GuestVersionNewer, "guest_version_newer"},
        {"H2_DifferentMod", "2 humans with guest DifferentMod blocks as GuestDifferentMod",
         LSS_SLOT_OPEN, LSS_SLOT_EMPTY, 2u, 1u, C::DifferentMod, C::None, false, false, true,
         R::GuestDifferentMod, "guest_different_mod"},
        {"H2_GuestEditing", "2 humans with compatible guest still editing blocks as GuestEditing",
         LSS_SLOT_OPEN, LSS_SLOT_EMPTY, 2u, 1u, C::Compatible, C::None, true, false, true,
         R::GuestEditing, "guest_editing"},
        {"H2_Ready", "2 humans with Open + Empty and compatible ready guest allows start",
         LSS_SLOT_OPEN, LSS_SLOT_EMPTY, 2u, 1u, C::Compatible, C::None, false, false, true,
         R::None, "valid"},
        {"H3_SingleOpenOnly", "3 humans with only one Open slot blocks as NeedOpenSlotForTwoHumans",
         LSS_SLOT_OPEN, LSS_SLOT_AI_RANDOM, 3u, 1u, C::Compatible, C::None, false, false, false,
         R::NeedOpenSlotForTwoHumans, "open_slot_required"},
        {"H3_MissingSecondGuestStatus", "3 humans missing second guest status blocks as GuestModChecking",
         LSS_SLOT_OPEN, LSS_SLOT_OPEN, 3u, 1u, C::Compatible, C::None, false, false, false,
         R::GuestModChecking, "guest_mod_checking"},
        {"H3_Priority_MissingBeatsDifferent", "3 humans: MissingMod takes precedence over DifferentMod",
         LSS_SLOT_OPEN, LSS_SLOT_OPEN, 3u, 2u, C::DifferentMod, C::MissingMod, false, false, false,
         R::GuestMissingMod, "guest_missing_mod"},
        {"H3_Priority_DifferentBeatsOlder", "3 humans: DifferentMod takes precedence over VersionOlder",
         LSS_SLOT_OPEN, LSS_SLOT_OPEN, 3u, 2u, C::VersionOlder, C::DifferentMod, false, false, false,
         R::GuestDifferentMod, "guest_different_mod"},
        {"H3_Priority_OlderBeatsNewer", "3 humans: VersionOlder takes precedence over VersionNewer",
         LSS_SLOT_OPEN, LSS_SLOT_OPEN, 3u, 2u, C::VersionNewer, C::VersionOlder, false, false, false,
         R::GuestVersionOlder, "guest_version_older"},
        {"H3_Priority_NewerBeatsCheckingAndEdit", "3 humans: VersionNewer takes precedence over Checking and Editing",
         LSS_SLOT_OPEN, LSS_SLOT_OPEN, 3u, 2u, C::Checking, C::VersionNewer, true, false, false,
         R::GuestVersionNewer, "guest_version_newer"},
        {"H3_Priority_CheckingBeatsEdit", "3 humans: Checking takes precedence over GuestEditing",
         LSS_SLOT_OPEN, LSS_SLOT_OPEN, 3u, 2u, C::Compatible, C::Checking, true, false, false,
         R::GuestModChecking, "guest_mod_checking"},
        {"H3_Guest2Editing", "3 humans: either guest editing blocks as GuestEditing",
         LSS_SLOT_OPEN, LSS_SLOT_OPEN, 3u, 2u, C::Compatible, C::Compatible, false, true, false,
         R::GuestEditing, "guest_editing"},
        {"H3_BothReady", "3 humans: two compatible ready guests allow start",
         LSS_SLOT_OPEN, LSS_SLOT_OPEN, 3u, 2u, C::Compatible, C::Compatible, false, false, false,
         R::None, "valid"},
        {"H4_TooManyHumans", "4 humans exceeds party capacity and blocks as TooManyHumans",
         LSS_SLOT_OPEN, LSS_SLOT_OPEN, 4u, 2u, C::Compatible, C::Compatible, false, false, false,
         R::TooManyHumans, "party_human_count_invalid"},
        {"InvalidSlotKind", "Unrecognized slot kind blocks as InvalidComposition",
         6u, LSS_SLOT_AI_RANDOM, 1u, 1u, C::None, C::None, false, false, true,
         R::InvalidComposition, "slot_kind_invalid"}
    };
}

class AiStartBlockClassificationSuite : public ::testing::TestWithParam<StartBlockCase> {};

TEST_P(AiStartBlockClassificationSuite, ClassifiesStartBlockAndPrecedence) {
    const StartBlockCase& tc = GetParam();
    allure::test()
        .name(tc.title)
        .description(
            "When a host clicks Start in AI mode, the lobby evaluates slot composition, guest mod compatibility, and whether any guest is still editing a hero loadout, returning the highest-severity block reason.\n\n"
            "This test verifies that:\n\n"
            "1. slot parity and human count limits are checked before guest handshake states;\n"
            "2. every `GuestModCompatStatus` and `guestEditing` flag maps to its expected `AiStartBlockReason` and message token;\n"
            "3. in 3-human parties, severity precedence orders `MissingMod > DifferentMod > VersionOlder > VersionNewer > Checking > GuestEditing > None`.\n\n"
            "**Technical terms:**\n\n"
            "1. `ClassifyAiStartBlock` — multi-guest start-gate classifier supporting both single-guest and array overloads.\n"
            "2. `GuestModCompatStatus` — handshake result (`None`, `Checking`, `MissingMod`, `VersionOlder`, `VersionNewer`, `DifferentMod`, `Compatible`).\n"
            "3. `AiStartBlockReason` — prioritized UI block enum driving Start button tooltips and disabled states.")
        .epic("Lobby & Session Rules")
        .feature("AI Session & Start Readiness")
        .story("Start block classification and multi-guest severity priority")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp")
        .parameter("slot_2", SlotKindName(tc.first))
        .parameter("slot_3", SlotKindName(tc.second))
        .parameter("joined_humans", std::to_string(tc.joinedHumans))
        .parameter("guest_0_compat", CompatStatusName(tc.compat0))
        .hiddenParameter("value", tc.caseId);

    allure::step("Run start block classifier", [&]() {
        const char* reason = "unset";
        AiStartBlockReason actual = AiStartBlockReason::None;
        if (tc.useSingleGuestOverload) {
            actual = lss::ClassifyAiStartBlock(
                tc.first, tc.second, tc.joinedHumans, tc.compat0, tc.editing0, &reason);
        } else {
            const GuestModCompatStatus compats[2] = {tc.compat0, tc.compat1};
            const bool editing[2] = {tc.editing0, tc.editing1};
            actual = lss::ClassifyAiStartBlock(
                tc.first, tc.second, tc.joinedHumans, compats, editing, tc.guestCount, &reason);
        }

        std::ostringstream json;
        json << "{\n"
             << "  \"slot_2\": \"" << SlotKindName(tc.first) << "\",\n"
             << "  \"slot_3\": \"" << SlotKindName(tc.second) << "\",\n"
             << "  \"joined_humans\": " << tc.joinedHumans << ",\n"
             << "  \"guest_count\": " << tc.guestCount << ",\n"
             << "  \"guests\": [\n"
             << "    {\"compat\": \"" << CompatStatusName(tc.compat0) << "\", \"editing\": "
             << (tc.editing0 ? "true" : "false") << "},\n"
             << "    {\"compat\": \"" << CompatStatusName(tc.compat1) << "\", \"editing\": "
             << (tc.editing1 ? "true" : "false") << "}\n"
             << "  ],\n"
             << "  \"actual_block\": \"" << BlockReasonName(actual) << "\",\n"
             << "  \"reason\": \"" << JsonEscape(reason ? reason : "<null>") << "\"\n"
             << "}";
        AttachJson("Start block classification snapshot", json.str());

        allure::step("Verify block reason enum and token", [&]() {
            CheckEq(std::string("AiStartBlockReason equals ") + BlockReasonName(tc.expectedBlock),
                    static_cast<unsigned>(actual), static_cast<unsigned>(tc.expectedBlock));
            CheckTrue("Reason pointer is non-null", reason != nullptr);
            if (reason != nullptr) {
                CheckEq(std::string("Reason token equals ") + tc.expectedReason,
                        std::string(reason), std::string(tc.expectedReason));
            }
        });
    });
}

INSTANTIATE_TEST_SUITE_P(
    BlockDecisionTable,
    AiStartBlockClassificationSuite,
    ::testing::ValuesIn(BuildStartBlockCases()),
    CaseParamName{});

// -----------------------------------------------------------------------------
// 4. DraftStateValid boundary suite
// -----------------------------------------------------------------------------

struct DraftStateCase {
    const char* caseId;
    const char* title;
    bool nullState;
    unsigned slotArg;
    unsigned generationArg;
    unsigned abiVersion;
    unsigned structSizeOffset;
    unsigned phase;
    unsigned startKind;
    unsigned globalMode;
    unsigned validity;
    unsigned stateGeneration;
    unsigned slotKind;
    unsigned slotFields;
    unsigned slotLevel;
    bool expectedValid;
};

inline void PrintTo(const DraftStateCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

DraftStateCase MakeDraftStateCase(const char* caseId, const char* title, bool expectedValid) {
    DraftStateCase tc = {};
    tc.caseId = caseId;
    tc.title = title;
    tc.nullState = false;
    tc.slotArg = 0u;
    tc.generationArg = 12u;
    tc.abiVersion = LSS_SESSION_STATE_ABI_V1;
    tc.structSizeOffset = 0u;
    tc.phase = LSS_SESSION_EDITABLE;
    tc.startKind = LSS_START_NONE;
    tc.globalMode = LSS_MODE_AI;
    tc.validity = LSS_SNAPSHOT_SELECTION_VALID;
    tc.stateGeneration = 12u;
    tc.slotKind = LSS_SLOT_AI_CUSTOM;
    tc.slotFields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
    tc.slotLevel = 13u;
    tc.expectedValid = expectedValid;
    return tc;
}

std::vector<DraftStateCase> BuildDraftStateCases() {
    std::vector<DraftStateCase> cases;

    cases.push_back(MakeDraftStateCase("Valid_Slot0", "Draft state allows editable custom AI slot 0", true));
    {
        auto tc = MakeDraftStateCase("Valid_Slot1", "Draft state allows editable custom AI slot 1", true);
        tc.slotArg = 1u;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftStateCase("Reject_NullState", "Draft state rejects null session pointer", false);
        tc.nullState = true;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftStateCase("Reject_Slot2", "Draft state rejects out-of-range slot 2", false);
        tc.slotArg = 2u;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftStateCase("Reject_SlotMax", "Draft state rejects UINT_MAX slot index", false);
        tc.slotArg = UINT_MAX;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftStateCase("Reject_GenMismatch", "Draft state rejects generation mismatch", false);
        tc.generationArg = 13u;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftStateCase("Valid_GenZero", "Draft state allows matched generation zero", true);
        tc.stateGeneration = 0u;
        tc.generationArg = 0u;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftStateCase("Valid_GenMax", "Draft state allows matched UINT_MAX generation", true);
        tc.stateGeneration = UINT_MAX;
        tc.generationArg = UINT_MAX;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftStateCase("Reject_AbiMismatch", "Draft state rejects unsupported ABI version", false);
        tc.abiVersion = LSS_SESSION_STATE_ABI_V1 + 1u;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftStateCase("Reject_ShortStructSize", "Draft state rejects truncated struct_size", false);
        tc.structSizeOffset = static_cast<unsigned>(-1);
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftStateCase("Valid_LargerStructSize", "Draft state accepts forward-compatible larger struct_size", true);
        tc.structSizeOffset = 4u;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftStateCase("Reject_FrozenPhase", "Draft state rejects frozen session phase", false);
        tc.phase = LSS_SESSION_FROZEN;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftStateCase("Reject_StartInFlight", "Draft state rejects session already starting", false);
        tc.startKind = LSS_START_LOCAL;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftStateCase("Reject_SoloMode", "Draft state rejects non-AI global mode", false);
        tc.globalMode = LSS_MODE_SOLO;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftStateCase("Reject_MissingSelectionValid", "Draft state rejects snapshot missing SELECTION_VALID", false);
        tc.validity = LSS_SNAPSHOT_TUPLE_VALID;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftStateCase("Valid_ExtraValidityBits", "Draft state tolerates extra validity flags alongside SELECTION_VALID", true);
        tc.validity = LSS_SNAPSHOT_TUPLE_VALID | LSS_SNAPSHOT_SELECTION_VALID;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftStateCase("Reject_NonCustomSlot", "Draft state rejects AI_RANDOM slot", false);
        tc.slotKind = LSS_SLOT_AI_RANDOM;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftStateCase("Reject_MissingLevelField", "Draft state rejects slot missing HAS_LEVEL flag", false);
        tc.slotFields = LSS_SLOT_HAS_KIND;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftStateCase("Reject_MissingKindField", "Draft state rejects slot missing HAS_KIND flag", false);
        tc.slotFields = LSS_SLOT_HAS_LEVEL;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftStateCase("Valid_ExtraSlotFields", "Draft state tolerates additional slot fields such as HAS_GEAR", true);
        tc.slotFields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_GEAR;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftStateCase("Reject_Level0", "Draft state rejects level 0 below minimum", false);
        tc.slotLevel = 0u;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftStateCase("Valid_Level1", "Draft state accepts minimum level 1", true);
        tc.slotLevel = 1u;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftStateCase("Valid_Level20", "Draft state accepts maximum level 20", true);
        tc.slotLevel = 20u;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftStateCase("Reject_Level21", "Draft state rejects level 21 above maximum", false);
        tc.slotLevel = 21u;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftStateCase("Reject_LevelMax", "Draft state rejects UINT_MAX level", false);
        tc.slotLevel = UINT_MAX;
        cases.push_back(tc);
    }

    return cases;
}

class DraftStateValidationSuite : public ::testing::TestWithParam<DraftStateCase> {};

TEST_P(DraftStateValidationSuite, ValidatesDraftSessionPreconditions) {
    const DraftStateCase& tc = GetParam();
    allure::test()
        .name(tc.title)
        .description(
            "Opening or applying a companion editor draft requires an editable AI-mode session whose ABI header, generation counter, and custom slot metadata all match.\n\n"
            "This test verifies that:\n\n"
            "1. valid editable AI custom slots at levels 1..20 are accepted;\n"
            "2. null pointers, out-of-range slots, stale generations, frozen phases, wrong global modes, and invalid ABI headers are rejected.\n\n"
            "**Technical terms:**\n\n"
            "1. `DraftStateValid` — session-side precondition guard for companion draft edits.\n"
            "2. `LSS_SESSION_STATE_ABI_V1` — ABI version `1` checked alongside `struct_size`.\n"
            "3. `LSS_SNAPSHOT_SELECTION_VALID` — validity bit proving lobby slot selection was captured cleanly.")
        .epic("Lobby & Session Rules")
        .feature("AI Session & Start Readiness")
        .story("Companion editor draft session preconditions")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("normal")
        .tag("cpp")
        .parameter("slot", std::to_string(tc.slotArg))
        .parameter("level", std::to_string(tc.slotLevel))
        .hiddenParameter("value", tc.caseId);

    allure::step("Construct session state and run DraftStateValid", [&]() {
        LssSessionStateV1 state = EditableBaselineState();
        state.abi_version = tc.abiVersion;
        if (tc.structSizeOffset == static_cast<unsigned>(-1)) {
            state.struct_size = sizeof(state) - 1u;
        } else {
            state.struct_size = sizeof(state) + tc.structSizeOffset;
        }
        state.phase = tc.phase;
        state.start_kind = tc.startKind;
        state.global_mode = tc.globalMode;
        state.validity = tc.validity;
        state.generation = tc.stateGeneration;

        const unsigned targetIdx = tc.slotArg < 2u ? tc.slotArg : 0u;
        state.slots[targetIdx].kind = tc.slotKind;
        state.slots[targetIdx].fields = tc.slotFields;
        state.slots[targetIdx].level = tc.slotLevel;

        const LssSessionStateV1* ptr = tc.nullState ? nullptr : &state;
        const bool valid = lss::DraftStateValid(ptr, tc.slotArg, tc.generationArg);

        std::ostringstream json;
        json << "{\n"
             << "  \"null_state\": " << (tc.nullState ? "true" : "false") << ",\n"
             << "  \"slot_arg\": " << tc.slotArg << ",\n"
             << "  \"generation_arg\": " << tc.generationArg << ",\n"
             << "  \"state_generation\": " << tc.stateGeneration << ",\n"
             << "  \"abi_version\": " << tc.abiVersion << ",\n"
             << "  \"struct_size\": " << state.struct_size << ",\n"
             << "  \"slot_kind\": \"" << SlotKindName(tc.slotKind) << "\",\n"
             << "  \"slot_level\": " << tc.slotLevel << ",\n"
             << "  \"valid\": " << (valid ? "true" : "false") << "\n"
             << "}";
        AttachJson("DraftStateValid evaluation", json.str());

        allure::step("Verify DraftStateValid result", [&]() {
            CheckEq(tc.expectedValid ? "DraftStateValid returns true" : "DraftStateValid returns false",
                    valid, tc.expectedValid);
        });
    });
}

INSTANTIATE_TEST_SUITE_P(
    DraftStateBoundaries,
    DraftStateValidationSuite,
    ::testing::ValuesIn(BuildDraftStateCases()),
    CaseParamName{});

// -----------------------------------------------------------------------------
// 5. DraftMatches boundary suite
// -----------------------------------------------------------------------------

struct DraftMatchCase {
    const char* caseId;
    const char* title;
    bool nullDraft;
    bool nullState;
    bool active;
    unsigned draftSlot;
    unsigned stage;
    unsigned draftGen;
    unsigned stateGen;
    unsigned heroIndex;
    unsigned sourceHeroIndex;
    unsigned sourceLevel;
    unsigned level;
    unsigned gearCount;
    unsigned abiVersion;
    unsigned structSize;
    bool zeroAbiAndSize;
    unsigned phase;
    unsigned startKind;
    unsigned globalMode;
    unsigned validity;
    unsigned slot0Kind;
    unsigned slot1Kind;
    unsigned targetSlotFields;
    unsigned targetSlotLevel;
    bool expectedMatch;
    bool alsoCheckDraftStateInvalid;
};

inline void PrintTo(const DraftMatchCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

DraftMatchCase MakeDraftMatchCase(const char* caseId, const char* title, bool expectedMatch) {
    DraftMatchCase tc = {};
    tc.caseId = caseId;
    tc.title = title;
    tc.nullDraft = false;
    tc.nullState = false;
    tc.active = true;
    tc.draftSlot = 0u;
    tc.stage = 1u;
    tc.draftGen = 12u;
    tc.stateGen = 12u;
    tc.heroIndex = 0u;
    tc.sourceHeroIndex = 7u;
    tc.sourceLevel = 13u;
    tc.level = 19u;
    tc.gearCount = 0u;
    tc.abiVersion = LSS_SESSION_STATE_ABI_V1;
    tc.structSize = sizeof(LssSessionStateV1);
    tc.zeroAbiAndSize = false;
    tc.phase = LSS_SESSION_EDITABLE;
    tc.startKind = LSS_START_NONE;
    tc.globalMode = LSS_MODE_AI;
    tc.validity = LSS_SNAPSHOT_SELECTION_VALID;
    tc.slot0Kind = LSS_SLOT_AI_CUSTOM;
    tc.slot1Kind = LSS_SLOT_AI_CUSTOM;
    tc.targetSlotFields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
    tc.targetSlotLevel = 13u;
    tc.expectedMatch = expectedMatch;
    tc.alsoCheckDraftStateInvalid = false;
    return tc;
}

std::vector<DraftMatchCase> BuildDraftMatchCases() {
    std::vector<DraftMatchCase> cases;

    cases.push_back(MakeDraftMatchCase("Baseline_DifferentEditedLevel",
        "DraftMatches succeeds when edited level differs from source level", true));
    {
        auto tc = MakeDraftMatchCase("Reject_NullDraft", "DraftMatches rejects null draft pointer", false);
        tc.nullDraft = true;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftMatchCase("Reject_NullState", "DraftMatches rejects null session pointer", false);
        tc.nullState = true;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftMatchCase("Reject_InactiveDraft", "DraftMatches rejects inactive draft", false);
        tc.active = false;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftMatchCase("Reject_Slot2", "DraftMatches rejects out-of-range slot 2", false);
        tc.draftSlot = 2u;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftMatchCase("Reject_SlotMax", "DraftMatches rejects UINT_MAX slot index", false);
        tc.draftSlot = UINT_MAX;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftMatchCase("Valid_Slot1_IgnoresSlot0Open",
            "DraftMatches inspects the draft's selected slot 1 even when slot 0 is Open", true);
        tc.draftSlot = 1u;
        tc.slot0Kind = LSS_SLOT_OPEN;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftMatchCase("Reject_GenMismatch", "DraftMatches rejects generation mismatch", false);
        tc.draftGen = 13u;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftMatchCase("Valid_GenZero", "DraftMatches allows matched generation zero", true);
        tc.draftGen = 0u;
        tc.stateGen = 0u;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftMatchCase("Valid_GenMax", "DraftMatches allows matched UINT_MAX generation", true);
        tc.draftGen = UINT_MAX;
        tc.stateGen = UINT_MAX;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftMatchCase("Valid_IgnoresAbiAndSize",
            "DraftMatches ignores ABI and struct_size while DraftStateValid still enforces them", true);
        tc.zeroAbiAndSize = true;
        tc.alsoCheckDraftStateInvalid = true;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftMatchCase("Reject_FrozenPhase", "DraftMatches rejects frozen session phase", false);
        tc.phase = LSS_SESSION_FROZEN;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftMatchCase("Reject_StartLocal", "DraftMatches rejects session already starting", false);
        tc.startKind = LSS_START_LOCAL;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftMatchCase("Reject_VanillaMode", "DraftMatches rejects non-AI global mode", false);
        tc.globalMode = LSS_MODE_VANILLA;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftMatchCase("Reject_MissingSelectionValid", "DraftMatches rejects missing SELECTION_VALID", false);
        tc.validity = LSS_SNAPSHOT_TUPLE_VALID;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftMatchCase("Reject_NonCustomSlot", "DraftMatches rejects Open slot", false);
        tc.slot0Kind = LSS_SLOT_OPEN;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftMatchCase("Reject_MissingKindField", "DraftMatches rejects missing HAS_KIND flag", false);
        tc.targetSlotFields = LSS_SLOT_HAS_LEVEL;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftMatchCase("Reject_MissingLevelField", "DraftMatches rejects missing HAS_LEVEL flag", false);
        tc.targetSlotFields = LSS_SLOT_HAS_KIND;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftMatchCase("Valid_ExtraValidityAndSlotFields",
            "DraftMatches tolerates extra validity and slot field bits", true);
        tc.validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
        tc.targetSlotFields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR;
        cases.push_back(tc);
    }

    // Stage boundaries
    const unsigned stages[] = {0u, 1u, 2u, 3u, UINT_MAX};
    const bool stageValid[] = {false, true, true, false, false};
    const char* const stageIds[] = {"Stage_0", "Stage_1", "Stage_2", "Stage_3", "Stage_Max"};
    for (size_t i = 0; i < 5; ++i) {
        auto tc = MakeDraftMatchCase(stageIds[i],
            stageValid[i] ? "DraftMatches accepts valid draft stage" : "DraftMatches rejects out-of-range stage",
            stageValid[i]);
        tc.stage = stages[i];
        cases.push_back(tc);
    }

    // Hero index and source hero index boundaries (0..7 valid, 8 invalid, 9 sentinel valid, 10/UINT_MAX invalid)
    const unsigned heroes[] = {0u, 7u, 8u, 9u, 10u, UINT_MAX};
    const bool heroValid[] = {true, true, false, true, false, false};
    const char* const heroIds[] = {"Hero_0", "Hero_7", "Hero_8", "Hero_9_Sentinel", "Hero_10", "Hero_Max"};
    const char* const srcHeroIds[] = {"SrcHero_0", "SrcHero_7", "SrcHero_8", "SrcHero_9_Sentinel", "SrcHero_10", "SrcHero_Max"};
    for (size_t i = 0; i < 6; ++i) {
        auto tc = MakeDraftMatchCase(heroIds[i],
            heroValid[i] ? "DraftMatches accepts valid heroIndex" : "DraftMatches rejects invalid heroIndex",
            heroValid[i]);
        tc.heroIndex = heroes[i];
        cases.push_back(tc);

        auto stc = MakeDraftMatchCase(srcHeroIds[i],
            heroValid[i] ? "DraftMatches accepts valid sourceHeroIndex" : "DraftMatches rejects invalid sourceHeroIndex",
            heroValid[i]);
        stc.sourceHeroIndex = heroes[i];
        cases.push_back(stc);
    }
    {
        auto tc = MakeDraftMatchCase("BothHeroSentinels", "DraftMatches accepts sentinel 9 in both hero fields", true);
        tc.heroIndex = 9u;
        tc.sourceHeroIndex = 9u;
        cases.push_back(tc);
    }

    // Edited level and source level boundaries
    const unsigned levels[] = {0u, 1u, 20u, 21u, UINT_MAX};
    const bool levelValid[] = {false, true, true, false, false};
    const char* const levelIds[] = {"Level_0", "Level_1", "Level_20", "Level_21", "Level_Max"};
    const char* const srcLevelIds[] = {"SrcLevel_0", "SrcLevel_1", "SrcLevel_20", "SrcLevel_21", "SrcLevel_Max"};
    for (size_t i = 0; i < 5; ++i) {
        auto tc = MakeDraftMatchCase(levelIds[i],
            levelValid[i] ? "DraftMatches accepts valid edited level" : "DraftMatches rejects invalid edited level",
            levelValid[i]);
        tc.level = levels[i];
        cases.push_back(tc);

        auto stc = MakeDraftMatchCase(srcLevelIds[i],
            levelValid[i] ? "DraftMatches accepts valid matching source level" : "DraftMatches rejects invalid source level",
            levelValid[i]);
        stc.sourceLevel = levels[i];
        stc.targetSlotLevel = levels[i];
        cases.push_back(stc);
    }

    // Gear count boundaries
    {
        auto tc = MakeDraftMatchCase("GearCount_7", "DraftMatches accepts maximum 7 gear entries", true);
        tc.gearCount = 7u;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftMatchCase("GearCount_8", "DraftMatches rejects 8 gear entries", false);
        tc.gearCount = 8u;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftMatchCase("GearCount_Max", "DraftMatches rejects UINT_MAX gear entries", false);
        tc.gearCount = UINT_MAX;
        cases.push_back(tc);
    }

    // Source level vs edited level semantics
    {
        auto tc = MakeDraftMatchCase("Reject_SlotLevelMatchesEditedNotSource",
            "DraftMatches compares session slot level against sourceLevel rather than edited level", false);
        tc.targetSlotLevel = 19u;
        cases.push_back(tc);
    }
    {
        auto tc = MakeDraftMatchCase("Valid_SourceLevelUpdatedToMatchSlot",
            "DraftMatches succeeds once sourceLevel matches session slot level", true);
        tc.sourceLevel = 19u;
        tc.targetSlotLevel = 19u;
        cases.push_back(tc);
    }

    return cases;
}

class DraftMatchValidationSuite : public ::testing::TestWithParam<DraftMatchCase> {};

TEST_P(DraftMatchValidationSuite, VerifiesDraftConsistencyWithSessionState) {
    const DraftMatchCase& tc = GetParam();
    allure::test()
        .name(tc.title)
        .description(
            "Before committing an edited companion loadout back to the lobby, the guard checks that the draft view still matches the session's generation, selected slot, and original source level.\n\n"
            "This test verifies that:\n\n"
            "1. valid draft stages (1..2), hero indices (0..7 or sentinel 9), levels (1..20), and gear counts (0..7) match;\n"
            "2. mismatches in generation, slot state, or `sourceLevel` reject stale drafts cleanly.\n\n"
            "**Technical terms:**\n\n"
            "1. `DraftMatches` — guard comparing a `DraftGuardView` against the current `LssSessionStateV1`.\n"
            "2. `sourceLevel` — companion slot level captured when the editor opened, compared against `slots[slot].level`.\n"
            "3. `sentinel 9` — placeholder hero index representing no custom hero override yet.")
        .epic("Lobby & Session Rules")
        .feature("AI Session & Start Readiness")
        .story("Companion editor draft guard matching rules")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("normal")
        .tag("cpp")
        .parameter("slot", std::to_string(tc.draftSlot))
        .parameter("stage", std::to_string(tc.stage))
        .hiddenParameter("value", tc.caseId);

    allure::step("Construct draft view and session state", [&]() {
        LssSessionStateV1 state = EditableBaselineState();
        state.abi_version = tc.zeroAbiAndSize ? 0u : tc.abiVersion;
        state.struct_size = tc.zeroAbiAndSize ? 0u : tc.structSize;
        state.phase = tc.phase;
        state.start_kind = tc.startKind;
        state.global_mode = tc.globalMode;
        state.validity = tc.validity;
        state.generation = tc.stateGen;
        state.slots[0].kind = tc.slot0Kind;
        state.slots[1].kind = tc.slot1Kind;
        const unsigned targetSlot = tc.draftSlot < 2u ? tc.draftSlot : 0u;
        state.slots[targetSlot].fields = tc.targetSlotFields;
        state.slots[targetSlot].level = tc.targetSlotLevel;

        lss::DraftGuardView draft = EditableDraftBaseline();
        draft.active = tc.active;
        draft.slot = tc.draftSlot;
        draft.stage = tc.stage;
        draft.generation = tc.draftGen;
        draft.heroIndex = tc.heroIndex;
        draft.sourceHeroIndex = tc.sourceHeroIndex;
        draft.sourceLevel = tc.sourceLevel;
        draft.level = tc.level;
        draft.gearCount = tc.gearCount;

        const bool matched = lss::DraftMatches(tc.nullDraft ? nullptr : &draft,
                                               tc.nullState ? nullptr : &state);

        std::ostringstream json;
        json << "{\n"
             << "  \"draft_active\": " << (tc.active ? "true" : "false") << ",\n"
             << "  \"draft_slot\": " << tc.draftSlot << ",\n"
             << "  \"stage\": " << tc.stage << ",\n"
             << "  \"hero_index\": " << tc.heroIndex << ",\n"
             << "  \"source_hero_index\": " << tc.sourceHeroIndex << ",\n"
             << "  \"source_level\": " << tc.sourceLevel << ",\n"
             << "  \"edited_level\": " << tc.level << ",\n"
             << "  \"gear_count\": " << tc.gearCount << ",\n"
             << "  \"matched\": " << (matched ? "true" : "false") << "\n"
             << "}";
        AttachJson("DraftMatches evaluation", json.str());

        allure::step("Verify DraftMatches decision", [&]() {
            CheckEq(tc.expectedMatch ? "DraftMatches returns true" : "DraftMatches returns false",
                    matched, tc.expectedMatch);
            if (tc.alsoCheckDraftStateInvalid) {
                CheckFalse("DraftStateValid still rejects zeroed ABI and struct_size",
                           lss::DraftStateValid(&state, 0u, tc.stateGen));
            }
        });
    });
}

INSTANTIATE_TEST_SUITE_P(
    DraftMatchBoundaries,
    DraftMatchValidationSuite,
    ::testing::ValuesIn(BuildDraftMatchCases()),
    CaseParamName{});

TEST(SessionRulesTest, EvaluatesChangedAndSavedDraftViewsIndependently) {
    allure::test()
        .name("Changed and saved draft views are evaluated independently")
        .description(
            "When comparing an unsaved modified draft copy against the original saved draft snapshot, mutating the copy must not affect validation of the saved snapshot.\n\n"
            "This test verifies that:\n\n"
            "1. a copied draft with a mismatched `sourceLevel` is rejected;\n"
            "2. the original saved `DraftGuardView` continues to match the unchanged session state.\n\n"
            "**Technical terms:**\n\n"
            "1. `DraftGuardView` — non-owning value struct borrowing draft fields for stateless validation.")
        .epic("Lobby & Session Rules")
        .feature("AI Session & Start Readiness")
        .story("Companion editor draft guard matching rules")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("minor")
        .tag("cpp");

    allure::step("Compare mutated copy against untouched saved draft", [&]() {
        const LssSessionStateV1 state = EditableBaselineState();
        const lss::DraftGuardView saved = EditableDraftBaseline();
        lss::DraftGuardView changed = saved;
        changed.sourceLevel = 14u;

        CheckFalse("Mutated draft with sourceLevel 14 is rejected", lss::DraftMatches(&changed, &state));
        CheckTrue("Original saved draft remains valid", lss::DraftMatches(&saved, &state));
    });
}

// -----------------------------------------------------------------------------
// 6. Integration: Frozen multi-slot snapshot shape & offline party progression
// -----------------------------------------------------------------------------

enum FrozenSlotMutation {
    MUTATE_NONE = 0,
    MUTATE_HUMAN_EXTRA_FIELDS,
    MUTATE_HUMAN_LEVEL,
    MUTATE_HUMAN_GEAR_COUNT,
    MUTATE_HUMAN_HERO_BUFFER,
    MUTATE_HUMAN_GEAR_BUFFER,
    MUTATE_CLEAR_CUSTOM_COMPLETE
};

struct FrozenPartyCase {
    const char* caseId;
    const char* title;
    unsigned globalMode;
    unsigned slot0Kind;
    unsigned slot1Kind;
    FrozenSlotMutation mutation;
    bool expectedShapeValid;
    bool checkOfflineParty;
    bool expectedOfflineParty;
};

inline void PrintTo(const FrozenPartyCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

std::vector<FrozenPartyCase> BuildFrozenPartyCases() {
    return {
        {"Human_AiRandom", "Frozen party allows HUMAN + AI_RANDOM in AI mode",
         LSS_MODE_AI, LSS_SLOT_HUMAN, LSS_SLOT_AI_RANDOM, MUTATE_NONE, true, true, true},
        {"AiRandom_Human", "Frozen party allows AI_RANDOM + HUMAN in AI mode",
         LSS_MODE_AI, LSS_SLOT_AI_RANDOM, LSS_SLOT_HUMAN, MUTATE_NONE, true, false, false},
        {"Human_RejectExtraFields", "Frozen shape rejects HUMAN slot carrying non-kind field bits",
         LSS_MODE_AI, LSS_SLOT_HUMAN, LSS_SLOT_AI_RANDOM, MUTATE_HUMAN_EXTRA_FIELDS, false, false, false},
        {"Human_RejectNonZeroLevel", "Frozen shape rejects HUMAN slot carrying non-zero level",
         LSS_MODE_AI, LSS_SLOT_HUMAN, LSS_SLOT_AI_RANDOM, MUTATE_HUMAN_LEVEL, false, false, false},
        {"Human_RejectNonZeroGearCount", "Frozen shape rejects HUMAN slot carrying non-zero gear_count",
         LSS_MODE_AI, LSS_SLOT_HUMAN, LSS_SLOT_AI_RANDOM, MUTATE_HUMAN_GEAR_COUNT, false, false, false},
        {"Human_RejectNonZeroHeroBuffer", "Frozen shape rejects HUMAN slot carrying non-zero hero buffer",
         LSS_MODE_AI, LSS_SLOT_HUMAN, LSS_SLOT_AI_RANDOM, MUTATE_HUMAN_HERO_BUFFER, false, false, false},
        {"Human_RejectNonZeroGearBuffer", "Frozen shape rejects HUMAN slot carrying non-zero gear buffer",
         LSS_MODE_AI, LSS_SLOT_HUMAN, LSS_SLOT_AI_RANDOM, MUTATE_HUMAN_GEAR_BUFFER, false, false, false},
        {"DualHuman_3Player", "Frozen party allows dual HUMAN slots for 3-player co-op AI mode",
         LSS_MODE_AI, LSS_SLOT_HUMAN, LSS_SLOT_HUMAN, MUTATE_NONE, true, true, true},
        {"Human_Empty_O2E3", "Frozen party allows O2-E3 (HUMAN + EMPTY) for 2-player match",
         LSS_MODE_AI, LSS_SLOT_HUMAN, LSS_SLOT_EMPTY, MUTATE_NONE, true, true, true},
        {"Empty_Human_E2O3", "Frozen party allows E2-O3 (EMPTY + HUMAN) for 2-player match",
         LSS_MODE_AI, LSS_SLOT_EMPTY, LSS_SLOT_HUMAN, MUTATE_NONE, true, false, false},
        {"Human_Open_Unjoined", "Frozen shape rejects HUMAN alongside unresolved OPEN slot",
         LSS_MODE_AI, LSS_SLOT_HUMAN, LSS_SLOT_OPEN, MUTATE_NONE, false, false, false},
        {"Solo_Human_Rejected", "Frozen party rejects HUMAN slot when global mode is SOLO",
         LSS_MODE_SOLO, LSS_SLOT_HUMAN, LSS_SLOT_EMPTY, MUTATE_NONE, false, true, false},
        {"Open_AiRandom_RejectedOffline", "HasOfflineLastStandParty rejects unjoined OPEN + AI_RANDOM",
         LSS_MODE_AI, LSS_SLOT_OPEN, LSS_SLOT_AI_RANDOM, MUTATE_NONE, true, true, false},
        {"Human_AiCustom_Complete", "Frozen shape allows HUMAN + complete AI_CUSTOM companion",
         LSS_MODE_AI, LSS_SLOT_HUMAN, LSS_SLOT_AI_CUSTOM, MUTATE_NONE, true, false, false},
        {"Human_AiCustom_MissingCompleteBit", "Frozen shape rejects HUMAN + AI_CUSTOM without CUSTOM_COMPLETE",
         LSS_MODE_AI, LSS_SLOT_HUMAN, LSS_SLOT_AI_CUSTOM, MUTATE_CLEAR_CUSTOM_COMPLETE, false, false, false},
    };
}

void ConfigureFrozenSlot(LssSessionSlotV1* slot, unsigned kind) {
    *slot = {};
    slot->kind = kind;
    if (kind == LSS_SLOT_AI_RANDOM) {
        slot->fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
        slot->level = 12u;
    } else if (kind == LSS_SLOT_AI_CUSTOM) {
        slot->fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR;
        slot->level = 20u;
        std::memcpy(slot->hero, "farseer", sizeof("farseer"));
    } else {
        slot->fields = LSS_SLOT_HAS_KIND;
    }
}

class FrozenPartySnapshotSuite : public ::testing::TestWithParam<FrozenPartyCase> {};

TEST_P(FrozenPartySnapshotSuite, ValidatesFrozenPartyShapeAndOfflineEligibility) {
    const FrozenPartyCase& tc = GetParam();
    allure::test()
        .name(tc.title)
        .description(
            "When a host starts a match, the lobby snapshot freezes into a read-only tuple describing every seat (Human, Custom AI, Random AI, or Empty) and determines whether offline progression rules apply.\n\n"
            "This test verifies that:\n\n"
            "1. frozen human seats contain only `LSS_SLOT_HAS_KIND` with zeroed AI loadout buffers;\n"
            "2. 2-player (`HUMAN + EMPTY` / `HUMAN + AI`) and 3-player (`HUMAN + HUMAN`) frozen AI-mode parties satisfy both snapshot shape validation and offline progression eligibility;\n"
            "3. unresolved `OPEN` seats, `SOLO` mode with humans, or incomplete `AI_CUSTOM` flags are rejected.\n\n"
            "**Technical terms:**\n\n"
            "1. `LssProductSessionSnapshotShapeValidV1` — C ABI validator verifying frozen slot invariants.\n"
            "2. `HasOfflineLastStandParty` — helper classifying local/private-party sessions eligible for offline progression.\n"
            "3. `LSS_SNAPSHOT_CUSTOM_COMPLETE` — validity bit required whenever a frozen slot is `LSS_SLOT_AI_CUSTOM`.")
        .epic("Lobby & Session Rules")
        .feature("AI Session & Start Readiness")
        .story("Frozen multi-slot party shape and offline progression boundary")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp")
        .parameter("global_mode", tc.globalMode == LSS_MODE_SOLO ? "SOLO" : "AI")
        .parameter("slot_2", SlotKindName(tc.slot0Kind))
        .parameter("slot_3", SlotKindName(tc.slot1Kind))
        .hiddenParameter("value", tc.caseId);

    allure::step("Build frozen session snapshot", [&]() {
        LssSessionStateV1 frozen = MakeFrozenSession(7u, tc.globalMode, LSS_START_LOCAL);
        frozen.validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
        if (tc.slot0Kind == LSS_SLOT_AI_CUSTOM || tc.slot1Kind == LSS_SLOT_AI_CUSTOM) {
            frozen.validity |= LSS_SNAPSHOT_CUSTOM_COMPLETE;
        }
        ConfigureFrozenSlot(&frozen.slots[0], tc.slot0Kind);
        ConfigureFrozenSlot(&frozen.slots[1], tc.slot1Kind);

        switch (tc.mutation) {
        case MUTATE_HUMAN_EXTRA_FIELDS:
            frozen.slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
            break;
        case MUTATE_HUMAN_LEVEL:
            frozen.slots[0].level = 5u;
            break;
        case MUTATE_HUMAN_GEAR_COUNT:
            frozen.slots[0].gear_count = 1u;
            break;
        case MUTATE_HUMAN_HERO_BUFFER:
            frozen.slots[0].hero[0] = 'x';
            break;
        case MUTATE_HUMAN_GEAR_BUFFER:
            frozen.slots[0].gear[6] = 42u;
            break;
        case MUTATE_CLEAR_CUSTOM_COMPLETE:
            frozen.validity &= ~LSS_SNAPSHOT_CUSTOM_COMPLETE;
            break;
        case MUTATE_NONE:
        default:
            break;
        }

        const bool shapeValid = LssProductSessionSnapshotShapeValidV1(&frozen) != 0;
        const bool offlineParty = lss::HasOfflineLastStandParty(frozen);

        std::ostringstream json;
        json << "{\n"
             << "  \"global_mode\": \"" << (tc.globalMode == LSS_MODE_SOLO ? "SOLO" : "AI") << "\",\n"
             << "  \"slot_2\": \"" << SlotKindName(tc.slot0Kind) << "\",\n"
             << "  \"slot_3\": \"" << SlotKindName(tc.slot1Kind) << "\",\n"
             << "  \"validity\": " << frozen.validity << ",\n"
             << "  \"shape_valid\": " << (shapeValid ? "true" : "false") << ",\n"
             << "  \"offline_party\": " << (offlineParty ? "true" : "false") << "\n"
             << "}";
        AttachJson("Frozen party snapshot evaluation", json.str());

        allure::step("Verify frozen snapshot shape and offline party rules", [&]() {
            CheckEq(tc.expectedShapeValid ? "LssProductSessionSnapshotShapeValidV1 returns non-zero"
                                          : "LssProductSessionSnapshotShapeValidV1 returns zero",
                    shapeValid, tc.expectedShapeValid);
            if (tc.checkOfflineParty) {
                CheckEq(tc.expectedOfflineParty ? "HasOfflineLastStandParty returns true"
                                                : "HasOfflineLastStandParty returns false",
                        offlineParty, tc.expectedOfflineParty);
            }
        });
    });
}

INSTANTIATE_TEST_SUITE_P(
    FrozenPartyShapes,
    FrozenPartySnapshotSuite,
    ::testing::ValuesIn(BuildFrozenPartyCases()),
    CaseParamName{});

} // namespace
