#ifndef LSS_LAUNCHER_UPDATE_GITHUB_RELEASE_CLIENT_H
#define LSS_LAUNCHER_UPDATE_GITHUB_RELEASE_CLIENT_H

#include "release_update_protocol.h"

#include <atomic>
#include <cstdint>
#include <string>

namespace lss_launcher::update {

enum class UpdateDownloadStatus {
    Ok,
    Cancelled,
    NetworkError,
    ChecksumMismatch,
    ArchiveInvalid,
    WriteFailed,
    AccessDenied,
    AntivirusBlocked
};

struct DownloadProgress {
    uint64_t bytes_done{0u};
    uint64_t bytes_total{0u};
};

using ProgressCallback = void (*)(const DownloadProgress&, void* context);

// Performs a lightweight WinHTTP HEAD probe (redirects disabled) against GitHub
// `/releases/latest` (or `probe_url_override` in loopback tests). Never touches the
// rate-limited REST API.
// Returns true iff the HTTP probe completed cleanly; `out->found` is true iff a strictly
// newer stable `vX.Y.Z` release is published. Returns false on network/offline/cancel errors.
bool CheckLatestRelease(const SemanticVersion& current,
                        const std::atomic<bool>* cancel,
                        RemoteReleaseInfo* out,
                        const wchar_t* probe_url_override = nullptr);

// Downloads `SHA256SUMS.txt` and `zip_asset_name` pinned to `release.version`
// (or relative to `base_url_override` in loopback tests), verifies the archive SHA-256
// (and optional EXE SHA-256 if present in `SHA256SUMS.txt`), extracts `expected_exe_entry`
// in-process with zlib raw inflate, validates PE32 x86 headers, and writes `staged_exe_path`.
UpdateDownloadStatus DownloadAndExtractReleaseExe(const RemoteReleaseInfo& release,
                                                  const wchar_t* zip_asset_name,
                                                  const char* expected_exe_entry,
                                                  const std::wstring& staged_exe_path,
                                                  const std::atomic<bool>* cancel,
                                                  ProgressCallback on_progress,
                                                  void* progress_context,
                                                  const wchar_t* base_url_override = nullptr);

} // namespace lss_launcher::update

#endif // LSS_LAUNCHER_UPDATE_GITHUB_RELEASE_CLIENT_H
