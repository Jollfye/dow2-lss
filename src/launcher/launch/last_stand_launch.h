#ifndef LSS_LAST_STAND_LAUNCH_H
#define LSS_LAST_STAND_LAUNCH_H

#include <windows.h>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace lss_launcher {

struct ModLaunchProfile {
    const wchar_t* player_executable;
    const wchar_t* module_name;
    bool developer_mode;
};

constexpr ModLaunchProfile kLssLaunchProfile{L"LssLauncher.exe", L"LSS", false};

struct LaunchMediaOptions {
    bool skip_movies = false;
    bool disable_sound = false;
    bool windowed = false;
    bool background = false;
    unsigned target_display = 0u;
    std::wstring join_uri;
    uint32_t connect_lobby_id = 0u;
};

bool ParseLaunchMediaOptions(const wchar_t* command_line, LaunchMediaOptions* options);

enum class LauncherInstallReadiness : uint8_t {
    FolderInvalid = 0,
    NeedsInstall,
    NeedsUpdate,
    NeedsRepair,
    ReadyToPlay
};

enum class LauncherJoinPlanKind : uint8_t {
    RejectInvalidInput = 0,
    RejectWrongMod,
    QueuePendingInstall,
    QueuePendingUpdate,
    QueuePendingRepair,
    QueuePendingFolder,
    DispatchJoinNow
};

struct LauncherJoinPlan {
    LauncherJoinPlanKind kind{LauncherJoinPlanKind::RejectInvalidInput};
    uint32_t lobby_id{0u};
    bool retain_pending{false};
};

struct PendingJoinState {
    uint32_t lobby_id{0u};
    std::wstring display_code;

    bool has_pending() const { return lobby_id != 0u; }
    void clear() {
        lobby_id = 0u;
        display_code.clear();
    }
    void set(uint32_t id, std::wstring code) {
        lobby_id = id;
        display_code = std::move(code);
    }
};

inline LauncherJoinPlan PlanLauncherJoin(bool parse_ok,
                                         bool wrong_mod,
                                         uint32_t parsed_lobby_id,
                                         LauncherInstallReadiness readiness) {
    if (!parse_ok) {
        return {wrong_mod ? LauncherJoinPlanKind::RejectWrongMod : LauncherJoinPlanKind::RejectInvalidInput,
                0u, false};
    }
    if (parsed_lobby_id == 0u) {
        return {LauncherJoinPlanKind::RejectInvalidInput, 0u, false};
    }
    switch (readiness) {
    case LauncherInstallReadiness::ReadyToPlay:
        return {LauncherJoinPlanKind::DispatchJoinNow, parsed_lobby_id, false};
    case LauncherInstallReadiness::NeedsInstall:
        return {LauncherJoinPlanKind::QueuePendingInstall, parsed_lobby_id, true};
    case LauncherInstallReadiness::NeedsUpdate:
        return {LauncherJoinPlanKind::QueuePendingUpdate, parsed_lobby_id, true};
    case LauncherInstallReadiness::NeedsRepair:
        return {LauncherJoinPlanKind::QueuePendingRepair, parsed_lobby_id, true};
    case LauncherInstallReadiness::FolderInvalid:
    default:
        return {LauncherJoinPlanKind::QueuePendingFolder, parsed_lobby_id, true};
    }
}

inline bool ConsumePendingJoinAfterInstall(PendingJoinState* pending,
                                           bool install_succeeded,
                                           LauncherInstallReadiness post_install_readiness,
                                           uint32_t* out_auto_join_lobby_id) {
    if (out_auto_join_lobby_id) *out_auto_join_lobby_id = 0u;
    if (!pending || !pending->has_pending()) return false;
    if (install_succeeded && post_install_readiness == LauncherInstallReadiness::ReadyToPlay) {
        if (out_auto_join_lobby_id) *out_auto_join_lobby_id = pending->lobby_id;
        pending->clear();
        return true;
    }
    return false;
}

struct PlayerInstallation {
    std::wstring game_root;
    std::wstring steam_exe;
};

// The launcher may be in its installed mod folder or in an extracted package.
std::wstring InstalledGameRoot(const ModLaunchProfile& profile);
std::wstring GameDirectoryInput(std::wstring text);

enum class SteamGameState { Idle, GameRunning, SteamBusy, Unavailable };

SteamGameState CheckSteamGameIdle(DWORD* error);
std::vector<DWORD> FindRunningGameProcessIds(DWORD* error = nullptr);
bool ProcessHasLoadedModuleName(DWORD pid, const wchar_t* module_file_name);
bool IsProcessAlive(DWORD pid);
bool BringGameWindowToForeground(DWORD pid);
std::wstring SteamGameCommand(const std::wstring& steam, const ModLaunchProfile& profile,
                              const LaunchMediaOptions& media);
bool StartSteamGame(const std::wstring& steam, const ModLaunchProfile& profile,
                    const LaunchMediaOptions& media, DWORD* error);

} // namespace lss_launcher
#endif
