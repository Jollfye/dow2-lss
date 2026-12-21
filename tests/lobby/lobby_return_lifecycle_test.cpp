#include "tests/support/allure_test_helpers.h"
#include "tests/support/session_state_helpers.h"
#include "tests/support/trace_assertions.h"
#include "../../src/adapters/dow2/ui/lobby/lifecycle/lobby_return_lifecycle.h"
#include "../../src/adapters/dow2/ui/lobby/start/local_match_map_selection.h"

#include <cstring>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

namespace lss::ui {
// This accessor only observes the real interlocked stop witness. The tests
// create and clear witnesses through the same events as the native adapter.
struct LobbyReturnLifecycleTestAccess {
    static unsigned StopGeneration(const LobbyReturnLifecycle& owner) {
        return static_cast<unsigned>(InterlockedCompareExchange(&owner.gameStopGeneration_, 0, 0));
    }
};
} // namespace lss::ui

namespace {

using namespace lss::ui;
using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckTrace;
using lss::test::CheckTrue;
using lss::test::ExpectedEditableFromFrozen;
using lss::test::JsonEscape;
using lss::test::MakeFrozenSession;
using lss::test::SameSessionState;
using lss::test::TraceToJsonArray;

static_assert(sizeof(void*) == 4u, "the lifecycle fixture targets i686");
static_assert(!std::is_copy_constructible<LobbyReturnLifecycle>::value, "owner is not copied");
static_assert(!std::is_copy_assignable<LobbyReturnLifecycle>::value, "owner is not assigned");
static_assert(!std::is_move_constructible<LobbyReturnLifecycle>::value, "owner is not moved");
static_assert(!std::is_move_assignable<LobbyReturnLifecycle>::value, "owner is not moved");

// All operations are synchronous ports around the real owner. This simulated
// publisher copies the proposed value and can accept or refuse it; it is not a
// stand-in for, or a test of, SessionCoordinator internals.
struct Fixture {
    LobbyReturnLifecycle& owner;
    LssSessionStateV1 session = MakeFrozenSession(41u);
    LssSessionStateV1 proposal = {};
    LssSessionStateV1 notified = {};
    bool readable = true;
    bool engineThread = true;
    bool acceptPublish = true;
    bool retired = false;
    unsigned retiredCalls = 0u;
    unsigned publications = 0u;
    unsigned observations = 0x5A5Au;
    bool notificationHadSnapshot = false;
    bool closeDebrief = false;
    bool resetDebrief = false;
    unsigned closeStop = 0u;
    unsigned resetStop = 0u;
    std::vector<std::string> trace;

    explicit Fixture(LobbyReturnLifecycle& value) : owner(value) {}

    static Fixture& Call(void* context, const char* name) {
        Fixture& f = *static_cast<Fixture*>(context);
        if (f.retired) ++f.retiredCalls;
        f.trace.emplace_back(name);
        return f;
    }

    static bool Read(void* context, LssSessionStateV1* out) {
        Fixture& f = Call(context, "read");
        if (!f.readable) return false;
        *out = f.session;
        return true;
    }

    static bool Complete(void* context, const LssSessionStateV1* state) {
        Call(context, "complete");
        return IsCompleteFrozenSession(state); // the production predicate
    }

    static bool EngineThread(void* context) {
        return Call(context, "thread").engineThread;
    }

    static void Close(void* context, const char* reason) {
        Fixture& f = Call(context, "close");
        f.trace.back() += std::string(":") + (reason ? reason : "<null>");
        f.closeDebrief = f.owner.DebriefSeen();
        f.closeStop = LobbyReturnLifecycleTestAccess::StopGeneration(f.owner);
    }

    static void Notify(void* context, LobbyReturnDebrief event, const LssSessionStateV1* state) {
        const char* name = event == LobbyReturnDebrief::Recorded ? "notify:recorded" :
                           event == LobbyReturnDebrief::SnapshotRefused ? "notify:snapshot" : "notify:native";
        Fixture& f = Call(context, name);
        f.notificationHadSnapshot = state != nullptr;
        if (state) f.notified = *state;
    }

    static bool Publish(void* context, const LssSessionStateV1* next) {
        Fixture& f = Call(context, "publish");
        ++f.publications;
        f.proposal = *next;
        if (!f.acceptPublish) return false;
        f.session = *next;
        return true;
    }

    static void Reset(void* context) {
        Fixture& f = Call(context, "reset");
        f.resetDebrief = f.owner.DebriefSeen();
        f.resetStop = LobbyReturnLifecycleTestAccess::StopGeneration(f.owner);
        f.observations = 0u;
    }

    LobbyReturnPorts Ports() {
        return LobbyReturnPorts{this, Read, Complete, EngineThread, Close, Notify, Publish, Reset};
    }
};

std::string FormatLifecycleSnapshotJson(const Fixture& f) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"debrief_seen\": " << (f.owner.DebriefSeen() ? "true" : "false") << ",\n"
        << "  \"stop_generation\": " << LobbyReturnLifecycleTestAccess::StopGeneration(f.owner) << ",\n"
        << "  \"session_phase\": " << f.session.phase << ",\n"
        << "  \"session_generation\": " << f.session.generation << ",\n"
        << "  \"session_freeze_generation\": " << f.session.freeze_generation << ",\n"
        << "  \"publications\": " << f.publications << ",\n"
        << "  \"observations\": " << f.observations << ",\n"
        << "  \"trace\": " << TraceToJsonArray(f.trace) << "\n"
        << "}";
    return oss.str();
}

