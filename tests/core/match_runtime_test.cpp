#include "tests/support/allure_test_helpers.h"
#include "tests/support/session_state_helpers.h"
#include "../../src/core/match/match_runtime.h"
#include "../../src/core/model/heroes/hero_identity.h"

#include <sstream>
#include <string>

namespace {

using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckLt;
using lss::test::CheckNe;
using lss::test::CheckTrue;
using lss::test::JsonEscape;
using lss::test::MakeFrozenSession;

const char* SnapshotChangeName(MatchRuntime::SnapshotChange change) {
    switch (change) {
    case MatchRuntime::First: return "First";
    case MatchRuntime::Unchanged: return "Unchanged";
    case MatchRuntime::DifferentGeneration: return "DifferentGeneration";
    case MatchRuntime::Drift: return "Drift";
    default: return "Unknown";
    }
}

const char* SelectionSourceName(MatchRuntime::SelectionSource source) {
    switch (source) {
    case MatchRuntime::Explicit: return "Explicit";
    case MatchRuntime::Reused: return "Reused";
    case MatchRuntime::Random: return "Random";
    case MatchRuntime::Auto: return "Auto";
    default: return "Unknown";
    }
}

LssSessionStateV1 MakeFrozenMatchSnapshot(unsigned generation, unsigned level0) {
    LssSessionStateV1 state = MakeFrozenSession(generation, LSS_MODE_AI, LSS_START_LOCAL);
    state.legacy_mode = 0u;
    state.freeze_generation = 0u;
    state.validity = LSS_SNAPSHOT_SELECTION_VALID;
    state.slots[0].kind = LSS_SLOT_AI_CUSTOM;
    state.slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
    state.slots[0].level = level0;
    state.slots[0].gear_count = 0u;
    state.slots[0].hero[0] = '\0';
    state.slots[0].gear[0] = 0u;
    state.slots[0].gear[1] = 0u;
    state.slots[1].kind = LSS_SLOT_AI_RANDOM;
    state.slots[1].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
    state.slots[1].level = 20u;
    return state;
}

std::string FormatSnapshotTransitionJson(const char* transition, const MatchRuntime& runtime,
                                         const LssSessionStateV1& candidate,
                                         MatchRuntime::SnapshotChange classification,
                                         bool matches) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"transition\": \"" << JsonEscape(transition) << "\",\n"
        << "  \"runtime_captured\": " << (runtime.Captured() ? "true" : "false") << ",\n"
        << "  \"runtime_generation\": " << runtime.Generation() << ",\n"
        << "  \"candidate_generation\": " << candidate.generation << ",\n"
        << "  \"slot_0_level\": " << candidate.slots[0].level << ",\n"
        << "  \"classification\": \"" << SnapshotChangeName(classification) << "\",\n"
        << "  \"matches\": " << (matches ? "true" : "false") << "\n"
        << "}";
    return oss.str();
}

