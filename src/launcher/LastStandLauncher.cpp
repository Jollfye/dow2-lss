#include "install/launcher_package_snapshot.h"
#include "install/uri_protocol_registration.h"
#include "launcher_resources.h"
#include "update/github_release_client.h"
#include "update/launcher_self_update.h"
#include "update/release_update_protocol.h"
#include "window/launcher_self_removal.h"
#include "window/launcher_text.h"
#include "window/launcher_version.h"
#include "window/launcher_window.h"
#include "../core/network/lobby_invite_ipc_protocol.h"
#include "../core/network/lobby_invite_link.h"
#include "../core/version/product_version.h"
#include "launch/lobby_cold_join.h"
#include "launch/steam_game_discovery.h"

#if defined(LSS_LAUNCHER_FINAL_STAND)
#include "../variants/lssfs/runtime/final_stand_profile.h"
#include "launch/final_stand_play.h"
#else
#include "launch/last_stand_play.h"
#endif
#include "runtime_build_identity.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <memory>
#include <new>
#include <shellapi.h>
#include <utility>

namespace {

using namespace lss_launcher;
namespace install = lss_package_install;

#if defined(LSS_LAUNCHER_FINAL_STAND)
constexpr wchar_t kTitle[] = L"Last Stand Solo for Final Stand";
constexpr ModLaunchProfile kLauncherProfile{L"LssFsLauncher.exe", lss::final_stand::kModuleName, true};
constexpr lss_network::InviteModTarget kCurrentModTarget = lss_network::InviteModTarget::kLssFs;
constexpr LauncherTheme kLauncherTheme = LauncherTheme::FinalStand;
constexpr wchar_t kSingleInstanceMutex[] = L"Local\\LastStandLauncher_LSSFS";
constexpr wchar_t kRuntimeModuleName[] = L"LSSFS.dll";
constexpr LauncherMessage kWrongModMessage = JoinWrongModNeedsLss;
constexpr wchar_t kReleaseZipAsset[] = L"LSSFS.zip";
constexpr char kReleaseExeEntry[] = "LssFsLauncher.exe";

bool BindFinalStandPatch(const GameInstallation& game, install::LauncherPackageSnapshot& package) {
    lss_install::StockPatchIdentity patch{};
    return lss_install::ProbeFinalStandStockPatch(game.root.c_str(), &patch) && package.BindBorrowedPatch(patch);
}
#else
constexpr wchar_t kTitle[] = L"Last Stand Solo";
constexpr ModLaunchProfile kLauncherProfile{L"LssLauncher.exe", L"LSS", false};
constexpr lss_network::InviteModTarget kCurrentModTarget = lss_network::InviteModTarget::kLss;
constexpr LauncherTheme kLauncherTheme = LauncherTheme::Retribution;
constexpr wchar_t kSingleInstanceMutex[] = L"Local\\LastStandLauncher_LSS";
constexpr wchar_t kRuntimeModuleName[] = L"LSS.dll";
constexpr LauncherMessage kWrongModMessage = JoinWrongModNeedsLssFs;
constexpr wchar_t kReleaseZipAsset[] = L"LSS.zip";
constexpr char kReleaseExeEntry[] = "LssLauncher.exe";
#endif
constexpr unsigned kReleaseGeneration = LSS_LAUNCHER_GENERATION;
constexpr update::SemanticVersion kCurrentVersion{
    lss::version::kMajor, lss::version::kMinor, lss::version::kPatch
};

std::wstring RunningExecutablePath() {
    wchar_t path[MAX_PATH * 2u] = {};
    const DWORD len = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    return (len > 0u && len < ARRAYSIZE(path)) ? std::wstring(path, len) : std::wstring();
}

std::wstring DirectoryOfPath(const std::wstring& path) {
    const size_t sep = path.find_last_of(L"\\/");
    if (sep == std::wstring::npos) return {};
    return path.substr(0u, (sep == 2u && path[1] == L':') ? 3u : sep);
}

bool EndsWithExeInsensitive(const std::wstring& path) {
    if (path.size() < 4u) return false;
    return CompareStringOrdinal(path.c_str() + (path.size() - 4u), 4, L".exe", 4, TRUE) == CSTR_EQUAL;
}

bool IsDirectoryWritable(const std::wstring& dir) {
    if (dir.empty()) return false;
    const DWORD attr = GetFileAttributesW(dir.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) return true;
    std::wstring probe = dir;
    if (probe.back() != L'\\' && probe.back() != L'/') probe += L'\\';
    probe += L".lss_write_probe_";
    probe += std::to_wstring(GetCurrentProcessId());
    probe += L'_';
    probe += std::to_wstring(GetTickCount());
    const HANDLE file = CreateFileW(
        probe.c_str(), GENERIC_WRITE | DELETE, 0u, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        CloseHandle(file);
        return true;
    }
    const DWORD err = GetLastError();
    return err != ERROR_ACCESS_DENIED && err != ERROR_WRITE_PROTECT;
}

void SelfHealInstalledUriProtocol(const std::wstring& installed_root) {
    if (installed_root.empty()) return;
    const std::wstring exe_path = RunningExecutablePath();
    if (!exe_path.empty()) {
        (void)EnsureUriProtocolRegistered(kCurrentModTarget, exe_path);
    }
}

LauncherInstallReadiness InstallReadinessFromView(const LauncherViewState& view) {
    if (view.waiting_for_game_exit) return LauncherInstallReadiness::ReadyToPlay;
    if (view.primary_action == LauncherPrimaryAction::Play && view.can_use_primary)
        return LauncherInstallReadiness::ReadyToPlay;
    if (view.primary_action == LauncherPrimaryAction::Install && view.can_use_primary)
        return LauncherInstallReadiness::NeedsInstall;
    if (view.primary_action == LauncherPrimaryAction::Update && view.can_use_primary)
        return LauncherInstallReadiness::NeedsUpdate;
    if (view.can_reinstall) return LauncherInstallReadiness::NeedsRepair;
    return LauncherInstallReadiness::FolderInvalid;
}

LauncherMessage PendingJoinMessageForReadiness(LauncherInstallReadiness readiness) {
    switch (readiness) {
    case LauncherInstallReadiness::NeedsInstall: return JoinPendingInstall;
    case LauncherInstallReadiness::NeedsUpdate: return JoinPendingUpdate;
    case LauncherInstallReadiness::NeedsRepair: return JoinPendingRepair;
    case LauncherInstallReadiness::FolderInvalid:
    default: return JoinPendingChooseFolder;
    }
}

struct RemoteUpdateCache {
    SRWLOCK lock = SRWLOCK_INIT;
    update::RemoteReleaseInfo info{};
    bool dismissed{false};
    bool swap_pending{false};
    update::SelfUpdateLaunchParams pending_swap{};
    bool pending_swap_needs_elevation{false};
    std::wstring pending_release_url;

    void SetFound(const update::RemoteReleaseInfo& next) {
        AcquireSRWLockExclusive(&lock);
        if (next.found) {
            info = next;
        }
        ReleaseSRWLockExclusive(&lock);
    }

    bool GetActive(update::RemoteReleaseInfo* out) {
        AcquireSRWLockShared(&lock);
        const bool active = info.found && !dismissed;
        if (active && out) *out = info;
        ReleaseSRWLockShared(&lock);
        return active;
    }

    std::wstring ReleaseUrl() {
        AcquireSRWLockShared(&lock);
        std::wstring url = info.release_url;
        ReleaseSRWLockShared(&lock);
        return url;
    }

    void Dismiss() {
        AcquireSRWLockExclusive(&lock);
        dismissed = true;
        ReleaseSRWLockExclusive(&lock);
    }

    void SetPendingSwap(update::SelfUpdateLaunchParams params, bool needs_elevation, std::wstring release_url) {
        AcquireSRWLockExclusive(&lock);
        pending_swap = std::move(params);
        pending_swap_needs_elevation = needs_elevation;
        pending_release_url = std::move(release_url);
        swap_pending = true;
        ReleaseSRWLockExclusive(&lock);
    }

