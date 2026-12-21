#include "lss_lobby_pump.h"

#include "../../../../adapters/dow2/runtime/game_image/native_memory_guard.h"
#include "../../../../adapters/dow2/ui/controls/level_control_bridge.h"
#include "../../../../adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"
#include "../../hero_selection/companion/lss_companion_hero_editor.h"
#include "../../hero_selection/host/lss_host_hero_editor.h"
#include "../../runtime/hooks/native_last_stand_tick.h"
#include "../../runtime/game_image/native_runtime_access.h"
#include "../../wargear/sessions/native_companion_inventory_session.h"
#include "../../wargear/sessions/native_host_inventory_session.h"
#include "../lifecycle/native_lobby_lifecycle.h"
#include "../start/native_local_match_map.h"
#include "../start/native_local_start.h"
#include "lss_lobby_callbacks.h"
#include "native_lobby_localization.h"
#if !defined(LSS_LOCAL_PLAY_ONLY)
#include "../../../../adapters/dow2/network/lobby_invite_ipc_server.h"
#include "../../../../adapters/dow2/network/online_compatibility_identity.h"
#include "../../../../adapters/dow2/ui/controls/native_message_box.h"
#endif
#include <windows.h>
#include <wchar.h>

namespace lss::ui {
namespace {

constexpr unsigned kFormVisibilityOffset = 0x1Cu;
constexpr unsigned kPumpIntervalMs = 200u;
constexpr unsigned kPumpFastIntervalMs = 33u;

volatile LONG g_pumpRunning = 0;
volatile LONG g_fastPump = 0;
unsigned g_pumpImageBase = 0u;
UINT g_pumpMessage = 0u;
HHOOK g_pumpHook = nullptr;
HWND g_pumpWindow = nullptr;
DWORD g_pumpThreadId = 0u;
HANDLE g_pumpStopEvent = nullptr;
HANDLE g_pumpWorkerThread = nullptr;
HMODULE g_runtimePin = nullptr;

bool g_lobbyWasVisible = false;
unsigned g_lastLobbyForm = 0u;
lss::dow2::NativeLastStandLobbyMovie g_lastLobbyMovie = {};

struct WindowSearch {
    DWORD pid;
    HWND hwnd;
};

BOOL CALLBACK FindGameWindowProc(HWND hwnd, LPARAM lParam) {
    auto* search = reinterpret_cast<WindowSearch*>(lParam);
    DWORD pid = 0u;
    if (!GetWindowThreadProcessId(hwnd, &pid) || pid != search->pid) return TRUE;
    if (GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
    wchar_t title[128] = {};
    if (GetWindowTextW(hwnd, title, sizeof(title) / sizeof(title[0])) <= 0) return TRUE;
    if (wcsstr(title, L"Dawn of War II") != nullptr) {
        search->hwnd = hwnd;
        return FALSE;
    }
    return TRUE;
}

HWND FindGameWindow() {
    WindowSearch search = {GetCurrentProcessId(), nullptr};
    EnumWindows(&FindGameWindowProc, reinterpret_cast<LPARAM>(&search));
    return search.hwnd;
}

void ResetLobbyControlTracking() {
    g_lobbyModeSelection.ResetPopulatedForm();
    g_lobbyModeSelection.ResetPopulationAls();
    g_lobbyModeSelection.ResetWrittenItem();
    g_companionSlotControls.ResetPopulatedForms();
    g_companionSlotControls.ResetPopulateAls();
    ResetLevelControlObservations();
}

#if !defined(LSS_LOCAL_PLAY_ONLY)
bool LssModalEditorActive() {
    return LssHostHeroEditorActive() || LssCompanionHeroEditorActive() ||
           NativeHostInventorySessionActive() || NativeCompanionInventorySessionActive();
}

lss_network::LobbyJoinIpcStatus CanJoinLssInviteNow(void* context) {
    const unsigned imageBase = static_cast<unsigned>(reinterpret_cast<uintptr_t>(context));
    bool inMatch = false;
    if (!lss_network::ReadNativeDow2InMatchFlag(imageBase, &inMatch)) {
        return lss_network::LobbyJoinIpcStatus::kNotReady;
    }
    if (inMatch) {
        return lss_network::LobbyJoinIpcStatus::kInMatch;
    }
    if (LssModalEditorActive()) {
        return lss_network::LobbyJoinIpcStatus::kEditorActive;
    }
    if (!lss::network::IsOnlineCompatibilityIdentityActive()) {
        return lss_network::LobbyJoinIpcStatus::kNotReady;
    }
    return lss_network::LobbyJoinIpcStatus::kOkJoining;
}

bool ExecuteLssNativeInviteJoin(void* context, uint32_t platformLobbyId) {
    const unsigned imageBase = static_cast<unsigned>(reinterpret_cast<uintptr_t>(context));
    return lss_network::ExecuteNativeDow2PlatformLobbyJoin(imageBase, platformLobbyId);
}

bool ConsumeLssStaleInviteError(void*, int* outErrorCode) {
    return lss_network::ConsumePendingStaleInviteError(outErrorCode);
}

bool IsLssInMatchForStalePopup(void* context) {
    const unsigned imageBase = static_cast<unsigned>(reinterpret_cast<uintptr_t>(context));
    bool inMatch = false;
    return lss_network::ReadNativeDow2InMatchFlag(imageBase, &inMatch) && inMatch;
}

bool IsLssEditorActiveForStalePopup(void*) {
    return LssModalEditorActive();
}

bool ShowLssStaleInvitePopup(void* context, int) {
    const unsigned imageBase = static_cast<unsigned>(reinterpret_cast<uintptr_t>(context));
    EnsureLssInviteLinkLocalization(imageBase);
    return lss::dow2::ShowNativeOkMessageBox(
        imageBase, LssStaleLobbyTitle(), LssStaleLobbyBody());
}

void PollLssInviteIpcAndStalePopupOnUiThread(unsigned imageBase) {
    void* const ctx = reinterpret_cast<void*>(static_cast<uintptr_t>(imageBase));
    const lss_network::LobbyInviteJoinCallbacks joinCallbacks = {
        ctx, &CanJoinLssInviteNow, &ExecuteLssNativeInviteJoin
    };
    (void)lss_network::PollLobbyInviteIpcServer(joinCallbacks);

    const lss::dow2::StaleInvitePopupPorts popupPorts = {
        ctx,
        &ConsumeLssStaleInviteError,
        &IsLssInMatchForStalePopup,
        &IsLssEditorActiveForStalePopup,
        &ShowLssStaleInvitePopup
    };
    (void)lss::dow2::PollStaleInvitePopup(popupPorts);
}
#endif

void PumpLssLobbyUiOnGameThread() {
    const unsigned imageBase = g_pumpImageBase;
    if (!imageBase || g_testEngine || !NativeRuntimeImageVerified()) return;
    auto& lifecycle = NativeLobbyLifecycleBindings();
    if (!lifecycle.engineThread) lifecycle.engineThread = GetCurrentThreadId();
    if (lifecycle.inHandler) return;
#if !defined(LSS_LOCAL_PLAY_ONLY)
    PollLssInviteIpcAndStalePopupOnUiThread(imageBase);
#endif
    const auto updateCadence = []() {
        const bool fast = LssHostHeroEditorActive() || LssCompanionHeroEditorActive() ||
            NativeHostInventorySessionActive() || NativeCompanionInventorySessionActive() ||
            LocalMatchMapSetterPending();
        InterlockedExchange(&g_fastPump, fast ? 1L : 0L);
    };

    lss::dow2::NativeLastStandLobbyMovie currentLobby = {};
    if (!lss::dow2::ReadCurrentNativeLastStandLobbyMovie(imageBase, &currentLobby)) {
        if (g_lobbyWasVisible && g_lastLobbyForm) OnLobbyFormHidden(g_lastLobbyForm);
        if (g_lastLobbyForm) {
            ResetLssLobbyCallbackBindings();
            ResetLobbyControlTracking();
        }
        g_lobbyWasVisible = false;
        g_lastLobbyForm = 0u;
        g_lastLobbyMovie = {};
        (void)LssPollEditableSessionV1();
        SyncGuestOpenMatchArming(imageBase);
        updateCadence();
        return;
    }

    unsigned char vis = 0u;
    const bool isVisible = lss::dow2::native_memory::ReadU8(
        currentLobby.movie + kFormVisibilityOffset, &vis) && vis == 1u;

    if (g_lastLobbyMovie != currentLobby) {
        if (g_lobbyWasVisible && g_lastLobbyForm) OnLobbyFormHidden(g_lastLobbyForm);
        ResetLssLobbyCallbackBindings();
        ResetLobbyControlTracking();
        g_lobbyWasVisible = false;
        g_lastLobbyForm = reinterpret_cast<unsigned>(currentLobby.form);
        g_lastLobbyMovie = currentLobby;
    }

    SyncGuestOpenMatchArming(imageBase);
    SyncOpenSyncLocalLobbyProfile(imageBase, isVisible);

    if (!isVisible) {
        if (g_lobbyWasVisible) {
            OnLobbyFormHidden(g_lastLobbyForm);
            g_lobbyWasVisible = false;
        }
        SyncLssHiddenLobbyInvitePause(imageBase, g_lastLobbyForm);
        (void)LssPollEditableSessionV1();
        updateCadence();
        return;
    }

    if (g_lobbyWasVisible || g_lobbyModeSelection.PopulatedForm() == g_lastLobbyForm) {
        int liveModeSelection = -1;
        if (!lss::dow2::ReadNativeLastStandLobbyDropDownSelection(
                imageBase, currentLobby, 1u, &liveModeSelection) ||
            liveModeSelection < 0) {
            ResetLssLobbyCallbackBindings(currentLobby);
            ResetLobbyControlTracking();
            g_lobbyWasVisible = false;
        }
    }

    (void)BindLssLobbyCallbacks(imageBase, currentLobby);
    const unsigned partyForm = lss::dow2::ReadCurrentNativeLastStandPartyForm(imageBase);
    if (partyForm) (void)BindLssPartyCallbacks(imageBase, partyForm);

    const bool needsVisibleSetup = !g_lobbyWasVisible ||
        g_lobbyModeSelection.PopulatedForm() != g_lastLobbyForm ||
        g_lobbyModeSelection.PopulateAl() != 1 ||
        g_lobbyModeSelection.SelectAl() != 1;
    if (needsVisibleSetup) {
        SyncLssLobbyRouting(imageBase, currentLobby, partyForm);
        OnLobbyFormVisible(g_lastLobbyForm);
        if (g_lobbyModeSelection.PopulatedForm() == g_lastLobbyForm &&
            g_lobbyModeSelection.PopulateAl() == 1 &&
            g_lobbyModeSelection.SelectAl() == 1) {
            g_lobbyWasVisible = true;
        }
    }

    if (g_lobbyWasVisible) {
        TickLobbyUi(g_lastLobbyForm);
        (void)LssPollEditableSessionV1();
        SyncLssLobbyRouting(imageBase, currentLobby, partyForm);
    }
    updateCadence();
}

LRESULT CALLBACK LobbyPumpHookProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code >= 0 && lParam && InterlockedCompareExchange(&g_pumpRunning, 0, 0) != 0) {
        const auto* msg = reinterpret_cast<const CWPSTRUCT*>(lParam);
        if (msg->message == g_pumpMessage && msg->hwnd == g_pumpWindow) {
            PumpLssLobbyUiOnGameThread();
        }
    }
    return CallNextHookEx(g_pumpHook, code, wParam, lParam);
}

void DetachHook() {
    if (g_pumpHook) {
        UnhookWindowsHookEx(g_pumpHook);
        g_pumpHook = nullptr;
    }
    g_pumpWindow = nullptr;
    g_pumpThreadId = 0u;
}

DWORD WINAPI LobbyPumpWorkerThread(LPVOID) {
    while (InterlockedCompareExchange(&g_pumpRunning, 0, 0) != 0) {
        if (!g_pumpWindow || !IsWindow(g_pumpWindow) || !g_pumpHook) {
            DetachHook();
            HWND hwnd = FindGameWindow();
            if (hwnd && IsWindow(hwnd)) {
                const DWORD tid = GetWindowThreadProcessId(hwnd, nullptr);
                if (tid) {
                    HHOOK hook = SetWindowsHookExW(WH_CALLWNDPROC, &LobbyPumpHookProc, g_runtimePin, tid);
                    if (hook) {
                        g_pumpWindow = hwnd;
                        g_pumpThreadId = tid;
                        g_pumpHook = hook;
                    }
                }
            }
        }
        if (g_pumpHook && g_pumpWindow && IsWindow(g_pumpWindow)) {
            DWORD_PTR result = 0u;
            SendMessageTimeoutW(g_pumpWindow, g_pumpMessage, 0u, 0,
                                SMTO_ABORTIFHUNG | SMTO_NORMAL, 250u, &result);
        }
        const unsigned intervalMs = InterlockedCompareExchange(&g_fastPump, 0, 0) != 0
            ? kPumpFastIntervalMs : kPumpIntervalMs;
        if (WaitForSingleObject(g_pumpStopEvent, intervalMs) != WAIT_TIMEOUT) break;
    }
    DetachHook();
    return 0u;
}

} // namespace

