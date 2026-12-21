#ifndef LSS_LAUNCHER_WINDOW_LAUNCHER_VERSION_H
#define LSS_LAUNCHER_WINDOW_LAUNCHER_VERSION_H

#include <string>

namespace lss_launcher {

// Reads [global] ModVersion from a DoW II .module descriptor; returns empty if missing/invalid.
std::wstring ReadDescriptorModVersion(const std::wstring& module_path);

// Resolves DoW II Retribution version from <game_root>\DOW2.module (fallback "3.19").
std::wstring ResolveDow2DisplayVersion(const std::wstring& game_root);

// Resolves Final Stand version from <game_root>\finalstand.module (fallback from final_stand_mount_profile.json).
std::wstring ResolveFinalStandDisplayVersion(const std::wstring& game_root);

// Formats the concise header version summary shown under the launcher subtitle.
std::wstring FormatLauncherVersionLine(const std::wstring& game_root,
                                       bool is_final_stand,
                                       const wchar_t* mod_name,
                                       const char* mod_semver);

} // namespace lss_launcher

#endif
