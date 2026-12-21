#include "lobby_invite_ipc_protocol.h"

#include <windows.h>

#include <cstring>

namespace lss_network {
namespace {

DWORD RemainingTimeoutMs(DWORD deadline_tick) {
    const int32_t diff = static_cast<int32_t>(deadline_tick - GetTickCount());
    return diff > 0 ? static_cast<DWORD>(diff) : 0u;
}

class ScopedWinHandle {
public:
    explicit ScopedWinHandle(HANDLE handle = nullptr) : handle_(handle) {}
    ~ScopedWinHandle() { Reset(); }

    ScopedWinHandle(const ScopedWinHandle&) = delete;
    ScopedWinHandle& operator=(const ScopedWinHandle&) = delete;

    HANDLE Get() const { return handle_; }
    bool Valid() const { return handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE; }

    void Reset(HANDLE next = nullptr) {
        if (Valid()) {
            CloseHandle(handle_);
        }
        handle_ = next;
    }

private:
    HANDLE handle_ = nullptr;
};

bool IsValidIpcStatus(uint32_t raw) {
    return raw <= static_cast<uint32_t>(LobbyJoinIpcStatus::kInternalError);
}

} // namespace

std::wstring FormatLobbyJoinPipeName(InviteModTarget mod, uint32_t process_id) {
    if (process_id == 0u) return {};
    if (mod == InviteModTarget::kLss) {
        return std::wstring(L"\\\\.\\pipe\\LssLobbyJoin_lss_") + std::to_wstring(process_id);
    }
    if (mod == InviteModTarget::kLssFs) {
        return std::wstring(L"\\\\.\\pipe\\LssLobbyJoin_lssfs_") + std::to_wstring(process_id);
    }
    return {};
}

LobbyJoinIpcStatus SendLobbyJoinIpcRequest(InviteModTarget mod,
                                           uint32_t process_id,
                                           uint32_t platform_lobby_id,
                                           uint32_t timeout_ms) {
    if (process_id == 0u || platform_lobby_id == 0u ||
        (mod != InviteModTarget::kLss && mod != InviteModTarget::kLssFs)) {
        return LobbyJoinIpcStatus::kInvalidArgs;
    }
    const std::wstring pipe_name = FormatLobbyJoinPipeName(mod, process_id);
    if (pipe_name.empty()) {
        return LobbyJoinIpcStatus::kInvalidArgs;
    }
    return SendLobbyJoinIpcRequestToPipe(pipe_name, mod, platform_lobby_id, timeout_ms);
}

LobbyJoinIpcStatus SendLobbyJoinIpcRequestToPipe(const std::wstring& pipe_name,
                                                 InviteModTarget mod,
                                                 uint32_t platform_lobby_id,
                                                 uint32_t timeout_ms) {
    if (pipe_name.empty()) {
        return LobbyJoinIpcStatus::kInvalidArgs;
    }

    const DWORD effective_timeout = timeout_ms == 0u ? 1u : timeout_ms;
    const DWORD deadline = GetTickCount() + effective_timeout;

    ScopedWinHandle pipe;
    for (;;) {
        HANDLE raw = CreateFileW(
            pipe_name.c_str(),
            GENERIC_READ | GENERIC_WRITE,
            0u,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
            nullptr);
        if (raw != INVALID_HANDLE_VALUE) {
            pipe.Reset(raw);
            break;
        }
        const DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            return LobbyJoinIpcStatus::kPipeUnavailable;
        }
        if (err == ERROR_PIPE_BUSY) {
            const DWORD rem = RemainingTimeoutMs(deadline);
            if (rem == 0u) {
                return LobbyJoinIpcStatus::kTimeout;
            }
            if (!WaitNamedPipeW(pipe_name.c_str(), rem)) {
                const DWORD wait_err = GetLastError();
                if (wait_err == ERROR_SEM_TIMEOUT) {
                    return LobbyJoinIpcStatus::kTimeout;
                }
                if (wait_err == ERROR_FILE_NOT_FOUND || wait_err == ERROR_PATH_NOT_FOUND) {
                    return LobbyJoinIpcStatus::kPipeUnavailable;
                }
                if (RemainingTimeoutMs(deadline) == 0u) {
                    return LobbyJoinIpcStatus::kTimeout;
                }
            }
            continue;
        }
        return LobbyJoinIpcStatus::kPipeUnavailable;
    }

    DWORD pipe_mode = PIPE_READMODE_MESSAGE;
    if (!SetNamedPipeHandleState(pipe.Get(), &pipe_mode, nullptr, nullptr)) {
        return LobbyJoinIpcStatus::kInternalError;
    }

    ScopedWinHandle io_event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!io_event.Valid()) {
        return LobbyJoinIpcStatus::kInternalError;
    }

    LobbyJoinIpcRequest request{};
    request.magic = kLobbyJoinIpcMagic;
    request.version = kLobbyJoinIpcVersion;
    request.mod_target = static_cast<uint8_t>(mod);
    request.reserved = 0u;
    request.platform_lobby_id = platform_lobby_id;

    LobbyJoinIpcResponse response{0u, 0u, 0u, 0u};

    OVERLAPPED ov{};
    ov.hEvent = io_event.Get();

    DWORD bytes_read = 0u;
    const BOOL transacted = TransactNamedPipe(
        pipe.Get(),
        &request,
        static_cast<DWORD>(sizeof(request)),
        &response,
        static_cast<DWORD>(sizeof(response)),
        &bytes_read,
        &ov);

    if (!transacted) {
        const DWORD err = GetLastError();
        if (err != ERROR_IO_PENDING) {
            return (err == ERROR_BROKEN_PIPE || err == ERROR_PIPE_NOT_CONNECTED)
                ? LobbyJoinIpcStatus::kPipeUnavailable
                : LobbyJoinIpcStatus::kInternalError;
        }
        const DWORD rem = RemainingTimeoutMs(deadline);
        const DWORD wait_rc = WaitForSingleObject(io_event.Get(), rem);
        if (wait_rc == WAIT_TIMEOUT) {
            CancelIo(pipe.Get());
            DWORD ignored = 0u;
            (void)GetOverlappedResult(pipe.Get(), &ov, &ignored, TRUE);
            return LobbyJoinIpcStatus::kTimeout;
        }
        if (wait_rc != WAIT_OBJECT_0 ||
            !GetOverlappedResult(pipe.Get(), &ov, &bytes_read, FALSE)) {
            const DWORD res_err = GetLastError();
            return (res_err == ERROR_BROKEN_PIPE || res_err == ERROR_PIPE_NOT_CONNECTED)
                ? LobbyJoinIpcStatus::kPipeUnavailable
                : LobbyJoinIpcStatus::kInternalError;
        }
    }

    if (bytes_read != sizeof(response) ||
        response.magic != kLobbyJoinIpcMagic ||
        response.version != kLobbyJoinIpcVersion ||
        !IsValidIpcStatus(response.status)) {
        return LobbyJoinIpcStatus::kInternalError;
    }
    return static_cast<LobbyJoinIpcStatus>(response.status);
}

} // namespace lss_network
