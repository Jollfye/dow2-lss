#include "final_stand_play.h"

#include "final_stand_version.generated.h"
#include "game_window_placement.h"
#include "steam_game_discovery.h"
#include "../../bootstrap/verification/runtime_image.h"
#include "../../variants/lssfs/match/host/final_stand_native_map_stage.h"
#include "../../variants/lssfs/runtime/final_stand_profile.h"

namespace lss_launcher {

namespace fs = lss::final_stand;

namespace {

bool RecoveryPendingOrUnavailable(const std::wstring& folder) {
    static const wchar_t* const names[] = {
        L"LSSFS\\.lssfs-tx\\journal", L"LSSFS\\.lssfs-tx\\committed",
        L"LSSFS-Install-State\\journal", L"LSSFS-Install-State\\committed",
    };
    for (const wchar_t* name : names) {
        const std::wstring path = folder + name;
        if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return true;
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) return true;
    }
    return false;
}

} // namespace

const ModLaunchProfile kFinalStandLaunchProfile{L"LssFsLauncher.exe", fs::kModuleName, true};

FinalStandPlayResult PlayFinalStand(const PlayerInstallation& installation,
                                   const LaunchMediaOptions& media,
                                   const RuntimeImageIdentity& runtime_identity,
                                   const std::atomic<bool>* cancel) {
    if (IsLaunchWaitCancelled(cancel)) {
        return {GameLaunchState::InvalidRequest,
                L"Launch cancelled.",
                ERROR_SUCCESS, false, 0u};
    }
    std::wstring folder = installation.game_root;
    if (folder.empty()) {
        return {GameLaunchState::InvalidRequest,
                L"Choose the supported Final Stand " LSS_PINNED_FINAL_STAND_VERSION_W L" installation.",
                ERROR_SUCCESS, false, 0u};
    }
    if (folder.back() != L'\\') folder += L'\\';
    if (RecoveryPendingOrUnavailable(folder)) {
        return {GameLaunchState::InvalidRequest,
                L"Reinstall or repair LSSFS before starting the game.",
                ERROR_SUCCESS, false, 0u};
    }
    const std::wstring game = folder + L"DOW2.exe";
    if (!fs::IsSupportedFinalStandBuild(game.c_str())) {
        return {GameLaunchState::UnsupportedGame,
                L"LSSFS requires the supported Final Stand " LSS_PINNED_FINAL_STAND_VERSION_W L" installation.",
                ERROR_SUCCESS, false, 0u};
    }
    if (fs::CheckFinalStandMount(game.c_str()) != fs::HostStatus::FinalStandHostObserved) {
        return {GameLaunchState::InvalidPackage,
                L"The LSSFS files are missing or do not match this Final Stand installation.",
                ERROR_SUCCESS, false, 0u};
    }

    const std::wstring runtime_path = folder + fs::kRuntimePath;
    lss_bootstrap::VerifiedImage runtime;
    if (!runtime_identity.size ||
        !runtime.Open(runtime_path.c_str(), runtime_identity.sha256, runtime_identity.size, true)) {
        return {GameLaunchState::InvalidPackage,
                L"Use the LSSFS runtime supplied with this LssFsLauncher.",
                ERROR_SUCCESS, false, 0u};
    }

    std::wstring steam;
    if (!ValidateSteamExecutable(installation.steam_exe.c_str(), &steam)) {
        return {GameLaunchState::SteamUnavailable,
                L"Could not locate Steam to start LSSFS.",
                ERROR_SUCCESS, false, 0u};
    }

    DWORD error = ERROR_SUCCESS;
    switch (CheckSteamGameIdle(&error)) {
    case SteamGameState::GameRunning:
        return {GameLaunchState::GameAlreadyRunning,
                L"Close Dawn of War II: Retribution before starting LSSFS.",
                error, false, 0u};
    case SteamGameState::SteamBusy:
        return {GameLaunchState::SteamAppBusy,
                L"Steam still reports the game as running. Close the current session and try again.",
                error, false, 0u};
    case SteamGameState::Unavailable:
        return {GameLaunchState::StationUnavailable,
                L"Could not check whether the game is running.",
                error, false, 0u};
    case SteamGameState::Idle:
        break;
    }

    if (IsLaunchWaitCancelled(cancel)) {
        return {GameLaunchState::InvalidRequest,
                L"Launch cancelled.",
                ERROR_SUCCESS, false, 0u};
    }

    // Clear any leftover staged map files from a prior crash before DOW2.exe's
    // startup scenario scan runs so survive02.info remains stock until map selection.
    (void)fs::ClearStagedNativeFinalStandMapForGameRoot(folder.c_str());

    LaunchMediaOptions fs_media = media;
    // LSSFS delivers lobby join IDs strictly over local IPC after online compatibility
    // identity ("finalstand") and Relic Online login are active; never forward +connect_lobby.
    fs_media.connect_lobby_id = 0u;
    if (!StartSteamGame(steam, kFinalStandLaunchProfile, fs_media, &error)) {
        return {GameLaunchState::SteamStartFailed,
                L"Could not start the game through Steam.",
                error, false, 0u};
    }

    DWORD game_pid = 0u;
    bool have_game = false;
    if (fs_media.background) {
        have_game = ApplyEarlyBackgroundFocusGuardForGame(
                        game.c_str(), kFinalStandGameWaitSeconds, &game_pid, cancel) &&
            game_pid != 0u;
        if (!have_game && !IsLaunchWaitCancelled(cancel) &&
            game_pid != 0u && IsProcessAlive(game_pid)) {
            game_pid = 0u;
            have_game = WaitForGameProcess(game.c_str(), 10u, &game_pid, cancel) && game_pid != 0u;
        }
        if (have_game && !IsLaunchWaitCancelled(cancel)) {
            (void)MoveGameWindowToDisplay(game_pid, 30u, fs_media.target_display, true, cancel);
        }
    } else {
        have_game = WaitForGameProcess(game.c_str(), kFinalStandGameWaitSeconds, &game_pid, cancel) &&
            game_pid != 0u;
        if (have_game && !IsLaunchWaitCancelled(cancel) && fs_media.target_display != 0u) {
            (void)MoveGameWindowToDisplay(game_pid, 30u, fs_media.target_display, false, cancel);
        }
    }

    if (IsLaunchWaitCancelled(cancel)) {
        return {GameLaunchState::BootstrapUnconfirmed,
                L"Launch cancelled.",
                ERROR_SUCCESS, true, 0u};
    }
    if (!have_game || game_pid == 0u) {
        return {GameLaunchState::BootstrapUnconfirmed,
                L"Dawn of War II did not start in time. Please try again.",
                ERROR_SUCCESS, true, 0u};
    }
    if (!IsProcessAlive(game_pid)) {
        return {GameLaunchState::BootstrapFailed,
                L"Dawn of War II exited before startup completed.",
                ERROR_SUCCESS, true, 0u};
    }
    return {GameLaunchState::Ready, nullptr, ERROR_SUCCESS, true, game_pid};
}

} // namespace lss_launcher