TEST(LobbyReturnLifecycleTest, DebriefWitnessAdmissionAndOptionalDiagnostics) {
    allure::test()
        .name("Debrief witness admission validates native preconditions, snapshot completeness, and optional notification")
        .description(
            "When returning from a Last Stand match through the post-game debrief screen, the lobby lifecycle owner records a debrief witness only when native preconditions and the frozen session snapshot are valid.\n\n"
            "This test verifies that:\n\n"
            "1. an ordinary visible lobby with no recorded witness performs no thread or snapshot reads;\n"
            "2. missing original handler, unpinned receiver, or off-engine thread refuses debrief without reading the snapshot;\n"
            "3. unreadable or incomplete frozen snapshots refuse debrief without setting a witness;\n"
            "4. a valid debrief records the witness before closing the countdown and sending diagnostic notifications, and works identically when `debriefNotification` is null.\n\n"
            "**Technical terms:**\n\n"
            "1. `DebriefAfterNative` — lifecycle entry point validating debrief preconditions and recording `debriefSeen_`.\n"
            "2. `LobbyReturnPorts::debriefNotification` — optional diagnostic callback whose absence must not alter admission.\n"
            "3. `VisibleLobby` — re-arm coordinator returning `NoWitness` when neither debrief nor game-stop is latched.")
        .epic("Lobby & Session Rules")
        .feature("Lobby Return & Game-Stop Reset Lifecycle")
        .story("Post-match debrief witness admission and diagnostics independence")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp");

    LobbyReturnLifecycle owner;
    Fixture f(owner);
    LobbyReturnPorts ports = f.Ports();

    allure::step("Verify visible lobby without witness performs no reads", [&]() {
        const LobbyReturnRearmResult idle = owner.VisibleLobby(ports);
        AttachJson("Idle visible lobby state", FormatLifecycleSnapshotJson(f));
        CheckEq("VisibleLobby returns NoWitness",
                static_cast<unsigned>(idle.result), static_cast<unsigned>(LobbyReturnRearm::NoWitness));
        CheckTrace("No witness performs no thread or snapshot read", f.trace, {});
    });

    allure::step("Reject debrief when native preconditions fail", [&]() {
        const bool badFacts[][3] = {{false, true, true}, {true, false, true}, {true, true, false}};
        for (const auto& facts : badFacts) {
            f.trace.clear();
            const LobbyReturnDebrief outcome = owner.DebriefAfterNative(facts[0], facts[1], facts[2], ports);
            CheckEq("Debrief returns NativeRefused",
                    static_cast<unsigned>(outcome), static_cast<unsigned>(LobbyReturnDebrief::NativeRefused));
            CheckTrace("Invalid native facts notify without reading snapshot", f.trace, {"notify:native"});
            CheckFalse("Debrief witness remains unset", owner.DebriefSeen());
            CheckFalse("Notification carries no snapshot", f.notificationHadSnapshot);
        }
    });

    allure::step("Reject debrief on unreadable or incomplete frozen snapshot", [&]() {
        f.trace.clear();
        f.readable = false;
        const LobbyReturnDebrief unreadableOutcome = owner.DebriefAfterNative(true, true, true, ports);
        CheckEq("Unreadable snapshot returns SnapshotRefused",
                static_cast<unsigned>(unreadableOutcome),
                static_cast<unsigned>(LobbyReturnDebrief::SnapshotRefused));
        CheckTrace("Unreadable snapshot stops before predicate", f.trace, {"read", "notify:snapshot"});
        CheckFalse("Unreadable debrief sets no witness", owner.DebriefSeen());
        CheckFalse("Unreadable notification carries no snapshot", f.notificationHadSnapshot);

        f.trace.clear();
        f.readable = true;
        f.session.validity &= ~LSS_SNAPSHOT_TUPLE_VALID;
        const LobbyReturnDebrief incompleteOutcome = owner.DebriefAfterNative(true, true, true, ports);
        AttachJson("Incomplete snapshot debrief state", FormatLifecycleSnapshotJson(f));
        CheckEq("Incomplete snapshot returns SnapshotRefused",
                static_cast<unsigned>(incompleteOutcome),
                static_cast<unsigned>(LobbyReturnDebrief::SnapshotRefused));
        CheckTrace("Incomplete snapshot checks predicate before refusing",
                   f.trace, {"read", "complete", "notify:snapshot"});
        CheckFalse("Incomplete debrief sets no witness", owner.DebriefSeen());
    });

    allure::step("Record valid debrief and verify null notification independence", [&]() {
        f.trace.clear();
        f.session = MakeFrozenSession(41u);
        const LobbyReturnDebrief recorded = owner.DebriefAfterNative(true, true, true, ports);
        AttachJson("Recorded debrief state", FormatLifecycleSnapshotJson(f));

        CheckEq("Valid debrief returns Recorded",
                static_cast<unsigned>(recorded), static_cast<unsigned>(LobbyReturnDebrief::Recorded));
        CheckTrace("Debrief reads, validates, closes countdown, then notifies",
                   f.trace, {"read", "complete", "close:debrief", "notify:recorded"});
        CheckTrue("Debrief witness is set", owner.DebriefSeen());
        CheckTrue("Debrief witness precedes closeCountdown", f.closeDebrief);
        CheckEq("Stop witness remains 0 during debrief", f.closeStop, 0u);
        CheckTrue("Recorded notification includes snapshot", f.notificationHadSnapshot);
        CheckTrue("Notified snapshot matches current session", SameSessionState(f.notified, f.session));

        owner.DebriefUninstallAttempted();
        f.trace.clear();
        ports.debriefNotification = nullptr;
        const LobbyReturnDebrief nullNotify = owner.DebriefAfterNative(true, true, true, ports);
        CheckEq("Debrief succeeds with null diagnostic notification",
                static_cast<unsigned>(nullNotify), static_cast<unsigned>(LobbyReturnDebrief::Recorded));
        CheckTrace("Null notification still records and closes countdown",
                   f.trace, {"read", "complete", "close:debrief"});
    });
}

