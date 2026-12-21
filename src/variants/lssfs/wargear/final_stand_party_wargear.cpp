#include "final_stand_party_wargear.h"

#include "final_stand_version.generated.h"
#include "final_stand_gear_presentation.h"
#include "../hero_selection/companion/final_stand_companion_hero_editor.h"
#include "../hero_selection/host/final_stand_host_level_editor.h"
#include "../runtime/final_stand_host.h"
#include "../runtime/final_stand_profile.h"
#include "../runtime/final_stand_texture_mip_guard.h"
#include "../lobby/final_stand_local_lobby.h"
#include "../lobby/final_stand_local_lobby_view.h"
#include "../lobby/start/final_stand_local_start.h"
#include "../match/host/final_stand_open_admission.h"
#include "../hero_selection/roster/final_stand_roster.h"
#include "../../../adapters/dow2/network/lobby_invite_ipc_server.h"
#include "../../../adapters/dow2/network/online_compatibility_identity.h"
#include "../../../adapters/dow2/network/open_party_sync.h"
#include "../../../adapters/dow2/runtime/services/background_focus_guard.h"
#include "../../../adapters/dow2/runtime/services/hud_scale_guard.h"
#include "../../../adapters/dow2/ui/controls/native_message_box.h"
#include "../../../adapters/dow2/ui/lobby/party/native_lobby_wargear_hover.h"
#include "../../../adapters/dow2/runtime/game_image/component_contract.h"
#include "../../../adapters/dow2/runtime/game_image/native_memory_guard.h"
#include "../../../adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"
#include "../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include <array>
#include <cstring>
#include <cwchar>

