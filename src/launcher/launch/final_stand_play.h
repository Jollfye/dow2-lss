#ifndef LSS_FINAL_STAND_PLAY_H
#define LSS_FINAL_STAND_PLAY_H

#include "game_launch_session.h"

#include <atomic>

namespace lss_launcher {

extern const ModLaunchProfile kFinalStandLaunchProfile;
inline constexpr unsigned kFinalStandGameWaitSeconds = 180u;

struct FinalStandPlayResult {
    GameLaunchState state = GameLaunchState::InvalidRequest;
    const wchar_t* error = nullptr;
    DWORD system_error = ERROR_SUCCESS;
    bool steam_command_started = false;
    DWORD game_pid = 0u;

    bool ready() const {
        return state == GameLaunchState::Ready && error == nullptr && game_pid != 0u;
    }
};

// Supply the selected Steam installation and the matching packaged runtime identity.
// Launches Steam/DOW2.exe without +connect_lobby (connect_lobby_id is forced to 0),
// waits for the verified DOW2.exe process ID (applying background focus guard / display
// placement when requested and honoring optional launcher shutdown cancellation),
// and returns the structured launch state and game_pid.
FinalStandPlayResult PlayFinalStand(const PlayerInstallation& installation,
                                   const LaunchMediaOptions& media,
                                   const RuntimeImageIdentity& runtime_identity,
                                   const std::atomic<bool>* cancel = nullptr);

} // namespace lss_launcher
#endif