TEST(LobbyReturnLifecycleTest, GameStopPreparationCompletionAndHookRestoration) {
    allure::test()
        .name("Game-stop witness prepares invocation generation, commits on matching stop, and clears independently")
        .description(
            "When a player leaves or stops a match before debrief, the native game-stop hook prepares an invocation-local frozen generation and commits it only if the post-stop snapshot still matches.\n\n"
            "This test verifies that:\n\n"
            "1. missing native preconditions or zero witness refuse stop preparation and completion without reading the session;\n"
            "2. unreadable, incomplete, or generation-shifted snapshots refuse without altering any prior stop witness;\n"
            "3. a matching post-stop snapshot commits the stop generation, and `DebriefUninstallAttempted` / `GameStopHookRestored` clear only their respective witnesses.\n\n"
            "**Technical terms:**\n\n"
            "1. `PrepareGameStop` — pre-stop gate returning an invocation-local `freeze_generation` witness.\n"
            "2. `CompleteGameStop` — post-stop commit checking `current.freeze_generation == witness`.\n"
            "3. `gameStopGeneration_` — interlocked generation witness observed via `LobbyReturnLifecycleTestAccess`.")
        .epic("Lobby & Session Rules")
        .feature("Lobby Return & Game-Stop Reset Lifecycle")
        .story("Game-stop two-phase witness protocol and independent hook restoration")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp");

    LobbyReturnLifecycle owner;
    Fixture f(owner);
    LobbyReturnPorts ports = f.Ports();

    allure::step("Reject invalid native stop preconditions without reading session", [&]() {
        const LobbyReturnStopWitness badPrep = owner.PrepareGameStop(false, ports);
        const LobbyReturnStopCompletion badNative = owner.CompleteGameStop(false, 41u, ports);
        const LobbyReturnStopCompletion zeroWitness = owner.CompleteGameStop(true, 0u, ports);
        CheckEq("PrepareGameStop(false) returns NativeRefused",
                static_cast<unsigned>(badPrep.result),
                static_cast<unsigned>(LobbyReturnStopPreparation::NativeRefused));
        CheckEq("CompleteGameStop(false) returns NativeRefused",
                static_cast<unsigned>(badNative),
                static_cast<unsigned>(LobbyReturnStopCompletion::NativeRefused));
        CheckEq("CompleteGameStop(witness=0) returns NativeRefused",
                static_cast<unsigned>(zeroWitness),
                static_cast<unsigned>(LobbyReturnStopCompletion::NativeRefused));
        CheckTrace("Invalid stop facts do not read snapshot", f.trace, {});
    });

    allure::step("Reject unreadable and incomplete pre-stop snapshots", [&]() {
        f.engineThread = false;
        f.readable = false;
        CheckEq("Unreadable pre-stop snapshot returns SnapshotRefused",
                static_cast<unsigned>(owner.PrepareGameStop(true, ports).result),
                static_cast<unsigned>(LobbyReturnStopPreparation::SnapshotRefused));
        CheckTrace("Unreadable pre-stop skips predicate", f.trace, {"read"});

        f.trace.clear();
        f.readable = true;
        f.session.validity &= ~LSS_SNAPSHOT_TUPLE_VALID;
        CheckEq("Incomplete pre-stop snapshot returns SnapshotRefused",
                static_cast<unsigned>(owner.PrepareGameStop(true, ports).result),
                static_cast<unsigned>(LobbyReturnStopPreparation::SnapshotRefused));
        CheckTrace("Incomplete pre-stop calls shared predicate", f.trace, {"read", "complete"});
    });

    LobbyReturnStopWitness prepared = {};
    allure::step("Prepare valid stop witness and verify generation mismatch vs match", [&]() {
        f.trace.clear();
        f.session = MakeFrozenSession(41u);
        prepared = owner.PrepareGameStop(true, ports);
        CheckEq("PrepareGameStop returns Prepared",
                static_cast<unsigned>(prepared.result),
                static_cast<unsigned>(LobbyReturnStopPreparation::Prepared));
        CheckEq("Prepared generation equals 41", prepared.generation, 41u);
        CheckEq("StopGeneration remains 0 before completion",
                LobbyReturnLifecycleTestAccess::StopGeneration(owner), 0u);
        CheckTrace("Stop preparation reads and validates without thread gate", f.trace, {"read", "complete"});

        f.trace.clear();
        f.session = MakeFrozenSession(42u);
        CheckEq("Mismatched post-stop generation returns SnapshotRefused",
                static_cast<unsigned>(owner.CompleteGameStop(true, prepared.generation, ports)),
                static_cast<unsigned>(LobbyReturnStopCompletion::SnapshotRefused));
        CheckEq("StopGeneration stays 0 after mismatched completion",
                LobbyReturnLifecycleTestAccess::StopGeneration(owner), 0u);
        CheckTrace("Post-stop compares fresh snapshot", f.trace, {"read", "complete"});

        f.trace.clear();
        f.session = MakeFrozenSession(41u);
        CheckEq("Matching post-stop snapshot records stop witness",
                static_cast<unsigned>(owner.CompleteGameStop(true, prepared.generation, ports)),
                static_cast<unsigned>(LobbyReturnStopCompletion::Recorded));
        CheckEq("StopGeneration committed as 41",
                LobbyReturnLifecycleTestAccess::StopGeneration(owner), 41u);
        CheckTrace("Stop completion reads and validates without thread gate", f.trace, {"read", "complete"});
    });

    allure::step("Preserve prior stop witness on failed completion and clear witnesses independently", [&]() {
        f.trace.clear();
        f.session.validity &= ~LSS_SNAPSHOT_SELECTION_VALID;
        CheckEq("Incomplete completion returns SnapshotRefused",
                static_cast<unsigned>(owner.CompleteGameStop(true, prepared.generation, ports)),
                static_cast<unsigned>(LobbyReturnStopCompletion::SnapshotRefused));
        CheckEq("Prior StopGeneration 41 preserved on incomplete completion",
                LobbyReturnLifecycleTestAccess::StopGeneration(owner), 41u);

        f.trace.clear();
        f.readable = false;
        CheckEq("Unreadable completion returns SnapshotRefused",
                static_cast<unsigned>(owner.CompleteGameStop(true, prepared.generation, ports)),
                static_cast<unsigned>(LobbyReturnStopCompletion::SnapshotRefused));
        CheckEq("Prior StopGeneration 41 preserved on unreadable completion",
                LobbyReturnLifecycleTestAccess::StopGeneration(owner), 41u);
        CheckTrace("Unreadable completion does not call predicate", f.trace, {"read"});

        f.readable = true;
        f.session = MakeFrozenSession(41u);
        owner.DebriefAfterNative(true, true, true, ports);
        owner.DebriefUninstallAttempted();
        AttachJson("After debrief uninstall", FormatLifecycleSnapshotJson(f));
        CheckFalse("DebriefUninstallAttempted clears debrief witness", owner.DebriefSeen());
        CheckEq("DebriefUninstallAttempted preserves stop witness 41",
                LobbyReturnLifecycleTestAccess::StopGeneration(owner), 41u);

        owner.DebriefAfterNative(true, true, true, ports);
        owner.GameStopHookRestored();
        AttachJson("After game-stop hook restored", FormatLifecycleSnapshotJson(f));
        CheckTrue("GameStopHookRestored preserves debrief witness", owner.DebriefSeen());
        CheckEq("GameStopHookRestored clears stop witness to 0",
                LobbyReturnLifecycleTestAccess::StopGeneration(owner), 0u);
    });
}