TEST(MatchRuntimeTest, SnapshotCaptureAndDriftClassification) {
    allure::test()
        .name("Match runtime captures frozen snapshot and classifies same-generation drift vs new generation")
        .description(
            "Once a Last Stand match starts, the runtime records the frozen lobby configuration and watches for unexpected changes or new match generations.\n\n"
            "This test verifies that:\n\n"
            "1. an uncaptured runtime classifies any incoming snapshot as `First` and does not match it;\n"
            "2. capturing a snapshot stores its generation and classifies identical polls as `Unchanged`;\n"
            "3. modifying a slot field at the same generation classifies as `Drift`, whereas advancing the generation classifies as `DifferentGeneration`.\n\n"
            "**Technical terms:**\n\n"
            "1. `MatchRuntime::Classify` — compares a candidate `LssSessionStateV1` against the captured match snapshot.\n"
            "2. `SnapshotChange::Drift` — state indicating a payload mutation occurred without incrementing `generation`.\n"
            "3. `SnapshotChange::DifferentGeneration` — state indicating a fresh lobby/match generation began.")
        .epic("Match Execution & SCAR Runtime")
        .feature("Match Runtime State Transitions")
        .story("Frozen snapshot capture and drift detection")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    MatchRuntime runtime;
    const LssSessionStateV1 s1 = MakeFrozenMatchSnapshot(4u, 10u);

    allure::step("Inspect initial uncaptured runtime state", [&]() {
        const MatchRuntime::SnapshotChange initialClass = runtime.Classify(s1);
        const bool initialMatch = runtime.Matches(s1);
        AttachJson("Initial uncaptured runtime state",
                   FormatSnapshotTransitionJson("initial_poll", runtime, s1, initialClass, initialMatch));

        allure::step("Verify uncaptured runtime classifies snapshot as First", [&]() {
            CheckFalse("Runtime is initially not captured", runtime.Captured());
            CheckEq("Initial Classify returns First",
                    static_cast<unsigned>(initialClass), static_cast<unsigned>(MatchRuntime::First));
            CheckFalse("Matches returns false before capture", initialMatch);
        });
    });

    allure::step("Capture generation 4 snapshot and poll unchanged state", [&]() {
        runtime.Capture(s1);
        const MatchRuntime::SnapshotChange sameClass = runtime.Classify(s1);
        const bool sameMatch = runtime.Matches(s1);
        AttachJson("Captured generation 4 snapshot",
                   FormatSnapshotTransitionJson("captured_unchanged", runtime, s1, sameClass, sameMatch));

        allure::step("Verify captured generation and Unchanged match", [&]() {
            CheckTrue("Runtime reports Captured() == true", runtime.Captured());
            CheckEq("Stored Generation() equals 4", runtime.Generation(), 4u);
            CheckTrue("Matches returns true for identical snapshot", sameMatch);
            CheckEq("Classify returns Unchanged",
                    static_cast<unsigned>(sameClass), static_cast<unsigned>(MatchRuntime::Unchanged));
        });
    });

    allure::step("Mutate slot 0 level at same generation to trigger Drift", [&]() {
        LssSessionStateV1 drift = s1;
        drift.slots[0].level = 11u;
        const MatchRuntime::SnapshotChange driftClass = runtime.Classify(drift);
        const bool driftMatch = runtime.Matches(drift);
        AttachJson("Same-generation drift snapshot",
                   FormatSnapshotTransitionJson("same_generation_drift", runtime, drift, driftClass, driftMatch));

        allure::step("Verify same-generation payload change classifies as Drift", [&]() {
            CheckFalse("Matches returns false on drifted snapshot", driftMatch);
            CheckEq("Classify returns Drift",
                    static_cast<unsigned>(driftClass), static_cast<unsigned>(MatchRuntime::Drift));
        });
    });

    allure::step("Advance snapshot to generation 5", [&]() {
        const LssSessionStateV1 nextGen = MakeFrozenMatchSnapshot(5u, 10u);
        const MatchRuntime::SnapshotChange nextClass = runtime.Classify(nextGen);
        const bool nextMatch = runtime.Matches(nextGen);
        AttachJson("Next generation transition snapshot",
                   FormatSnapshotTransitionJson("generation_advance", runtime, nextGen, nextClass, nextMatch));

        allure::step("Verify new generation classifies as DifferentGeneration", [&]() {
            CheckEq("Classify returns DifferentGeneration",
                    static_cast<unsigned>(nextClass),
                    static_cast<unsigned>(MatchRuntime::DifferentGeneration));
        });
    });
}

