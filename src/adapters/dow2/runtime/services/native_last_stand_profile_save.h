#ifndef LSS_NATIVE_LAST_STAND_PROFILE_SAVE_H
#define LSS_NATIVE_LAST_STAND_PROFILE_SAVE_H

namespace lss::dow2 {

// Install on the verified Retribution image before its first profile load.
// The reader and storage hooks stay resident for the lifetime of the game.
bool InstallNativeLastStandProfileSave(unsigned image);

} // namespace lss::dow2

#endif
