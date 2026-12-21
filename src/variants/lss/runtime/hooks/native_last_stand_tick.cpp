#include "native_last_stand_tick.h"

#include "../../../../adapters/dow2/runtime/services/diagnostics_sink.h"
#include "../../../../core/session/session_coordinator.h"
#include "../../../../ui/lobby/lobby_mode_selection.h"
#include "../../../../utils/windows_thread_status_scope.h"
#include "../../hero_selection/companion/lss_companion_hero_editor.h"
#include "../../hero_selection/host/host_native_editor.h"
#include "../../hero_selection/host/lss_host_hero_editor.h"
#include "../../hero_selection/roster/lss_hero_roster.h"
#include "../../hero_selection/preview/lss_hero_preview.h"
#include "../../lobby/party/native_companion_defaults.h"
#include "../../lobby/controls/lss_lobby_callbacks.h"
#include "../../lobby/lifecycle/native_lobby_lifecycle.h"
#include "../../lobby/party/native_lobby_preview.h"
#include "../../lobby/start/native_local_match_map.h"
#include "../../wargear/sessions/native_companion_inventory_session.h"
#include "../../wargear/sessions/native_host_inventory_session.h"
#include "../game_image/native_runtime_access.h"
#include "../../lobby/start/native_local_start.h"
#if !defined(LSS_LOCAL_PLAY_ONLY)
#include "../../../../adapters/dow2/network/open_party_sync.h"
#endif
#include "../native_settings.h"

namespace lss::ui {

#define LSS_UI_PREPARE_LOG() lss::runtime::LastStandDiagnostics().ShouldLog()
#define Log(...) do { if (LSS_UI_PREPARE_LOG()) LogToRuntime(__VA_ARGS__); } while (0)

const unsigned kTickLogFirst  = 8u;
const unsigned kTickHeartbeat = 64u;

unsigned g_ticks = 0u;
unsigned g_tickReads = 0u;
unsigned g_tickChanged = 0u;
unsigned g_tickUnchanged = 0u;
unsigned g_tickSkipped = 0u;
unsigned g_tickIdle = 0u;

void TickLobbyUi(unsigned form) {
    (void)form;
    const auto& lifecycle = NativeLobbyLifecycleBindings();
    const auto& lobby = NativeLobbyPreviewBindings();
#if defined(LSS_UNIFIED_RUNTIME)
    if (!NativeEditorInputEnabled()) return;
#endif
    g_ticks++;
    if (SuppressLocalMapReentrantTick()) {
        // The native setter calls its update helper synchronously. A nested tick may not enter
        // either this setter path or the configured LSS UI persistence read while it is active.
        return;
    }
    if (lifecycle.enabled != 1u) {
        Refuse(kGuardDisabled, "tick");
        return;
    }
    if (lifecycle.inHandler) {
        lifecycle.reentrancy++; Refuse(kGuardReentrant, "nested tick");
        return;
    }
    lss::ui::PollPendingHostOpenSync();
    lss::ui::EnsureGuestOpenMatchProgressionPrepared();
    if (LocalMatchMapSetterPending()) TryLocalMapSetter("tick");
    if (lobby.persist != 1u) {
        // Only read the selected mode when persistence can consume it.
        g_tickIdle++;
        if (g_tickIdle == 1u)
            Log("LSS_UI TICK n=%u persist=0 (the tick is COUNTED and reads nothing: the write half "
                "is off, so no getter or settings commit is made)", g_ticks);
        return;
    }
#ifdef LSS_UI_MUTATION_TICK_NO_FORM_GATE
    // This mutation omits the null-form and vtable gates to exercise refusal.
#else
    if (lobby.lobbyMode.PopulatedForm() == 0u) {
        g_tickSkipped++;
        Refuse(kGuardTickNoForm,
               "no form has carried a populate that returned al=1 in this process, so there is no "
               "control to read (the getter is NOT called: its failure direction is uninitialised)");
        return;
    }
    if (!ReadableRange(lobby.lobbyMode.PopulatedForm(), 4u) ||
        *(const unsigned*)lobby.lobbyMode.PopulatedForm() != FormVtableExpected()) {
        char d[240] = {};
        if (LSS_UI_PREPARE_LOG()) wsprintfA(d, "form=0x%08X no longer carries LastStandMatchMakingForm's vtable (expected "
                     "0x%08X): the object this process populated is gone, so nothing is read",
                  lobby.lobbyMode.PopulatedForm(), FormVtableExpected());
        g_tickSkipped++;
        Refuse(kGuardTickFormVtable, d);
        return;
    }
#endif
    // Read through the populated form with reentrancy guarded. Capture the written
    // selection before the call because a changed pick is adopted during readback.
    const unsigned getsBefore = g_gets;
    const int writtenBefore = lobby.lobbyMode.WrittenItem();
    lifecycle.inHandler = true;
#ifdef LSS_UI_MUTATION_TICK_NO_READ
    // This mutation omits readback to exercise the countdown-tick check.
#else
    ReadBackPick(lobby.lobbyMode.PopulatedForm(), lobby.turns);
#endif
    lifecycle.inHandler = false;
    g_tickReads++;
    const bool didRead = (g_gets != getsBefore);
    const int readShown = didRead ? (int)g_lastRead : -1;
    if (didRead) {
        if (g_lastRead == (unsigned)writtenBefore) g_tickUnchanged++;   // THE WRITE-ONLY-ON-CHANGE HALF
        else g_tickChanged++;                                           // its own PICK line carries it
    }
    if (g_ticks <= kTickLogFirst || (g_ticks % kTickHeartbeat) == 0u) {
        Log("LSS_UI TICK n=%u read=%d written_before=%d written_now=%d ticks=%u reads=%u changed=%u "
            "unchanged=%u skipped=%u gets=%u (the countdown tick is the SAME read-back path a "
            "visibility turn uses: same getter, same form gate, same store write - and a read equal "
            "to written_before writes NOTHING)", g_ticks, readShown, writtenBefore, lobby.lobbyMode.WrittenItem(), g_ticks,
            g_tickReads, g_tickChanged, g_tickUnchanged, g_tickSkipped, g_gets);
    }
}

}  // namespace lss::ui

