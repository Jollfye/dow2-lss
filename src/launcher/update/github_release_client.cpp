#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif

#include "github_release_client.h"

#include "../../core/version/product_version.h"
#include "../../utils/windows_sha256.h"

#include <windows.h>
#include <winhttp.h>

#include <atomic>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

namespace lss_launcher::update {
namespace {

constexpr wchar_t kDefaultLatestProbeUrl[] = L"https://github.com/Jollfye/dow2-lss/releases/latest";
constexpr unsigned kMaxRedirectHops = 5u;
constexpr DWORD kReadChunkBytes = 64u * 1024u;
constexpr DWORD kCancelPollMs = 50u;
constexpr DWORD kProbeOpTimeoutMs = 6000u;
constexpr DWORD kDownloadHeaderTimeoutMs = 15000u;
constexpr DWORD kDownloadReadTimeoutMs = 30000u;
constexpr ULONGLONG kProgressThrottleMs = 66u;

class WinHttpHandle {
public:
    explicit WinHttpHandle(HINTERNET handle = nullptr) : handle_(handle) {}
    ~WinHttpHandle() { Reset(); }
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;

    HINTERNET get() const { return handle_; }
    explicit operator bool() const { return handle_ != nullptr; }
    void Reset(HINTERNET handle = nullptr) {
        if (handle_) WinHttpCloseHandle(handle_);
        handle_ = handle;
    }

private:
    HINTERNET handle_;
};

class ScopedFileHandle {
public:
    explicit ScopedFileHandle(HANDLE handle = INVALID_HANDLE_VALUE) : handle_(handle) {}
    ~ScopedFileHandle() { Reset(); }
    ScopedFileHandle(const ScopedFileHandle&) = delete;
    ScopedFileHandle& operator=(const ScopedFileHandle&) = delete;

    HANDLE get() const { return handle_; }
    explicit operator bool() const { return handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE; }
    void Reset(HANDLE handle = INVALID_HANDLE_VALUE) {
        if (handle_ && handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
        handle_ = handle;
    }

private:
    HANDLE handle_;
};

bool IsCancelled(const std::atomic<bool>* cancel) {
    return cancel && cancel->load(std::memory_order_acquire);
}

// Asynchronous WinHTTP request wrapper using Win32 events + WinHttpSetStatusCallback
// so stalled connects/headers/reads abort within <= 50 ms on *cancel without extra threads.
class AsyncHttpRequest {
public:
    enum class OpResult { Ok, Cancelled, Error };

    AsyncHttpRequest() = default;
    ~AsyncHttpRequest() { Close(); }
    AsyncHttpRequest(const AsyncHttpRequest&) = delete;
    AsyncHttpRequest& operator=(const AsyncHttpRequest&) = delete;

    bool Open(HINTERNET connect, const wchar_t* verb, const wchar_t* path, DWORD flags) {
        Close();
        step_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        closed_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!step_event_ || !closed_event_) {
            Close();
            return false;
        }
        request_ = WinHttpOpenRequest(connect, verb, path, nullptr, WINHTTP_NO_REFERER,
                                      WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (!request_) {
            Close();
            return false;
        }
        DWORD_PTR ctx = reinterpret_cast<DWORD_PTR>(this);
        if (!WinHttpSetOption(request_, WINHTTP_OPTION_CONTEXT_VALUE, &ctx, sizeof(ctx))) {
            Close();
            return false;
        }
        const WINHTTP_STATUS_CALLBACK prev = WinHttpSetStatusCallback(
            request_, &AsyncHttpRequest::StatusCallback,
            WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING, 0u);
        if (prev == WINHTTP_INVALID_STATUS_CALLBACK) {
            Close();
            return false;
        }
        callback_installed_ = true;
        return true;
    }

    HINTERNET handle() const { return request_; }

    void Close() {
        if (request_) {
            HINTERNET h = request_;
            request_ = nullptr;
            WinHttpCloseHandle(h);
            if (callback_installed_ && closed_event_) {
                (void)WaitForSingleObject(closed_event_, 10000u);
            }
            callback_installed_ = false;
        }
        if (step_event_) {
            CloseHandle(step_event_);
            step_event_ = nullptr;
        }
        if (closed_event_) {
            CloseHandle(closed_event_);
            closed_event_ = nullptr;
        }
    }