TEST(MatchRuntimeTest, DeterministicCompanionHeroDraws) {
    allure::test()
        .name("Deterministic hero draws respect bounds, exclusion, and unset fallbacks")
        .description(
            "When companions are set to Random, every client in a local or co-op session must pick the same companion heroes from the match seed without duplicating an already-taken hero.\n\n"
            "This test verifies that:\n\n"
            "1. zero-count and singleton exclusion draws return index 0 safely;\n"
            "2. identical seed and slot-address inputs always produce the same bounded hero index;\n"
            "3. excluding a taken hero never returns that index across 32 seeds, while `kUnset` or out-of-range exclusions fall back to the unconstrained draw.\n\n"
            "**Technical terms:**\n\n"
            "1. `MatchRuntime::Draw` — deterministic hash-based hero index selector over `[0, count)`.\n"
            "2. `MatchRuntime::DrawExcluding` — deterministic draw skipping a `taken` hero index.\n"
            "3. `MatchRuntime::kUnset` — sentinel `0xFFFFFFFD` denoting no hero taken or resolved.")
        .epic("Match Execution & SCAR Runtime")
        .feature("Match Runtime State Transitions")
        .story("Deterministic random companion hero selection")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    allure::step("Verify degenerate count boundaries return 0", [&]() {
        CheckEq("Draw with count 0 returns 0", MatchRuntime::Draw(123u, 0x10u, 0u), 0u);
        CheckEq("DrawExcluding with count 0 returns 0",
                MatchRuntime::DrawExcluding(123u, 0x10u, 0u, 0u), 0u);
        CheckEq("DrawExcluding with count 1 returns 0",
                MatchRuntime::DrawExcluding(123u, 0x10u, 1u, 0u), 0u);
    });

    const unsigned first = MatchRuntime::Draw(0x5A5Au, 0x2000u, 8u);
    const unsigned again = MatchRuntime::Draw(0x5A5Au, 0x2000u, 8u);

    allure::step("Verify Draw determinism and bounds", [&]() {
        std::ostringstream json;
        json << "{\n"
             << "  \"seed\": 23130,\n"
             << "  \"slot_address\": 8192,\n"
             << "  \"roster_count\": 8,\n"
             << "  \"first_draw\": " << first << ",\n"
             << "  \"repeat_draw\": " << again << "\n"
             << "}";
        AttachJson("Deterministic Draw probe", json.str());

        CheckLt("Draw result is within 8-hero roster", first, 8u);
        CheckEq("Repeated Draw with same inputs produces same hero", first, again);
    });

    allure::step("Verify DrawExcluding skips taken index 3 across 32 seeds", [&]() {
        unsigned outOfBoundsCount = 0u;
        unsigned excludedHitCount = 0u;
        std::ostringstream json;
        json << "{\n  \"excluded_hero\": 3,\n  \"samples\": [";
        for (unsigned seed = 0u; seed < 32u; ++seed) {
            const unsigned picked = MatchRuntime::DrawExcluding(seed, 0x3000u + seed, 8u, 3u);
            if (seed > 0u) json << ", ";
            json << picked;
            if (picked >= 8u) ++outOfBoundsCount;
            if (picked == 3u) ++excludedHitCount;
        }
        json << "]\n}";
        AttachJson("DrawExcluding 32-seed sweep", json.str());

        CheckEq("Zero draws exceeded roster count 8", outOfBoundsCount, 0u);
        CheckEq("Zero draws selected excluded hero 3", excludedHitCount, 0u);
    });

    allure::step("Verify DrawExcluding falls back to Draw when exclusion is kUnset or out of bounds", [&]() {
        CheckEq("DrawExcluding with kUnset matches unconstrained Draw",
                MatchRuntime::DrawExcluding(0x5A5Au, 0x2000u, 8u, MatchRuntime::kUnset), first);
        CheckEq("DrawExcluding with taken == 8 matches unconstrained Draw",
                MatchRuntime::DrawExcluding(0x5A5Au, 0x2000u, 8u, 8u), first);
    });
}