extern "C" __declspec(dllexport) int __cdecl LssPollEditableSessionV1(void) {
    const auto& lobby = lss::ui::NativeLobbyPreviewBindings();
#if defined(LSS_UNIFIED_RUNTIME)
    if (!lss::ui::NativeEditorInputEnabled()) return 0;
#endif
    const bool onUiThread = lobby.engineThread && GetCurrentThreadId() == lobby.engineThread &&
        !lobby.inHandler && !lobby.startInHandler;
    if (onUiThread) {
        (void)lss::ui::EnsureLssHeroEquipmentProbe();
#if !defined(LSS_LOCAL_PLAY_ONLY)
        lss::open_sync::TickOpenPartySync(lss::ui::NativeRuntimeVa(0x00400000u));
#endif
        lss::ui::PollPendingHostOpenSync();
        lss::ui::EnsureGuestOpenMatchProgressionPrepared();
        lss::ui::RefreshNativeCompanionInventorySession();
        lss::ui::RefreshNativeHostInventorySession();
        lss::ui::RefreshLssHostHeroEditor();
        lss::ui::RefreshLssCompanionHeroEditor();
    }
    LssSessionStateV1 currentSession = {};
    if (lss::ui::ReadSessionSnapshot(&currentSession) && currentSession.phase != LSS_SESSION_EDITABLE) return 1;
    if (lobby.session.Current().phase != LSS_SESSION_EDITABLE) return 1;
    if (!onUiThread) return 0;
    if (!lobby.lobbyMode.PopulatedForm() || lobby.lobbyMode.PopulateAl() != 1 ||
        !lss::ui::ReadableRange(lobby.lobbyMode.PopulatedForm(), 4u) ||
        *(const unsigned*)lobby.lobbyMode.PopulatedForm() != lss::ui::FormVtableExpected()) {
        return 0;
    }
    (void)lss::ui::SyncLssHeroRosterFromNative(lobby.session.Current().generation);
    lss::ui::RefreshFreshCustomDefaultIdentityValue();
    lss::ui::RefreshEditableSession();
    return 1;
}
