#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif

#include "launcher_self_update.h"

#include "release_update_protocol.h"
#include "../../utils/windows_sha256.h"

#include <shellapi.h>

#include <cstring>
#include <cwchar>
#include <vector>

namespace lss_launcher::update {
namespace {

constexpr size_t kMaxArgChars = 512u;
constexpr size_t kMaxJoinUriChars = 128u;
constexpr DWORD kParentWaitTimeoutMs = 15000u;
constexpr DWORD kElevatedHelperTimeoutMs = 120000u;

class ScopedHandle {
public:
    explicit ScopedHandle(HANDLE handle = nullptr) : handle_(handle) {}
    ~ScopedHandle() { Reset(); }
    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;

    HANDLE get() const { return handle_; }
    explicit operator bool() const { return handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE; }
    void Reset(HANDLE handle = nullptr) {
        if (handle_ && handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
        handle_ = handle;
    }

private:
    HANDLE handle_;
};

std::wstring QuoteArgument(const std::wstring& value) {
    std::wstring out(1u, L'"');
    size_t slashes = 0u;
    for (wchar_t ch : value) {
        if (ch == L'\\') {
            ++slashes;
            continue;
        }
        out.append(ch == L'"' ? slashes * 2u + 1u : slashes, L'\\');
        out.push_back(ch);
        slashes = 0u;
    }
    out.append(slashes * 2u, L'\\');
    out.push_back(L'"');
    return out;
}

bool ValidNonEmptyArg(const wchar_t* text, size_t max_chars = kMaxArgChars) {
    if (!text || !*text) return false;
    size_t len = 0u;
    for (const wchar_t* p = text; *p; ++p) {
        if (*p < 32 || ++len > max_chars) return false;
    }
    return len > 0u;
}

bool IsDriveAbsolutePath(const std::wstring& path) {
    if (path.size() < 4u || path.size() > kMaxArgChars) return false;
    const wchar_t drive = path[0];
    const bool alpha = (drive >= L'A' && drive <= L'Z') || (drive >= L'a' && drive <= L'z');
    return alpha && path[1] == L':' && (path[2] == L'\\' || path[2] == L'/');
}

bool EndsWithIgnoreCaseW(const std::wstring& text, const wchar_t* suffix) {
    if (!suffix) return false;
    const size_t slen = std::wcslen(suffix);
    if (text.size() < slen) return false;
    return CompareStringOrdinal(text.c_str() + (text.size() - slen), static_cast<int>(slen),
                                suffix, static_cast<int>(slen), TRUE) == CSTR_EQUAL;
}

std::wstring DirectoryOf(const std::wstring& path) {
    const size_t sep = path.find_last_of(L"\\/");
    if (sep == std::wstring::npos) return {};
    return path.substr(0u, sep == 2u && path[1] == L':' ? 3u : sep);
}

std::wstring LeafOf(const std::wstring& path) {
    const size_t sep = path.find_last_of(L"\\/");
    return sep == std::wstring::npos ? path : path.substr(sep + 1u);
}

bool ParseStrictUintPtr(const wchar_t* text, uintptr_t* out) {
    if (!text || !*text || !out) return false;
    uintptr_t val = 0u;
    for (const wchar_t* p = text; *p; ++p) {
        if (*p < L'0' || *p > L'9') return false;
        const uintptr_t d = static_cast<uintptr_t>(*p - L'0');
        if (val > (static_cast<uintptr_t>(-1) - d) / 10u) return false;
        val = val * 10u + d;
    }
    if (val == 0u || val == static_cast<uintptr_t>(-1)) return false;
    *out = val;
    return true;
}

bool ParseStrictRangeUint(const wchar_t* text, unsigned min_val, unsigned max_val, unsigned* out) {
    if (!text || !*text || !out) return false;
    if (text[0] == L'0' && text[1] != L'\0') return false;
    unsigned val = 0u;
    for (const wchar_t* p = text; *p; ++p) {
        if (*p < L'0' || *p > L'9') return false;
        const unsigned d = static_cast<unsigned>(*p - L'0');
        if (val > (max_val - d) / 10u) return false;
        val = val * 10u + d;
    }
    if (val < min_val || val > max_val) return false;
    *out = val;
    return true;
}

bool DeletePlainFileIfPresent(const std::wstring& path) {
    if (path.empty()) return true;
    const DWORD attr = GetFileAttributesW(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) {
        const DWORD err = GetLastError();
        return err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND;
    }
    if (attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    if (attr & FILE_ATTRIBUTE_READONLY) {
        (void)SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
    }
    if (DeleteFileW(path.c_str())) return true;
    const DWORD err = GetLastError();
    return err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND;
}

bool DirectoryIsWritable(const std::wstring& dir) {
    if (dir.empty()) return false;
    const DWORD attr = GetFileAttributesW(dir.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY) ||
        (attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
        return false;
    }
    std::wstring probe = dir;
    if (probe.back() != L'\\' && probe.back() != L'/') probe.push_back(L'\\');
    probe += L".lss_update_probe_";
    probe += std::to_wstring(GetCurrentProcessId());
    probe += L"_";
    probe += std::to_wstring(GetTickCount());
    probe += L".tmp";

    const HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE | DELETE, 0u, nullptr, CREATE_NEW,
                                 FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_TEMPORARY |
                                     FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT,
                                 nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

bool EnsurePlainDirectory(const std::wstring& dir) {
    if (dir.empty()) return false;
    if (!CreateDirectoryW(dir.c_str(), nullptr)) {
        if (GetLastError() != ERROR_ALREADY_EXISTS) return false;
    }
    const DWORD attr = GetFileAttributesW(dir.c_str());
    return attr != INVALID_FILE_ATTRIBUTES &&
           (attr & FILE_ATTRIBUTE_DIRECTORY) != 0u &&
           (attr & FILE_ATTRIBUTE_REPARSE_POINT) == 0u;
}

std::wstring LocalFallbackUpdateDir() {
    wchar_t base[MAX_PATH * 2u] = {};
    DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", base, ARRAYSIZE(base));
    std::wstring root;
    if (len > 0u && len < ARRAYSIZE(base)) {
        root.assign(base, len);
    } else {
        len = GetTempPathW(ARRAYSIZE(base), base);
        if (len == 0u || len >= ARRAYSIZE(base)) return {};
        root.assign(base, len);
    }
    while (root.size() > 3u && (root.back() == L'\\' || root.back() == L'/')) {
        root.pop_back();
    }
    const std::wstring app_dir = root + L"\\LastStandSolo";
    const std::wstring update_dir = app_dir + L"\\update";
    if (!EnsurePlainDirectory(app_dir) || !EnsurePlainDirectory(update_dir)) return {};
    return update_dir;
}

bool HashFilePath(const std::wstring& path, char out_hex[65]) {
    if (!out_hex) return false;
    out_hex[0] = '\0';
    ScopedHandle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                  OPEN_EXISTING,
                                  FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN,
                                  nullptr));
    if (!file) return false;
    return lss::ui::Sha256HexOfFile(file.get(), out_hex);
}

SelfUpdateSwapStatus ClassifySwapError(DWORD err) {
    if (err == ERROR_VIRUS_INFECTED || err == ERROR_VIRUS_DELETED) {
        return SelfUpdateSwapStatus::AntivirusBlocked;
    }
    if (err == ERROR_ACCESS_DENIED) {
        return SelfUpdateSwapStatus::NeedElevation;
    }
    return SelfUpdateSwapStatus::Failed;
}

} // namespace

bool ParsePostUpdateArgs(int argc, wchar_t** argv, PostUpdateOptions* out) {
    if (!out) return false;
    *out = PostUpdateOptions{};
    if (argc < 2 || !argv || !argv[1]) return true;

    const bool is_post_update = std::wcscmp(argv[1], kPostUpdateArg) == 0;
    const bool is_elevated_apply = std::wcscmp(argv[1], kElevatedApplyArg) == 0;
    if (!is_post_update && !is_elevated_apply) return true;

    PostUpdateOptions parsed{};
    parsed.active = true;
    parsed.elevated_apply = is_elevated_apply;

    for (int i = 2; i < argc; ++i) {
        const wchar_t* arg = argv[i];
        if (!arg) return false;

        if (is_elevated_apply) {
            if (std::wcscmp(arg, L"--target-exe") == 0) {
                if (i + 1 >= argc || !ValidNonEmptyArg(argv[i + 1])) return false;
                parsed.target_exe_path = argv[++i];
            } else if (std::wcscmp(arg, L"--staged-exe") == 0) {
                if (i + 1 >= argc || !ValidNonEmptyArg(argv[i + 1])) return false;
                parsed.staged_exe_path = argv[++i];
            } else if (std::wcscmp(arg, L"--apply-game-root") == 0) {
                if (i + 1 >= argc || !ValidNonEmptyArg(argv[i + 1])) return false;
                parsed.apply_game_root = argv[++i];
            } else if (std::wcscmp(arg, L"--updated-tag") == 0) {
                if (i + 1 >= argc || !ValidNonEmptyArg(argv[i + 1], 64u)) return false;
                parsed.updated_tag = argv[++i];
            } else {
                return false;
            }
            continue;
        }

        // --lss-post-update options
        if (std::wcscmp(arg, L"--wait-pid-handle") == 0) {
            if (i + 1 >= argc || !ParseStrictUintPtr(argv[i + 1], &parsed.wait_parent_handle)) {
                return false;
            }
            ++i;
        } else if (std::wcscmp(arg, L"--cleanup-old") == 0) {
            if (i + 1 >= argc || !ValidNonEmptyArg(argv[i + 1])) return false;
            parsed.cleanup_old_path = argv[++i];
        } else if (std::wcscmp(arg, L"--apply-game-root") == 0) {
            if (i + 1 >= argc || !ValidNonEmptyArg(argv[i + 1])) return false;
            parsed.apply_game_root = argv[++i];
        } else if (std::wcscmp(arg, L"--updated-tag") == 0) {
            if (i + 1 >= argc || !ValidNonEmptyArg(argv[i + 1], 64u)) return false;
            parsed.updated_tag = argv[++i];
        } else if (std::wcscmp(arg, L"--join-uri") == 0) {
            if (i + 1 >= argc || !ValidNonEmptyArg(argv[i + 1], kMaxJoinUriChars)) return false;
            parsed.join_uri = argv[++i];
        } else if (std::wcscmp(arg, L"--language") == 0) {
            unsigned lang = 0u;
            if (i + 1 >= argc || !ParseStrictRangeUint(argv[i + 1], 0u, 9u, &lang)) return false;
            parsed.language_index = static_cast<int>(lang);
            ++i;
        } else if (std::wcscmp(arg, L"--no-movies") == 0) {
            parsed.skip_movies = true;
            parsed.has_media_flags = true;
        } else if (std::wcscmp(arg, L"--no-sound") == 0) {
            parsed.disable_sound = true;
            parsed.has_media_flags = true;
        } else if (std::wcscmp(arg, L"--window") == 0) {
            parsed.windowed = true;
            parsed.has_media_flags = true;
        } else if (std::wcscmp(arg, L"--background") == 0) {
            parsed.background = true;
            parsed.has_media_flags = true;
        } else if (std::wcscmp(arg, L"--display") == 0) {
            unsigned disp = 0u;
            if (i + 1 >= argc || !ParseStrictRangeUint(argv[i + 1], 1u, 16u, &disp)) return false;
            parsed.target_display = disp;
            parsed.has_media_flags = true;
            ++i;
        } else {
            return false;
        }
    }

    if (is_elevated_apply) {
        if (!IsDriveAbsolutePath(parsed.target_exe_path) ||
            !EndsWithIgnoreCaseW(parsed.target_exe_path, L".exe") ||
            !IsDriveAbsolutePath(parsed.staged_exe_path)) {
            return false;
        }
    }

    *out = std::move(parsed);
    return true;
}

void SweepStaleUpdateArtifacts(const std::wstring& exe_path) {
    if (exe_path.empty()) return;
    (void)DeletePlainFileIfPresent(exe_path + L".old");
    (void)DeletePlainFileIfPresent(exe_path + L".new");

    const std::wstring leaf = LeafOf(exe_path);
    if (leaf.empty()) return;
    wchar_t base[MAX_PATH * 2u] = {};
    const DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", base, ARRAYSIZE(base));
    if (len > 0u && len < ARRAYSIZE(base)) {
        std::wstring fallback_staged(base, len);
        while (fallback_staged.size() > 3u &&
               (fallback_staged.back() == L'\\' || fallback_staged.back() == L'/')) {
            fallback_staged.pop_back();
        }
        fallback_staged += L"\\LastStandSolo\\update\\";
        fallback_staged += leaf;
        if (CompareStringOrdinal(fallback_staged.c_str(), -1, exe_path.c_str(), -1, TRUE) != CSTR_EQUAL) {
            (void)DeletePlainFileIfPresent(fallback_staged);
        }
    }
}

void WaitForParentAndCleanupOld(uintptr_t wait_parent_handle, const std::wstring& cleanup_old_path) {
    if (wait_parent_handle != 0u) {
        HANDLE parent = reinterpret_cast<HANDLE>(wait_parent_handle);
        DWORD flags = 0u;
        if (GetHandleInformation(parent, &flags) && (flags & HANDLE_FLAG_INHERIT) != 0u) {
            (void)WaitForSingleObject(parent, kParentWaitTimeoutMs);
            CloseHandle(parent);
        }
    }
    if (cleanup_old_path.empty() || !EndsWithIgnoreCaseW(cleanup_old_path, L".old")) return;
    for (int attempt = 0; attempt < 20; ++attempt) {
        if (DeletePlainFileIfPresent(cleanup_old_path)) break;
        Sleep(50u);
    }
}

std::wstring ResolveStagingExePath(const std::wstring& self_exe_path,
                                   bool use_local_appdata_fallback,
                                   bool* used_fallback) {
    if (used_fallback) *used_fallback = false;
    if (self_exe_path.empty()) return {};

    if (!use_local_appdata_fallback) {
        const std::wstring dir = DirectoryOf(self_exe_path);
        if (!dir.empty() && DirectoryIsWritable(dir)) {
            return self_exe_path + L".new";
        }
    }

    const std::wstring update_dir = LocalFallbackUpdateDir();
    if (update_dir.empty()) return {};
    std::wstring leaf = LeafOf(self_exe_path);
    if (leaf.empty() || !EndsWithIgnoreCaseW(leaf, L".exe")) {
        leaf = L"LssLauncher.exe";
    }
    if (used_fallback) *used_fallback = true;
    return update_dir + L"\\" + leaf;
}

bool RestartUpdatedLauncher(const SelfUpdateLaunchParams& params,
                            const std::wstring& cleanup_old_path,
                            HANDLE* single_instance_mutex) {
    if (params.self_exe_path.empty()) return false;

    HANDLE raw_parent = nullptr;
    const HANDLE current = GetCurrentProcess();
    if (!DuplicateHandle(current, current, current, &raw_parent,
                         SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, TRUE, 0u)) {
        return false;
    }
    ScopedHandle parent_dup(raw_parent);

    SIZE_T attr_bytes = 0u;
    InitializeProcThreadAttributeList(nullptr, 1u, 0u, &attr_bytes);
    if (attr_bytes == 0u) return false;
    std::vector<uint8_t> attr_storage(attr_bytes);
    auto* attr_list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_storage.data());
    if (!InitializeProcThreadAttributeList(attr_list, 1u, 0u, &attr_bytes)) return false;