TEST(MatchRuntimeTest, CompanionSelectionAndIdentityLifecycle) {
    allure::test()
        .name("Runtime tracks seed, roster, committed companions, selection priority, and reset lifecycle")
        .description(
            "During match startup, the runtime lazily reads the match seed and hero roster, resolves each companion seat in priority order (`Reused > Explicit > Random > Auto`), and resets cleanly between matches.\n\n"
            "This test verifies that:\n\n"
            "1. initial slots are unset and seed/roster flags start unread;\n"
            "2. committing a peer slot's hero overrides `configuredOther` in `TakenByOther`;\n"
            "3. `Select` obeys `Reused`, `Explicit`, `Random`, and `Auto` precedence;\n"
            "4. `ResetIdentity` clears all resolved slot IDs, seed, and roster flags.\n\n"
            "**Technical terms:**\n\n"
            "1. `MatchRuntime::Select` — resolves a companion seat's hero and records its `SelectionSource`.\n"
            "2. `TakenByOther` — returns the committed peer hero if known, otherwise `configuredOther`.\n"
            "3. `ResetIdentity` — clears match-scoped identity state when returning to lobby.")
        .epic("Match Execution & SCAR Runtime")
        .feature("Match Runtime State Transitions")
        .story("Per-match companion identity lifecycle and reset")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    MatchRuntime runtime;

    allure::step("Verify initial unset runtime state", [&]() {
        CheckEq("Slot 0 initially kUnset", runtime.Resolved(0u), MatchRuntime::kUnset);
        CheckEq("Slot 1 initially kUnset", runtime.Resolved(1u), MatchRuntime::kUnset);
        CheckFalse("Seed initially unread", runtime.SeedRead());
        CheckFalse("Roster initially unread", runtime.RosterRead());
    });

    allure::step("Record seed, roster, and commit peer companion hero", [&]() {
        runtime.SetSeed(0xCAFEBABEu);
        runtime.MarkSeedRead();
        runtime.SetRoster(8u);
        runtime.MarkRosterRead();

        const unsigned beforeCommitTaken = runtime.TakenByOther(0u, 5u);
        runtime.Commit(1u, 2u);
        const unsigned afterCommitTaken = runtime.TakenByOther(0u, 5u);

        std::ostringstream json;
        json << "{\n"
             << "  \"seed\": " << runtime.Seed() << ",\n"
             << "  \"roster\": " << runtime.Roster() << ",\n"
             << "  \"taken_before_commit\": " << beforeCommitTaken << ",\n"
             << "  \"committed_slot_1_hero\": " << runtime.Resolved(1u) << ",\n"
             << "  \"taken_after_commit\": " << afterCommitTaken << "\n"
             << "}";
        AttachJson("Seed, roster, and peer commit state", json.str());

        CheckTrue("SeedRead is true after MarkSeedRead", runtime.SeedRead());
        CheckEq("Recorded Seed equals 0xCAFEBABE", runtime.Seed(), 0xCAFEBABEu);
        CheckTrue("RosterRead is true after MarkRosterRead", runtime.RosterRead());
        CheckEq("Recorded Roster equals 8", runtime.Roster(), 8u);
        CheckEq("TakenByOther falls back to configuredOther 5 before peer commit", beforeCommitTaken, 5u);
        CheckEq("TakenByOther returns committed peer hero 2 after commit", afterCommitTaken, 2u);
    });

    allure::step("Verify Select precedence across Explicit, Random, Auto, and Reused", [&]() {
        const MatchRuntime::Selection explicitPick =
            runtime.Select(0u, 4u, false, false, 0x100u, 2u);
        const MatchRuntime::Selection randomPick =
            runtime.Select(0u, 4u, true, false, 0x100u, 2u);
        const MatchRuntime::Selection autoPick =
            runtime.Select(0u, 4u, false, true, 0x100u, 2u);
        const MatchRuntime::Selection reusedPick =
            runtime.Select(1u, 4u, true, true, 0x100u, 0u);

        std::ostringstream json;
        json << "{\n"
             << "  \"explicit\": {\"source\": \"" << SelectionSourceName(explicitPick.source)
             << "\", \"hero\": " << explicitPick.hero << "},\n"
             << "  \"random\": {\"source\": \"" << SelectionSourceName(randomPick.source)
             << "\", \"hero\": " << randomPick.hero << "},\n"
             << "  \"auto\": {\"source\": \"" << SelectionSourceName(autoPick.source)
             << "\", \"hero\": " << autoPick.hero << "},\n"
             << "  \"reused\": {\"source\": \"" << SelectionSourceName(reusedPick.source)
             << "\", \"hero\": " << reusedPick.hero << "}\n"
             << "}";
        AttachJson("Selection priority transition outcomes", json.str());

        CheckEq("Explicit selection source is Explicit",
                static_cast<unsigned>(explicitPick.source), static_cast<unsigned>(MatchRuntime::Explicit));
        CheckEq("Explicit selection preserves configured hero 4", explicitPick.hero, 4u);

        CheckEq("Random selection source is Random",
                static_cast<unsigned>(randomPick.source), static_cast<unsigned>(MatchRuntime::Random));
        CheckLt("Random selection stays within 8-hero roster", randomPick.hero, 8u);
        CheckNe("Random selection excludes taken hero 2", randomPick.hero, 2u);

        CheckEq("Auto selection source is Auto",
                static_cast<unsigned>(autoPick.source), static_cast<unsigned>(MatchRuntime::Auto));
        CheckLt("Auto selection stays within 8-hero roster", autoPick.hero, 8u);

        CheckEq("Reused selection source is Reused",
                static_cast<unsigned>(reusedPick.source), static_cast<unsigned>(MatchRuntime::Reused));
        CheckEq("Reused selection returns committed slot hero 2 ahead of Random/Auto", reusedPick.hero, 2u);
    });

    allure::step("Reset identity state and verify clean slate", [&]() {
        runtime.ResetIdentity();

        std::ostringstream json;
        json << "{\n"
             << "  \"slot_0_resolved\": " << runtime.Resolved(0u) << ",\n"
             << "  \"slot_1_resolved\": " << runtime.Resolved(1u) << ",\n"
             << "  \"seed_read\": " << (runtime.SeedRead() ? "true" : "false") << ",\n"
             << "  \"seed\": " << runtime.Seed() << ",\n"
             << "  \"roster_read\": " << (runtime.RosterRead() ? "true" : "false") << ",\n"
             << "  \"roster\": " << runtime.Roster() << "\n"
             << "}";
        AttachJson("Runtime state after ResetIdentity", json.str());

        CheckEq("Slot 0 reset to kUnset", runtime.Resolved(0u), MatchRuntime::kUnset);
        CheckEq("Slot 1 reset to kUnset", runtime.Resolved(1u), MatchRuntime::kUnset);
        CheckFalse("SeedRead reset to false", runtime.SeedRead());
        CheckEq("Seed reset to 0", runtime.Seed(), 0u);
        CheckFalse("RosterRead reset to false", runtime.RosterRead());
        CheckEq("Roster reset to 0", runtime.Roster(), 0u);
    });
}