TEST(LobbyReturnLifecycleTest, IndependentWitnessRearmRespectsEngineThreadAndClearsOnce) {
    allure::test()
        .name("Either debrief or game-stop witness rearms the editable lobby once on the engine thread")
        .description(
            "Returning to the lobby can be triggered either by a completed post-game debrief or by a native game-stop witness.\n\n"
            "This test verifies that for each independent witness:\n\n"
            "1. a foreign (non-engine) thread is refused before reading the snapshot and preserves both witness and lobby observations;\n"
            "2. on the engine thread, `VisibleLobby` publishes the exact editable copy (`generation + 1`, `freeze_generation = 0`), closes countdown while the witness is still visible, then clears witnesses before resetting observations;\n"
            "3. a subsequent `VisibleLobby` call returns `NoWitness` with no callbacks.\n\n"
            "**Technical terms:**\n\n"
            "1. `ForeignEngineThread` — refusal outcome when `isEngineThread` returns `false`.\n"
            "2. `closeCountdown(\"fresh_lobby\")` — callback invoked before witnesses are cleared.\n"
            "3. `resetLobbyObservations` — callback invoked after witnesses are cleared.")
        .epic("Lobby & Session Rules")
        .feature("Lobby Return & Game-Stop Reset Lifecycle")
        .story("Single-shot editable lobby rearm from independent debrief or stop witnesses")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp");

    for (unsigned useStop = 0u; useStop != 2u; ++useStop) {
        const std::string branch = useStop ? "Game-stop witness branch" : "Debrief witness branch";
        allure::step(branch, [&]() {
            LobbyReturnLifecycle owner;
            Fixture f(owner);
            LobbyReturnPorts ports = f.Ports();
            if (useStop) {
                const LobbyReturnStopWitness witness = owner.PrepareGameStop(true, ports);
                CheckEq("Game-stop witness recorded",
                        static_cast<unsigned>(owner.CompleteGameStop(true, witness.generation, ports)),
                        static_cast<unsigned>(LobbyReturnStopCompletion::Recorded));
            } else {
                CheckEq("Debrief witness recorded",
                        static_cast<unsigned>(owner.DebriefAfterNative(true, true, true, ports)),
                        static_cast<unsigned>(LobbyReturnDebrief::Recorded));
            }

            const LssSessionStateV1 expected = ExpectedEditableFromFrozen(f.session);
            f.trace.clear();
            f.engineThread = false;
            const LobbyReturnRearmResult foreign = owner.VisibleLobby(ports);
            CheckEq("Foreign thread returns ForeignEngineThread",
                    static_cast<unsigned>(foreign.result),
                    static_cast<unsigned>(LobbyReturnRearm::ForeignEngineThread));
            CheckTrace("Foreign thread skips snapshot read", f.trace, {"thread"});
            CheckEq("Foreign thread preserves observations", f.observations, 0x5A5Au);
            CheckEq("Foreign thread performs 0 publications", f.publications, 0u);
            if (useStop) {
                CheckEq("Foreign thread preserves stop witness",
                        LobbyReturnLifecycleTestAccess::StopGeneration(owner), 41u);
            } else {
                CheckTrue("Foreign thread preserves debrief witness", owner.DebriefSeen());
            }

            f.trace.clear();
            f.engineThread = true;
            const LobbyReturnRearmResult result = owner.VisibleLobby(ports);
            AttachJson("Rearm result snapshot", FormatLifecycleSnapshotJson(f));

            CheckEq("Engine thread returns Published",
                    static_cast<unsigned>(result.result),
                    static_cast<unsigned>(LobbyReturnRearm::Published));
            CheckTrue("snapshotRead is true", result.snapshotRead);
            CheckEq("debriefSeen matches witness source", result.debriefSeen, !useStop);
            CheckEq("stoppedCurrent matches witness source", result.stoppedCurrent, useStop != 0u);
            CheckEq("stopGeneration matches witness source", result.stopGeneration, useStop ? 41u : 0u);
            CheckTrace("Independent witness rearm callback order",
                       f.trace, {"thread", "read", "complete", "publish", "close:fresh_lobby", "reset"});
            CheckTrue("Proposed snapshot matches expected editable state", SameSessionState(f.proposal, expected));
            CheckTrue("Committed session matches expected editable state", SameSessionState(f.session, expected));
            CheckEq("closeCountdown saw debrief state", f.closeDebrief, !useStop);
            CheckEq("closeCountdown saw stop generation", f.closeStop, useStop ? 41u : 0u);
            CheckFalse("resetLobbyObservations saw debrief cleared", f.resetDebrief);
            CheckEq("resetLobbyObservations saw stop generation cleared", f.resetStop, 0u);
            CheckEq("Lobby observations reset to 0", f.observations, 0u);

            f.trace.clear();
            const LobbyReturnRearmResult repeat = owner.VisibleLobby(ports);
            CheckEq("Second VisibleLobby returns NoWitness",
                    static_cast<unsigned>(repeat.result),
                    static_cast<unsigned>(LobbyReturnRearm::NoWitness));
            CheckTrace("Repeat visibility performs no callbacks", f.trace, {});
        });
    }
}