namespace lss::final_stand {
namespace {

using MovieValue = dow2::NativeLastStandMovieValue;

constexpr unsigned kFirstPartyWargearOffset = 0x68u;
constexpr unsigned kIconPathCapacity = 256u;
constexpr char kMovieImagePrefix[] = "img://";
constexpr unsigned kMovieImagePrefixLength = sizeof(kMovieImagePrefix) - 1u;
constexpr UINT kRefreshIntervalMs = 200u;
constexpr UINT kEditorRefreshIntervalMs = 33u;
volatile LONG g_editorActive = 0L;
UINT g_refreshMessage = 0u;
constexpr wchar_t kGameTitle[] = L"Dawn of War II";
constexpr wchar_t kRefreshMessage[] = L"LSSFS.RefreshHostWargearPresentation";

using HostGear = unsigned[dow2::kNativeLastStandGearCells];
using HostGearUrls = std::array<char[kPartyGearIconCapacity], dow2::kNativeLastStandGearCells>;
static_assert(kPartyGearIconCapacity == kMovieImagePrefixLength + kIconPathCapacity);

bool PrefixWargearIconUrl(char* url) {
    const char* path = url + kMovieImagePrefixLength;
    if (_strnicmp(path, "DATA:UI/", 8u) && _strnicmp(path, "DATA:UI\\", 8u)) return false;
    std::memcpy(url, kMovieImagePrefix, kMovieImagePrefixLength);
    return true;
}

struct HostPresentation {
    unsigned party;
    dow2::NativeLastStandHostLoadout equipment;
};
HostPresentation shown = {};

void PresentHostWargear(unsigned image, unsigned party, const dow2::NativeLastStandHostLoadout& host,
                        HostGear& displayed) {
    std::array<unsigned, dow2::kNativeLastStandGearCells> additions = {};
    bool needsPresentation = shown.party != party || !(shown.equipment == host);
    for (unsigned cell = 0u; cell < dow2::kNativeLastStandGearCells; ++cell) {
        const unsigned item = host.gear[cell].nativeItem;
        if (displayed[cell] && displayed[cell] != item) return;
        if (displayed[cell] || !item) continue;
        additions[cell] = item;
        needsPresentation = true;
    }
    if (!needsPresentation) return;

    MovieValue arguments[dow2::kNativeLastStandGearCells] = {};
    HostGearUrls urls = {};
    for (unsigned cell = 0u; cell < dow2::kNativeLastStandGearCells; ++cell) {
        arguments[cell] = MovieValue::Text(urls[cell]);
        const unsigned item = host.gear[cell].nativeItem;
        if (!item) continue;

        char* path = &urls[cell][kMovieImagePrefixLength];
        if (!dow2::ReadNativeLastStandWargearIcon(image, item, path, kIconPathCapacity) ||
            !PrefixWargearIconUrl(urls[cell])) return;
    }

    if (!dow2::InvokeNativeLastStandPartyMovie(image, party, "Receive_LssFsShowHostWargear",
                                              arguments, ARRAYSIZE(arguments))) return;
    shown = {party, host};

    // The party's tooltip handler reads the same presentation cells as the icons.
    for (unsigned cell = 0u; cell < dow2::kNativeLastStandGearCells; ++cell) {
        if (additions[cell] && !displayed[cell]) displayed[cell] = additions[cell];
    }
}

void RefreshHostWargear() {
    const auto image = reinterpret_cast<unsigned>(GetModuleHandleW(nullptr));
    const unsigned party = dow2::ReadCurrentNativeLastStandPartyForm(image);
    if (!party) {
        shown = {};
        return;
    }
    const unsigned cells = party + kFirstPartyWargearOffset;
    dow2::NativeLastStandHostLoadout host;
    if (party <= UINT_MAX - kFirstPartyWargearOffset - sizeof(HostGear) &&
        dow2::native_memory::PageWritable(cells, sizeof(HostGear)) &&
        dow2::ReadNativeLastStandHostLoadout(image, &host)) {
        PresentHostWargear(image, party, host, *reinterpret_cast<HostGear*>(cells));
    }
}

struct GameWindow { HWND handle; DWORD thread; };

BOOL CALLBACK FindGameWindow(HWND window, LPARAM data) {
    DWORD process = 0u;
    const DWORD thread = GetWindowThreadProcessId(window, &process);
    if (!thread || process != GetCurrentProcessId() || !IsWindowVisible(window) || GetWindow(window, GW_OWNER))
        return TRUE;
    wchar_t title[64];
    if (!GetWindowTextW(window, title, ARRAYSIZE(title)) || std::wcscmp(title, kGameTitle)) return TRUE;
    *reinterpret_cast<GameWindow*>(data) = {window, thread};
    return FALSE;
}

lss_network::LobbyJoinIpcStatus CanJoinFsInviteNow(void* context) {
    const unsigned image = static_cast<unsigned>(reinterpret_cast<uintptr_t>(context));
    if (!image) {
        return lss_network::LobbyJoinIpcStatus::kNotReady;
    }
    bool inMatch = false;
    if (!lss_network::ReadNativeDow2InMatchFlag(image, &inMatch)) {
        return lss_network::LobbyJoinIpcStatus::kNotReady;
    }
    if (inMatch) {
        return lss_network::LobbyJoinIpcStatus::kInMatch;
    }
    if (HostLevelEditorActive() || LocalCompanionHeroEditorActive()) {
        return lss_network::LobbyJoinIpcStatus::kEditorActive;
    }
    if (!network::IsOnlineCompatibilityIdentityActive()) {
        return lss_network::LobbyJoinIpcStatus::kNotReady;
    }
    return lss_network::LobbyJoinIpcStatus::kOkJoining;
}

bool ExecuteFsNativeInviteJoin(void* context, uint32_t platformLobbyId) {
    const unsigned image = static_cast<unsigned>(reinterpret_cast<uintptr_t>(context));
    if (!image || !network::IsOnlineCompatibilityIdentityActive()) {
        return false;
    }
    // Synchronize the Relic compatibility record ("finalstand") before dispatching native
    // join. ExecuteNativeDow2PlatformLobbyJoin checks IsRelicOnlineAccountReady(image) first
    // and returns false (mapped to kNotReady by PollLobbyInviteIpcServer) until Relic login finishes.
    lvoi::NotifySessionChanged();
    if (!network::IsOnlineCompatibilityIdentityActive()) {
        return false;
    }
    return lss_network::ExecuteNativeDow2PlatformLobbyJoin(image, platformLobbyId);
}

bool ConsumeFsStaleInviteError(void*, int* outErrorCode) {
    return lss_network::ConsumePendingStaleInviteError(outErrorCode);
}

bool IsFsInMatchForStalePopup(void* context) {
    const unsigned image = static_cast<unsigned>(reinterpret_cast<uintptr_t>(context));
    bool inMatch = false;
    return lss_network::ReadNativeDow2InMatchFlag(image, &inMatch) && inMatch;
}

bool IsFsEditorActiveForStalePopup(void*) {
    return HostLevelEditorActive() || LocalCompanionHeroEditorActive();
}

bool ShowFsStaleInvitePopup(void* context, int) {
    const unsigned image = static_cast<unsigned>(reinterpret_cast<uintptr_t>(context));
    EnsureFinalStandInviteLinkText(image);
    return dow2::ShowNativeOkMessageBox(
        image, FinalStandStaleLobbyTitle(), FinalStandStaleLobbyBody());
}

void PollFsInviteIpcAndStalePopupOnUiThread(unsigned image) {
    if (!image) return;
    void* const ctx = reinterpret_cast<void*>(static_cast<uintptr_t>(image));
    const lss_network::LobbyInviteJoinCallbacks joinCallbacks = {
        ctx, &CanJoinFsInviteNow, &ExecuteFsNativeInviteJoin
    };
    (void)lss_network::PollLobbyInviteIpcServer(joinCallbacks);

    const dow2::StaleInvitePopupPorts popupPorts = {
        ctx,
        &ConsumeFsStaleInviteError,
        &IsFsInMatchForStalePopup,
        &IsFsEditorActiveForStalePopup,
        &ShowFsStaleInvitePopup
    };
    (void)dow2::PollStaleInvitePopup(popupPorts);
}

LRESULT CALLBACK RefreshOnGameThread(int code, WPARAM sender, LPARAM data) {
    if (code == HC_ACTION && data) {
        const auto& message = *reinterpret_cast<const CWPSTRUCT*>(data);
        if (message.wParam == reinterpret_cast<WPARAM>(&RefreshHostWargear) &&
            g_refreshMessage != 0u && message.message == g_refreshMessage) {
            const unsigned image = reinterpret_cast<unsigned>(GetModuleHandleW(nullptr));
            PollFsInviteIpcAndStalePopupOnUiThread(image);
            const ULONGLONG now = GetTickCount64();
            static ULONGLONG lastSlowRefreshTick = 0u;
            const bool runSlow = InterlockedCompareExchange(&g_editorActive, 0L, 0L) == 0L ||
                (now - lastSlowRefreshTick >= kRefreshIntervalMs);
            if (runSlow) {
                lastSlowRefreshTick = now;
                dow2::NativeLastStandPartySnapshot party = {};
                const bool isGuest = image && dow2::ReadNativeLastStandPartySnapshot(image, &party) &&
                    party.serviceValid && party.hasParty && !party.localIsHost;
                if (!isGuest) RefreshHostWargear();
                if (image) lss::open_sync::TickOpenPartySync(image);
            }
            RefreshLocalLobby();
            InterlockedExchange(&g_editorActive,
                                (HostLevelEditorActive() || LocalCompanionHeroEditorActive()) ? 1L : 0L);
            if (runSlow) lvoi::NotifySessionChanged();
        }
    }
    return CallNextHookEx(nullptr, code, sender, data);
}

DWORD WINAPI BindHostWargear(void*) {
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(&BindHostWargear), &module)) return 0u;
    GameWindow window = {};
    const ULONGLONG deadline = GetTickCount64() + 45000u;
    do {
        EnumWindows(&FindGameWindow, reinterpret_cast<LPARAM>(&window));
        if (window.handle && GetModuleHandleW(L"LastStandPatch.dll")) break;
        Sleep(100u);
    } while (GetTickCount64() < deadline);
    if (!window.handle || !FinalStandHostActive()) return 0u;

