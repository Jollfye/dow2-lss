#ifndef LSS_LAUNCHER_UPDATE_LAUNCHER_SELF_UPDATE_H
#define LSS_LAUNCHER_UPDATE_LAUNCHER_SELF_UPDATE_H

#include <windows.h>

#include <cstdint>
#include <string>

namespace lss_launcher::update {

inline constexpr wchar_t kPostUpdateArg[] = L"--lss-post-update";
inline constexpr wchar_t kElevatedApplyArg[] = L"--lss-elevated-apply";

struct PostUpdateOptions {
    bool active{false};
    bool elevated_apply{false};
    uintptr_t wait_parent_handle{0u};
    std::wstring cleanup_old_path;
    std::wstring target_exe_path;
    std::wstring staged_exe_path;
    std::wstring apply_game_root;
    std::wstring updated_tag;
    std::wstring join_uri;
    int language_index{-1};
    bool has_media_flags{false};
    bool skip_movies{false};
    bool disable_sound{false};
    bool windowed{false};
    bool background{false};
    unsigned target_display{0u};
};

enum class SelfUpdateSwapStatus {
    Restarted,
    NeedElevation,
    Failed,
    AntivirusBlocked
};

struct SelfUpdateLaunchParams {
    std::wstring self_exe_path;
    std::wstring staged_exe_path;
    std::wstring apply_game_root;
    std::wstring updated_tag;
    std::wstring join_uri;
    int language_index{0};
    bool skip_movies{false};
    bool disable_sound{false};
    bool windowed{false};
    bool background{false};
    unsigned target_display{0u};
};

// Parses `--lss-post-update` or `--lss-elevated-apply` pre-UI arguments.
// Returns true with `out->active == false` for normal launches.
// Returns false (fail closed) if a post-update/elevated-apply mode has malformed arguments.
bool ParsePostUpdateArgs(int argc, wchar_t** argv, PostUpdateOptions* out);

// Best-effort startup cleanup of stale `<exe_path>.old` and `<exe_path>.new` artifacts.
void SweepStaleUpdateArtifacts(const std::wstring& exe_path);

// Waits for the inherited parent process handle (bounded timeout) so the previous image
// is unmapped, closes the handle, and deletes `cleanup_old_path` with brief retries.
void WaitForParentAndCleanupOld(uintptr_t wait_parent_handle, const std::wstring& cleanup_old_path);

// Resolves a safe staging path for the downloaded launcher EXE:
// - Default: `<self_exe_path>.new` (same volume/directory for atomic rename & AV hygiene).
// - Fallback (when `use_local_appdata_fallback` is true or `<self_dir>` is non-writable):
//   `%LOCALAPPDATA%\LastStandSolo\update\<exe_leaf>` (ends in `.exe` so `ShellExecuteW("runas")` works).
std::wstring ResolveStagingExePath(const std::wstring& self_exe_path,
                                   bool use_local_appdata_fallback,
                                   bool* used_fallback = nullptr);

// Releases `*single_instance_mutex` (if non-null and non-empty), duplicates the current process
// handle with SYNCHRONIZE via PROC_THREAD_ATTRIBUTE_HANDLE_LIST, and launches `params.self_exe_path`
// with `--lss-post-update` and forwarded state/media flags.
bool RestartUpdatedLauncher(const SelfUpdateLaunchParams& params,
                            const std::wstring& cleanup_old_path,
                            HANDLE* single_instance_mutex);

// Atomically swaps `params.self_exe_path` -> `.old` and `params.staged_exe_path` -> `params.self_exe_path`
// (rolling back on partial failure), releases `*single_instance_mutex`, and restarts the updated EXE.
SelfUpdateSwapStatus SwapSelfAndRestart(const SelfUpdateLaunchParams& params,
                                        HANDLE* single_instance_mutex);

// Invokes `ShellExecuteExW` with `runas` on `params.staged_exe_path` strictly for the local
// verified file swap + optional `install::Install`. Waits for exit and returns true iff exit code == 0.
// Sets `*user_cancelled = true` when UAC is declined (`ERROR_CANCELLED`).
bool RunElevatedApplyHelper(HWND owner,
                            const SelfUpdateLaunchParams& params,
                            bool* user_cancelled);

// Executes `--lss-elevated-apply`: copies `opts.staged_exe_path` beside `opts.target_exe_path`,
// verifies exact copy, atomically swaps `target` -> `.old` and new -> `target` (rolling back on error),
// schedules reboot cleanup of `.old` if still locked, and runs `install_fn(opts.apply_game_root, ctx)`
// when `opts.apply_game_root` is non-empty. Returns 0 on success.
int ExecuteElevatedApply(const PostUpdateOptions& opts,
                         bool (*install_fn)(const std::wstring& game_root, void* ctx),
                         void* ctx);

} // namespace lss_launcher::update

#endif // LSS_LAUNCHER_UPDATE_LAUNCHER_SELF_UPDATE_H