TEST(LobbyReturnLifecycleTest, StaleStopAndPublishRefusalPreserveWitnessesUntilRetrySucceeds) {
    allure::test()
        .name("Stale game-stop witnesses do not thaw newer matches, and publish refusal preserves both witnesses for retry")
        .description(
            "If an older match left a stop witness (`generation 41`) and a newer match (`generation 42`) is now frozen, the stale stop witness must not unlock the lobby.\n\n"
            "This test verifies that:\n\n"
            "1. a stale stop witness alone returns `StaleGameStop` before calling the predicate or publishing;\n"
            "2. recording a real debrief for generation `42` admits rearm despite the stale stop witness, and a `publishFreshLobby` refusal preserves the session, both witnesses, and observations;\n"
            "3. retrying once `publishFreshLobby` accepts completes publication, closes countdown with both witnesses intact, and resets observations after clearing both witnesses.\n\n"
            "**Technical terms:**\n\n"
            "1. `StaleGameStop` — outcome when `stopGeneration != current.freeze_generation` and `!debriefSeen`.\n"
            "2. `PublishRefused` — outcome when `publishFreshLobby` returns `false`, preserving witnesses for retry.")
        .epic("Lobby & Session Rules")
        .feature("Lobby Return & Game-Stop Reset Lifecycle")
        .story("Stale stop-witness rejection and publish-refusal retry preservation")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp");

    LobbyReturnLifecycle owner;
    Fixture f(owner);
    LobbyReturnPorts ports = f.Ports();

    allure::step("Record generation 41 stop witness and advance session to frozen generation 42", [&]() {
        const LobbyReturnStopWitness witness = owner.PrepareGameStop(true, ports);
        CheckEq("Older stop witness recorded",
                static_cast<unsigned>(owner.CompleteGameStop(true, witness.generation, ports)),
                static_cast<unsigned>(LobbyReturnStopCompletion::Recorded));
        f.session = MakeFrozenSession(42u);
        f.trace.clear();

        const LobbyReturnRearmResult stale = owner.VisibleLobby(ports);
        AttachJson("Stale stop check state", FormatLifecycleSnapshotJson(f));

        CheckEq("Stale stop returns StaleGameStop",
                static_cast<unsigned>(stale.result),
                static_cast<unsigned>(LobbyReturnRearm::StaleGameStop));
        CheckEq("Stale stop reports recorded generation 41", stale.stopGeneration, 41u);
        CheckFalse("debriefSeen is false", stale.debriefSeen);
        CheckFalse("stoppedCurrent is false", stale.stoppedCurrent);
        CheckTrace("Stale stop stops before predicate or publish", f.trace, {"thread", "read"});
        CheckEq("StopGeneration 41 remains intact",
                LobbyReturnLifecycleTestAccess::StopGeneration(owner), 41u);
        CheckEq("Observations remain intact", f.observations, 0x5A5Au);
    });

    const LssSessionStateV1 before = f.session;
    const LssSessionStateV1 expected = ExpectedEditableFromFrozen(before);

    allure::step("Record debrief for generation 42 and handle publish refusal", [&]() {
        CheckEq("New debrief records independently of stale stop",
                static_cast<unsigned>(owner.DebriefAfterNative(true, true, true, ports)),
                static_cast<unsigned>(LobbyReturnDebrief::Recorded));
        f.acceptPublish = false;
        f.trace.clear();

        const LobbyReturnRearmResult refused = owner.VisibleLobby(ports);
        AttachJson("Publish refusal state", FormatLifecycleSnapshotJson(f));

        CheckEq("Refused publish returns PublishRefused",
                static_cast<unsigned>(refused.result),
                static_cast<unsigned>(LobbyReturnRearm::PublishRefused));
        CheckTrue("debriefSeen is true on refusal", refused.debriefSeen);
        CheckFalse("stoppedCurrent remains false on stale stop", refused.stoppedCurrent);
        CheckEq("stopGeneration remains 41", refused.stopGeneration, 41u);
        CheckTrace("Publish refusal stops before close and reset",
                   f.trace, {"thread", "read", "complete", "publish"});
        CheckTrue("Proposed snapshot matches expected editable state", SameSessionState(f.proposal, expected));
        CheckTrue("Session remains unchanged at frozen generation 42", SameSessionState(f.session, before));
        CheckTrue("Debrief witness preserved on publish refusal", owner.DebriefSeen());
        CheckEq("StopGeneration 41 preserved on publish refusal",
                LobbyReturnLifecycleTestAccess::StopGeneration(owner), 41u);
        CheckEq("Observations preserved on publish refusal", f.observations, 0x5A5Au);
    });

    allure::step("Retry publication when publisher accepts and verify full cleanup", [&]() {
        f.acceptPublish = true;
        f.trace.clear();
        const LobbyReturnRearmResult success = owner.VisibleLobby(ports);
        AttachJson("Retry success state", FormatLifecycleSnapshotJson(f));

        CheckEq("Retry returns Published",
                static_cast<unsigned>(success.result),
                static_cast<unsigned>(LobbyReturnRearm::Published));
        CheckTrue("debriefSeen is true", success.debriefSeen);
        CheckFalse("stoppedCurrent is false", success.stoppedCurrent);
        CheckEq("stopGeneration was 41", success.stopGeneration, 41u);
        CheckTrace("Successful retry closes before resetting observations",
                   f.trace, {"thread", "read", "complete", "publish", "close:fresh_lobby", "reset"});
        CheckTrue("Proposal matches editable state", SameSessionState(f.proposal, expected));
        CheckTrue("Committed session matches editable state", SameSessionState(f.session, expected));
        CheckTrue("closeCountdown observed debrief witness", f.closeDebrief);
        CheckEq("closeCountdown observed stop generation 41", f.closeStop, 41u);
        CheckFalse("resetLobbyObservations observed debrief cleared", f.resetDebrief);
        CheckEq("resetLobbyObservations observed stop generation cleared", f.resetStop, 0u);
        CheckEq("Observations reset to 0", f.observations, 0u);
    });
}

