#include "tests/support/allure_test_helpers.h"
#include "../../src/adapters/dow2/ui/hero_selection/roster/hero_selection_roster_identity.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <ostream>
#include <sstream>
#include <string>
#include <type_traits>

namespace {

using lss::ui::HeroSelectionCopiedRow;
using lss::ui::HeroSelectionJoinOutcome;
using lss::ui::HeroSelectionJoinResult;
using lss::ui::HeroSelectionRosterIdentity;
using lss::ui::HeroSelectionRosterPorts;
using lss::ui::HeroSelectionRowRead;

const unsigned kRows = lss::ui::kHeroSelectionRosterCount;
const unsigned kUnmapped = 0xFFFFFFFFu;

static_assert(kRows == 8u, "the standalone catalogue has eight persisted hero IDs");
static_assert(!std::is_copy_constructible<HeroSelectionRosterIdentity>::value,
              "the module-lifetime owner is not copied");
static_assert(!std::is_copy_assignable<HeroSelectionRosterIdentity>::value,
              "the module-lifetime owner is not copy-assigned");
static_assert(!std::is_move_constructible<HeroSelectionRosterIdentity>::value,
              "the module-lifetime owner is not moved");
static_assert(!std::is_move_assignable<HeroSelectionRosterIdentity>::value,
              "the module-lifetime owner is not move-assigned");

// Independent expected names; they are copied into rows, never treated as native addresses.
const char* const kTokens[kRows] = {
    "sbps\\core\\race_eldar\\survive\\farseer_hero",
    "sbps\\core\\race_ork\\survive\\mekboy_hero",
    "sbps\\core\\race_marine\\survive\\tactical_marine_hero",
    "sbps\\core\\race_tyranid\\survive\\hive_tyrant_hero",
    "sbps\\core\\race_chaos\\survive\\chaos_sorcerer_hero",
    "sbps\\core\\race_imperial_guard\\survive\\ig_commander_hero",
    "sbps\\core\\race_tau\\survive\\commander_hero",
    "sbps\\core\\race_necron\\survive\\necron_overlord_hero"
};

const unsigned kOrdered[kRows] = {0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u};
const unsigned kPermuted[kRows] = {5u, 1u, 7u, 0u, 6u, 3u, 2u, 4u};
const unsigned kOtherPermutation[kRows] = {7u, 2u, 4u, 0u, 6u, 1u, 3u, 5u};

HeroSelectionRosterIdentity startupOwner;

bool Equal(const char* actual, const char* expected) {
    return actual && std::strcmp(actual, expected) == 0;
}

struct Fixture {
    HeroSelectionCopiedRow rows[kRows];
    HeroSelectionRowRead reads[kRows];
    unsigned canonicalByRow[kRows];
    unsigned readOrder[kRows];
    unsigned readCalls;
    unsigned threadCalls;
    unsigned threadValue;
    const HeroSelectionRosterIdentity* owner;
    unsigned expectedGeneration;
    unsigned previousThread;
    bool previousExpectedOrder;
    bool validRows;
    bool zeroedOutput;
    bool threadAfterRows;
    bool threadAfterJoin;
};

void Init(Fixture& fixture, const unsigned* canonicalByRow, unsigned identityBase,
          unsigned threadValue) {
    fixture = Fixture{};
    fixture.threadValue = threadValue;
    fixture.validRows = true;
    fixture.zeroedOutput = true;
    for (unsigned row = 0u; row < kRows; ++row) {
        fixture.canonicalByRow[row] = canonicalByRow[row];
        std::strcpy(fixture.rows[row].filename, kTokens[canonicalByRow[row]]);
        // Arbitrary scalar IDs only: no pointer casts or native-object dereferences.
        fixture.rows[row].pbg = identityBase + row + 1u;
        fixture.rows[row].filenameAddress = identityBase + 100u + row;
        fixture.reads[row] = HeroSelectionRowRead::Copied;
    }
}

HeroSelectionRowRead ReadRow(void* context, unsigned row, HeroSelectionCopiedRow* out) {
    Fixture& fixture = *static_cast<Fixture*>(context);
    if (fixture.readCalls < kRows) fixture.readOrder[fixture.readCalls] = row;
    ++fixture.readCalls;
    if (row >= kRows || !out) {
        fixture.validRows = false;
        return HeroSelectionRowRead::SelectorRowUnreadable;
    }
    bool zero = out->pbg == 0u && out->filenameAddress == 0u;
    for (unsigned i = 0u; i < lss::ui::kHeroSelectionFilenameCapacity; ++i)
        zero = zero && out->filename[i] == '\0';
    fixture.zeroedOutput = fixture.zeroedOutput && zero;
    const HeroSelectionRowRead read = fixture.reads[row];
    if (read == HeroSelectionRowRead::Copied || read == HeroSelectionRowRead::FilenameCopyFailed)
        *out = fixture.rows[row];
    return read;
}

unsigned CaptureThread(void* context) {
    Fixture& fixture = *static_cast<Fixture*>(context);
    ++fixture.threadCalls;
    fixture.threadAfterRows = fixture.readCalls == kRows;
    const HeroSelectionRosterIdentity* owner = fixture.owner;
    bool joined = owner && owner->Mask() == 0xFFu && !owner->Conflict() &&
                  owner->Generation() == fixture.expectedGeneration &&
                  owner->PbgGeneration() == fixture.expectedGeneration &&
                  owner->CaptureThread() == fixture.previousThread &&
                  owner->ExpectedOrderFlag() == fixture.previousExpectedOrder;
    for (unsigned row = 0u; owner && row < kRows; ++row) {
        const unsigned canonical = fixture.canonicalByRow[row];
        joined = joined && owner->NativeIndex(canonical) == row &&
                 owner->Pbg(canonical) == fixture.rows[row].pbg;
    }
    fixture.threadAfterJoin = joined;
    return fixture.threadValue;
}

HeroSelectionRosterPorts Ports(Fixture& fixture, const HeroSelectionRosterIdentity& owner,
                               unsigned generation) {
    fixture.owner = &owner;
    fixture.expectedGeneration = generation;
    fixture.previousThread = owner.CaptureThread();
    fixture.previousExpectedOrder = owner.ExpectedOrderFlag();
    const HeroSelectionRosterPorts ports = {&fixture, ReadRow, CaptureThread};
    return ports;
}

bool AllRowsRead(const Fixture& fixture, unsigned threadCalls) {
    bool ok = fixture.validRows && fixture.zeroedOutput && fixture.readCalls == kRows &&
              fixture.threadCalls == threadCalls;
    for (unsigned row = 0u; row < kRows; ++row)
        ok = ok && fixture.readOrder[row] == row;
    return ok && (!threadCalls || (fixture.threadAfterRows && fixture.threadAfterJoin));
}

struct Snapshot {
    unsigned indices[kRows];
    unsigned pbgs[kRows];
    unsigned mask;
    bool conflict;
    unsigned generation;
    bool expectedOrder;
    unsigned pbgGeneration;
    unsigned captureThread;
};

Snapshot Take(const HeroSelectionRosterIdentity& owner) {
    Snapshot state = {};
    for (unsigned canonical = 0u; canonical < kRows; ++canonical) {
        state.indices[canonical] = owner.NativeIndex(canonical);
        state.pbgs[canonical] = owner.Pbg(canonical);
    }
    state.mask = owner.Mask();
    state.conflict = owner.Conflict();
    state.generation = owner.Generation();
    state.expectedOrder = owner.ExpectedOrderFlag();
    state.pbgGeneration = owner.PbgGeneration();
    state.captureThread = owner.CaptureThread();
    return state;
}

bool Same(const Snapshot& left, const Snapshot& right) {
    bool same = left.mask == right.mask && left.conflict == right.conflict &&
                left.generation == right.generation &&
                left.expectedOrder == right.expectedOrder &&
                left.pbgGeneration == right.pbgGeneration &&
                left.captureThread == right.captureThread;
    for (unsigned canonical = 0u; canonical < kRows; ++canonical)
        same = same && left.indices[canonical] == right.indices[canonical] &&
               left.pbgs[canonical] == right.pbgs[canonical];
    return same;
}

bool RowsAccepted(const HeroSelectionJoinResult& result, const Fixture& fixture,
                  const unsigned* canonicalByRow) {
    bool accepted = true;
    for (unsigned row = 0u; row < kRows; ++row) {
        accepted = accepted && result.rows[row].canonical == static_cast<int>(canonicalByRow[row]) &&
                   Equal(result.rows[row].reason, "accepted") &&
                   Equal(result.rows[row].copied.filename, fixture.rows[row].filename) &&
                   result.rows[row].copied.pbg == fixture.rows[row].pbg &&
                   result.rows[row].copied.filenameAddress == fixture.rows[row].filenameAddress;
    }
    return accepted;
}

bool MappingMatches(const HeroSelectionRosterIdentity& owner, const Fixture& fixture,
                    const unsigned* canonicalByRow, unsigned generation) {
    bool matches = true;
    for (unsigned row = 0u; row < kRows; ++row) {
        const unsigned canonical = canonicalByRow[row];
        matches = matches && owner.NativeIndex(canonical) == row &&
                  owner.CanonicalForNativeIndex(row, generation) == static_cast<int>(canonical) &&
                  owner.Pbg(canonical) == fixture.rows[row].pbg;
    }
    return matches;
}

const char* OutcomeName(HeroSelectionJoinOutcome outcome) {
    switch (outcome) {
    case HeroSelectionJoinOutcome::Joined: return "Joined";
    case HeroSelectionJoinOutcome::RowRefused: return "RowRefused";
    case HeroSelectionJoinOutcome::IndexConflict: return "IndexConflict";
    case HeroSelectionJoinOutcome::PbgInvalid: return "PbgInvalid";
    }
    return "Unknown";
}

std::string FormatOwnerSnapshotJson(const HeroSelectionRosterIdentity& owner,
                                    const HeroSelectionJoinResult* result) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"mask\": " << owner.Mask() << ",\n"
        << "  \"conflict\": " << (owner.Conflict() ? "true" : "false") << ",\n"
        << "  \"generation\": " << owner.Generation() << ",\n"
        << "  \"expected_order_flag\": " << (owner.ExpectedOrderFlag() ? "true" : "false") << ",\n"
        << "  \"pbg_generation\": " << owner.PbgGeneration() << ",\n"
        << "  \"capture_thread\": " << owner.CaptureThread() << ",\n"
        << "  \"native_indices\": [";
    for (unsigned c = 0u; c < kRows; ++c) {
        if (c > 0u) oss << ", ";
        oss << owner.NativeIndex(c);
    }
    oss << "],\n"
        << "  \"pbgs\": [";
    for (unsigned c = 0u; c < kRows; ++c) {
        if (c > 0u) oss << ", ";
        oss << owner.Pbg(c);
    }
    oss << "]";
    if (result) {
        oss << ",\n"
            << "  \"join_outcome\": \"" << OutcomeName(result->outcome) << "\",\n"
            << "  \"refusal\": \"" << lss::test::JsonEscape(result->refusal ? result->refusal : "<null>") << "\"\n";
    } else {
        oss << "\n";
    }
    oss << "}";
    return oss.str();
}

