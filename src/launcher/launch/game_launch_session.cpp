#include "game_launch_session.h"
#include "game_window_placement.h"
#include "steam_game_discovery.h"

#include "../../bootstrap/injector/runtime_bootstrap.h"
#include "../../bootstrap/verification/runtime_image.h"
#include "runtime_build_identity.h"
#include "../../bootstrap/verification/supported_game.h"

#include <string>

namespace lss_launcher {
namespace {

const DWORD kPathCapacity = 520u;

bool Slash(wchar_t ch) { return ch == L'\\' || ch == L'/'; }

bool AbsolutePath(const wchar_t* path) {
    if (!path || !*path) return false;
    if (((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) &&
        path[1] == L':' && Slash(path[2])) return true;
    if (!Slash(path[0]) || !Slash(path[1]) || !path[2] || path[2] == L'?' || path[2] == L'.')
        return false;
    const wchar_t* p = path + 2;
    while (*p && !Slash(*p)) ++p;
    if (!*p || !p[1] || Slash(p[1])) return false;
    return true;
}

bool NormalPath(const wchar_t* input, std::wstring* result) {
    wchar_t full[kPathCapacity] = {};
    if (!result || !AbsolutePath(input) ||
        !lss_bootstrap::FullPath(input, full, kPathCapacity)) return false;
    *result = full;
    return true;
}

bool Join(const std::wstring& root, const wchar_t* leaf, std::wstring* result) {
    if (!result || root.empty() || !leaf || !*leaf) return false;
    std::wstring joined = root;
    if (!Slash(joined[joined.size() - 1u])) joined += L'\\';
    joined += leaf;
    return NormalPath(joined.c_str(), result);
}

} // namespace

GameLaunchResult LaunchGameSession(const GameLaunchRequest& request) {
    GameLaunchResult result = { GameLaunchState::InvalidRequest, 0, false };
    if (!request.runtime.sha256 || !request.runtime.size ||
        request.game_wait_seconds < 5u || request.game_wait_seconds > 3600u) return result;
    if (lss::bootstrap::kRuntimeIdentityComplete != 1u ||
        request.runtime.size != lss::bootstrap::kRuntimeImageSize ||
        lstrcmpA(request.runtime.sha256, lss::bootstrap::kRuntimeImageSha256)) {
        result.state = GameLaunchState::InvalidPackage;
        return result;
    }

    std::wstring steam, root, game, runtime;
    if (!NormalPath(request.steam_exe, &steam) || !NormalPath(request.game_root, &root) ||
        !Join(root, L"DOW2.exe", &game) || !Join(root, L"LSS\\LSS.dll", &runtime)) return result;
    if (!ValidateSteamExecutable(steam.c_str(), &steam)) {
        result.state = GameLaunchState::SteamUnavailable;
        return result;
    }

    lss_bootstrap::VerifiedImage game_image, runtime_image;
    if (!game_image.Open(game.c_str(), LSS_SUPPORTED_GAME_SHA256, 0, false)) {
        result.state = GameLaunchState::UnsupportedGame;
        return result;
    }
    if (!runtime_image.Open(runtime.c_str(), request.runtime.sha256, request.runtime.size, true)) {
        result.state = GameLaunchState::InvalidPackage;
        return result;
    }
    switch (CheckSteamGameIdle(&result.system_error)) {
    case SteamGameState::Unavailable:
        result.state = GameLaunchState::StationUnavailable;
        return result;
    case SteamGameState::GameRunning:
        result.state = GameLaunchState::GameAlreadyRunning;
        return result;
    case SteamGameState::SteamBusy:
        result.state = GameLaunchState::SteamAppBusy;
        return result;
    case SteamGameState::Idle:
        break;
    }
    if (!game_image.MatchesPath(game.c_str()) || !runtime_image.MatchesPath(runtime.c_str())) {
        result.state = GameLaunchState::InvalidPackage;
        return result;
    }
    LaunchMediaOptions lss_media = request.media;
    // LSS delivers lobby join IDs strictly over local IPC after Ready so online_compatibility_identity
    // ("DOW2") is active before JoinParty runs; never forward +connect_lobby on the LSS command line.
    lss_media.connect_lobby_id = 0u;
    if (!StartSteamGame(steam, kLssLaunchProfile, lss_media, &result.system_error)) {
        result.state = GameLaunchState::SteamStartFailed;
        return result;
    }
    result.steam_command_started = true;

    DWORD game_pid = 0u;
    if (lss_media.background) {
        (void)ApplyEarlyBackgroundFocusGuardForGame(game.c_str(), request.game_wait_seconds, &game_pid);
    }

    const lss_bootstrap::BootstrapResult bootstrap =
        lss_bootstrap::RunVerifiedRuntime(game.c_str(), runtime.c_str(), request.game_wait_seconds);
    result.state = bootstrap == lss_bootstrap::BootstrapResult::Ready ? GameLaunchState::Ready :
                   bootstrap == lss_bootstrap::BootstrapResult::Unconfirmed ?
                       GameLaunchState::BootstrapUnconfirmed : GameLaunchState::BootstrapFailed;
    if (bootstrap == lss_bootstrap::BootstrapResult::Ready) {
        if (game_pid == 0u) {
            (void)WaitForGameProcess(game.c_str(), 10u, &game_pid);
        }
        result.game_pid = game_pid;
        if (lss_media.background && game_pid != 0u) {
            (void)MoveGameWindowToDisplay(game_pid, 30u, lss_media.target_display, true);
        } else if (!lss_media.background && lss_media.target_display != 0u && game_pid != 0u) {
            (void)MoveGameWindowToDisplay(game_pid, 30u, lss_media.target_display, false);
        }
    }
    return result;
}

} // namespace lss_launcher