TEST(MatchRuntimeTest, PlayableRandomHeroPoolFiltering) {
    allure::test()
        .name("Random companion draw filters by playable hero access mask")
        .description(
            "When DLC or host access rules restrict which heroes are playable, random companions may only be drawn from the unlocked bitmask carried in the frozen snapshot.\n\n"
            "This test verifies that:\n\n"
            "1. a 3-hero playable mask (`Farseer`, `Captain`, `Overlord`) with `Captain` already taken draws only `Farseer` and `Overlord`;\n"
            "2. a single unlocked hero fills both companion seats even when already taken;\n"
            "3. an empty playable mask returns `kUnset`, while a full 8-hero mask matches standard `DrawExcluding`.\n\n"
            "**Technical terms:**\n\n"
            "1. `LSS_SNAPSHOT_RANDOM_HERO_ACCESS_KNOWN` — validity bit indicating the host populated per-hero access bits.\n"
            "2. `LSS_RANDOM_HERO_ACCESS_SHIFT` — bit offset `8` packing the 8-bit hero access mask into `validity`.")
        .epic("Match Execution & SCAR Runtime")
        .feature("Match Runtime State Transitions")
        .story("DLC-aware playable hero mask filtering for random companions")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    using namespace lss;
    MatchRuntime runtime;
    runtime.SetRoster(kHeroCount);

    auto freezePlayable = [&](unsigned playable) {
        LssSessionStateV1 state = MakeFrozenMatchSnapshot(1u, 1u);
        state.validity |= LSS_SNAPSHOT_RANDOM_HERO_ACCESS_KNOWN |
                          (playable << LSS_RANDOM_HERO_ACCESS_SHIFT);
        runtime.Capture(state);
    };
    auto choose = [&](unsigned taken) {
        return runtime.Select(1u, MatchRuntime::kUnset, true, false, 2u, taken).hero;
    };

    allure::step("Sweep 64 seeds with partial 3-hero pool and Captain taken", [&]() {
        const unsigned available = (1u << HERO_FARSEER) | (1u << HERO_CAPTAIN) | (1u << HERO_OVERLORD);
        freezePlayable(available);
        unsigned seen = 0u;
        unsigned invalidDraws = 0u;
        for (unsigned seed = 0u; seed < 64u; ++seed) {
            runtime.SetSeed(seed);
            const unsigned hero = choose(HERO_CAPTAIN);
            if (hero >= kHeroCount) {
                ++invalidDraws;
            } else {
                seen |= (1u << hero);
            }
        }

        std::ostringstream json;
        json << "{\n"
             << "  \"available_mask\": " << available << ",\n"
             << "  \"taken_hero\": " << static_cast<unsigned>(HERO_CAPTAIN) << ",\n"
             << "  \"observed_mask\": " << seen << ",\n"
             << "  \"expected_mask\": " << (available & ~(1u << HERO_CAPTAIN)) << ",\n"
             << "  \"invalid_draws\": " << invalidDraws << "\n"
             << "}";
        AttachJson("Partial playable hero pool sweep", json.str());

        CheckEq("All 64 draws stayed within kHeroCount", invalidDraws, 0u);
        CheckEq("Both remaining unlocked heroes (Farseer and Overlord) were drawn without Captain",
                seen, available & ~(1u << HERO_CAPTAIN));
    });

    allure::step("Verify single-hero, empty, and full-access pool edge cases", [&]() {
        freezePlayable(1u << HERO_OVERLORD);
        const unsigned soleHero = choose(HERO_OVERLORD);

        freezePlayable(0u);
        const unsigned emptyHero = choose(MatchRuntime::kUnset);

        const unsigned fullMask = (1u << kHeroCount) - 1u;
        freezePlayable(fullMask);
        const unsigned fullHero = choose(HERO_MEKBOY);
        const unsigned expectedFull =
            MatchRuntime::DrawExcluding(runtime.Seed(), 2u, kHeroCount, HERO_MEKBOY);

        std::ostringstream json;
        json << "{\n"
             << "  \"sole_overlord_draw\": " << soleHero << ",\n"
             << "  \"empty_pool_draw\": " << emptyHero << ",\n"
             << "  \"full_pool_draw\": " << fullHero << ",\n"
             << "  \"expected_full_pool_draw\": " << expectedFull << "\n"
             << "}";
        AttachJson("Pool boundary transitions", json.str());

        CheckEq("Sole unlocked Overlord fills second seat even when Overlord is taken",
                soleHero, static_cast<unsigned>(HERO_OVERLORD));
        CheckEq("Empty playable pool returns kUnset", emptyHero, MatchRuntime::kUnset);
        CheckEq("Full 8-hero access preserves standard DrawExcluding behavior", fullHero, expectedFull);
    });
}

