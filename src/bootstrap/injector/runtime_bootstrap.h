#ifndef LSS_RUNTIME_BOOTSTRAP_H
#define LSS_RUNTIME_BOOTSTRAP_H

namespace lss_bootstrap {

enum class BootstrapResult { Ready, Failed, Unconfirmed };

// Operates only on the pinned DOW2 image and the exact LSS.dll at its supported
// installed path. Holds both verified files and the target process through
// loading and the operational Ready check; never starts Steam or the game.
// Waits share a bounded game_wait_seconds + 150-second budget.
BootstrapResult RunVerifiedRuntime(const wchar_t* game, const wchar_t* runtime,
                                   unsigned game_wait_seconds);

} // namespace lss_bootstrap
#endif