    OpResult SendAndReceive(const std::atomic<bool>* cancel, DWORD timeout_ms) {
        if (!request_) return OpResult::Error;
        if (IsCancelled(cancel)) {
            Close();
            return OpResult::Cancelled;
        }
        ResetStep();
        if (!WinHttpSendRequest(request_, WINHTTP_NO_ADDITIONAL_HEADERS, 0u,
                                WINHTTP_NO_REQUEST_DATA, 0u, 0u,
                                reinterpret_cast<DWORD_PTR>(this))) {
            Close();
            return IsCancelled(cancel) ? OpResult::Cancelled : OpResult::Error;
        }
        const OpResult send_res = WaitStep(cancel, timeout_ms);
        if (send_res != OpResult::Ok) return send_res;

        if (IsCancelled(cancel)) {
            Close();
            return OpResult::Cancelled;
        }
        ResetStep();
        if (!WinHttpReceiveResponse(request_, nullptr)) {
            Close();
            return IsCancelled(cancel) ? OpResult::Cancelled : OpResult::Error;
        }
        return WaitStep(cancel, timeout_ms);
    }

    OpResult ReadChunk(void* buffer,
                       DWORD capacity,
                       DWORD* out_read,
                       const std::atomic<bool>* cancel,
                       DWORD timeout_ms) {
        if (!request_ || !buffer || !out_read) return OpResult::Error;
        *out_read = 0u;
        if (IsCancelled(cancel)) {
            Close();
            return OpResult::Cancelled;
        }
        ResetStep();
        if (!WinHttpReadData(request_, buffer, capacity, nullptr)) {
            Close();
            return IsCancelled(cancel) ? OpResult::Cancelled : OpResult::Error;
        }
        const OpResult read_res = WaitStep(cancel, timeout_ms);
        if (read_res != OpResult::Ok) return read_res;
        *out_read = bytes_read_.load(std::memory_order_acquire);
        return OpResult::Ok;
    }

private:
    void ResetStep() {
        failed_.store(false, std::memory_order_relaxed);
        bytes_read_.store(0u, std::memory_order_relaxed);
        ResetEvent(step_event_);
    }

    OpResult WaitStep(const std::atomic<bool>* cancel, DWORD timeout_ms) {
        const ULONGLONG start = GetTickCount64();
        for (;;) {
            if (IsCancelled(cancel)) {
                Close();
                return OpResult::Cancelled;
            }
            const DWORD wait = WaitForSingleObject(step_event_, kCancelPollMs);
            if (wait == WAIT_OBJECT_0) {
                if (IsCancelled(cancel)) {
                    Close();
                    return OpResult::Cancelled;
                }
                return failed_.load(std::memory_order_acquire) ? OpResult::Error : OpResult::Ok;
            }
            if (wait != WAIT_TIMEOUT) {
                Close();
                return OpResult::Error;
            }
            if (GetTickCount64() - start >= timeout_ms) {
                Close();
                return OpResult::Error;
            }
        }
    }

    static void CALLBACK StatusCallback(HINTERNET,
                                        DWORD_PTR context,
                                        DWORD status,
                                        LPVOID,
                                        DWORD status_info_length) {
        auto* self = reinterpret_cast<AsyncHttpRequest*>(context);
        if (!self) return;
        switch (status) {
        case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
        case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
            SetEvent(self->step_event_);
            break;
        case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
            self->bytes_read_.store(status_info_length, std::memory_order_release);
            SetEvent(self->step_event_);
            break;
        case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
            self->failed_.store(true, std::memory_order_release);
            SetEvent(self->step_event_);
            break;
        case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
            SetEvent(self->closed_event_);
            break;
        default:
            break;
        }
    }