TEST(LobbyReturnLifecycleTest, SnapshotShapesRejectMalformedAndAdmitSoloAndVanilla) {
    allure::test()
        .name("Visible-lobby rearm rejects malformed or overflowing snapshots while admitting valid SOLO and VANILLA shapes")
        .description(
            "Even when a debrief witness is already latched, `VisibleLobby` must refuse to rearm from corrupt, incomplete, or generation-overflowing snapshots.\n\n"
            "This test verifies that:\n\n"
            "1. 7 malformed snapshot variants plus `generation == 0xFFFFFFFF` overflow and unreadable reads return `SnapshotRefused` while keeping the witness and observations intact;\n"
            "2. valid frozen `LSS_MODE_SOLO` (`LSS_START_LOCAL`) and `LSS_MODE_VANILLA` (`LSS_START_VANILLA_SEARCH`) snapshots publish their preserved editable copies.\n\n"
            "**Technical terms:**\n\n"
            "1. `IsCompleteFrozenSession` — shared predicate validating ABI, phase, generation, validity bits, and mode/start-kind pairing.\n"
            "2. `0xFFFFFFFF` generation — upper boundary rejected by `PrepareEditableLobby` to prevent `generation + 1` wraparound.")
        .epic("Lobby & Session Rules")
        .feature("Lobby Return & Game-Stop Reset Lifecycle")
        .story("Frozen snapshot shape validation and generation overflow guard")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp");

    LobbyReturnLifecycle owner;
    Fixture f(owner);
    LobbyReturnPorts ports = f.Ports();

    allure::step("Reject 8 malformed/overflowing snapshots and unreadable snapshot", [&]() {
        CheckEq("Record initial debrief witness",
                static_cast<unsigned>(owner.DebriefAfterNative(true, true, true, ports)),
                static_cast<unsigned>(LobbyReturnDebrief::Recorded));
        const LssSessionStateV1 valid = f.session;
        std::vector<LssSessionStateV1> invalid(8u, valid);
        invalid[0].abi_version = 0u;
        invalid[1].struct_size = sizeof(valid) - 1u;
        invalid[2].phase = LSS_SESSION_EDITABLE;
        invalid[3].freeze_generation++;
        invalid[4].validity &= ~LSS_SNAPSHOT_TUPLE_VALID;
        invalid[5].generation = invalid[5].freeze_generation = 0u;
        invalid[6].start_kind = LSS_START_VANILLA_SEARCH; // AI mode cannot be a vanilla-search snapshot.
        invalid[7].generation = invalid[7].freeze_generation = 0xFFFFFFFFu;

        unsigned refusedCount = 0u;
        for (unsigned i = 0u; i < invalid.size(); ++i) {
            f.session = invalid[i];
            f.trace.clear();
            CheckEq("Shared predicate distinguishes malformed snapshots from 0xFFFFFFFF overflow",
                    IsCompleteFrozenSession(&f.session), i == 7u);
            const LobbyReturnRearmResult res = owner.VisibleLobby(ports);
            if (res.result == LobbyReturnRearm::SnapshotRefused) ++refusedCount;
            CheckTrace("Invalid snapshot never publishes", f.trace, {"thread", "read", "complete"});
            CheckTrue("Snapshot refusal retains debrief witness", owner.DebriefSeen());
            CheckEq("Snapshot refusal performs 0 publications", f.publications, 0u);
            CheckEq("Snapshot refusal retains observations", f.observations, 0x5A5Au);
        }
        CheckEq("All 8 invalid/overflowing snapshot shapes returned SnapshotRefused", refusedCount, 8u);

        f.readable = false;
        f.trace.clear();
        const LobbyReturnRearmResult unreadable = owner.VisibleLobby(ports);
        AttachJson("Unreadable snapshot refusal state", FormatLifecycleSnapshotJson(f));
        CheckEq("Unreadable snapshot returns SnapshotRefused",
                static_cast<unsigned>(unreadable.result),
                static_cast<unsigned>(LobbyReturnRearm::SnapshotRefused));
        CheckTrace("Unreadable snapshot skips predicate", f.trace, {"thread", "read"});
    });

    allure::step("Admit valid frozen SOLO and VANILLA snapshots", [&]() {
        for (unsigned vanilla = 0u; vanilla != 2u; ++vanilla) {
            LobbyReturnLifecycle shapeOwner;
            Fixture shape(shapeOwner);
            shape.session = vanilla ? MakeFrozenSession(22u, LSS_MODE_VANILLA, LSS_START_VANILLA_SEARCH)
                                    : MakeFrozenSession(22u, LSS_MODE_SOLO, LSS_START_LOCAL);
            const LssSessionStateV1 expected = ExpectedEditableFromFrozen(shape.session);
            LobbyReturnPorts shapePorts = shape.Ports();
            CheckTrue("Shared predicate admits valid SOLO/VANILLA frozen shape",
                      IsCompleteFrozenSession(&shape.session));
            CheckEq("Debrief witness recorded for valid shape",
                    static_cast<unsigned>(shapeOwner.DebriefAfterNative(true, true, true, shapePorts)),
                    static_cast<unsigned>(LobbyReturnDebrief::Recorded));
            shape.trace.clear();
            const LobbyReturnRearmResult rearm = shapeOwner.VisibleLobby(shapePorts);
            AttachJson(vanilla ? "VANILLA shape rearm" : "SOLO shape rearm",
                       FormatLifecycleSnapshotJson(shape));
            CheckEq("Valid shape returns Published",
                    static_cast<unsigned>(rearm.result),
                    static_cast<unsigned>(LobbyReturnRearm::Published));
            CheckTrue("Published state preserves editable copy", SameSessionState(shape.session, expected));
            CheckTrace("Valid frozen shape follows normal rearm order",
                       shape.trace, {"thread", "read", "complete", "publish", "close:fresh_lobby", "reset"});
        }
    });
}