    HANDLE inherited[] = {parent_dup.get()};
    if (!UpdateProcThreadAttribute(attr_list, 0u, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                   static_cast<void*>(inherited), sizeof(inherited), nullptr, nullptr)) {
        DeleteProcThreadAttributeList(attr_list);
        return false;
    }

    std::wstring cmd = QuoteArgument(params.self_exe_path);
    cmd += L" ";
    cmd += kPostUpdateArg;
    cmd += L" --wait-pid-handle ";
    cmd += std::to_wstring(reinterpret_cast<uintptr_t>(parent_dup.get()));
    if (!cleanup_old_path.empty()) {
        cmd += L" --cleanup-old ";
        cmd += QuoteArgument(cleanup_old_path);
    }
    if (!params.apply_game_root.empty()) {
        cmd += L" --apply-game-root ";
        cmd += QuoteArgument(params.apply_game_root);
    }
    if (!params.updated_tag.empty()) {
        cmd += L" --updated-tag ";
        cmd += QuoteArgument(params.updated_tag);
    }
    if (params.language_index >= 0 && params.language_index <= 9) {
        cmd += L" --language ";
        cmd += std::to_wstring(params.language_index);
    }
    if (!params.join_uri.empty()) {
        cmd += L" --join-uri ";
        cmd += QuoteArgument(params.join_uri);
    }
    if (params.skip_movies) cmd += L" --no-movies";
    if (params.disable_sound) cmd += L" --no-sound";
    if (params.windowed) cmd += L" --window";
    if (params.background) cmd += L" --background";
    if (params.target_display >= 1u && params.target_display <= 16u) {
        cmd += L" --display ";
        cmd += std::to_wstring(params.target_display);
    }