    char descriptorVersion[16] = {};
    wchar_t executable[MAX_PATH] = {};
    const DWORD executableLength = GetModuleFileNameW(nullptr, executable, ARRAYSIZE(executable));
    const bool hasVersion = executableLength > 0u && executableLength < ARRAYSIZE(executable) &&
        ReadFinalStandDescriptorVersion(executable, descriptorVersion);
    runtime::RuntimeContext compatContext = {};
    compatContext.runtime_module = RuntimeModule();
    const auto compatPolicy = network::DefaultOnlineCompatibilityPolicy(
        version::kProductLssFs, hasVersion ? descriptorVersion : LSS_PINNED_FINAL_STAND_VERSION);
    runtime::StartOnlineCompatibilityIdentity(compatContext, compatPolicy);
    const unsigned image = reinterpret_cast<unsigned>(GetModuleHandleW(nullptr));
    InstallFinalStandOpenAdmission(image);
    (void)InstallFinalStandTextureMipGuard();
    (void)dow2::InstallHudScaleGuard(image);
    (void)dow2::InstallBackgroundFocusGuard();
    (void)dow2::InstallNativeLobbyWargearHoverHook(image, &ResolveLocalLobbyWargearHover);
    (void)lss_network::StartLobbyInviteIpcServer(
        lss_network::InviteModTarget::kLssFs, static_cast<uint32_t>(GetCurrentProcessId()));
    (void)lss_network::InstallStaleInviteErrorHook(image);