bool StartLssLobbyPump(unsigned imageBase) {
    if (InterlockedCompareExchange(&g_pumpRunning, 0, 0) != 0) return true;
    if (g_testEngine) return true;
    if (!imageBase) return false;
    if (!g_runtimePin) {
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                reinterpret_cast<LPCWSTR>(&LobbyPumpHookProc), &g_runtimePin)) {
            return false;
        }
    }
    if (!g_pumpMessage) {
        g_pumpMessage = RegisterWindowMessageW(L"LSS_LobbyUiPumpV1");
        if (!g_pumpMessage) return false;
    }
    g_pumpStopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_pumpStopEvent) return false;

    g_pumpImageBase = imageBase;
    g_lobbyWasVisible = false;
    g_lastLobbyForm = 0u;
    g_lastLobbyMovie = {};
    InterlockedExchange(&g_pumpRunning, 1);
    g_pumpWorkerThread = CreateThread(nullptr, 0u, &LobbyPumpWorkerThread, nullptr, 0u, nullptr);
    if (!g_pumpWorkerThread) {
        InterlockedExchange(&g_pumpRunning, 0);
        CloseHandle(g_pumpStopEvent);
        g_pumpStopEvent = nullptr;
        return false;
    }
    return true;
}

void StopLssLobbyPump() {
    InterlockedExchange(&g_pumpRunning, 0);
    if (g_pumpStopEvent) SetEvent(g_pumpStopEvent);
    if (g_pumpWorkerThread) {
        WaitForSingleObject(g_pumpWorkerThread, 1000u);
        CloseHandle(g_pumpWorkerThread);
        g_pumpWorkerThread = nullptr;
    }
    if (g_pumpStopEvent) {
        CloseHandle(g_pumpStopEvent);
        g_pumpStopEvent = nullptr;
    }
    DetachHook();
    ResetLssLobbyCallbackBindings();
    g_lobbyWasVisible = false;
    g_lastLobbyForm = 0u;
    g_lastLobbyMovie = {};
}

} // namespace lss::ui