struct FirstPassRefusalCase {
    const char* paramName;
    const char* label;
    const char* expectedReason;
    unsigned shape;
};

inline void PrintTo(const FirstPassRefusalCase& tc, std::ostream* os) {
    *os << tc.paramName;
}

struct FirstPassRefusalParamName {
    std::string operator()(const ::testing::TestParamInfo<FirstPassRefusalCase>& info) const {
        return info.param.paramName;
    }
};

class HeroSelectionFirstPassRefusalSuite : public ::testing::TestWithParam<FirstPassRefusalCase> {};

struct PbgPrefixRefusalCase {
    const char* paramName;
    unsigned failingRow;
};

inline void PrintTo(const PbgPrefixRefusalCase& tc, std::ostream* os) {
    *os << tc.paramName;
}

struct PbgPrefixRefusalParamName {
    std::string operator()(const ::testing::TestParamInfo<PbgPrefixRefusalCase>& info) const {
        return info.param.paramName;
    }
};

class HeroSelectionPbgPrefixRefusalSuite : public ::testing::TestWithParam<PbgPrefixRefusalCase> {};

TEST(HeroSelectionRosterIdentitySuite, StartupStateHasUnmappedIndicesAndStableTokens) {
    allure::test()
        .name("Startup roster state is unmapped and canonical hero blueprint tokens are stable")
        .description(
            "Before the Hero Selection screen captures the native hero roster, all 8 canonical "
            "hero slots start unmapped with zero PBG identities and zero generation state. Each "
            "canonical hero blueprint token must match the standalone catalogue, remain pointer-stable "
            "across resets, compare case-sensitively, and reject invalid inputs.\n\n"
            "**Technical terms:**\n\n"
            "1. `HeroSelectionRosterIdentity` — module-lifetime non-copyable owner of native-row-to-canonical mapping.\n"
            "2. `Token` / `CanonicalFromToken` — bidirectional canonical hero blueprint string lookup.\n"
            "3. `lstrcmpA` — Windows ANSI string comparison verifying case-sensitive token matching.")
        .epic("Multiplayer & Native Runtime")
        .feature("Hero Selection Roster Row & Identity Mapping")
        .story("Startup identity state and canonical blueprint tokens")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("critical")
        .tag("cpp");

    HeroSelectionRosterIdentity& owner = startupOwner;
    bool startup = owner.Mask() == 0u && !owner.Conflict() && owner.Generation() == 0u &&
                   !owner.ExpectedOrderFlag() && owner.PbgGeneration() == 0u &&
                   owner.CaptureThread() == 0u && !owner.Ready(0u) &&
                   !owner.ExpectedOrder(0u);
    bool tokens = true;
    const char* stable[kRows] = {};

    allure::step("Inspect startup unmapped state and canonical blueprint tokens", [&]() {
        for (unsigned canonical = 0u; canonical < kRows; ++canonical) {
            stable[canonical] = HeroSelectionRosterIdentity::Token(canonical);
            startup = startup && owner.NativeIndex(canonical) == kUnmapped &&
                      owner.Pbg(canonical) == 0u &&
                      owner.CanonicalForNativeIndex(canonical, 0u) == -1;
            tokens = tokens && stable[canonical] == lss::HeroBlueprint(canonical) &&
                     Equal(stable[canonical], kTokens[canonical]) &&
                     HeroSelectionRosterIdentity::CanonicalFromToken(kTokens[canonical]) ==
                         static_cast<int>(canonical);
        }
        owner.BeginEditorCapture();
        for (unsigned canonical = 0u; canonical < kRows; ++canonical)
            tokens = tokens && stable[canonical] == HeroSelectionRosterIdentity::Token(canonical);
        lss::test::AttachJson("Startup roster owner snapshot", FormatOwnerSnapshotJson(owner, nullptr));
    });

    allure::step("Verify startup state, stable token pointers, and case-sensitive rejection", [&]() {
        lss::test::CheckTrue("Startup state has unmapped indices and zero capture metadata", startup);
        lss::test::CheckTrue("Canonical tokens have stable pointers across BeginEditorCapture", tokens);
        lss::test::CheckTrue("Out-of-range Token(kRows) returns nullptr",
                             !HeroSelectionRosterIdentity::Token(kRows));
        lss::test::CheckTrue("Sentinel Token(kUnmapped) returns nullptr",
                             !HeroSelectionRosterIdentity::Token(kUnmapped));
        lss::test::CheckEq("Null token returns -1", HeroSelectionRosterIdentity::CanonicalFromToken(nullptr), -1);
        lss::test::CheckEq("Empty token returns -1", HeroSelectionRosterIdentity::CanonicalFromToken(""), -1);
        lss::test::CheckEq("Unknown token returns -1",
                           HeroSelectionRosterIdentity::CanonicalFromToken("unknown_hero"), -1);

        char changedCase[lss::ui::kHeroSelectionFilenameCapacity] = {};
        std::strcpy(changedCase, kTokens[0]);
        changedCase[0] = 'S';
        const int platformResult = lstrcmpA(changedCase, kTokens[0]);
        lss::test::CheckTrue("Windows lstrcmpA detects case difference", platformResult != 0);
        lss::test::CheckEq("Case-altered token is rejected (-1)",
                           HeroSelectionRosterIdentity::CanonicalFromToken(changedCase), -1);
    });
}