    const UINT message = RegisterWindowMessageW(kRefreshMessage);
    g_refreshMessage = message;
    if (!message) {
        lss_network::StopLobbyInviteIpcServer();
        (void)lss_network::RemoveStaleInviteErrorHook();
        dow2::RestoreHudScaleGuard();
        dow2::RestoreBackgroundFocusGuard();
        dow2::RestoreNativeLobbyWargearHoverHook();
        DisarmFinalStandOpenAdmission(image, true);
        lss::open_sync::RestoreOpenPartySyncHook();
        runtime::StopOnlineCompatibilityIdentity();
        return 0u;
    }
    const HHOOK hook = SetWindowsHookExW(WH_CALLWNDPROC, &RefreshOnGameThread, nullptr, window.thread);
    if (!hook) {
        lss_network::StopLobbyInviteIpcServer();
        (void)lss_network::RemoveStaleInviteErrorHook();
        dow2::RestoreHudScaleGuard();
        dow2::RestoreBackgroundFocusGuard();
        dow2::RestoreNativeLobbyWargearHoverHook();
        DisarmFinalStandOpenAdmission(image, true);
        lss::open_sync::RestoreOpenPartySyncHook();
        runtime::StopOnlineCompatibilityIdentity();
        return 0u;
    }
    DWORD process = 0u;
    while (GetWindowThreadProcessId(window.handle, &process) == window.thread && process == GetCurrentProcessId()) {
        DWORD_PTR ignored = 0u;
        SendMessageTimeoutW(window.handle, message, reinterpret_cast<WPARAM>(&RefreshHostWargear), 0u,
                            SMTO_BLOCK | SMTO_ABORTIFHUNG, 200u, &ignored);
        const UINT intervalMs = InterlockedCompareExchange(&g_editorActive, 0L, 0L) != 0L
            ? kEditorRefreshIntervalMs : kRefreshIntervalMs;
        Sleep(intervalMs);
    }
    UnhookWindowsHookEx(hook);
    lss_network::StopLobbyInviteIpcServer();
    (void)lss_network::RemoveStaleInviteErrorHook();
    dow2::RestoreHudScaleGuard();
    dow2::RestoreBackgroundFocusGuard();
    dow2::RestoreNativeLobbyWargearHoverHook();
    DisarmFinalStandOpenAdmission(image, true);
    lss::open_sync::RestoreOpenPartySyncHook();
    runtime::StopOnlineCompatibilityIdentity();
    return 0u;
}

} // namespace

void StartHostWargearPresentation() {
    if (HANDLE worker = CreateThread(nullptr, 0u, &BindHostWargear, nullptr, 0u, nullptr)) CloseHandle(worker);
}

bool ReadPartyGearIcon(unsigned hero, const char* blueprint, char (&uri)[kPartyGearIconCapacity]) {
    uri[0] = '\0';
    if (!*blueprint) return true;
    const auto* item = FindAuthoredHeroWargear(hero, blueprint);
    const auto* display = item ? FindFinalStandGearPresentation(item->blueprintIndex) : nullptr;
    if (!display || !display->iconPath) return false;
    const size_t length = std::strlen(display->iconPath);
    if (!length) return true;
    if (length >= kIconPathCapacity) return false;
    std::memcpy(uri + kMovieImagePrefixLength, display->iconPath, length + 1u);
    return PrefixWargearIconUrl(uri);
}

bool ShowLocalHostWargear(unsigned image, unsigned party, const LocalHostMissionLoadout* loadout,
                         unsigned owner, unsigned replacedCells) {
    MovieValue arguments[3u + dow2::kNativeLastStandGearCells] = {
        MovieValue::Boolean(loadout != nullptr), MovieValue::Number(owner), MovieValue::Number(replacedCells)
    };
    HostGearUrls urls = {};
    const int hero = loadout ? FindAuthoredHero(loadout->squad) : -1;
    if (loadout && hero < 0) return false;
    for (unsigned cell = 0u; cell < dow2::kNativeLastStandGearCells; ++cell) {
        arguments[cell + 3u] = MovieValue::Text(urls[cell]);
        if (loadout && !ReadPartyGearIcon(static_cast<unsigned>(hero), loadout->equipped[cell], urls[cell]))
            return false;
    }
    return dow2::InvokeNativeLastStandPartyMovie(image, party, "Receive_LssFsShowLocalHostWargear",
                                                arguments, ARRAYSIZE(arguments));
}

} // namespace lss::final_stand
