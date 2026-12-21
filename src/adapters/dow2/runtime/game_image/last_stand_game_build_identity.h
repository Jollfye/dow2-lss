#ifndef LSS_LAST_STAND_GAME_BUILD_IDENTITY_H
#define LSS_LAST_STAND_GAME_BUILD_IDENTITY_H

namespace lss::game_state {

// Named-module/base and PE identity used by the native hook installers. The
// separate runtime SHA-256 proof is established before component startup.
struct LastStandGameBuildIdentity {
    unsigned long base;
    bool base_expected;
    bool found_by_name;
    unsigned machine;
    unsigned timedate;
    unsigned size_of_image;
    unsigned optional_magic;
    bool valid;
};

// Publishes the one base used by RuntimeAddr before any hook is installed.
// The main-module fallback is retained for diagnostic reporting only: it can
// never satisfy the named-module identity required to install a hook.
LastStandGameBuildIdentity InitializeLastStandGameBuildIdentity();

} // namespace lss::game_state

#endif // LSS_LAST_STAND_GAME_BUILD_IDENTITY_H
