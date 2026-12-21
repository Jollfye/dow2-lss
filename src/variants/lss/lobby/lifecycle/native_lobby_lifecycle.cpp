#include "native_lobby_lifecycle.h"
#include "../../results/native_local_debrief.h"

#include <string.h>

#include "../../../../adapters/dow2/runtime/services/diagnostics_sink.h"
#include "../../../../adapters/dow2/ui/controls/level_control_bridge.h"
#include "../../../../adapters/dow2/ui/lobby/start/lobby_local_start_countdown.h"
#include "../../../../adapters/dow2/ui/lobby/lifecycle/lobby_return_lifecycle.h"
#include "../../../../adapters/dow2/ui/lobby/start/local_match_map_selection.h"
#include "../../../../core/session/session_coordinator.h"
#include "../../../../utils/windows_thread_status_scope.h"
#include "../../hero_selection/host/lss_host_hero_editor.h"
#include "../../hero_selection/preview/lss_hero_preview.h"
#include "../../runtime/last_stand_runtime.h"
#include "../../runtime/hooks/native_last_stand_installation.h"
#include "../../runtime/game_image/native_runtime_access.h"
#include "../controls/lss_lobby_callbacks.h"
#include "../controls/native_lobby_localization.h"
#include "../start/native_local_start.h"
#if !defined(LSS_LOCAL_PLAY_ONLY)
#include "../../../../adapters/dow2/network/open_party_sync.h"
#include "../../../../adapters/dow2/network/online_compatibility_identity.h"
#endif