    bool TakePendingSwap(update::SelfUpdateLaunchParams* out_params, bool* out_needs_elevation,
                         std::wstring* out_release_url) {
        AcquireSRWLockExclusive(&lock);
        const bool had = swap_pending;
        if (had) {
            if (out_params) *out_params = std::move(pending_swap);
            if (out_needs_elevation) *out_needs_elevation = pending_swap_needs_elevation;
            if (out_release_url) *out_release_url = std::move(pending_release_url);
            pending_swap = {};
            pending_swap_needs_elevation = false;
            pending_release_url.clear();
            swap_pending = false;
        }
        ReleaseSRWLockExclusive(&lock);
        return had;
    }
};

struct BgCheckShared {
    volatile LONG ref_count{1};
    std::atomic<bool> cancel{false};
    SRWLOCK lock = SRWLOCK_INIT;
    HWND target_hwnd{nullptr};
    bool completed{false};
    bool ok{false};
    update::RemoteReleaseInfo result{};

    void AddRef() { InterlockedIncrement(&ref_count); }
    void Release() {
        if (InterlockedDecrement(&ref_count) == 0) {
            delete this;
        }
    }
};

DWORD WINAPI RunBackgroundUpdateCheck(void* data) {
    auto* shared = static_cast<BgCheckShared*>(data);
    update::RemoteReleaseInfo info{};
    const bool ok = update::CheckLatestRelease(kCurrentVersion, &shared->cancel, &info);
    HWND notify = nullptr;
    AcquireSRWLockExclusive(&shared->lock);
    shared->completed = true;
    shared->ok = ok;
    shared->result = std::move(info);
    if (!shared->cancel.load(std::memory_order_acquire)) {
        notify = shared->target_hwnd;
    }
    ReleaseSRWLockExclusive(&shared->lock);
    if (notify) {
        PostMessageW(notify, kRemoteUpdateCheckDoneMsg, 0, 0);
    }
    shared->Release();
    return 0;
}

LauncherViewState Describe(std::wstring directory, LauncherLanguage language,
                           const install::CompiledRelease* release, bool discovered_path = false) {
    LauncherViewState view{};
    view.game_directory = GameDirectoryInput(std::move(directory));
    view.language = language;
#if defined(LSS_LAUNCHER_FINAL_STAND)
    view.theme = LauncherTheme::FinalStand;
#else
    view.theme = LauncherTheme::Retribution;
#endif
    view.version_line = FormatLauncherVersionLine(
        view.game_directory,
        view.theme == LauncherTheme::FinalStand,
        view.theme == LauncherTheme::FinalStand ? L"LSSFS" : L"LSS",
        lss::version::kSemVer);
    auto status = [&](LauncherMessage message, LauncherStatus kind = LauncherStatus::Normal) {
        view.status = LauncherMessageText(language, message);
        view.status_kind = kind;
    };
    if (view.game_directory.empty()) {
        status(ChooseFolder);
        return view;
    }
    GameInstallation game{};
    if (!ValidateGameFolder(view.game_directory.c_str(), &game)) {
        status(UnsupportedFolder, LauncherStatus::Error);
        return view;
    }
    if (discovered_path) {
        view.game_directory = game.root;
        view.version_line = FormatLauncherVersionLine(
            view.game_directory,
            view.theme == LauncherTheme::FinalStand,
            view.theme == LauncherTheme::FinalStand ? L"LSSFS" : L"LSS",
            lss::version::kSemVer);
    }
#if defined(LSS_LAUNCHER_FINAL_STAND)
    auto executable = game.root;
    if (executable.back() != L'\\') executable += L'\\';
    executable += L"DOW2.exe";
    const auto fs_compat = lss::final_stand::InspectFinalStandInstallation(executable.c_str());
    const bool fs_missing = fs_compat == lss::final_stand::FinalStandCompatibility::UnsupportedGame ||
        fs_compat == lss::final_stand::FinalStandCompatibility::NotInstalled;
    const bool updated_fs = fs_compat == lss::final_stand::FinalStandCompatibility::UpdatedVersion;

    install::CompiledStageFile effective_files[install::kPayloadCount]{};
    install::CompiledRelease effective_release{};
    lss_install::StockPatchIdentity stock_patch{};
    const bool have_stock_patch = !fs_missing &&
        lss_install::ProbeFinalStandStockPatch(game.root.c_str(), &stock_patch);
    if (release && release->files && release->file_count == install::kPayloadCount) {
        std::copy_n(release->files, install::kPayloadCount, effective_files);
        if (have_stock_patch) {
            effective_files[install::kBorrowedPatchIndex].byte_count = stock_patch.size;
            std::memcpy(effective_files[install::kBorrowedPatchIndex].sha256, stock_patch.sha256,
                        sizeof(effective_files[install::kBorrowedPatchIndex].sha256));
        }
        effective_release = *release;
        effective_release.files = effective_files;
    }
    const install::InspectionPolicy policy{effective_release.files ? &effective_release : nullptr};
#else
    const install::InspectionPolicy policy{release};
#endif
    install::Session session;
    install::Result result{};
    install::Inspection observed{};
    bool inspected = policy.release && install::Open(&session, game.root.c_str(), &result);
    if (inspected) {
        inspected = install::Inspect(&session, policy, &observed, &result);
        if (!inspected && (result.refusal == install::kPendingRecovery ||
                           result.refusal == install::kSettingsRecoveryRequired)) {
            install::Result recovery_result{};
            if (install::Recover(&session, false, &recovery_result)) {
                inspected = install::Inspect(&session, policy, &observed, &result);
            } else {
                result = recovery_result;
            }
        }
    }
    if (!inspected) {
        if (result.refusal == install::kGameRunningOrCensusUnavailable) {
            view.primary_action = LauncherPrimaryAction::Play;
            view.waiting_for_game_exit = true;
            status(GameSessionActive);
        } else if (result.refusal == install::kInvalidJournal) {
#if defined(LSS_LAUNCHER_FINAL_STAND)
            if (fs_missing || !have_stock_patch) {
                view.can_remove = true;
                status(FinalStandRequired, LauncherStatus::Error);
                return view;
            }
#endif
            view.can_reinstall = true;
            view.can_remove = true;
            status(RepairAvailable, LauncherStatus::Error);
        } else {
            status(Unavailable, LauncherStatus::Error);
        }
        return view;
    }
#if defined(LSS_LAUNCHER_FINAL_STAND)
    if (fs_missing || !have_stock_patch) {
        view.can_remove = observed.package_files_present > 0;
        status(FinalStandRequired, LauncherStatus::Error);
        return view;
    }
#endif
    if (observed.package_files_present == 0) {
        view.primary_action = LauncherPrimaryAction::Install;
        view.can_use_primary = true;
#if defined(LSS_LAUNCHER_FINAL_STAND)
        if (updated_fs) {
            status(FinalStandUpdatedInstall, LauncherStatus::Warning);
            return view;
        }
#endif
        status(Ready, LauncherStatus::Ready);
        return view;
    }
#if defined(LSS_LAUNCHER_FINAL_STAND)
    const bool patch_mismatch =
        lss::final_stand::CheckFinalStandMount(executable.c_str()) ==
        lss::final_stand::HostStatus::AddOnPatchUnavailable;
#else
    const bool patch_mismatch = false;
#endif
    const bool complete_match = observed.package_files_present == observed.package_files_checked &&
        observed.package_files_mismatched == 0 && !patch_mismatch;
    if (complete_match) {
        view.primary_action = LauncherPrimaryAction::Play;
        view.can_use_primary = true;
        view.can_reinstall = true;
        view.can_remove = true;
#if defined(LSS_LAUNCHER_FINAL_STAND)
        if (updated_fs) {
            status(FinalStandUpdatedInstalled, LauncherStatus::Warning);
            return view;
        }
#endif
        status(Installed, LauncherStatus::Ready);
        return view;
    }
    if (observed.package_files_present == observed.package_files_checked && !observed.launcher_matches) {
        view.primary_action = LauncherPrimaryAction::Update;
        view.can_use_primary = true;
        view.can_reinstall = true;
        view.can_remove = true;
#if defined(LSS_LAUNCHER_FINAL_STAND)
        if (updated_fs) {
            status(FinalStandUpdatedUpdate, LauncherStatus::Warning);
            return view;
        }
#endif
        status(UpdateAvailable, LauncherStatus::Ready);
        return view;
    }
    if (observed.package_files_present < observed.package_files_checked && !observed.launcher_matches) {
        view.primary_action = LauncherPrimaryAction::Install;
        view.can_use_primary = true;
        view.can_reinstall = true;
        view.can_remove = true;
        status(RepairAvailable, LauncherStatus::Warning);
        return view;
    }
    view.primary_action = LauncherPrimaryAction::Play;
    view.can_use_primary = false;
    view.can_reinstall = true;
    view.can_remove = true;
    status(RepairAvailable, LauncherStatus::Warning);
    return view;
}

void ApplyRemoteUpdateOverlay(LauncherViewState& view, RemoteUpdateCache& cache) {
    update::RemoteReleaseInfo remote{};
    if (!cache.GetActive(&remote)) return;
    if (view.waiting_for_game_exit || view.busy) return;
    const bool keep_warning = view.status_kind == LauncherStatus::Warning;
    view.primary_action = LauncherPrimaryAction::Update;
    view.can_use_primary = true;
    view.remote_update_action = true;
    view.status = FormatLauncherTagMessage(view.language, RemoteUpdateAvailable, remote.tag);
    view.status_kind = keep_warning ? LauncherStatus::Warning : LauncherStatus::Ready;
}

LauncherViewState DescribeWithOverlay(std::wstring directory, LauncherLanguage language,
                                      const install::CompiledRelease* release,
                                      RemoteUpdateCache& cache, bool discovered_path = false) {
    auto view = Describe(std::move(directory), language, release, discovered_path);
    ApplyRemoteUpdateOverlay(view, cache);
    return view;
}

std::wstring DetermineApplyGameRootForUpdate(const std::wstring& directory,
                                             const install::CompiledRelease* release) {
    GameInstallation game{};
    if (!ValidateGameFolder(GameDirectoryInput(directory).c_str(), &game)) return {};
#if defined(LSS_LAUNCHER_FINAL_STAND)
    std::wstring executable = game.root;
    if (!executable.empty() && executable.back() != L'\\') executable += L'\\';
    executable += L"DOW2.exe";
    const auto fs_compat = lss::final_stand::InspectFinalStandInstallation(executable.c_str());
    const bool fs_missing = fs_compat == lss::final_stand::FinalStandCompatibility::UnsupportedGame ||
        fs_compat == lss::final_stand::FinalStandCompatibility::NotInstalled;
    lss_install::StockPatchIdentity stock_patch{};
    if (fs_missing || !lss_install::ProbeFinalStandStockPatch(game.root.c_str(), &stock_patch)) {
        return {};
    }
    install::CompiledStageFile effective_files[install::kPayloadCount]{};
    install::CompiledRelease effective_release{};
    if (release && release->files && release->file_count == install::kPayloadCount) {
        std::copy_n(release->files, install::kPayloadCount, effective_files);
        effective_files[install::kBorrowedPatchIndex].byte_count = stock_patch.size;
        std::memcpy(effective_files[install::kBorrowedPatchIndex].sha256, stock_patch.sha256,
                    sizeof(effective_files[install::kBorrowedPatchIndex].sha256));
        effective_release = *release;
        effective_release.files = effective_files;
    }
    const install::InspectionPolicy policy{effective_release.files ? &effective_release : nullptr};
#else
    const install::InspectionPolicy policy{release};
#endif
    if (!policy.release) return {};
    install::Session session;
    install::Result result{};
    install::Inspection observed{};
    if (!install::Open(&session, game.root.c_str(), &result)) return {};
    bool inspected = install::Inspect(&session, policy, &observed, &result);
    if (!inspected && (result.refusal == install::kPendingRecovery ||
                       result.refusal == install::kSettingsRecoveryRequired)) {
        install::Result recovery_result{};
        if (install::Recover(&session, false, &recovery_result)) {
            inspected = install::Inspect(&session, policy, &observed, &result);
        } else {
            result = recovery_result;
        }
    }
    if (!inspected) {
        return result.refusal == install::kInvalidJournal ? game.root : std::wstring();
    }
    return observed.package_files_present > 0u ? game.root : std::wstring();
}

bool ApplyLauncherAction(LauncherAction action, const std::wstring& directory, bool delete_settings,
                         install::LauncherPackageSnapshot& package) {
    GameInstallation game{};
    if (!ValidateGameFolder(GameDirectoryInput(directory).c_str(), &game)) return false;
#if defined(LSS_LAUNCHER_FINAL_STAND)
    if (action != LauncherAction::Remove && !BindFinalStandPatch(game, package)) return false;
#endif
    install::Session session;
    install::Result result{};
    const auto stage = package.Stage();
    if (!stage.release || !install::Open(&session, game.root.c_str(), &result)) return false;
    if (action == LauncherAction::Remove)
        return install::Uninstall(&session, delete_settings ? install::kDeleteSettings : install::kKeepSettings,
                                  &result, stage.release);
    return install::Install(&session, stage, &result,
                            action == LauncherAction::Reinstall ? install::kRepairCurrent : install::kInstallNormally);
}

bool InstallForElevatedUpdate(const std::wstring& game_root, void* ctx) {
    auto* package = static_cast<install::LauncherPackageSnapshot*>(ctx);
    return package != nullptr && ApplyLauncherAction(LauncherAction::Install, game_root, false, *package);
}

std::wstring InstalledRemovalRoot(LauncherAction action, const std::wstring& directory) {
    if (action != LauncherAction::Remove) return {};
    const auto own_root = InstalledGameRoot(kLauncherProfile);
    if (own_root.empty()) return {};
    GameInstallation selected{};
    if (!ValidateGameFolder(GameDirectoryInput(directory).c_str(), &selected)) return {};
    while (selected.root.size() > 3u && selected.root.back() == L'\\') selected.root.pop_back();
    if (CompareStringOrdinal(own_root.c_str(), -1, selected.root.c_str(), -1, TRUE) != CSTR_EQUAL) return {};
    return selected.root;
}

bool ScheduleRemoval(const std::wstring& directory, bool delete_settings, std::optional<LauncherLanguage> feedback,
                     const install::LauncherPackageSnapshot& package) {
    const auto stage = package.Stage();
    if (!stage.release) return false;
    const auto& program = stage.payloads[install::kLauncherIndex];
    return ScheduleLauncherSelfRemoval({directory, delete_settings, feedback},
                                       static_cast<const unsigned char*>(program.bytes), program.byte_count,
                                       stage.release->files[install::kLauncherIndex].sha256);
}

LauncherMessage StartGame(const std::wstring& root,
                          const LaunchMediaOptions& media,
                          const std::atomic<bool>* cancel = nullptr) {
    GameInstallation game{};
    if (!ValidateGameFolder(root.c_str(), &game)) return UnsupportedFolder;
    const auto discovered = DiscoverSteamGames();
    if (std::none_of(discovered.games.begin(), discovered.games.end(),
                     [&](const GameInstallation& candidate) { return SameGame(candidate, game); }))
        return SteamRegistration;
    const PlayerInstallation installation{game.root, discovered.steam_exe};
    const RuntimeImageIdentity runtime{lss::bootstrap::kRuntimeImageSha256, lss::bootstrap::kRuntimeImageSize};
#if defined(LSS_LAUNCHER_FINAL_STAND)
    return PlayFinalStand(installation, media, runtime, cancel).ready() ? Playing : Failed;
#else
    (void)cancel;
    return PlayLastStand(installation, media, runtime).ready() ? Playing : Failed;
#endif
}

uint64_t ColdJoinNowMs(void*) { return GetTickCount64(); }

void ColdJoinSleepMs(void*, uint32_t duration_ms) { Sleep(duration_ms); }

bool ColdJoinIsCancelled(void* context) {
    const auto* cancel = static_cast<const std::atomic<bool>*>(context);
    return cancel && cancel->load(std::memory_order_acquire);
}

bool ColdJoinIsProcessAlive(void*, DWORD pid) { return IsProcessAlive(pid); }

lss_network::LobbyJoinIpcStatus ColdJoinSendIpcRequest(void*,
                                                       lss_network::InviteModTarget mod_target,
                                                       DWORD pid,
                                                       uint32_t lobby_id,
                                                       uint32_t timeout_ms) {
    return lss_network::SendLobbyJoinIpcRequest(mod_target, pid, lobby_id, timeout_ms);
}

void ColdJoinBringToForeground(void*, DWORD pid) { (void)BringGameWindowToForeground(pid); }

JoinOutcome JoinLobbySession(const std::wstring& root,
                             const LaunchMediaOptions& media,
                             uint32_t lobby_id,
                             const std::atomic<bool>* cancel = nullptr) {
    if (lobby_id == 0u) return {JoinInvalidInput, LauncherStatus::Error};

    // Warm join path: if DOW2.exe is already running, probe the matching mod's local IPC pipe
    // directly with zero game restart.
    const std::vector<DWORD> running_pids = FindRunningGameProcessIds();
    if (!running_pids.empty()) {
        bool saw_matching_starting = false;
        bool saw_ipc_error = false;
        for (DWORD pid : running_pids) {
            const auto ipc = lss_network::SendLobbyJoinIpcRequest(
                kCurrentModTarget, pid, lobby_id, kLauncherJoinIpcTimeoutMs);
            switch (ipc) {
            case lss_network::LobbyJoinIpcStatus::kOkJoining:
                if (!media.background) (void)BringGameWindowToForeground(pid);
                return {JoinRunningGame, LauncherStatus::Ready};
            case lss_network::LobbyJoinIpcStatus::kInMatch:
                return {JoinGameInMatch, LauncherStatus::Warning};
            case lss_network::LobbyJoinIpcStatus::kEditorActive:
                return {JoinEditorActive, LauncherStatus::Warning};
            case lss_network::LobbyJoinIpcStatus::kNotReady:
                return {JoinGameNotReady, LauncherStatus::Warning};
            case lss_network::LobbyJoinIpcStatus::kWrongMod:
                return {JoinCloseOtherGameFirst, LauncherStatus::Error};
            case lss_network::LobbyJoinIpcStatus::kPipeUnavailable:
                if (ProcessHasLoadedModuleName(pid, kRuntimeModuleName)) {
                    saw_matching_starting = true;
                }
                break;
            case lss_network::LobbyJoinIpcStatus::kTimeout:
            case lss_network::LobbyJoinIpcStatus::kInternalError:
            case lss_network::LobbyJoinIpcStatus::kInvalidArgs:
            default:
                saw_ipc_error = true;
                break;
            }
        }
        if (saw_matching_starting) return {JoinGameNotReady, LauncherStatus::Warning};
        if (saw_ipc_error) return {JoinIpcFailed, LauncherStatus::Error};
        return {JoinCloseOtherGameFirst, LauncherStatus::Error};
    }

    // Cold start path: verify Steam & game folder, launch without +connect_lobby, and
    // deliver the lobby ID over local IPC once online compatibility identity and Relic login are ready.
    if (CheckSteamGameIdle(nullptr) == SteamGameState::SteamBusy) {
        return {GameSessionActive, LauncherStatus::Normal};
    }
    GameInstallation game{};
    if (!ValidateGameFolder(root.c_str(), &game)) return {UnsupportedFolder, LauncherStatus::Error};
    const auto discovered = DiscoverSteamGames();
    if (std::none_of(discovered.games.begin(), discovered.games.end(),
                     [&](const GameInstallation& candidate) { return SameGame(candidate, game); })) {
        return {SteamRegistration, LauncherStatus::Error};
    }
    const PlayerInstallation installation{game.root, discovered.steam_exe};
    const RuntimeImageIdentity runtime{lss::bootstrap::kRuntimeImageSha256, lss::bootstrap::kRuntimeImageSize};
    const LaunchMediaOptions launch_media = PrepareColdJoinLaunchMedia(media);

    GameLaunchState launch_state = GameLaunchState::InvalidRequest;
    DWORD game_pid = 0u;
    bool launch_ready = false;
    if (cancel && cancel->load(std::memory_order_acquire)) {
        return {JoinIpcFailed, LauncherStatus::Warning};
    }
#if defined(LSS_LAUNCHER_FINAL_STAND)
    const auto play = PlayFinalStand(installation, launch_media, runtime, cancel);
    launch_state = play.state;
    game_pid = play.game_pid;
    launch_ready = play.ready();
#else
    const auto play = PlayLastStand(installation, launch_media, runtime);
    launch_state = play.launch.state;
    game_pid = play.launch.game_pid;
    launch_ready = play.ready();
#endif
    if (!launch_ready || game_pid == 0u) {
        return MapColdJoinLaunchFailure(launch_ready, launch_state, game_pid);
    }

    const ColdJoinIpcPollPorts ports{
        const_cast<std::atomic<bool>*>(cancel),
        &ColdJoinNowMs,
        &ColdJoinSleepMs,
        &ColdJoinIsCancelled,
        &ColdJoinIsProcessAlive,
        &ColdJoinSendIpcRequest,
        &ColdJoinBringToForeground
    };
    return PollColdJoinIpcUntilReady(
        ports, kCurrentModTarget, game_pid, lobby_id, launch_media.background);
}

std::wstring FormatDownloadProgressText(LauncherLanguage language, const std::wstring& tag,
                                        uint64_t bytes_done, uint64_t bytes_total) {
    std::wstring base = FormatLauncherTagMessage(language, RemoteUpdateDownloading, tag);
    wchar_t detail[96] = {};
    const double done_mb = static_cast<double>(bytes_done) / (1024.0 * 1024.0);
    if (bytes_total > 0u) {
        const double total_mb = static_cast<double>(bytes_total) / (1024.0 * 1024.0);
        unsigned pct = static_cast<unsigned>((bytes_done * 100u) / bytes_total);
        if (pct > 100u) pct = 100u;
        std::swprintf(detail, ARRAYSIZE(detail), L" %u%% (%.1f / %.1f MB)", pct, done_mb, total_mb);
    } else if (bytes_done > 0u) {
        std::swprintf(detail, ARRAYSIZE(detail), L" (%.1f MB)", done_mb);
    }
    base += detail;
    return base;
}

struct Work {
    LauncherWindow& window;
    LauncherRequest request;
    LaunchMediaOptions media;
    install::LauncherPackageSnapshot& package;
    RemoteUpdateCache& remote_cache;
    uint32_t join_lobby_id{0u};
    uint32_t pending_join_lobby_id{0u};
    std::wstring post_update_tag;
    const std::atomic<bool>* cancel{nullptr};
};

struct DownloadWork {
    LauncherWindow* window{nullptr};
    LauncherRequest request;
    LaunchMediaOptions media;
    install::LauncherPackageSnapshot* package{nullptr};
    RemoteUpdateCache* remote_cache{nullptr};
    update::RemoteReleaseInfo release;
    std::atomic<bool>* cancel{nullptr};
    uint32_t pending_join_lobby_id{0u};
    LauncherViewState base_view;
};

struct DownloadProgressContext {
    LauncherWindow* window{nullptr};
    const std::atomic<bool>* cancel{nullptr};
    LauncherViewState base_view;
    std::wstring tag;
    DWORD last_tick{0u};
};

void OnDownloadProgress(const update::DownloadProgress& progress, void* raw) {
    auto* ctx = static_cast<DownloadProgressContext*>(raw);
    if (!ctx || !ctx->window) return;
    if (ctx->cancel && ctx->cancel->load(std::memory_order_acquire)) return;
    const DWORD now = GetTickCount();
    const bool complete = progress.bytes_total > 0u && progress.bytes_done >= progress.bytes_total;
    if (!complete && ctx->last_tick != 0u && (now - ctx->last_tick) < 80u) return;
    ctx->last_tick = now;

    LauncherViewState view = ctx->base_view;
    view.busy = true;
    view.can_cancel = true;
    view.status = FormatDownloadProgressText(view.language, ctx->tag, progress.bytes_done, progress.bytes_total);
    view.status_kind = LauncherStatus::Normal;
    if (progress.bytes_total > 0u) {
        view.has_progress = true;
        const float ratio = static_cast<float>(static_cast<double>(progress.bytes_done) /
                                               static_cast<double>(progress.bytes_total));
        view.progress_fraction = std::max(0.0f, std::min(1.0f, ratio));
    } else {
        view.has_progress = false;
        view.progress_fraction = 0.0f;
    }
    if (ctx->cancel && ctx->cancel->load(std::memory_order_acquire)) return;
    ctx->window->post_state(std::move(view));
}

bool IsGameRunningNow() {
    const auto state = CheckSteamGameIdle(nullptr);
    return !FindRunningGameProcessIds().empty() ||
        state == SteamGameState::GameRunning || state == SteamGameState::SteamBusy;
}

DWORD WINAPI RunDownloadUpdate(void* data) {
    std::unique_ptr<DownloadWork> work(static_cast<DownloadWork*>(data));
    if (!work || !work->window || !work->package || !work->remote_cache) return 0;
    const auto& request = work->request;
    const auto* release_pkg = work->package->Stage().release;

    if (IsGameRunningNow()) {
        auto view = DescribeWithOverlay(request.game_directory, request.language, release_pkg, *work->remote_cache);
        view.pending_join_lobby_id = work->pending_join_lobby_id;
        view.waiting_for_game_exit = true;
        view.can_use_primary = false;
        view.status = LauncherMessageText(request.language, RemoteUpdateCloseGameFirst);
        view.status_kind = LauncherStatus::Warning;
        work->window->post_state(std::move(view));
        return 0;
    }

    const std::wstring self_exe = RunningExecutablePath();
    const std::wstring self_dir = DirectoryOfPath(self_exe);
    const std::wstring apply_game_root = DetermineApplyGameRootForUpdate(request.game_directory, release_pkg);

    bool needs_elevation = self_exe.empty() || !IsDirectoryWritable(self_dir);
    if (!needs_elevation && !apply_game_root.empty()) {
        std::wstring mod_dir = apply_game_root;
        if (mod_dir.back() != L'\\') mod_dir += L'\\';
        mod_dir += kLauncherProfile.module_name;
        if (!IsDirectoryWritable(apply_game_root) || !IsDirectoryWritable(mod_dir)) {
            needs_elevation = true;
        }
    }

    bool used_fallback = false;
    const std::wstring staged_path = update::ResolveStagingExePath(self_exe, needs_elevation, &used_fallback);
    if (used_fallback) needs_elevation = true;

    update::UpdateDownloadStatus dl_status = update::UpdateDownloadStatus::WriteFailed;
    if (!staged_path.empty()) {
        DownloadProgressContext progress_ctx{work->window, work->cancel, work->base_view, work->release.tag, 0u};
        dl_status = update::DownloadAndExtractReleaseExe(
            work->release, kReleaseZipAsset, kReleaseExeEntry, staged_path,
            work->cancel, &OnDownloadProgress, &progress_ctx);
    }

    if (work->cancel && work->cancel->load(std::memory_order_acquire)) {
        dl_status = update::UpdateDownloadStatus::Cancelled;
    }

    if (dl_status == update::UpdateDownloadStatus::Ok) {
        if (IsGameRunningNow()) {
            DeleteFileW(staged_path.c_str());
            auto view = DescribeWithOverlay(request.game_directory, request.language, release_pkg, *work->remote_cache);
            view.pending_join_lobby_id = work->pending_join_lobby_id;
            view.waiting_for_game_exit = true;
            view.can_use_primary = false;
            view.status = LauncherMessageText(request.language, RemoteUpdateCloseGameFirst);
            view.status_kind = LauncherStatus::Warning;
            work->window->post_state(std::move(view));
            return 0;
        }

        update::SelfUpdateLaunchParams params{};
        params.self_exe_path = self_exe;
        params.staged_exe_path = staged_path;
        params.apply_game_root = apply_game_root;
        params.updated_tag = work->release.tag;
        if (work->pending_join_lobby_id != 0u) {
            params.join_uri = lss_network::FormatCustomJoinUriW(kCurrentModTarget, work->pending_join_lobby_id);
        }
        params.language_index = static_cast<int>(request.language);
        params.skip_movies = work->media.skip_movies;
        params.disable_sound = work->media.disable_sound;
        params.windowed = work->media.windowed;
        params.background = work->media.background;
        params.target_display = work->media.target_display;

        work->remote_cache->SetPendingSwap(std::move(params), needs_elevation, work->release.release_url);

        LauncherViewState verifying = work->base_view;
        verifying.busy = true;
        verifying.can_cancel = false;
        verifying.has_progress = true;
        verifying.progress_fraction = 1.0f;
        verifying.status = FormatLauncherTagMessage(request.language, RemoteUpdateVerifying, work->release.tag);
        verifying.status_kind = LauncherStatus::Normal;
        work->window->post_state(std::move(verifying));
        (void)work->window->post_remote_update_ready_to_swap();
        return 0;
    }

    if (!staged_path.empty()) {
        DeleteFileW(staged_path.c_str());
    }
    work->remote_cache->Dismiss();

    LauncherMessage msg = RemoteUpdateFailed;
    LauncherStatus kind = LauncherStatus::Error;
    switch (dl_status) {
    case update::UpdateDownloadStatus::Cancelled:
        msg = RemoteUpdateCancelled;
        kind = LauncherStatus::Warning;
        break;
    case update::UpdateDownloadStatus::NetworkError:
        msg = RemoteUpdateNetworkError;
        break;
    case update::UpdateDownloadStatus::ChecksumMismatch:
        msg = RemoteUpdateChecksumError;
        break;
    case update::UpdateDownloadStatus::ArchiveInvalid:
        msg = RemoteUpdateArchiveError;
        break;
    case update::UpdateDownloadStatus::AccessDenied:
        msg = RemoteUpdateAccessDenied;
        break;
    case update::UpdateDownloadStatus::AntivirusBlocked:
        msg = RemoteUpdateAntivirusBlocked;
        break;
    case update::UpdateDownloadStatus::WriteFailed:
    case update::UpdateDownloadStatus::Ok:
    default:
        msg = RemoteUpdateFailed;
        break;
    }

    auto view = DescribeWithOverlay(request.game_directory, request.language, release_pkg, *work->remote_cache);
    view.pending_join_lobby_id = work->pending_join_lobby_id;
    view.status = FormatLauncherTagMessage(request.language, msg, work->release.tag);
    view.status_kind = kind;
    work->window->post_state(std::move(view));
    return 0;
}

DWORD WINAPI RunAction(void* data) {
    std::unique_ptr<Work> work(static_cast<Work*>(data));
    const auto& request = work->request;
    if (request.action == LauncherAction::JoinLobby) {
        const JoinOutcome outcome = JoinLobbySession(
            request.game_directory, work->media, work->join_lobby_id, work->cancel);
        auto view = DescribeWithOverlay(request.game_directory, request.language,
                                        work->package.Stage().release, work->remote_cache);
        view.status = LauncherMessageText(request.language, outcome.message);
        view.status_kind = outcome.kind;
        work->window.post_state(std::move(view));
        return 0;
    }
    LauncherMessage message = Failed;
    if (request.action == LauncherAction::Play) {
        message = StartGame(request.game_directory, work->media, work->cancel);
    } else if (ApplyLauncherAction(request.action, request.game_directory, request.remove_settings, work->package)) {
        message = request.action == LauncherAction::Remove ? Removed : Applied;
    }
    auto view = DescribeWithOverlay(request.game_directory, request.language,
                                    work->package.Stage().release, work->remote_cache);
    if (message == Applied && work->pending_join_lobby_id != 0u &&
        InstallReadinessFromView(view) == LauncherInstallReadiness::ReadyToPlay) {
        view.join_input_text = lss_network::FormatLobbyCodeHexW(work->pending_join_lobby_id);
        view.sync_join_input = true;
        view.auto_trigger_join = true;
        view.status = LauncherMessageText(request.language, JoinWaitingForSteam);
        view.status_kind = LauncherStatus::Ready;
        work->window.post_state(std::move(view));
        return 0;
    }
    if (work->pending_join_lobby_id != 0u && request.action != LauncherAction::Remove) {
        view.pending_join_lobby_id = work->pending_join_lobby_id;
    }
    if (message == Applied && !work->post_update_tag.empty()) {
        if (view.status_kind != LauncherStatus::Warning) {
            view.status = FormatLauncherTagMessage(request.language, RemoteUpdateApplied, work->post_update_tag);
            view.status_kind = LauncherStatus::Ready;
        }
    } else if (message != Applied || view.status_kind != LauncherStatus::Warning) {
        view.status = LauncherMessageText(request.language, message);
        view.status_kind = message == Applied || message == Removed || message == Playing
            ? LauncherStatus::Ready : LauncherStatus::Error;
    }
    work->window.post_state(std::move(view));
    return 0;
}

int QuietOperation(int count, wchar_t** args, install::LauncherPackageSnapshot& package) {
    if (count < 4 || wcscmp(args[1], L"--game-root")) return -1;
    LauncherAction action;
    if (count == 4 && !wcscmp(args[3], L"--install-only")) action = LauncherAction::Install;
    else if (count == 4 && !wcscmp(args[3], L"--repair-only")) action = LauncherAction::Reinstall;
    else if (count == 5 && !wcscmp(args[3], L"--uninstall") &&
             (!wcscmp(args[4], L"--keep-settings") || !wcscmp(args[4], L"--delete-settings")))
        action = LauncherAction::Remove;
    else return 2;
    const bool delete_settings = action == LauncherAction::Remove && !wcscmp(args[4], L"--delete-settings");
    const auto removal_root = InstalledRemovalRoot(action, args[2]);
    const bool applied = !removal_root.empty()
        ? ScheduleRemoval(removal_root, delete_settings, std::nullopt, package)
        : ApplyLauncherAction(action, args[2], delete_settings, package);
    return applied ? 0 : 3;
}

void OfferManualReleaseDownload(HWND owner, LauncherLanguage language, const std::wstring& release_url) {
    if (release_url.empty()) return;
    if (MessageBoxW(owner, LauncherManualDownloadPromptText(language), kTitle,
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON1) == IDYES) {
        ShellExecuteW(owner, L"open", release_url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

} // namespace

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int) {
    int count = 0;
    wchar_t** args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!args) return 2;
    install::LauncherPackageSnapshot package;
    const bool verified = package.Load(GetModuleHandleW(nullptr), lss_launcher_resources::kFiles,
                                       ARRAYSIZE(lss_launcher_resources::kFiles), kReleaseGeneration);
    const int maintenance = RunLauncherSelfRemoval(count, args, [&](const char* sha256) {
        return verified && !std::strcmp(package.Stage().release->files[install::kLauncherIndex].sha256, sha256);
    }, [&](const LauncherRemovalRequest& request) {
        const bool result = ApplyLauncherAction(LauncherAction::Remove, request.game_root, request.delete_settings,
                                                package);
        if (request.feedback) {
            MessageBoxW(nullptr, LauncherMessageText(*request.feedback, result ? Removed : Failed), kTitle,
                        MB_OK | (result ? MB_ICONINFORMATION : MB_ICONERROR));
        }
        return result;
    });
    if (maintenance >= 0) {
        LocalFree(static_cast<void*>(args));
        return maintenance;
    }

    update::PostUpdateOptions post_update{};
    if (!update::ParsePostUpdateArgs(count, args, &post_update)) {
        LocalFree(static_cast<void*>(args));
        return 2;
    }
    if (post_update.elevated_apply) {
        LocalFree(static_cast<void*>(args));
        return update::ExecuteElevatedApply(post_update, &InstallForElevatedUpdate, &package);
    }

    const int quiet = post_update.active ? -1 : QuietOperation(count, args, package);
    LocalFree(static_cast<void*>(args));
    if (quiet >= 0) return quiet;
    const auto* release = package.Stage().release;

    if (post_update.active) {
        update::WaitForParentAndCleanupOld(post_update.wait_parent_handle, post_update.cleanup_old_path);
    }
    update::SweepStaleUpdateArtifacts(RunningExecutablePath());

    LaunchMediaOptions media{};
    if (post_update.active) {
        if (post_update.has_media_flags) {
            media.skip_movies = post_update.skip_movies;
            media.disable_sound = post_update.disable_sound;
            media.windowed = post_update.windowed;
            media.background = post_update.background;
            media.target_display = post_update.target_display;
        }
        media.join_uri = post_update.join_uri;
    } else if (!ParseLaunchMediaOptions(GetCommandLineW(), &media)) {
        return 2;
    }

    uint32_t startup_join_lobby_id = 0u;
    std::wstring startup_canonical_uri;
    bool startup_wrong_mod = false;
    if (!media.join_uri.empty()) {
        const auto parsed = lss_network::ParseStrictJoinUriW(media.join_uri, kCurrentModTarget);
        if (parsed.ok()) {
            startup_join_lobby_id = parsed.platform_lobby_id;
            startup_canonical_uri = lss_network::FormatCustomJoinUriW(kCurrentModTarget, startup_join_lobby_id);
        } else if (parsed.error == lss_network::InviteParseError::kWrongMod) {
            startup_wrong_mod = true;
        } else {
            return 2;
        }
    }

    auto directory = InstalledGameRoot(kLauncherProfile);
    SelfHealInstalledUriProtocol(directory);
    if (post_update.active && !post_update.apply_game_root.empty()) {
        directory = post_update.apply_game_root;
    }

    HANDLE instance_mutex = CreateMutexW(nullptr, FALSE, kSingleInstanceMutex);
    const bool already_running = instance_mutex && GetLastError() == ERROR_ALREADY_EXISTS;
    if (already_running) {
        bool forwarded = false;
        for (int attempt = 0; attempt < 30 && !forwarded; ++attempt) {
            if (startup_join_lobby_id != 0u) {
                forwarded = ForwardJoinUriToExistingWindow(kLauncherTheme, startup_canonical_uri);
            } else if (startup_wrong_mod) {
                forwarded = ForwardJoinUriToExistingWindow(kLauncherTheme, media.join_uri);
            } else if (!media.background) {
                forwarded = FocusExistingLauncherWindow(kLauncherTheme);
            } else {
                break;
            }
            if (!forwarded) Sleep(50u);
        }
        if (forwarded) {
            CloseHandle(instance_mutex);
            return 0;
        }
    }

    if (directory.empty()) {
        const auto discovered = DiscoverSteamGames();
        if (discovered.games.size() == 1) directory = discovered.games.front().root;
    }

    LauncherLanguage initial_language = LauncherLanguage::English;
    if (post_update.active && post_update.language_index >= 0 &&
        post_update.language_index < static_cast<int>(LauncherLanguage::Count)) {
        initial_language = static_cast<LauncherLanguage>(post_update.language_index);
    }

    PendingJoinState pending_join{};
    RemoteUpdateCache remote_update_cache{};
    std::atomic<bool> download_cancel{false};
    std::atomic<bool> shutdown_requested{false};
    BgCheckShared* bg_check_shared = nullptr;
    HANDLE bg_check_thread = nullptr;
    bool startup_check_dispatched = false;
    HANDLE worker = nullptr;

    const auto worker_is_running = [&]() -> bool {
        return worker != nullptr && WaitForSingleObject(worker, 0u) == WAIT_TIMEOUT;
    };
    const auto close_worker = [&] {
        if (!worker) return;
        WaitForSingleObject(worker, INFINITE);
        CloseHandle(worker);
        worker = nullptr;
    };
    const auto stop_background_check = [&] {
        if (!bg_check_shared) return;
        bg_check_shared->cancel.store(true, std::memory_order_release);
        AcquireSRWLockExclusive(&bg_check_shared->lock);
        bg_check_shared->target_hwnd = nullptr;
        ReleaseSRWLockExclusive(&bg_check_shared->lock);
        if (bg_check_thread) {
            (void)WaitForSingleObject(bg_check_thread, 150u);
            CloseHandle(bg_check_thread);
            bg_check_thread = nullptr;
        }
        bg_check_shared->Release();
        bg_check_shared = nullptr;
    };

    auto initial_view = Describe(std::move(directory), initial_language, release, true);
    bool need_post_update_apply = post_update.active && !post_update.apply_game_root.empty() &&
        !(initial_view.primary_action == LauncherPrimaryAction::Play && initial_view.can_use_primary) &&
        !initial_view.waiting_for_game_exit;
    if (need_post_update_apply) {
        if (startup_join_lobby_id != 0u) {
            const std::wstring code = lss_network::FormatLobbyCodeHexW(startup_join_lobby_id);
            pending_join.set(startup_join_lobby_id, code);
            initial_view.pending_join_lobby_id = startup_join_lobby_id;
            initial_view.join_input_text = code;
            initial_view.sync_join_input = true;
        }
        initial_view.busy = true;
        initial_view.status = FormatLauncherTagMessage(initial_language, RemoteUpdateVerifying,
                                                       post_update.updated_tag);
        initial_view.status_kind = LauncherStatus::Normal;
    } else if (startup_join_lobby_id != 0u) {
        initial_view.join_input_text = lss_network::FormatLobbyCodeHexW(startup_join_lobby_id);
        initial_view.sync_join_input = true;
        initial_view.auto_trigger_join = true;
    } else if (startup_wrong_mod) {
        initial_view.status = LauncherMessageText(initial_language, kWrongModMessage);
        initial_view.status_kind = LauncherStatus::Error;
    } else if (post_update.active && !post_update.updated_tag.empty() &&
               initial_view.status_kind != LauncherStatus::Warning &&
               initial_view.status_kind != LauncherStatus::Error) {
        const bool ready_to_play = initial_view.primary_action == LauncherPrimaryAction::Play &&
            initial_view.can_use_primary;
        initial_view.status = FormatLauncherTagMessage(
            initial_language,
            ready_to_play ? RemoteUpdateApplied : RemoteUpdateLauncherApplied,
            post_update.updated_tag);
        initial_view.status_kind = LauncherStatus::Ready;
    }

    const auto handler = [&](LauncherWindow& window, const LauncherRequest& request) {
        if (request.action == LauncherAction::WindowClosing) {
            shutdown_requested.store(true, std::memory_order_release);
            download_cancel.store(true, std::memory_order_release);
            stop_background_check();
            close_worker();
            return;
        }
        if (request.action == LauncherAction::CancelRemoteUpdate) {
            download_cancel.store(true, std::memory_order_release);
            auto view = Describe(request.game_directory, request.language, release);
            view.busy = true;
            view.can_cancel = false;
            view.status = LauncherMessageText(request.language, RemoteUpdateCancelled);
            view.status_kind = LauncherStatus::Warning;
            window.set_state(std::move(view));
            return;
        }
        if (request.action == LauncherAction::RemoteUpdateCheckDone) {
            update::RemoteReleaseInfo found_info{};
            bool ok = false;
            if (bg_check_shared) {
                AcquireSRWLockShared(&bg_check_shared->lock);
                ok = bg_check_shared->ok && bg_check_shared->result.found;
                if (ok) found_info = bg_check_shared->result;
                ReleaseSRWLockShared(&bg_check_shared->lock);
            }
            if (ok) {
                remote_update_cache.SetFound(found_info);
                if (!worker_is_running()) {
                    close_worker();
                    auto view = DescribeWithOverlay(request.game_directory, request.language,
                                                    release, remote_update_cache);
                    view.pending_join_lobby_id = pending_join.lobby_id;
                    if (pending_join.has_pending() &&
                        InstallReadinessFromView(view) != LauncherInstallReadiness::ReadyToPlay) {
                        view.status = LauncherMessageText(
                            request.language,
                            PendingJoinMessageForReadiness(InstallReadinessFromView(view)));
                        view.status_kind = LauncherStatus::Warning;
                    }
                    window.set_state(std::move(view));
                }
            }
            return;
        }
        if (request.action == LauncherAction::StartupCheck) {
            if (startup_check_dispatched) return;
            startup_check_dispatched = true;
            if (need_post_update_apply) {
                need_post_update_apply = false;
                close_worker();
                LauncherRequest apply_req = request;
                apply_req.action = LauncherAction::Install;
                apply_req.game_directory = post_update.apply_game_root;
                auto* work = new (std::nothrow) Work{
                    window, std::move(apply_req), media, package, remote_update_cache,
                    0u, pending_join.lobby_id, post_update.updated_tag
                };
                if (work) worker = CreateThread(nullptr, 0, RunAction, work, 0, nullptr);
                if (worker) return;
                delete work;
                auto view = DescribeWithOverlay(post_update.apply_game_root, request.language,
                                                release, remote_update_cache);
                view.pending_join_lobby_id = pending_join.lobby_id;
                view.status = FormatLauncherTagMessage(request.language, RemoteUpdateFailed, post_update.updated_tag);
                view.status_kind = LauncherStatus::Error;
                window.set_state(std::move(view));
                return;
            }
            if (!post_update.active && !bg_check_shared) {
                auto* shared = new (std::nothrow) BgCheckShared{};
                if (shared) {
                    shared->target_hwnd = window.hwnd();
                    shared->AddRef(); // worker thread reference
                    HANDLE thread = CreateThread(nullptr, 0, RunBackgroundUpdateCheck, shared, 0, nullptr);
                    if (thread) {
                        bg_check_shared = shared;
                        bg_check_thread = thread;
                    } else {
                        delete shared;
                    }
                }
            }
            return;
        }
        if (request.action == LauncherAction::RemoteUpdateReadyToSwap) {
            close_worker();
            update::SelfUpdateLaunchParams params{};
            bool needs_elevation = false;
            std::wstring release_url;
            if (!remote_update_cache.TakePendingSwap(&params, &needs_elevation, &release_url)) return;

            const auto ensure_instance_mutex = [&] {
                if (!instance_mutex) {
                    instance_mutex = CreateMutexW(nullptr, FALSE, kSingleInstanceMutex);
                }
            };
            auto restore_with_error = [&](LauncherMessage msg, LauncherStatus kind, bool offer_manual) {
                ensure_instance_mutex();
                if (!params.staged_exe_path.empty()) {
                    DeleteFileW(params.staged_exe_path.c_str());
                }
                remote_update_cache.Dismiss();
                auto view = DescribeWithOverlay(request.game_directory, request.language,
                                                release, remote_update_cache);
                view.pending_join_lobby_id = pending_join.lobby_id;
                view.status = FormatLauncherTagMessage(request.language, msg, params.updated_tag);
                view.status_kind = kind;
                window.set_state(std::move(view));
                if (offer_manual) {
                    OfferManualReleaseDownload(window.hwnd(), request.language, release_url);
                }
            };
            auto abort_game_running = [&] {
                ensure_instance_mutex();
                if (!params.staged_exe_path.empty()) {
                    DeleteFileW(params.staged_exe_path.c_str());
                }
                auto view = DescribeWithOverlay(request.game_directory, request.language,
                                                release, remote_update_cache);
                view.pending_join_lobby_id = pending_join.lobby_id;
                view.waiting_for_game_exit = true;
                view.can_use_primary = false;
                view.status = LauncherMessageText(request.language, RemoteUpdateCloseGameFirst);
                view.status_kind = LauncherStatus::Warning;
                window.set_state(std::move(view));
            };

            if (download_cancel.load(std::memory_order_acquire)) {
                restore_with_error(RemoteUpdateCancelled, LauncherStatus::Warning, false);
                return;
            }
            if (IsGameRunningNow()) {
                abort_game_running();
                return;
            }

            if (!needs_elevation) {
                auto restarting = Describe(request.game_directory, request.language, release);
                restarting.busy = true;
                restarting.status = LauncherMessageText(request.language, RemoteUpdateRestarting);
                restarting.status_kind = LauncherStatus::Normal;
                window.set_state(std::move(restarting));

                const auto swap_status = update::SwapSelfAndRestart(params, &instance_mutex);
                if (swap_status == update::SelfUpdateSwapStatus::Restarted) {
                    PostQuitMessage(0);
                    return;
                }
                ensure_instance_mutex();
                if (swap_status == update::SelfUpdateSwapStatus::AntivirusBlocked) {
                    restore_with_error(RemoteUpdateAntivirusBlocked, LauncherStatus::Error, true);
                    return;
                }
                if (swap_status == update::SelfUpdateSwapStatus::Failed) {
                    restore_with_error(RemoteUpdateFailed, LauncherStatus::Error, false);
                    return;
                }
                // SelfUpdateSwapStatus::NeedElevation: ensure staged path ends with .exe for ShellExecuteExW("runas").
                if (!EndsWithExeInsensitive(params.staged_exe_path)) {
                    const std::wstring exe_stage = update::ResolveStagingExePath(params.self_exe_path, true);
                    if (exe_stage.empty() || !MoveFileExW(params.staged_exe_path.c_str(), exe_stage.c_str(),
                                                          MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
                        restore_with_error(RemoteUpdateAccessDenied, LauncherStatus::Error, true);
                        return;
                    }
                    params.staged_exe_path = exe_stage;
                }
            }

            if (MessageBoxW(window.hwnd(), LauncherElevationConfirmText(request.language), kTitle,
                            MB_OKCANCEL | MB_ICONINFORMATION) != IDOK) {
                restore_with_error(RemoteUpdateCancelled, LauncherStatus::Warning, true);
                return;
            }
            if (download_cancel.load(std::memory_order_acquire)) {
                restore_with_error(RemoteUpdateCancelled, LauncherStatus::Warning, false);
                return;
            }
            if (IsGameRunningNow()) {
                abort_game_running();
                return;
            }
            bool user_cancelled = false;
            const bool elevated_ok = update::RunElevatedApplyHelper(window.hwnd(), params, &user_cancelled);
            if (!params.staged_exe_path.empty()) {
                DeleteFileW(params.staged_exe_path.c_str());
                params.staged_exe_path.clear();
            }
            if (!elevated_ok) {
                restore_with_error(
                    user_cancelled ? RemoteUpdateCancelled : RemoteUpdateAccessDenied,
                    user_cancelled ? LauncherStatus::Warning : LauncherStatus::Error,
                    true);
                return;
            }
            const std::wstring cleanup_old = params.self_exe_path + L".old";
            if (update::RestartUpdatedLauncher(params, cleanup_old, &instance_mutex)) {
                PostQuitMessage(0);
                return;
            }
            ensure_instance_mutex();
            remote_update_cache.Dismiss();
            auto view = DescribeWithOverlay(request.game_directory, request.language, release, remote_update_cache);
            view.pending_join_lobby_id = pending_join.lobby_id;
            view.status = FormatLauncherTagMessage(request.language, RemoteUpdateApplied, params.updated_tag);
            view.status_kind = LauncherStatus::Ready;
            window.set_state(std::move(view));
            return;
        }

        close_worker();
        if (request.action == LauncherAction::GameSessionPoll) {
            if (CheckSteamGameIdle(nullptr) == SteamGameState::Idle) {
                auto view = DescribeWithOverlay(request.game_directory, request.language,
                                                release, remote_update_cache);
                view.pending_join_lobby_id = pending_join.lobby_id;
                window.set_state(std::move(view));
            }
            return;
        }
        if (request.action == LauncherAction::GameDirectoryChanged ||
            request.action == LauncherAction::LanguageChanged || request.action == LauncherAction::Refresh) {
            auto view = DescribeWithOverlay(request.game_directory, request.language,
                                            release, remote_update_cache);
            view.pending_join_lobby_id = pending_join.lobby_id;
            if (pending_join.has_pending() &&
                InstallReadinessFromView(view) != LauncherInstallReadiness::ReadyToPlay) {
                view.status = LauncherMessageText(request.language,
                                                  PendingJoinMessageForReadiness(InstallReadinessFromView(view)));
                view.status_kind = LauncherStatus::Warning;
            }
            window.set_state(std::move(view));
            return;
        }
        if (request.action == LauncherAction::RemoteUpdate) {
            update::RemoteReleaseInfo active_release{};
            if (!remote_update_cache.GetActive(&active_release)) {
                auto view = DescribeWithOverlay(request.game_directory, request.language,
                                                release, remote_update_cache);
                window.set_state(std::move(view));
                return;
            }
            if (IsGameRunningNow()) {
                auto view = DescribeWithOverlay(request.game_directory, request.language,
                                                release, remote_update_cache);
                view.waiting_for_game_exit = true;
                view.can_use_primary = false;
                view.status = LauncherMessageText(request.language, RemoteUpdateCloseGameFirst);
                view.status_kind = LauncherStatus::Warning;
                window.set_state(std::move(view));
                return;
            }
            download_cancel.store(false, std::memory_order_release);
            auto view = Describe(request.game_directory, request.language, release);
            view.busy = true;
            view.can_cancel = true;
            view.has_progress = false;
            view.progress_fraction = 0.0f;
            view.pending_join_lobby_id = pending_join.lobby_id;
            view.status = FormatLauncherTagMessage(request.language, RemoteUpdateDownloading, active_release.tag);
            view.status_kind = LauncherStatus::Normal;
            LauncherViewState base_view = view;
            window.set_state(std::move(view));

            auto* work = new (std::nothrow) DownloadWork{
                &window, request, media, &package, &remote_update_cache,
                std::move(active_release), &download_cancel, pending_join.lobby_id, std::move(base_view)
            };
            if (work) worker = CreateThread(nullptr, 0, RunDownloadUpdate, work, 0, nullptr);
            if (worker) return;
            delete work;
            remote_update_cache.Dismiss();
            auto fail_view = DescribeWithOverlay(request.game_directory, request.language,
                                                 release, remote_update_cache);
            fail_view.pending_join_lobby_id = pending_join.lobby_id;
            fail_view.status = LauncherMessageText(request.language, Failed);
            fail_view.status_kind = LauncherStatus::Error;
            window.set_state(std::move(fail_view));
            return;
        }
        if (request.action == LauncherAction::JoinLobby || request.action == LauncherAction::JoinUriReceived) {
            const auto parsed = request.action == LauncherAction::JoinUriReceived
                ? lss_network::ParseStrictJoinUriW(request.join_input, kCurrentModTarget)
                : lss_network::ParseLobbyInviteInputW(request.join_input, kCurrentModTarget);
            auto view = DescribeWithOverlay(request.game_directory, request.language,
                                            release, remote_update_cache);
            const auto readiness = InstallReadinessFromView(view);
            const LauncherJoinPlan plan = PlanLauncherJoin(
                parsed.ok(),
                parsed.error == lss_network::InviteParseError::kWrongMod,
                parsed.platform_lobby_id,
                readiness);
            if (plan.kind == LauncherJoinPlanKind::RejectInvalidInput ||
                plan.kind == LauncherJoinPlanKind::RejectWrongMod) {
                view.pending_join_lobby_id = pending_join.lobby_id;
                view.status = LauncherMessageText(
                    request.language,
                    plan.kind == LauncherJoinPlanKind::RejectWrongMod ? kWrongModMessage : JoinInvalidInput);
                view.status_kind = LauncherStatus::Error;
                window.set_state(std::move(view));
                return;
            }
            const std::wstring code = lss_network::FormatLobbyCodeHexW(plan.lobby_id);
            if (plan.retain_pending) {
                pending_join.set(plan.lobby_id, code);
                view.pending_join_lobby_id = plan.lobby_id;
                view.join_input_text = code;
                view.sync_join_input = true;
                view.status = LauncherMessageText(request.language, PendingJoinMessageForReadiness(readiness));
                view.status_kind = LauncherStatus::Warning;
                window.set_state(std::move(view));
                return;
            }
            pending_join.clear();
            view.busy = true;
            view.join_input_text = code;
            view.sync_join_input = true;
            const bool game_running = !FindRunningGameProcessIds().empty();
            view.status = LauncherMessageText(request.language,
                                              game_running ? JoinRunningGame : JoinWaitingForSteam);
            view.status_kind = LauncherStatus::Normal;
            window.set_state(std::move(view));
            LauncherRequest join_req = request;
            join_req.action = LauncherAction::JoinLobby;
            join_req.join_input = code;
            auto* work = new (std::nothrow) Work{
                window, std::move(join_req), media, package, remote_update_cache,
                plan.lobby_id, 0u, {}, &shutdown_requested
            };
            if (work) worker = CreateThread(nullptr, 0, RunAction, work, 0, nullptr);
            if (worker) return;
            delete work;
            view = DescribeWithOverlay(request.game_directory, request.language, release, remote_update_cache);
            view.status = LauncherMessageText(request.language, Failed);
            view.status_kind = LauncherStatus::Error;
            window.set_state(std::move(view));
            return;
        }
        auto view = DescribeWithOverlay(request.game_directory, request.language, release, remote_update_cache);
        if (request.action == LauncherAction::Remove) {
            pending_join.clear();
        }
        const auto removal_root = InstalledRemovalRoot(request.action, request.game_directory);
        if (!removal_root.empty()) {
            if (ScheduleRemoval(removal_root, request.remove_settings, request.language, package)) {
                PostQuitMessage(0);
                return;
            }
            view.status = LauncherMessageText(request.language, Failed);
            view.status_kind = LauncherStatus::Error;
            window.set_state(std::move(view));
            return;
        }
        const uint32_t pending_for_install =
            (request.action == LauncherAction::Install || request.action == LauncherAction::Reinstall)
            ? pending_join.lobby_id : 0u;
        view.busy = true;
        view.pending_join_lobby_id = pending_for_install;
        view.status = LauncherMessageText(request.language, Busy);
        window.set_state(std::move(view));
        const std::atomic<bool>* action_cancel =
            request.action == LauncherAction::Play ? &shutdown_requested : nullptr;
        auto* work = new (std::nothrow) Work{
            window, request, media, package, remote_update_cache, 0u, pending_for_install, {}, action_cancel
        };
        if (work) worker = CreateThread(nullptr, 0, RunAction, work, 0, nullptr);
        if (worker) return;
        delete work;
        view = DescribeWithOverlay(request.game_directory, request.language, release, remote_update_cache);
        view.pending_join_lobby_id = pending_join.lobby_id;
        view.status = LauncherMessageText(request.language, Failed);
        view.status_kind = LauncherStatus::Error;
        window.set_state(std::move(view));
    };

    const int code = run_launcher_window(instance, kTitle, std::move(initial_view), handler,
        media.background, media.target_display);
    shutdown_requested.store(true, std::memory_order_release);
    stop_background_check();
    close_worker();
    if (instance_mutex) CloseHandle(instance_mutex);
    return code;
}