TEST(MatchRuntimeTest, ComputerSlotRaceAiPersonalityFallback) {
    allure::test()
        .name("Computer slot races without AI personality scripts fall back to Eldar")
        .description(
            "Vanilla Dawn of War II omits AI personality scripts for the Tau Commander race, so any AI seat assigned `tau` (or an empty/null race alias) must safely fall back to `eldar`.\n\n"
            "This test verifies that:\n\n"
            "1. `nullptr`, empty strings, and `tau` in any casing report no AI personality and resolve to `kComputerSlotFallbackRace` (`eldar`);\n"
            "2. all 7 playable races with AI personality scripts (`eldar`, `orks`, `space_marines`, `tyranids`, `chaos_marines`, `imperial_guard`, `necron`) stay enabled and return their original alias.\n\n"
            "**Technical terms:**\n\n"
            "1. `ComputerSlotRaceHasAiPersonality` — predicate checking whether `simulation/ai/personality/<race>/*.ai` exists.\n"
            "2. `ResolveComputerSlotRace` — returns the input race pointer when AI-capable, or `kComputerSlotFallbackRace` otherwise.")
        .epic("Match Execution & SCAR Runtime")
        .feature("Match Runtime State Transitions")
        .story("AI slot race personality check and Eldar fallback")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("normal")
        .tag("cpp");

    const char* const playableWithAi[] = {
        "eldar", "orks", "space_marines", "tyranids",
        "chaos_marines", "imperial_guard", "necron",
    };
    const char* const fallbackAliases[] = {"tau", "TAU", "Tau", "", nullptr};

    allure::step("Verify playable races with AI scripts retain their race alias", [&]() {
        std::ostringstream json;
        json << "{\n  \"playable_races\": [";
        for (size_t i = 0; i < sizeof(playableWithAi) / sizeof(playableWithAi[0]); ++i) {
            const char* const race = playableWithAi[i];
            if (i > 0) json << ", ";
            const bool hasAi = MatchRuntime::ComputerSlotRaceHasAiPersonality(race);
            const char* resolved = MatchRuntime::ResolveComputerSlotRace(race);
            json << "{\"input\": \"" << race << "\", \"has_ai\": " << (hasAi ? "true" : "false")
                 << ", \"resolved\": \"" << (resolved ? resolved : "<null>") << "\"}";

            CheckTrue(std::string("Race ") + race + " has AI personality", hasAi);
            CheckEq(std::string("ResolveComputerSlotRace preserves pointer for ") + race,
                    resolved, race);
        }
        json << "]\n}";
        AttachJson("Playable AI race resolution", json.str());
    });

    allure::step("Verify missing or Tau race aliases fall back to Eldar", [&]() {
        std::ostringstream json;
        json << "{\n  \"fallback_inputs\": [";
        for (size_t i = 0; i < sizeof(fallbackAliases) / sizeof(fallbackAliases[0]); ++i) {
            const char* const alias = fallbackAliases[i];
            if (i > 0) json << ", ";
            const bool hasAi = MatchRuntime::ComputerSlotRaceHasAiPersonality(alias);
            const char* resolved = MatchRuntime::ResolveComputerSlotRace(alias);
            const char* label = alias ? (*alias ? alias : "<empty>") : "<null>";
            json << "{\"input\": \"" << JsonEscape(label) << "\", \"has_ai\": "
                 << (hasAi ? "true" : "false") << ", \"resolved\": \""
                 << JsonEscape(resolved ? resolved : "<null>") << "\"}";

            CheckFalse(std::string("Alias ") + label + " lacks AI personality", hasAi);
            CheckEq(std::string("Alias ") + label + " falls back to kComputerSlotFallbackRace",
                    resolved, MatchRuntime::kComputerSlotFallbackRace);
        }
        json << "]\n}";
        AttachJson("Fallback race resolution", json.str());
    });
}

} // namespace