namespace lss::ui {

extern SessionCoordinator g_sessionCoordinator;
void LogSessionTuple(const char* event, unsigned debriefSeen, unsigned selfVa, const LssSessionStateV1* state);

#define Log(...) do { if (lss::runtime::LastStandDiagnostics().ShouldLog()) LogToRuntime(__VA_ARGS__); } while (0)

LobbyReturnLifecycle g_lobbyReturnLifecycle;
LobbyLocalStartCountdown g_lobbyLocalStartCountdown;
DWORD g_lastEditablePoll = 0u;
unsigned g_hits = 0;
unsigned g_turns = 0;
unsigned g_visibleTurns = 0;
unsigned g_turnCapLogged = 0u;

unsigned g_formVtableSeam = 0u;
unsigned FormVtableExpected() {
    if (g_formVtableSeam) return g_formVtableSeam;
    return kFormVtableVa + (g_base - kImageBase);
}

bool NativeLobbyHandlerOnEngineThread() {
    const auto& runtime = NativeLobbyLifecycleBindings();
    return runtime.inHandler && runtime.engineThread && GetCurrentThreadId() == runtime.engineThread;
}

struct NativeLobbyReturnContext {
    unsigned selfVa;
    bool selfPinned, engineThread, originalPresent;
};

bool LobbyReturnReadSession(void*, LssSessionStateV1* out) {
    return ReadSessionSnapshot(out);
}

bool LobbyReturnCompleteFrozen(void*, const LssSessionStateV1* current) {
    return IsCompleteFrozenSession(current);
}

bool LobbyReturnEngineThread(void*) {
    const DWORD engineThread = NativeLobbyLifecycleBindings().engineThread;
    return engineThread != 0u && GetCurrentThreadId() == engineThread;
}

void LobbyReturnCloseCountdown(void*, const char* reason) {
    g_lobbyLocalStartCountdown.Close(reason);
}

void LobbyReturnDebriefNotification(void* context, LobbyReturnDebrief result,
                                    const LssSessionStateV1* current) {
    const NativeLobbyReturnContext* native = (const NativeLobbyReturnContext*)context;
    if (result == LobbyReturnDebrief::Recorded) {
        LogSessionTuple("debrief", 1u, native->selfVa, current);
    } else {
        Log("LSS_UI LIFECYCLE debrief_seen=0 self_pinned=%u engine_thread=%u original=%u",
            native->selfPinned ? 1u : 0u, native->engineThread ? 1u : 0u,
            native->originalPresent ? 1u : 0u);
    }
}

bool LobbyReturnPublishFresh(void*, const LssSessionStateV1* next) {
    ClearPendingHostOpenSync();
#if !defined(LSS_LOCAL_PLAY_ONLY)
    if (lss::open_sync::HasActiveGuestOpenSession()) {
        lss::open_sync::ClearGuestOpenSession();
    } else if (lss::open_sync::IsOpenPartySyncInstalled()) {
        lss::open_sync::CancelHostOpenSync(g_base);
    }
    lss::open_sync::NotifyOpenMatchStopped(g_base);
#endif
    const bool published = g_sessionCoordinator.PublishFreshLobby(next);
#if !defined(LSS_LOCAL_PLAY_ONLY)
    if (published) lvoi::NotifySessionChanged();
#endif
    return published;
}
void LobbyReturnResetObservations(void*);

LobbyReturnPorts NativeLobbyReturnPorts(NativeLobbyReturnContext* context) {
    LobbyReturnPorts ports = { context, &LobbyReturnReadSession, &LobbyReturnCompleteFrozen,
        &LobbyReturnEngineThread, &LobbyReturnCloseCountdown, &LobbyReturnDebriefNotification,
        &LobbyReturnPublishFresh, &LobbyReturnResetObservations };
    return ports;
}

void NotifyLobbyOfNativeDebrief(unsigned selfVa, bool selfPinned, bool engineThread,
                               bool originalPresent) {
    NativeLobbyReturnContext context = { selfVa, selfPinned, engineThread, originalPresent };
    const LobbyReturnPorts ports = NativeLobbyReturnPorts(&context);
    g_lobbyReturnLifecycle.DebriefAfterNative(originalPresent, selfPinned, engineThread, ports);
}

LobbyReturnStopWitness PrepareLobbyReturnAfterNativeStop(bool nativePreconditions) {
    const LobbyReturnPorts ports = NativeLobbyReturnPorts(0);
    return g_lobbyReturnLifecycle.PrepareGameStop(nativePreconditions, ports);
}

LobbyReturnStopCompletion CompleteLobbyReturnAfterNativeStop(bool nativePreconditions, unsigned witness) {
#if !defined(LSS_LOCAL_PLAY_ONLY)
    if (LobbyReturnEngineThread(nullptr)) {
        lss::open_sync::NotifyOpenMatchStopped(g_base);
    }
#endif
    const LobbyReturnPorts ports = NativeLobbyReturnPorts(0);
    return g_lobbyReturnLifecycle.CompleteGameStop(nativePreconditions, witness, ports);
}

unsigned CompanionItemFromStore(void*, unsigned slot) {
    return SlotControlItemFromSettings(slot);
}

void CompanionReused(void*, unsigned form, unsigned slot) {
    Log("LSS_UI SLOT_POPULATE slot=%u dd_index=%u form=0x%08X reused=1 "
        "reason=preserve_current_selection", slot + 1u, slot + 2u, form);
}

CompanionVisiblePorts CompanionVisibleAdapterPorts() {
    const CompanionVisiblePorts ports = { CompanionPopulateAdapterPorts(),
        CompanionSelectAdapterPorts(), 0, &CompanionItemFromStore, &CompanionReused };
    return ports;
}

void LobbyReturnResetObservations(void*) {
    // These are per-lobby observations. Process totals remain intact, while the returned lobby
    // receives a fresh populate/read window and can sample another explicit Start selection.
    g_visibleTurns = 0u;
    g_turnCapLogged = 0u;
    g_lobbyModeSelection.ResetPopulatedForm();
    g_lobbyModeSelection.ResetPopulationAls();
    g_companionSlotControls.ResetPopulatedForms();
    g_companionSlotControls.ResetPopulateAls();
    ResetLevelControlObservations();
    g_lastEditablePoll = 0u;
    g_lobbyModeSelection.ResetWrittenItem();
    g_frozenAiReadbackLoggedGeneration = 0xFFFFFFFFu;
    g_lastRead = 0xFFFFFFFFu;
}

bool TryRearmFreshLobby(unsigned form) {
    const LobbyReturnPorts ports = NativeLobbyReturnPorts(0);
    const LobbyReturnRearmResult result = g_lobbyReturnLifecycle.VisibleLobby(ports);
    if (result.result == LobbyReturnRearm::NoWitness) return false;
    if (result.result == LobbyReturnRearm::ForeignEngineThread) {
        Log("LSS_UI LIFECYCLE rearm_refused=foreign_engine_thread form=0x%08X", form);
        return false;
    }
    if (result.result == LobbyReturnRearm::StaleGameStop) {
        Log("LSS_UI LIFECYCLE rearm_refused=stale_game_stop form=0x%08X "
            "stop_generation=%u freeze_generation=%u", form, result.stopGeneration,
            result.freezeGeneration);
        return false;
    }
    if (result.result == LobbyReturnRearm::SnapshotRefused) {
        Log("LSS_UI LIFECYCLE rearm_refused=not_complete_frozen form=0x%08X read=%u phase=%u "
            "generation=%u freeze_generation=%u validity=0x%X",
            form, result.snapshotRead ? 1u : 0u, result.phase, result.generation,
            result.freezeGeneration, result.validity);
        return false;
    }
    if (result.result == LobbyReturnRearm::PublishRefused) {
        Log("LSS_UI LIFECYCLE rearm_refused=publish form=0x%08X", form);
        return false;
    }
    Log("LSS_UI LIFECYCLE rearm=1 phase=EDITABLE old_generation=%u generation=%u "
        "freeze_generation=0 form=0x%08X selection=preserved debrief=%u game_stop=%u",
        result.generation, result.generation + 1u, form, result.debriefSeen ? 1u : 0u,
        result.stoppedCurrent ? 1u : 0u);
    return true;
}

void OnLobbyFormHidden(unsigned form) {
    const auto& runtime = NativeLobbyLifecycleBindings();
    if (!runtime.active() || !form) return;
    g_turns++;
    g_lobbyLocalStartCountdown.CloseForForm(form);
    ResetLssCopyLinkUiState();
    if (g_turns <= 4u) Log("LSS_UI TURN n=%u visible=0 form=0x%08X (nothing is called)", g_turns, form);
    // Read the populated control before the lobby closes, using the guarded getter.
#ifdef LSS_UI_MUTATION_NO_HIDE_READ
    // (the mutation: the hide turn reads nothing)
#else
    if (ReadableRange(form, 4u) && *(const unsigned*)form == FormVtableExpected())
        ReadBackPick(form, g_turns);
#endif
}

void OnLobbyFormVisible(unsigned form) {
    const auto& runtime = NativeLobbyLifecycleBindings();
    if (!runtime.active()) return;
    g_hits++;
    if (runtime.enabled != 1u) { Refuse(kGuardDisabled, "handler"); return; }
    if (runtime.inHandler) { runtime.reentrancy++; Refuse(kGuardReentrant, "nested notification"); return; }
    g_turns++;
    if (form == 0u) { Refuse(kGuardFormNull, ""); return; }
    if (!ReadableRange(form, 4u)) { Refuse(kGuardFormUnreadable, ""); return; }
    const unsigned vt = *(const unsigned*)form;
    if (vt != FormVtableExpected()) {
        Refuse(kGuardFormVtable, "not LastStandMatchMakingForm");
        return;
    }
    if (runtime.engineThread == 0u) runtime.engineThread = GetCurrentThreadId();
    ClearOpenDebriefParty();
    (void)EnsureLssHeroEquipmentProbe();
    TryRearmFreshLobby(form);
    // Editable control observations belong to the form that populated them.
    if (g_sessionCoordinator.Current().phase == LSS_SESSION_EDITABLE &&
        g_lobbyModeSelection.PopulatedForm() && g_lobbyModeSelection.PopulatedForm() != form)
        LobbyReturnResetObservations(0);
    if (g_index != 1u) {
        Refuse(kGuardModeIndex,
               "the global selector is fixed at index 1; companion selectors own indices 2 and 3");
        return;
    }
    if (g_lobbyModeSelection.Mode() >= kModeCount) { Refuse(kGuardModeOutOfRange, "mode is not 0..4"); return; }
    g_visibleTurns++;
    // Initialize editable lobby presentations; bound frozen LOCAL notifications.
    if (g_visibleTurns > 2u && g_sessionCoordinator.Current().phase == LSS_SESSION_FROZEN &&
        g_sessionCoordinator.Current().start_kind == LSS_START_LOCAL) {
        if (!g_turnCapLogged) { g_turnCapLogged = 1u; Refuse(kGuardTurnCap, "2 lobby-visible turns reached"); }
        return;
    }
    runtime.inHandler = true;
    BuildItems();
    g_companionSlotControls.EnsureBuilt();
    Log("LSS_UI TURN n=%u visible=1 form=0x%08X vtable=0x%08X mode=%u dd_index=%u items=%u "
        "(the mode control is addressed by index; index 0 is the map box and is NEVER written)",
        g_turns, form, vt, g_lobbyModeSelection.Mode(), g_index, kItemCount);
    // THE PICK FIRST, THE MIRROR SECOND - and that order is the whole write contract: a user's pick
    // is read (and persisted) BEFORE this turn's selection call, so the mirror reproduces the pick
    // instead of overwriting it.  On the FIRST visible turn there is no successful populate yet, so
    // `ReadBackPick` refuses `pick_before_populate` and nothing is read.
    ReadBackPick(form, g_turns);
    const int pal = CallPopulate(form);
    // The global selector is the feature gate.  If its populate or mirror select fails, retain
    // the legacy refusal/count/state and do not invoke peer controls on a form this feature could
    // not initialize as a whole.
    if (pal > 0 && CallSelect(form) > 0) {
        // Keep stable strings from an admitted lobby for the shared level dropdowns.
        if (PrepareSharedLevelControlLabels(form)) RecordLssHostPreparedLevelLabels(form);
        // Publish for each successful visible-lobby population, including a new movie lifecycle
        // that reuses a form address. Never attach, self-test, tick or publish on a failed gate.
        TryNativeSlotKindLabels(form);
        PublishLobbyLocalizedText(form);
        const CompanionVisiblePorts companionPorts = CompanionVisibleAdapterPorts();
        for (unsigned slot = 0u; slot < 2u; ++slot)
            g_companionSlotControls.PopulateOrReuse(form, slot, companionPorts);
        for (unsigned slot = 0u; slot < 2u; ++slot) {
            if (LevelControlPopulatedFor(form, slot)) {
                Log("LSS_UI SLOT_LEVEL_POPULATE slot=%u dd_index=%u form=0x%08X reused=1 "
                    "reason=preserve_current_selection", slot + 1u, slot + 4u, form);
                continue;
            }
            if (CallPopulateSlotLevel(form, slot) <= 0) continue;
            const unsigned level = SlotLevelControlItemFromSettings(slot);
            if (CallSelectSlotLevel(form, slot, level) <= 0) {
                // Native population's item 0 is Level 1. A failed saved-level restore must not
                // expose that initialization value as a ready preview or explicit Start value.
                InvalidateLevelControl(slot);
            }
        }
    }
    Log("LSS_UI APPLIED turn=%u dd_index=%u populate_al=%d select_al=%d mode=%u item=%d "
        "(the product selector is VANILLA/SOLO/AI; the numeric mode remains the stable legacy token)",
        g_visibleTurns, g_index, g_lobbyModeSelection.PopulateAl(), g_lobbyModeSelection.SelectAl(), g_lobbyModeSelection.Mode(),
        (int)GlobalItemFromLegacyMode(g_lobbyModeSelection.Mode()));
    runtime.inHandler = false;
}

}  // namespace lss::ui
