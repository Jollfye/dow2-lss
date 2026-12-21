#include "last_stand_play.h"

namespace lss_launcher {
namespace {

bool RecoveryPendingOrUnavailable(const std::wstring& root) {
    static const wchar_t* const names[] = {
        L"LSS\\.lss-tx\\journal", L"LSS\\.lss-tx\\committed",
        L"LSS-Install-State\\journal", L"LSS-Install-State\\committed",
        L"LSS\\LSS.ini.lss-journal", L"LSS\\LSS.ini.lss-tmp",
        L"LSS\\LSS.ini.lss-backup", L"LSS\\LSS.ini.lss-import"
    };
    std::wstring prefix = root;
    if (prefix.empty()) return true;
    if (prefix.back() != L'\\') prefix += L'\\';
    for (const wchar_t* name : names) {
        const std::wstring path = prefix + name;
        if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return true;
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) return true;
    }
    return false;
}

} // namespace

LastStandPlayResult PlayLastStand(const PlayerInstallation& installation,
                                 const LaunchMediaOptions& media,
                                 const RuntimeImageIdentity& runtime) {
    if (RecoveryPendingOrUnavailable(installation.game_root))
        return {{GameLaunchState::InvalidRequest, ERROR_SUCCESS, false}, true};

    const GameLaunchRequest request = {
        installation.steam_exe.c_str(), installation.game_root.c_str(), runtime, 180u, media
    };
    return {LaunchGameSession(request), false};
}

} // namespace lss_launcher
