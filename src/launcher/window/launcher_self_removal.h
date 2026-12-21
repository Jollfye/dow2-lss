#ifndef LSS_LAUNCHER_SELF_REMOVAL_H
#define LSS_LAUNCHER_SELF_REMOVAL_H

#include "launcher_window.h"

#include <functional>
#include <optional>
#include <string>

namespace lss_launcher {

struct LauncherRemovalRequest {
    std::wstring game_root;
    bool delete_settings;
    std::optional<LauncherLanguage> feedback;
};

// After scheduling succeeds, release the installer session and exit the running launcher.
bool ScheduleLauncherSelfRemoval(const LauncherRemovalRequest& request,
                                 const unsigned char* launcher_bytes, unsigned launcher_size,
                                 const char* launcher_sha256);

// Call before normal launcher argument handling. Normal startup reaps matching
// inactive copies and returns -1. Worker mode returns a process exit code.
// Snapshot verifies and retains the worker package. Apply runs after the installed
// launcher exits and must validate the game root in a new session.
int RunLauncherSelfRemoval(int argc, wchar_t** argv,
                           const std::function<bool(const char* expected_launcher_sha256)>& snapshot,
                           const std::function<bool(const LauncherRemovalRequest&)>& apply);

} // namespace lss_launcher
#endif