TEST(LobbyReturnLifecycleTest, PostMatchInitialHeroBindingFollowsFrozenGeneration) {
    allure::test()
        .name("Completed game-stop witness binds to its frozen generation and clears on editable rearm")
        .description(
            "Post-match initial hero selection checks `CompletedGameStopIs(generation)` to distinguish a freshly stopped match from a stale generation.\n\n"
            "This test verifies that:\n\n"
            "1. `CompletedGameStopIs(0)` and `CompletedGameStopIs(41)` are false before stop completion;\n"
            "2. completing generation `41` binds `CompletedGameStopIs(41) == true` and `CompletedGameStopIs(42) == false`;\n"
            "3. re-arming to editable generation `42` clears the completed stop witness.\n\n"
            "**Technical terms:**\n\n"
            "1. `CompletedGameStopIs` — generation-pinned predicate queried by post-match initial hero restoration.")
        .epic("Lobby & Session Rules")
        .feature("Lobby Return & Game-Stop Reset Lifecycle")
        .story("Post-match initial hero stop-generation binding")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("normal")
        .tag("cpp");

    LobbyReturnLifecycle owner;
    Fixture f(owner);
    const LobbyReturnPorts ports = f.Ports();
    f.session = MakeFrozenSession(41u);

    allure::step("Verify initial state before stop completion", [&]() {
        CheckFalse("CompletedGameStopIs(0) is false", owner.CompletedGameStopIs(0u));
        CheckFalse("CompletedGameStopIs(41) is false before stop", owner.CompletedGameStopIs(41u));
    });

    allure::step("Complete stop for generation 41 and rearm to editable generation 42", [&]() {
        const LobbyReturnStopWitness pre = owner.PrepareGameStop(true, ports);
        CheckEq("CompleteGameStop records witness",
                static_cast<unsigned>(owner.CompleteGameStop(true, pre.generation, ports)),
                static_cast<unsigned>(LobbyReturnStopCompletion::Recorded));
        CheckTrue("CompletedGameStopIs(41) is true", owner.CompletedGameStopIs(41u));
        CheckFalse("CompletedGameStopIs(42) is false", owner.CompletedGameStopIs(42u));

        CheckEq("Debrief witness recorded",
                static_cast<unsigned>(owner.DebriefAfterNative(true, true, true, ports)),
                static_cast<unsigned>(LobbyReturnDebrief::Recorded));
        const LobbyReturnRearmResult rearm = owner.VisibleLobby(ports);
        AttachJson("Post-match rearm state", FormatLifecycleSnapshotJson(f));

        CheckEq("VisibleLobby returns Published",
                static_cast<unsigned>(rearm.result),
                static_cast<unsigned>(LobbyReturnRearm::Published));
        CheckEq("Session phase becomes LSS_SESSION_EDITABLE", f.session.phase, LSS_SESSION_EDITABLE);
        CheckEq("Session generation increments to 42", f.session.generation, 42u);
        CheckEq("Session freeze_generation clears to 0", f.session.freeze_generation, 0u);
        CheckFalse("CompletedGameStopIs(41) clears after rearm", owner.CompletedGameStopIs(41u));
    });
}