TEST(HeroSelectionRosterIdentitySuite, OrderedAndPermutedCapturesPublishExpectedMappings) {
    allure::test()
        .name("Ordered generation-0 and permuted generation-27 captures publish exact hero mappings")
        .description(
            "Whether the native Hero Selection list is ordered canonically or permuted by a mod, "
            "joining all 8 valid rows must read rows once in native order, invoke the capture-thread "
            "callback once after joining, publish bidirectional indices and PBG tokens for that "
            "generation, and reject stale generations or out-of-range indices.\n\n"
            "**Technical terms:**\n\n"
            "1. `JoinCopiedRows` — reads 8 native rows, validates tokens and PBGs, and records capture thread.\n"
            "2. `ExpectedOrder(generation)` — true only when native row `i` matches canonical hero `i`.\n"
            "3. `PbgGeneration()` — generation associated with the published PBG identity array.")
        .epic("Multiplayer & Native Runtime")
        .feature("Hero Selection Roster Row & Identity Mapping")
        .story("Ordered and permuted roster join lifecycle")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("critical")
        .tag("cpp");

    HeroSelectionRosterIdentity owner;
    Fixture ordered;
    Init(ordered, kOrdered, 1000u, 101u);
    HeroSelectionJoinResult result = {};
    bool zeroJoined = false;

    allure::step("Join generation-0 ordered native roster", [&]() {
        zeroJoined = owner.JoinCopiedRows(Ports(ordered, owner, 0u), 0u, &result);
        lss::test::AttachJson("Generation-0 ordered join snapshot", FormatOwnerSnapshotJson(owner, &result));
    });

    allure::step("Verify generation-0 ordered indices, PBGs, and stale-index guards", [&]() {
        lss::test::CheckTrue("JoinCopiedRows succeeds for generation 0", zeroJoined);
        lss::test::CheckTrue("Outcome is Joined", result.outcome == HeroSelectionJoinOutcome::Joined);
        lss::test::CheckTrue("Refusal string is none", Equal(result.refusal, "none"));
        lss::test::CheckTrue("All 8 diagnostic rows accepted", RowsAccepted(result, ordered, kOrdered));
        lss::test::CheckTrue("All 8 rows read once and CaptureThread ran after join", AllRowsRead(ordered, 1u));
        lss::test::CheckEq("Mask equals 0xFF", owner.Mask(), 0xFFu);
        lss::test::CheckFalse("No index conflict", owner.Conflict());
        lss::test::CheckTrue("Owner is Ready at generation 0", owner.Ready(0u));
        lss::test::CheckTrue("Owner reports ExpectedOrder at generation 0", owner.ExpectedOrder(0u));
        lss::test::CheckEq("Generation equals 0", owner.Generation(), 0u);
        lss::test::CheckEq("PbgGeneration equals 0", owner.PbgGeneration(), 0u);
        lss::test::CheckEq("CaptureThread equals 101", owner.CaptureThread(), 101u);
        lss::test::CheckTrue("Bidirectional mapping and PBGs match ordered fixture",
                             MappingMatches(owner, ordered, kOrdered, 0u));
        lss::test::CheckFalse("Stale generation 1 is not Ready", owner.Ready(1u));
        lss::test::CheckFalse("Stale generation 1 is not ExpectedOrder", owner.ExpectedOrder(1u));
        lss::test::CheckEq("Stale generation 1 lookup returns -1", owner.CanonicalForNativeIndex(0u, 1u), -1);
        lss::test::CheckEq("Out-of-range kRows lookup returns -1", owner.CanonicalForNativeIndex(kRows, 0u), -1);
        lss::test::CheckEq("Sentinel kUnmapped lookup returns -1", owner.CanonicalForNativeIndex(kUnmapped, 0u), -1);
    });

    Fixture permuted;
    Init(permuted, kPermuted, 2000u, 202u);
    result = HeroSelectionJoinResult{};
    bool joined = false;

    allure::step("Join generation-27 permuted native roster", [&]() {
        joined = owner.JoinCopiedRows(Ports(permuted, owner, 27u), 27u, &result);
        lss::test::AttachJson("Generation-27 permuted join snapshot", FormatOwnerSnapshotJson(owner, &result));
    });

    allure::step("Verify generation-27 permuted mapping is Ready without ExpectedOrder", [&]() {
        lss::test::CheckTrue("JoinCopiedRows succeeds for generation 27", joined);
        lss::test::CheckTrue("Outcome is Joined", result.outcome == HeroSelectionJoinOutcome::Joined);
        lss::test::CheckTrue("Refusal string is none", Equal(result.refusal, "none"));
        lss::test::CheckTrue("All 8 diagnostic rows accepted", RowsAccepted(result, permuted, kPermuted));
        lss::test::CheckTrue("All 8 rows read once and CaptureThread ran after join", AllRowsRead(permuted, 1u));
        lss::test::CheckTrue("Owner is Ready at generation 27", owner.Ready(27u));
        lss::test::CheckFalse("Permuted roster is not ExpectedOrder(27)", owner.ExpectedOrder(27u));
        lss::test::CheckFalse("ExpectedOrderFlag is false", owner.ExpectedOrderFlag());
        lss::test::CheckFalse("Previous generation 0 is no longer Ready", owner.Ready(0u));
        lss::test::CheckEq("Mask equals 0xFF", owner.Mask(), 0xFFu);
        lss::test::CheckFalse("No index conflict", owner.Conflict());
        lss::test::CheckEq("Generation equals 27", owner.Generation(), 27u);
        lss::test::CheckEq("PbgGeneration equals 27", owner.PbgGeneration(), 27u);
        lss::test::CheckEq("CaptureThread equals 202", owner.CaptureThread(), 202u);
        lss::test::CheckTrue("Bidirectional mapping and PBGs match permuted fixture",
                             MappingMatches(owner, permuted, kPermuted, 27u));
    });
}