    HINTERNET request_{nullptr};
    HANDLE step_event_{nullptr};
    HANDLE closed_event_{nullptr};
    bool callback_installed_{false};
    std::atomic<bool> failed_{false};
    std::atomic<DWORD> bytes_read_{0u};
};

std::wstring BuildUserAgent() {
    std::wstring ua = L"LssLauncher/";
    for (const char* p = lss::version::kSemVer; *p; ++p) {
        ua.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*p)));
    }
    ua += L" (+https://github.com/Jollfye/dow2-lss)";
    return ua;
}

bool IsLoopbackHttpUrl(const wchar_t* url) {
    if (!url) return false;
    constexpr wchar_t kPrefix[] = L"http://127.0.0.1:";
    constexpr size_t kPrefixLen = (sizeof(kPrefix) / sizeof(kPrefix[0])) - 1u;
    if (std::wcsncmp(url, kPrefix, kPrefixLen) != 0) return false;
    const wchar_t* p = url + kPrefixLen;
    unsigned port = 0u;
    size_t digits = 0u;
    while (*p >= L'0' && *p <= L'9') {
        port = port * 10u + static_cast<unsigned>(*p - L'0');
        if (++digits > 5u || port > 65535u) return false;
        ++p;
    }
    return digits > 0u && port > 0u && (*p == L'/' || *p == L'\0');
}

bool IsPermittedUrl(const wchar_t* url, bool allow_loopback) {
    return IsAllowedReleaseDownloadUrl(url) || (allow_loopback && IsLoopbackHttpUrl(url));
}

struct ParsedUrl {
    bool is_https{false};
    INTERNET_PORT port{INTERNET_DEFAULT_HTTPS_PORT};
    std::wstring host;
    std::wstring path_and_query;
};

bool CrackUrl(const std::wstring& url, ParsedUrl* out) {
    if (!out || url.empty()) return false;
    URL_COMPONENTSW comps{};
    comps.dwStructSize = sizeof(comps);
    comps.dwHostNameLength = static_cast<DWORD>(-1);
    comps.dwUrlPathLength = static_cast<DWORD>(-1);
    comps.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0u, &comps)) {
        return false;
    }
    if (comps.nScheme != INTERNET_SCHEME_HTTPS && comps.nScheme != INTERNET_SCHEME_HTTP) {
        return false;
    }
    if (!comps.lpszHostName || comps.dwHostNameLength == 0u) return false;

    out->is_https = (comps.nScheme == INTERNET_SCHEME_HTTPS);
    out->port = comps.nPort;
    out->host.assign(comps.lpszHostName, comps.dwHostNameLength);
    out->path_and_query.clear();
    if (comps.lpszUrlPath && comps.dwUrlPathLength > 0u) {
        out->path_and_query.assign(comps.lpszUrlPath, comps.dwUrlPathLength);
    } else {
        out->path_and_query = L"/";
    }
    if (comps.lpszExtraInfo && comps.dwExtraInfoLength > 0u) {
        out->path_and_query.append(comps.lpszExtraInfo, comps.dwExtraInfoLength);
    }
    return true;
}

bool OpenHttpSession(bool loopback_mode,
                     int resolve_ms,
                     int connect_ms,
                     int send_ms,
                     int receive_ms,
                     WinHttpHandle* out_session) {
    if (!out_session) return false;
    const std::wstring ua = BuildUserAgent();
    HINTERNET raw = nullptr;
    if (loopback_mode) {
        raw = WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_NO_PROXY,
                          WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
    } else {
        raw = WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                          WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
        if (!raw && GetLastError() == ERROR_INVALID_PARAMETER) {
            raw = WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                              WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
        }
    }
    if (!raw) return false;
    out_session->Reset(raw);

    if (!loopback_mode) {
        DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
        if (!WinHttpSetOption(out_session->get(), WINHTTP_OPTION_SECURE_PROTOCOLS,
                              &protocols, sizeof(protocols))) {
            protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
            (void)WinHttpSetOption(out_session->get(), WINHTTP_OPTION_SECURE_PROTOCOLS,
                                   &protocols, sizeof(protocols));
        }
    }
    (void)WinHttpSetTimeouts(out_session->get(), resolve_ms, connect_ms, send_ms, receive_ms);
    return true;
}