    // Release single-instance mutex BEFORE launching so the restarted EXE never sees ERROR_ALREADY_EXISTS.
    if (single_instance_mutex && *single_instance_mutex) {
        CloseHandle(*single_instance_mutex);
        *single_instance_mutex = nullptr;
    }

    const std::wstring work_dir = DirectoryOf(params.self_exe_path);
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.lpAttributeList = attr_list;
    PROCESS_INFORMATION pi{};
    const BOOL started = CreateProcessW(params.self_exe_path.c_str(), &cmd[0], nullptr, nullptr,
                                        TRUE, EXTENDED_STARTUPINFO_PRESENT, nullptr,
                                        work_dir.empty() ? nullptr : work_dir.c_str(),
                                        &si.StartupInfo, &pi);
    const DWORD launch_err = started ? ERROR_SUCCESS : GetLastError();
    DeleteProcThreadAttributeList(attr_list);
    if (started) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return true;
    }
    SetLastError(launch_err);
    return false;
}

SelfUpdateSwapStatus SwapSelfAndRestart(const SelfUpdateLaunchParams& params,
                                        HANDLE* single_instance_mutex) {
    if (params.self_exe_path.empty() || params.staged_exe_path.empty()) {
        return SelfUpdateSwapStatus::Failed;
    }
    const DWORD staged_attr = GetFileAttributesW(params.staged_exe_path.c_str());
    if (staged_attr == INVALID_FILE_ATTRIBUTES ||
        (staged_attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
        return ClassifySwapError(GetLastError());
    }

    const std::wstring old_path = params.self_exe_path + L".old";
    if (!DeletePlainFileIfPresent(old_path)) {
        return ClassifySwapError(GetLastError());
    }

    // Step 1: Rename running executable to .old (supported on NTFS/same volume).
    if (!MoveFileExW(params.self_exe_path.c_str(), old_path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        return ClassifySwapError(GetLastError());
    }

    // Step 2: Move staged verified executable into place.
    if (!MoveFileExW(params.staged_exe_path.c_str(), params.self_exe_path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
        const DWORD err = GetLastError();
        (void)MoveFileExW(old_path.c_str(), params.self_exe_path.c_str(), MOVEFILE_REPLACE_EXISTING);
        return ClassifySwapError(err);
    }

    // Step 3: Spawn restarted launcher with parent-handle synchronization.
    if (!RestartUpdatedLauncher(params, old_path, single_instance_mutex)) {
        const DWORD err = GetLastError();
        // Roll back swap so the user is never left without a working launcher EXE.
        (void)MoveFileExW(params.self_exe_path.c_str(), params.staged_exe_path.c_str(),
                          MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED);
        (void)MoveFileExW(old_path.c_str(), params.self_exe_path.c_str(), MOVEFILE_REPLACE_EXISTING);
        return ClassifySwapError(err);
    }

    return SelfUpdateSwapStatus::Restarted;
}

bool RunElevatedApplyHelper(HWND owner,
                            const SelfUpdateLaunchParams& params,
                            bool* user_cancelled) {
    if (user_cancelled) *user_cancelled = false;
    if (params.self_exe_path.empty() || params.staged_exe_path.empty()) return false;

    std::wstring args = kElevatedApplyArg;
    args += L" --target-exe ";
    args += QuoteArgument(params.self_exe_path);
    args += L" --staged-exe ";
    args += QuoteArgument(params.staged_exe_path);
    if (!params.apply_game_root.empty()) {
        args += L" --apply-game-root ";
        args += QuoteArgument(params.apply_game_root);
    }
    if (!params.updated_tag.empty()) {
        args += L" --updated-tag ";
        args += QuoteArgument(params.updated_tag);
    }

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    sei.hwnd = owner;
    sei.lpVerb = L"runas";
    sei.lpFile = params.staged_exe_path.c_str();
    sei.lpParameters = args.c_str();
    sei.nShow = SW_HIDE;

    if (!ShellExecuteExW(&sei)) {
        if (GetLastError() == ERROR_CANCELLED && user_cancelled) {
            *user_cancelled = true;
        }
        return false;
    }
    if (!sei.hProcess) return false;

    ScopedHandle proc(sei.hProcess);
    if (WaitForSingleObject(proc.get(), kElevatedHelperTimeoutMs) != WAIT_OBJECT_0) {
        return false;
    }
    DWORD exit_code = 1u;
    return GetExitCodeProcess(proc.get(), &exit_code) != FALSE && exit_code == 0u;
}

int ExecuteElevatedApply(const PostUpdateOptions& opts,
                         bool (*install_fn)(const std::wstring& game_root, void* ctx),
                         void* ctx) {
    if (!opts.elevated_apply || opts.target_exe_path.empty() || opts.staged_exe_path.empty()) {
        return 2;
    }

    const DWORD staged_attr = GetFileAttributesW(opts.staged_exe_path.c_str());
    const DWORD target_attr = GetFileAttributesW(opts.target_exe_path.c_str());
    if (staged_attr == INVALID_FILE_ATTRIBUTES ||
        (staged_attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u ||
        target_attr == INVALID_FILE_ATTRIBUTES ||
        (target_attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u) {
        return 3;
    }

    char staged_sha[65] = {};
    if (!HashFilePath(opts.staged_exe_path, staged_sha)) {
        return 3;
    }

    // Copy staged binary beside target_exe_path on the same volume and verify hash.
    const std::wstring target_new = opts.target_exe_path + L".new";
    const std::wstring target_old = opts.target_exe_path + L".old";
    (void)DeletePlainFileIfPresent(target_new);
    if (!CopyFileW(opts.staged_exe_path.c_str(), target_new.c_str(), FALSE)) {
        return 3;
    }
    char copied_sha[65] = {};
    if (!HashFilePath(target_new, copied_sha) || std::strcmp(staged_sha, copied_sha) != 0) {
        (void)DeletePlainFileIfPresent(target_new);
        return 3;
    }

    (void)DeletePlainFileIfPresent(target_old);
    if (!MoveFileExW(opts.target_exe_path.c_str(), target_old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        (void)DeletePlainFileIfPresent(target_new);
        return 3;
    }
    if (!MoveFileExW(target_new.c_str(), opts.target_exe_path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        (void)MoveFileExW(target_old.c_str(), opts.target_exe_path.c_str(), MOVEFILE_REPLACE_EXISTING);
        (void)DeletePlainFileIfPresent(target_new);
        return 3;
    }

    // Optionally apply embedded mod payload into game_root while elevated.
    if (!opts.apply_game_root.empty() && install_fn != nullptr) {
        if (!install_fn(opts.apply_game_root, ctx)) {
            (void)DeletePlainFileIfPresent(opts.target_exe_path);
            (void)MoveFileExW(target_old.c_str(), opts.target_exe_path.c_str(), MOVEFILE_REPLACE_EXISTING);
            return 4;
        }
    }

    // Best-effort immediate removal of .old; if still mapped by the unelevated parent,
    // schedule reboot cleanup as an admin fallback.
    if (!DeletePlainFileIfPresent(target_old)) {
        (void)MoveFileExW(target_old.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    }
    return 0;
}

} // namespace lss_launcher::update