TEST_P(HeroSelectionFirstPassRefusalSuite, RefusesInvalidRowAndPreservesSeededState) {
    const FirstPassRefusalCase& tc = GetParam();
    allure::test()
        .name(std::string("First-pass refusal preserves prior state: ") + tc.label)
        .description(
            "When reading the native Hero Selection rows fails in pass 1 (unreadable selector row, "
            "unreadable PBG, failed filename copy, unknown hero token, or duplicate hero token), "
            "the join must fail before invoking the capture-thread callback and leave the previously "
            "seeded roster mapping intact.\n\n"
            "**Technical terms:**\n\n"
            "1. `HeroSelectionJoinOutcome::RowRefused` — first-pass refusal before committing new mapping state.\n"
            "2. `HeroSelectionRowDiagnostic` — per-row diagnostic reason (`selector_row_unreadable`, etc.).\n"
            "3. `CaptureThread` — callback that must not be invoked (`threadCalls == 0`) on row refusal.")
        .epic("Multiplayer & Native Runtime")
        .feature("Hero Selection Roster Row & Identity Mapping")
        .story("First-pass row refusal preserves prior roster state")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("critical")
        .tag("cpp")
        .parameter("Refusal reason", tc.expectedReason)
        .hiddenParameter("value", tc.paramName);

    HeroSelectionRosterIdentity owner;
    Fixture seed;
    Init(seed, kPermuted, 3000u, 303u);
    HeroSelectionJoinResult seedResult = {};
    Snapshot oldState = {};

    allure::step("Seed owner with valid permuted roster at generation 31", [&]() {
        const bool seeded = owner.JoinCopiedRows(Ports(seed, owner, 31u), 31u, &seedResult);
        lss::test::CheckTrue("Seed capture succeeds", seeded);
        oldState = Take(owner);
    });

    Fixture attempt;
    Init(attempt, kOrdered, 4000u + tc.shape * 200u, 404u + tc.shape);
    HeroSelectionJoinResult result = {};
    bool joined = true;

    allure::step(std::string("Attempt generation-99 join with failing row 2 (") + tc.expectedReason + ")", [&]() {
        if (tc.shape == 0u) attempt.reads[2] = HeroSelectionRowRead::SelectorRowUnreadable;
        if (tc.shape == 1u) attempt.reads[2] = HeroSelectionRowRead::FilenamePbgUnreadable;
        if (tc.shape == 2u) {
            attempt.reads[2] = HeroSelectionRowRead::FilenameCopyFailed;
            attempt.rows[2].filename[0] = '\0';
            attempt.rows[2].filenameAddress = 0u;
        }
        if (tc.shape == 3u) std::strcpy(attempt.rows[2].filename, "unknown_hero");
        if (tc.shape == 4u) std::strcpy(attempt.rows[2].filename, kTokens[1]);
        std::strcpy(attempt.rows[5].filename, "another_unknown_hero");

        joined = owner.JoinCopiedRows(Ports(attempt, owner, 99u), 99u, &result);
        lss::test::AttachJson("First-pass refusal snapshot", FormatOwnerSnapshotJson(owner, &result));
    });

    allure::step("Verify refusal diagnostics and intact prior generation-31 state", [&]() {
        lss::test::CheckFalse("JoinCopiedRows returns false", joined);
        lss::test::CheckTrue("Outcome is RowRefused", result.outcome == HeroSelectionJoinOutcome::RowRefused);
        lss::test::CheckTrue("First refusal matches expected reason", Equal(result.refusal, tc.expectedReason));
        lss::test::CheckTrue("Row 2 diagnostic matches expected reason",
                             Equal(result.rows[2].reason, tc.expectedReason));
        lss::test::CheckTrue("Row 5 secondary unknown token also recorded",
                             Equal(result.rows[5].reason, "filename_not_in_canonical_roster"));
        lss::test::CheckTrue("Row 6 diagnostic remains accepted", Equal(result.rows[6].reason, "accepted"));
        lss::test::CheckTrue("Row 7 diagnostic remains accepted", Equal(result.rows[7].reason, "accepted"));
        lss::test::CheckTrue("All 8 rows read without invoking CaptureThread", AllRowsRead(attempt, 0u));
        lss::test::CheckTrue("Owner snapshot matches prior seeded state", Same(oldState, Take(owner)));
        lss::test::CheckTrue("Seed generation 31 remains Ready", owner.Ready(31u));
        lss::test::CheckFalse("Failed generation 99 is not Ready", owner.Ready(99u));
    });
}

