#ifndef LSS_GAME_LAUNCH_SESSION_H
#define LSS_GAME_LAUNCH_SESSION_H

#include "last_stand_launch.h"

namespace lss_launcher {

// This build/package identity is not discovered from the installed file.
// The player must be built against its matching runtime.
struct RuntimeImageIdentity {
    const char* sha256;
    unsigned size;
};

struct GameLaunchRequest {
    const wchar_t* steam_exe;
    const wchar_t* game_root;
    RuntimeImageIdentity runtime;
    unsigned game_wait_seconds; // 5..3600
    LaunchMediaOptions media;
};

enum class GameLaunchState {
    Ready,
    InvalidRequest,
    UnsupportedGame,
    InvalidPackage,
    SteamUnavailable,
    StationUnavailable,
    GameAlreadyRunning,
    SteamAppBusy,
    SteamStartFailed,
    BootstrapFailed,
    BootstrapUnconfirmed
};

// Diagnostics are returned to the caller, not written to a log. Ready requires
// the exact runtime to report operational readiness in the verified game.
struct GameLaunchResult {
    GameLaunchState state;
    DWORD system_error;
    bool steam_command_started;
    DWORD game_pid = 0u;
};

GameLaunchResult LaunchGameSession(const GameLaunchRequest& request);

} // namespace lss_launcher
#endif