bool QueryHeaderString(HINTERNET request, DWORD info_level, std::wstring* out) {
    if (!request || !out) return false;
    out->clear();
    DWORD bytes = 0u;
    if (!WinHttpQueryHeaders(request, info_level, WINHTTP_HEADER_NAME_BY_INDEX,
                             nullptr, &bytes, WINHTTP_NO_HEADER_INDEX)) {
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes == 0u || bytes > 8192u) {
            return false;
        }
    }
    std::wstring buf(bytes / sizeof(wchar_t), L'\0');
    if (!WinHttpQueryHeaders(request, info_level, WINHTTP_HEADER_NAME_BY_INDEX,
                             &buf[0], &bytes, WINHTTP_NO_HEADER_INDEX)) {
        return false;
    }
    size_t chars = bytes / sizeof(wchar_t);
    while (chars > 0u && buf[chars - 1u] == L'\0') --chars;
    buf.resize(chars);
    *out = std::move(buf);
    return !out->empty();
}

bool QueryStatusCode(HINTERNET request, DWORD* out_status) {
    if (!request || !out_status) return false;
    DWORD status = 0u;
    DWORD size = sizeof(status);
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) {
        return false;
    }
    *out_status = status;
    return true;
}

bool ParseUint64Header(const std::wstring& text, uint64_t* out) {
    if (!out || text.empty()) return false;
    uint64_t val = 0u;
    for (wchar_t ch : text) {
        if (ch < L'0' || ch > L'9') return false;
        const uint64_t digit = static_cast<uint64_t>(ch - L'0');
        if (val > (UINT64_MAX - digit) / 10u) return false;
        val = val * 10u + digit;
    }
    *out = val;
    return true;
}

std::wstring ResolveRedirectTarget(const ParsedUrl& current, const std::wstring& location) {
    if (location.empty()) return {};
    if (location[0] == L'/') {
        std::wstring base = current.is_https ? L"https://" : L"http://";
        base += current.host;
        const bool default_port = (current.is_https && current.port == INTERNET_DEFAULT_HTTPS_PORT) ||
                                  (!current.is_https && current.port == INTERNET_DEFAULT_HTTP_PORT);
        if (!default_port) {
            base += L":";
            base += std::to_wstring(current.port);
        }
        base += location;
        return base;
    }
    return location;
}