const FirstPassRefusalCase kFirstPassRefusalCases[] = {
    {"selector_row_unreadable", "selector row unreadable", "selector_row_unreadable", 0u},
    {"filename_pbg_unreadable", "PBG address unreadable", "filename_pbg_unreadable", 1u},
    {"filename_copy_failed", "null or failed filename copy", "filename_copy_failed", 2u},
    {"unknown_token", "unknown blueprint token", "filename_not_in_canonical_roster", 3u},
    {"duplicate_token", "duplicate blueprint token", "duplicate_native_token", 4u},
};

INSTANTIATE_TEST_SUITE_P(
    FirstPassRefusals,
    HeroSelectionFirstPassRefusalSuite,
    ::testing::ValuesIn(kFirstPassRefusalCases),
    FirstPassRefusalParamName{});

TEST_P(HeroSelectionPbgPrefixRefusalSuite, ZeroPbgClearsMaskAndPreservesWrittenPrefix) {
    const PbgPrefixRefusalCase& tc = GetParam();
    allure::test()
        .name("Zero PBG at row " + std::to_string(tc.failingRow) + " clears mask and preserves written prefix")
        .description(
            "When all 8 blueprint tokens succeed in pass 1 but the PBG identity commit encounters "
            "a zero PBG at a row boundary, the join must refuse with `PbgInvalid`, clear the mask "
            "to `0`, preserve the prior generation metadata, and retain only the PBG prefix written "
            "before the failing row.\n\n"
            "**Technical terms:**\n\n"
            "1. `HeroSelectionJoinOutcome::PbgInvalid` — refusal outcome when a copied row reports `pbg == 0`.\n"
            "2. `native_roster_pbg_join_invalid` — static refusal reason string for zero-PBG port failure.\n"
            "3. `Mask()` — cleared to `0` while keeping prior `Generation()` and `CaptureThread()`.")
        .epic("Multiplayer & Native Runtime")
        .feature("Hero Selection Roster Row & Identity Mapping")
        .story("Zero-PBG second-pass refusal and prefix state invariant")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("critical")
        .tag("cpp")
        .parameter("Failing row", std::to_string(tc.failingRow))
        .hiddenParameter("value", tc.paramName);

    HeroSelectionRosterIdentity owner;
    Fixture seed;
    Init(seed, kOrdered, 6000u, 606u);
    HeroSelectionJoinResult seedResult = {};
    Snapshot oldState = {};

    allure::step("Seed owner with valid ordered roster at generation 42", [&]() {
        const bool seeded = owner.JoinCopiedRows(Ports(seed, owner, 42u), 42u, &seedResult);
        lss::test::CheckTrue("PBG prefix seed succeeds", seeded);
        oldState = Take(owner);
    });

    Fixture attempt;
    Init(attempt, kOtherPermutation, 7000u, 707u);
    // Port-level negative only: the native adapter refuses zero PBG before Copied.
    attempt.rows[tc.failingRow].pbg = 0u;
    HeroSelectionJoinResult result = {};
    bool joined = true;

    allure::step("Attempt generation-43 join with zero PBG at row " + std::to_string(tc.failingRow), [&]() {
        joined = owner.JoinCopiedRows(Ports(attempt, owner, 43u), 43u, &result);
        lss::test::AttachJson("Zero-PBG refusal snapshot", FormatOwnerSnapshotJson(owner, &result));
    });

    allure::step("Verify cleared mask, preserved metadata, and exact written PBG prefix", [&]() {
        unsigned expectedPbgs[kRows] = {};
        for (unsigned row = 0u; row < tc.failingRow; ++row)
            expectedPbgs[kOtherPermutation[row]] = attempt.rows[row].pbg;

        lss::test::CheckFalse("JoinCopiedRows returns false", joined);
        lss::test::CheckTrue("Outcome is PbgInvalid", result.outcome == HeroSelectionJoinOutcome::PbgInvalid);
        lss::test::CheckTrue("Refusal matches native_roster_pbg_join_invalid",
                             Equal(result.refusal, "native_roster_pbg_join_invalid"));
        lss::test::CheckTrue("All 8 rows accepted pass-1 diagnostics",
                             RowsAccepted(result, attempt, kOtherPermutation));
        lss::test::CheckTrue("All 8 rows read without invoking CaptureThread", AllRowsRead(attempt, 0u));
        lss::test::CheckEq("Mask is cleared to 0", owner.Mask(), 0u);
        lss::test::CheckFalse("No index conflict", owner.Conflict());
        lss::test::CheckEq("Generation remains at prior value", owner.Generation(), oldState.generation);
        lss::test::CheckEq("PbgGeneration remains at prior value", owner.PbgGeneration(), oldState.pbgGeneration);
        lss::test::CheckEq("CaptureThread remains at prior value", owner.CaptureThread(), oldState.captureThread);
        lss::test::CheckEq("ExpectedOrderFlag remains at prior value",
                           owner.ExpectedOrderFlag(), oldState.expectedOrder);
        lss::test::CheckFalse("Seed generation 42 is no longer Ready", owner.Ready(42u));
        lss::test::CheckFalse("Failed generation 43 is not Ready", owner.Ready(43u));
        lss::test::CheckFalse("ExpectedOrder(42) is false", owner.ExpectedOrder(42u));

        for (unsigned row = 0u; row < kRows; ++row) {
            const unsigned canonical = kOtherPermutation[row];
            lss::test::CheckEq("NativeIndex updated for row " + std::to_string(row),
                               owner.NativeIndex(canonical), row);
            lss::test::CheckEq("PBG prefix value matches for canonical hero " + std::to_string(canonical),
                               owner.Pbg(canonical), expectedPbgs[canonical]);
        }
    });
}

