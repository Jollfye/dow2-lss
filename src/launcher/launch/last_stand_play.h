#ifndef LSS_LAST_STAND_PLAY_H
#define LSS_LAST_STAND_PLAY_H

#include "game_launch_session.h"

namespace lss_launcher {

struct LastStandPlayResult {
    GameLaunchResult launch;
    bool recovery_required;

    bool ready() const { return !recovery_required && launch.state == GameLaunchState::Ready; }
};

// Supply the selected Steam installation and the matching packaged runtime identity.
// A successful result means the verified runtime reported readiness.
LastStandPlayResult PlayLastStand(const PlayerInstallation& installation,
                                 const LaunchMediaOptions& media,
                                 const RuntimeImageIdentity& runtime);

} // namespace lss_launcher
#endif
