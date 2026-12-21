#ifndef LSS_LAUNCHER_TEXT_H
#define LSS_LAUNCHER_TEXT_H

#include "launcher_window.h"

#include <string>

namespace lss_launcher {

enum LauncherMessage {
    ChooseFolder, UnsupportedFolder, Ready, Installed, RepairAvailable, Unavailable, Busy,
    Applied, Removed, Failed, SteamRegistration, Playing, FinalStandRequired, GameSessionActive,
    UpdateAvailable, FinalStandUpdatedInstall, FinalStandUpdatedInstalled, FinalStandUpdatedUpdate,
    RemoteUpdateAvailable, RemoteUpdateDownloading, RemoteUpdateVerifying, RemoteUpdateRestarting,
    RemoteUpdateApplied, RemoteUpdateLauncherApplied, RemoteUpdateCancelled, RemoteUpdateCloseGameFirst,
    RemoteUpdateNetworkError, RemoteUpdateChecksumError, RemoteUpdateArchiveError,
    RemoteUpdateAccessDenied, RemoteUpdateAntivirusBlocked, RemoteUpdateFailed,
    JoinInvalidInput, JoinWrongModNeedsLss, JoinWrongModNeedsLssFs,
    JoinWaitingForSteam, JoinRunningGame, JoinGameInMatch, JoinEditorActive,
    JoinGameNotReady, JoinCloseOtherGameFirst,
    JoinPendingInstall, JoinPendingUpdate, JoinPendingRepair, JoinPendingChooseFolder,
    JoinIpcFailed,
    LauncherMessageCount
};

const wchar_t* LauncherMessageText(LauncherLanguage language, LauncherMessage message);
std::wstring FormatLauncherTagMessage(LauncherLanguage language, LauncherMessage message, const std::wstring& tag);
const wchar_t* LauncherRemoveConfirmText(LauncherLanguage language, bool delete_settings);
const wchar_t* LauncherElevationConfirmText(LauncherLanguage language);
const wchar_t* LauncherManualDownloadPromptText(LauncherLanguage language);

} // namespace lss_launcher
#endif