const PbgPrefixRefusalCase kPbgPrefixRefusalCases[] = {
    {"row_0", 0u},
    {"row_3", 3u},
    {"row_7", 7u},
};

INSTANTIATE_TEST_SUITE_P(
    PbgPrefixRefusals,
    HeroSelectionPbgPrefixRefusalSuite,
    ::testing::ValuesIn(kPbgPrefixRefusalCases),
    PbgPrefixRefusalParamName{});

TEST(HeroSelectionRosterIdentitySuite, ResetAndRecapturePreserveScalarStateAndLatestThread) {
    allure::test()
        .name("Owner copies scalar state independently of caller buffers and preserves thread across editor reset")
        .description(
            "Diagnostic output consumption must not affect the roster owner's state, and zeroing "
            "caller row/diagnostic buffers afterwards must leave the owner intact. Calling "
            "`BeginEditorCapture()` clears indices, mask, and PBGs while keeping the prior capture "
            "thread until the next successful join.\n\n"
            "**Technical terms:**\n\n"
            "1. `BeginEditorCapture` — resets mapped roster indices and PBGs while keeping `CaptureThread()`.\n"
            "2. `HeroSelectionJoinResult` — caller-owned diagnostic output struct.\n"
            "3. `CaptureThread()` — thread ID captured only after a successful join.")
        .epic("Multiplayer & Native Runtime")
        .feature("Hero Selection Roster Row & Identity Mapping")
        .story("Scalar state ownership, editor reset, and recapture")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("normal")
        .tag("cpp");

    HeroSelectionRosterIdentity owner;
    HeroSelectionRosterIdentity diagnosticsIgnored;
    Fixture first;
    Fixture other;
    Init(first, kPermuted, 8000u, 808u);
    Init(other, kPermuted, 8000u, 808u);
    HeroSelectionJoinResult inspected = {};
    HeroSelectionJoinResult ignored = {};
    Snapshot joinedState = {};

    allure::step("Join identical rosters with and without consuming diagnostics", [&]() {
        const bool joined = owner.JoinCopiedRows(Ports(first, owner, 77u), 77u, &inspected);
        const bool otherJoined = diagnosticsIgnored.JoinCopiedRows(
            Ports(other, diagnosticsIgnored, 77u), 77u, &ignored);
        joinedState = Take(owner);
        lss::test::AttachJson("Joined owner state before buffer clear",
                              FormatOwnerSnapshotJson(owner, &inspected));

        lss::test::CheckTrue("Owner join succeeds", joined);
        lss::test::CheckTrue("Diagnostic-ignored owner join succeeds", otherJoined);
        lss::test::CheckTrue("Inspected refusal is none", Equal(inspected.refusal, "none"));
        lss::test::CheckTrue("Owner states match identically", Same(joinedState, Take(diagnosticsIgnored)));
        lss::test::CheckTrue("First fixture read all 8 rows and thread once", AllRowsRead(first, 1u));
        lss::test::CheckTrue("Other fixture read all 8 rows and thread once", AllRowsRead(other, 1u));
    });

    const unsigned oldReads = first.readCalls;
    const unsigned oldThreads = first.threadCalls;

    allure::step("Zero caller diagnostic and row buffers and verify scalar retention", [&]() {
        std::memset(&ignored, 0, sizeof(ignored));
        std::memset(&inspected, 0, sizeof(inspected));
        for (unsigned row = 0u; row < kRows; ++row) {
            first.rows[row].filename[0] = '\0';
            first.rows[row].pbg = 0u;
        }
        lss::test::CheckTrue("Owner snapshot unchanged after clearing caller buffers",
                             Same(joinedState, Take(owner)));
        lss::test::CheckTrue("Second owner snapshot unchanged", Same(joinedState, Take(diagnosticsIgnored)));
        lss::test::CheckTrue("Generation 77 remains Ready", owner.Ready(77u));
        lss::test::CheckEq("Row 0 canonical ID remains kPermuted[0]",
                           owner.CanonicalForNativeIndex(0u, 77u), static_cast<int>(kPermuted[0]));
    });

    allure::step("Reset roster via BeginEditorCapture and verify prior thread is retained", [&]() {
        owner.BeginEditorCapture();
        lss::test::AttachJson("State after BeginEditorCapture", FormatOwnerSnapshotJson(owner, nullptr));

        lss::test::CheckEq("Mask cleared to 0", owner.Mask(), 0u);
        lss::test::CheckFalse("Conflict cleared", owner.Conflict());
        lss::test::CheckEq("Generation cleared to 0", owner.Generation(), 0u);
        lss::test::CheckFalse("ExpectedOrderFlag cleared", owner.ExpectedOrderFlag());
        lss::test::CheckEq("PbgGeneration cleared to 0", owner.PbgGeneration(), 0u);
        lss::test::CheckEq("Prior CaptureThread 808 is preserved", owner.CaptureThread(), 808u);
        lss::test::CheckFalse("Generation 0 is not Ready after reset", owner.Ready(0u));
        lss::test::CheckFalse("ExpectedOrder(0) is false after reset", owner.ExpectedOrder(0u));
        for (unsigned canonical = 0u; canonical < kRows; ++canonical) {
            lss::test::CheckEq("Canonical index reset to kUnmapped", owner.NativeIndex(canonical), kUnmapped);
            lss::test::CheckEq("Canonical PBG reset to 0", owner.Pbg(canonical), 0u);
        }
        lss::test::CheckEq("Previous fixture readCalls unchanged", first.readCalls, oldReads);
        lss::test::CheckEq("Previous fixture threadCalls unchanged", first.threadCalls, oldThreads);
    });

    allure::step("Recapture generation-0 ordered roster with new ports and thread 909", [&]() {
        Fixture next;
        Init(next, kOrdered, 9000u, 909u);
        HeroSelectionJoinResult nextResult = {};
        const bool reJoined = owner.JoinCopiedRows(Ports(next, owner, 0u), 0u, &nextResult);
        lss::test::AttachJson("Recaptured owner snapshot", FormatOwnerSnapshotJson(owner, &nextResult));

        lss::test::CheckTrue("Recapture succeeds", reJoined);
        lss::test::CheckTrue("Recaptured generation 0 is Ready", owner.Ready(0u));
        lss::test::CheckTrue("Recaptured generation 0 is ExpectedOrder", owner.ExpectedOrder(0u));
        lss::test::CheckEq("CaptureThread updated to 909", owner.CaptureThread(), 909u);
        lss::test::CheckEq("PbgGeneration equals 0", owner.PbgGeneration(), 0u);
        lss::test::CheckTrue("Recaptured mapping matches next fixture",
                             MappingMatches(owner, next, kOrdered, 0u));
        lss::test::CheckTrue("Next fixture read all rows and thread once", AllRowsRead(next, 1u));
        lss::test::CheckEq("Previous fixture readCalls still unchanged", first.readCalls, oldReads);
        lss::test::CheckEq("Previous fixture threadCalls still unchanged", first.threadCalls, oldThreads);
    });
}