TEST(LobbyReturnLifecycleTest, InvocationPortsAreBorrowedPerCall) {
    allure::test()
        .name("LobbyReturnLifecycle borrows LobbyReturnPorts per synchronous call without retaining retired contexts")
        .description(
            "Because native callers construct `LobbyReturnPorts` on the stack for each hook invocation, the lifecycle owner must never cache a context pointer across calls.\n\n"
            "This test verifies that:\n\n"
            "1. a subsequent `VisibleLobby` call uses only the new `Ports` context and never invokes a retired prior debrief context;\n"
            "2. `CompleteGameStop` uses only its own `Ports` context and never invokes a retired `PrepareGameStop` context.\n\n"
            "**Technical terms:**\n\n"
            "1. `LobbyReturnPorts` — stack-borrowed synchronous callback table valid only for one call.")
        .epic("Lobby & Session Rules")
        .feature("Lobby Return & Game-Stop Reset Lifecycle")
        .story("Synchronous port borrowing and lifetime isolation")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("normal")
        .tag("cpp");

    allure::step("Verify VisibleLobby does not retain debrief ports", [&]() {
        LobbyReturnLifecycle owner;
        Fixture old(owner);
        Fixture current(owner);
        LobbyReturnPorts ports = old.Ports();
        CheckEq("Initial debrief records with old ports",
                static_cast<unsigned>(owner.DebriefAfterNative(true, true, true, ports)),
                static_cast<unsigned>(LobbyReturnDebrief::Recorded));
        old.retired = true;
        ports = current.Ports();
        const LobbyReturnRearmResult res = owner.VisibleLobby(ports);
        AttachJson("Current invocation trace after retired debrief", FormatLifecycleSnapshotJson(current));

        CheckEq("VisibleLobby publishes using current ports",
                static_cast<unsigned>(res.result),
                static_cast<unsigned>(LobbyReturnRearm::Published));
        CheckEq("Current context published once", current.publications, 1u);
        CheckEq("Retired debrief context received 0 calls", old.retiredCalls, 0u);
        CheckTrace("New invocation owns complete rearm trace",
                   current.trace, {"thread", "read", "complete", "publish", "close:fresh_lobby", "reset"});
    });

    allure::step("Verify CompleteGameStop does not retain PrepareGameStop ports", [&]() {
        LobbyReturnLifecycle stopOwner;
        Fixture pre(stopOwner);
        Fixture post(stopOwner);
        LobbyReturnPorts stopPorts = pre.Ports();
        const LobbyReturnStopWitness witness = stopOwner.PrepareGameStop(true, stopPorts);
        pre.retired = true;
        stopPorts = post.Ports();
        const LobbyReturnStopCompletion done = stopOwner.CompleteGameStop(true, witness.generation, stopPorts);
        AttachJson("Post-stop invocation trace after retired pre-stop", FormatLifecycleSnapshotJson(post));

        CheckEq("PrepareGameStop returned Prepared",
                static_cast<unsigned>(witness.result),
                static_cast<unsigned>(LobbyReturnStopPreparation::Prepared));
        CheckEq("CompleteGameStop returned Recorded",
                static_cast<unsigned>(done),
                static_cast<unsigned>(LobbyReturnStopCompletion::Recorded));
        CheckEq("Retired pre-stop context received 0 calls", pre.retiredCalls, 0u);
        CheckEq("StopGeneration recorded as 41",
                LobbyReturnLifecycleTestAccess::StopGeneration(stopOwner), 41u);
        CheckTrace("Stop completion uses new invocation context", post.trace, {"read", "complete"});
    });
}

} // namespace