UpdateDownloadStatus HttpGetToBuffer(const std::wstring& initial_url,
                                     bool allow_loopback,
                                     size_t max_bytes,
                                     const std::atomic<bool>* cancel,
                                     ProgressCallback on_progress,
                                     void* progress_context,
                                     std::vector<uint8_t>* out_bytes) {
    if (!out_bytes) return UpdateDownloadStatus::NetworkError;
    out_bytes->clear();
    if (IsCancelled(cancel)) return UpdateDownloadStatus::Cancelled;

    WinHttpHandle session;
    if (!OpenHttpSession(allow_loopback, 5000, 10000, 15000, 30000, &session)) {
        return UpdateDownloadStatus::NetworkError;
    }

    std::wstring current_url = initial_url;
    for (unsigned hop = 0u; hop <= kMaxRedirectHops; ++hop) {
        if (IsCancelled(cancel)) return UpdateDownloadStatus::Cancelled;
        if (!IsPermittedUrl(current_url.c_str(), allow_loopback)) {
            return UpdateDownloadStatus::NetworkError;
        }
        ParsedUrl parsed{};
        if (!CrackUrl(current_url, &parsed)) return UpdateDownloadStatus::NetworkError;

        WinHttpHandle connect(WinHttpConnect(session.get(), parsed.host.c_str(), parsed.port, 0u));
        if (!connect) return UpdateDownloadStatus::NetworkError;

        const DWORD req_flags = WINHTTP_FLAG_REFRESH | (parsed.is_https ? WINHTTP_FLAG_SECURE : 0u);
        AsyncHttpRequest request;
        if (!request.Open(connect.get(), L"GET", parsed.path_and_query.c_str(), req_flags)) {
            return UpdateDownloadStatus::NetworkError;
        }

        DWORD no_redirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        (void)WinHttpSetOption(request.handle(), WINHTTP_OPTION_REDIRECT_POLICY,
                               &no_redirect, sizeof(no_redirect));

        const AsyncHttpRequest::OpResult hdr_res =
            request.SendAndReceive(cancel, kDownloadHeaderTimeoutMs);
        if (hdr_res == AsyncHttpRequest::OpResult::Cancelled) return UpdateDownloadStatus::Cancelled;
        if (hdr_res != AsyncHttpRequest::OpResult::Ok) return UpdateDownloadStatus::NetworkError;

        DWORD status = 0u;
        if (!QueryStatusCode(request.handle(), &status)) return UpdateDownloadStatus::NetworkError;

        if (status == 301u || status == 302u || status == 303u || status == 307u || status == 308u) {
            if (hop == kMaxRedirectHops) return UpdateDownloadStatus::NetworkError;
            std::wstring location;
            if (!QueryHeaderString(request.handle(), WINHTTP_QUERY_LOCATION, &location)) {
                return UpdateDownloadStatus::NetworkError;
            }
            current_url = ResolveRedirectTarget(parsed, location);
            continue;
        }

        if (status != 200u) return UpdateDownloadStatus::NetworkError;

        uint64_t content_length = 0u;
        std::wstring cl_text;
        if (QueryHeaderString(request.handle(), WINHTTP_QUERY_CONTENT_LENGTH, &cl_text)) {
            if (!ParseUint64Header(cl_text, &content_length)) {
                return UpdateDownloadStatus::NetworkError;
            }
            if (content_length > max_bytes) {
                return UpdateDownloadStatus::ArchiveInvalid;
            }
        }

        std::vector<uint8_t> buffer;
        if (content_length > 0u) {
            buffer.reserve(static_cast<size_t>(content_length));
        }

        ULONGLONG last_report = 0u;
        if (on_progress && !IsCancelled(cancel)) {
            on_progress(DownloadProgress{0u, content_length}, progress_context);
            last_report = GetTickCount64();
        }

        std::vector<uint8_t> chunk(kReadChunkBytes);
        for (;;) {
            if (IsCancelled(cancel)) return UpdateDownloadStatus::Cancelled;
            DWORD bytes_read = 0u;
            const AsyncHttpRequest::OpResult read_res = request.ReadChunk(
                chunk.data(), kReadChunkBytes, &bytes_read, cancel, kDownloadReadTimeoutMs);
            if (read_res == AsyncHttpRequest::OpResult::Cancelled) {
                return UpdateDownloadStatus::Cancelled;
            }
            if (read_res != AsyncHttpRequest::OpResult::Ok) {
                return UpdateDownloadStatus::NetworkError;
            }
            if (bytes_read == 0u) break;
            if (bytes_read > max_bytes - buffer.size()) {
                return UpdateDownloadStatus::ArchiveInvalid;
            }
            buffer.insert(buffer.end(), chunk.begin(), chunk.begin() + bytes_read);

            if (on_progress && !IsCancelled(cancel)) {
                const ULONGLONG now = GetTickCount64();
                if (now - last_report >= kProgressThrottleMs ||
                    (content_length > 0u && buffer.size() >= content_length)) {
                    on_progress(DownloadProgress{static_cast<uint64_t>(buffer.size()), content_length},
                                progress_context);
                    last_report = now;
                }
            }
        }

        if (IsCancelled(cancel)) return UpdateDownloadStatus::Cancelled;
        if (content_length > 0u && buffer.size() != content_length) {
            return UpdateDownloadStatus::NetworkError;
        }
        if (on_progress && !IsCancelled(cancel)) {
            const uint64_t final_total = content_length > 0u ? content_length
                                                             : static_cast<uint64_t>(buffer.size());
            on_progress(DownloadProgress{static_cast<uint64_t>(buffer.size()), final_total},
                        progress_context);
        }
        out_bytes->swap(buffer);
        return UpdateDownloadStatus::Ok;
    }

    return UpdateDownloadStatus::NetworkError;
}