TEST(HeroSelectionRosterIdentitySuite, RuntimeSizedRosterSupportsExtendedHeroCountsAndRejectsInvalidInput) {
    allure::test()
        .name("Runtime-sized roster supports >8 custom heroes and rejects extent overflow, duplicates, or zero PBG")
        .description(
            "When a mod such as Final Stand expands the Hero Selection list beyond the 8 standalone "
            "heroes, the row reader must capture all runtime rows with their PBG tokens even when "
            "`canonical == -1`, while refusing invalid caller extents, out-of-range lookups, "
            "duplicate blueprints, and missing PBGs.\n\n"
            "**Technical terms:**\n\n"
            "1. `ReadHeroSelectionRosterRows` — reads an arbitrary runtime count of native hero rows.\n"
            "2. `FindNativeHeroSelectionRow` — looks up a validated row by native index.\n"
            "3. `native_roster_extent_invalid` — refusal reason when native count exceeds caller capacity.")
        .epic("Multiplayer & Native Runtime")
        .feature("Hero Selection Roster Row & Identity Mapping")
        .story("Runtime-sized custom hero roster reading and validation")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("critical")
        .tag("cpp");

    constexpr unsigned nativeCount = 10u;
    struct NativeFixture {
        HeroSelectionCopiedRow rows[nativeCount];
        unsigned reads;
        bool inOrder;
    } fixture = {};
    fixture.inOrder = true;
    for (unsigned index = 0u; index < nativeCount; ++index) {
        auto& row = fixture.rows[index];
        std::snprintf(row.filename, sizeof(row.filename), "sbps\\fixture\\hero_%u", index);
        row.pbg = 111u + index;
    }
    const HeroSelectionRosterPorts ports = {
        &fixture,
        [](void* context, unsigned nativeIndex, HeroSelectionCopiedRow* out) {
            auto& data = *static_cast<NativeFixture*>(context);
            data.inOrder = data.inOrder && nativeIndex == data.reads;
            ++data.reads;
            *out = data.rows[nativeIndex];
            return HeroSelectionRowRead::Copied;
        },
        nullptr,
    };
    lss::ui::HeroSelectionRowDiagnostic rows[nativeCount] = {};

    allure::step("Read 10-hero runtime roster beyond standalone 8-hero catalogue", [&]() {
        const char* failure = lss::ui::ReadHeroSelectionRosterRows(ports, nativeCount, rows, nativeCount);
        const auto* last = lss::ui::FindNativeHeroSelectionRow(rows, nativeCount, nativeCount - 1u);
        const auto* pastEnd = lss::ui::FindNativeHeroSelectionRow(rows, nativeCount, nativeCount);

        std::ostringstream oss;
        oss << "{\n"
            << "  \"failure\": \"" << lss::test::JsonEscape(failure ? failure : "<none>") << "\",\n"
            << "  \"reads\": " << fixture.reads << ",\n"
            << "  \"in_order\": " << (fixture.inOrder ? "true" : "false") << ",\n"
            << "  \"last_row_pbg\": " << (last ? last->pbg : 0u) << ",\n"
            << "  \"last_row_canonical\": " << rows[9].canonical << "\n"
            << "}";
        lss::test::AttachJson("10-hero runtime roster summary", oss.str());

        lss::test::CheckTrue("ReadHeroSelectionRosterRows succeeds (failure == nullptr)", !failure);
        lss::test::CheckEq("All 10 rows read", fixture.reads, nativeCount);
        lss::test::CheckTrue("Rows read sequentially in native order", fixture.inOrder);
        lss::test::CheckTrue("Row 9 lookup returns valid pointer", last != nullptr);
        if (last) {
            lss::test::CheckTrue("Row 9 filename matches fixture",
                                 Equal(last->filename, fixture.rows[9].filename));
            lss::test::CheckEq("Row 9 PBG equals 120", last->pbg, 120u);
        }
        lss::test::CheckEq("Row 9 canonical ID is -1 (outside standalone 8)", rows[9].canonical, -1);
        lss::test::CheckTrue("Out-of-range index lookup returns nullptr", !pastEnd);
    });

    allure::step("Refuse engine roster count exceeding caller storage capacity", [&]() {
        fixture.reads = 0u;
        const char* failure = lss::ui::ReadHeroSelectionRosterRows(ports, nativeCount + 1u, rows, nativeCount);
        lss::test::CheckTrue("Failure equals native_roster_extent_invalid",
                             Equal(failure, "native_roster_extent_invalid"));
        lss::test::CheckEq("Zero rows read when extent is invalid", fixture.reads, 0u);
    });

    allure::step("Refuse duplicate blueprint identity and absent PBG", [&]() {
        fixture.reads = 0u;
        fixture.rows[9] = fixture.rows[2];
        fixture.rows[8].pbg = 0u;
        const char* failure = lss::ui::ReadHeroSelectionRosterRows(ports, nativeCount, rows, nativeCount);
        const auto* row9 = lss::ui::FindNativeHeroSelectionRow(rows, nativeCount, 9u);
        const auto* row8 = lss::ui::FindNativeHeroSelectionRow(rows, nativeCount, 8u);

        std::ostringstream oss;
        oss << "{\n"
            << "  \"failure\": \"" << lss::test::JsonEscape(failure ? failure : "<none>") << "\",\n"
            << "  \"reads\": " << fixture.reads << ",\n"
            << "  \"row_8_resolved\": " << (row8 ? "true" : "false") << ",\n"
            << "  \"row_9_resolved\": " << (row9 ? "true" : "false") << "\n"
            << "}";
        lss::test::AttachJson("Duplicate token and absent PBG diagnostics", oss.str());

        lss::test::CheckTrue("Failure equals duplicate_native_token",
                             Equal(failure, "duplicate_native_token"));
        lss::test::CheckEq("All 10 rows scanned during validation", fixture.reads, nativeCount);
        lss::test::CheckTrue("Duplicate row 9 cannot resolve a selection", !row9);
        lss::test::CheckTrue("Zero-PBG row 8 cannot resolve a selection", !row8);
    });
}

} // namespace