bool WideAsciiToNarrow(const wchar_t* text, std::string* out) {
    if (!text || !*text || !out) return false;
    out->clear();
    for (const wchar_t* p = text; *p; ++p) {
        if (*p < 0x20 || *p > 0x7E) return false;
        out->push_back(static_cast<char>(*p));
    }
    return !out->empty();
}

UpdateDownloadStatus ClassifyFileError(DWORD err) {
    if (err == ERROR_VIRUS_INFECTED || err == ERROR_VIRUS_DELETED) {
        return UpdateDownloadStatus::AntivirusBlocked;
    }
    if (err == ERROR_ACCESS_DENIED) {
        return UpdateDownloadStatus::AccessDenied;
    }
    return UpdateDownloadStatus::WriteFailed;
}

UpdateDownloadStatus WriteAndVerifyStagedFile(const std::wstring& staged_exe_path,
                                              const std::vector<uint8_t>& exe_bytes,
                                              const char expected_exe_sha[65],
                                              const std::atomic<bool>* cancel) {
    if (staged_exe_path.empty() || exe_bytes.empty()) return UpdateDownloadStatus::WriteFailed;
    if (IsCancelled(cancel)) return UpdateDownloadStatus::Cancelled;

    const DWORD existing_attr = GetFileAttributesW(staged_exe_path.c_str());
    if (existing_attr != INVALID_FILE_ATTRIBUTES) {
        if (existing_attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) {
            return UpdateDownloadStatus::WriteFailed;
        }
        if (existing_attr & FILE_ATTRIBUTE_READONLY) {
            (void)SetFileAttributesW(staged_exe_path.c_str(), FILE_ATTRIBUTE_NORMAL);
        }
        if (!DeleteFileW(staged_exe_path.c_str())) {
            const DWORD err = GetLastError();
            if (err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND) {
                return ClassifyFileError(err);
            }
        }
    }

    ScopedFileHandle out(CreateFileW(staged_exe_path.c_str(), GENERIC_WRITE, 0u, nullptr,
                                     CREATE_ALWAYS,
                                     FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!out) {
        return ClassifyFileError(GetLastError());
    }

    size_t offset = 0u;
    while (offset < exe_bytes.size()) {
        if (IsCancelled(cancel)) {
            out.Reset();
            DeleteFileW(staged_exe_path.c_str());
            return UpdateDownloadStatus::Cancelled;
        }
        const size_t rem = exe_bytes.size() - offset;
        const DWORD to_write = rem > kReadChunkBytes ? kReadChunkBytes : static_cast<DWORD>(rem);
        DWORD written = 0u;
        if (!WriteFile(out.get(), exe_bytes.data() + offset, to_write, &written, nullptr) ||
            written != to_write) {
            const DWORD err = GetLastError();
            out.Reset();
            DeleteFileW(staged_exe_path.c_str());
            return ClassifyFileError(err);
        }
        offset += written;
    }

    if (!FlushFileBuffers(out.get())) {
        const DWORD err = GetLastError();
        out.Reset();
        DeleteFileW(staged_exe_path.c_str());
        return ClassifyFileError(err);
    }
    out.Reset();

    if (IsCancelled(cancel)) {
        DeleteFileW(staged_exe_path.c_str());
        return UpdateDownloadStatus::Cancelled;
    }

    // Re-open and verify SHA-256 on disk to detect silent AV quarantine or truncation.
    ScopedFileHandle verify(CreateFileW(staged_exe_path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                                        nullptr, OPEN_EXISTING,
                                        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN,
                                        nullptr));
    if (!verify) {
        const DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_VIRUS_INFECTED || err == ERROR_VIRUS_DELETED) {
            return UpdateDownloadStatus::AntivirusBlocked;
        }
        return ClassifyFileError(err);
    }

    char on_disk_sha[65] = {};
    if (!lss::ui::Sha256HexOfFile(verify.get(), on_disk_sha) ||
        std::strcmp(on_disk_sha, expected_exe_sha) != 0) {
        verify.Reset();
        DeleteFileW(staged_exe_path.c_str());
        return UpdateDownloadStatus::WriteFailed;
    }
    verify.Reset();

    if (IsCancelled(cancel)) {
        DeleteFileW(staged_exe_path.c_str());
        return UpdateDownloadStatus::Cancelled;
    }
    return UpdateDownloadStatus::Ok;
}

} // namespace

bool CheckLatestRelease(const SemanticVersion& current,
                        const std::atomic<bool>* cancel,
                        RemoteReleaseInfo* out,
                        const wchar_t* probe_url_override) {
    if (!out) return false;
    *out = RemoteReleaseInfo{};
    if (IsCancelled(cancel)) return false;

    const bool allow_loopback = (probe_url_override != nullptr && *probe_url_override != L'\0');
    const std::wstring target_url = allow_loopback ? std::wstring(probe_url_override)
                                                   : std::wstring(kDefaultLatestProbeUrl);
    if (!IsPermittedUrl(target_url.c_str(), allow_loopback)) return false;

    ParsedUrl parsed{};
    if (!CrackUrl(target_url, &parsed)) return false;

    WinHttpHandle session;
    if (!OpenHttpSession(allow_loopback && !parsed.is_https, 3000, 4000, 5000, 5000, &session)) {
        return false;
    }
    if (IsCancelled(cancel)) return false;

    WinHttpHandle connect(WinHttpConnect(session.get(), parsed.host.c_str(), parsed.port, 0u));
    if (!connect) return false;

    const DWORD req_flags = WINHTTP_FLAG_REFRESH | (parsed.is_https ? WINHTTP_FLAG_SECURE : 0u);
    AsyncHttpRequest request;
    if (!request.Open(connect.get(), L"HEAD", parsed.path_and_query.c_str(), req_flags)) {
        return false;
    }

    DWORD no_redirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    (void)WinHttpSetOption(request.handle(), WINHTTP_OPTION_REDIRECT_POLICY,
                           &no_redirect, sizeof(no_redirect));

    if (request.SendAndReceive(cancel, kProbeOpTimeoutMs) != AsyncHttpRequest::OpResult::Ok) {
        return false;
    }
    if (IsCancelled(cancel)) return false;

    DWORD status = 0u;
    if (!QueryStatusCode(request.handle(), &status)) return false;

    if (status == 404u) {
        // Unpublished / private repository or no releases yet: clean "no update" result.
        return true;
    }
    if (status == 301u || status == 302u || status == 303u || status == 307u || status == 308u) {
        std::wstring location;
        if (!QueryHeaderString(request.handle(), WINHTTP_QUERY_LOCATION, &location)) {
            return false;
        }
        SemanticVersion remote{};
        if (ParseReleaseTagVersion(location.c_str(), &remote) && IsNewerVersion(remote, current)) {
            out->found = true;
            out->version = remote;
            out->tag = FormatReleaseTag(remote);
            out->release_url = ReleasePageUrl(remote);
        }
        return true;
    }
    return false;
}

UpdateDownloadStatus DownloadAndExtractReleaseExe(const RemoteReleaseInfo& release,
                                                  const wchar_t* zip_asset_name,
                                                  const char* expected_exe_entry,
                                                  const std::wstring& staged_exe_path,
                                                  const std::atomic<bool>* cancel,
                                                  ProgressCallback on_progress,
                                                  void* progress_context,
                                                  const wchar_t* base_url_override) {
    if (!zip_asset_name || !*zip_asset_name || !expected_exe_entry || !*expected_exe_entry ||
        staged_exe_path.empty()) {
        return UpdateDownloadStatus::ArchiveInvalid;
    }
    if (IsCancelled(cancel)) return UpdateDownloadStatus::Cancelled;

    std::string zip_asset_ascii;
    if (!WideAsciiToNarrow(zip_asset_name, &zip_asset_ascii)) {
        return UpdateDownloadStatus::ArchiveInvalid;
    }

    const bool allow_loopback = (base_url_override != nullptr && *base_url_override != L'\0');
    std::wstring sums_url;
    std::wstring zip_url;
    if (allow_loopback) {
        std::wstring base(base_url_override);
        if (base.back() != L'/') base.push_back(L'/');
        sums_url = base + L"SHA256SUMS.txt";
        zip_url = base + zip_asset_name;
    } else {
        sums_url = ReleaseAssetUrl(release.version, L"SHA256SUMS.txt");
        zip_url = ReleaseAssetUrl(release.version, zip_asset_name);
    }
    if (sums_url.empty() || zip_url.empty()) return UpdateDownloadStatus::NetworkError;

    // 1. Download SHA256SUMS.txt pinned to release.version.
    std::vector<uint8_t> sums_bytes;
    const UpdateDownloadStatus sums_status = HttpGetToBuffer(
        sums_url, allow_loopback, kMaxSha256SumsBytes, cancel, nullptr, nullptr, &sums_bytes);
    if (sums_status != UpdateDownloadStatus::Ok) return sums_status;
    if (IsCancelled(cancel)) return UpdateDownloadStatus::Cancelled;

    char expected_zip_sha[65] = {};
    if (!ParseSha256SumsLine(reinterpret_cast<const char*>(sums_bytes.data()), sums_bytes.size(),
                             zip_asset_ascii.c_str(), &expected_zip_sha)) {
        return UpdateDownloadStatus::ChecksumMismatch;
    }

    char optional_exe_sha[65] = {};
    const bool has_optional_exe_sha = ParseSha256SumsLine(
        reinterpret_cast<const char*>(sums_bytes.data()), sums_bytes.size(),
        expected_exe_entry, &optional_exe_sha);

    // 2. Download the release ZIP with streaming progress.
    std::vector<uint8_t> zip_bytes;
    const UpdateDownloadStatus zip_status = HttpGetToBuffer(
        zip_url, allow_loopback, kMaxReleaseArchiveBytes, cancel,
        on_progress, progress_context, &zip_bytes);
    if (zip_status != UpdateDownloadStatus::Ok) return zip_status;
    if (IsCancelled(cancel)) return UpdateDownloadStatus::Cancelled;

    // 3. Verify ZIP SHA-256 BEFORE parsing archive headers.
    char actual_zip_sha[65] = {};
    if (!lss::ui::Sha256HexOf(zip_bytes.data(), static_cast<unsigned>(zip_bytes.size()), actual_zip_sha) ||
        std::strcmp(actual_zip_sha, expected_zip_sha) != 0) {
        return UpdateDownloadStatus::ChecksumMismatch;
    }
    if (IsCancelled(cancel)) return UpdateDownloadStatus::Cancelled;

    // 4. Extract single PE32 x86 EXE in-process via zlib raw inflate.
    std::vector<uint8_t> exe_bytes;
    if (!ExtractSingleExeFromZip(zip_bytes.data(), zip_bytes.size(), expected_exe_entry,
                                 kMaxReleaseExeBytes, &exe_bytes, nullptr)) {
        return UpdateDownloadStatus::ArchiveInvalid;
    }
    zip_bytes.clear();
    zip_bytes.shrink_to_fit();
    if (IsCancelled(cancel)) return UpdateDownloadStatus::Cancelled;

    // 5. Compute extracted EXE SHA-256 (verify against optional SHA256SUMS entry if present).
    char actual_exe_sha[65] = {};
    if (!lss::ui::Sha256HexOf(exe_bytes.data(), static_cast<unsigned>(exe_bytes.size()), actual_exe_sha)) {
        return UpdateDownloadStatus::ChecksumMismatch;
    }
    if (has_optional_exe_sha && std::strcmp(actual_exe_sha, optional_exe_sha) != 0) {
        return UpdateDownloadStatus::ChecksumMismatch;
    }
    if (IsCancelled(cancel)) return UpdateDownloadStatus::Cancelled;

    // 6. Write and verify staged EXE on disk.
    return WriteAndVerifyStagedFile(staged_exe_path, exe_bytes, actual_exe_sha, cancel);
}

} // namespace lss_launcher::update
