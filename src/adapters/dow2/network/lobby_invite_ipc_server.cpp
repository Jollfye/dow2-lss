#include "lobby_invite_ipc_server.h"

#ifdef LSS_ENABLE_DEVELOPMENT_PROFILE
#include "open_party_sync.h"
#endif

#include "../runtime/game_image/native_memory_guard.h"
#include "../ui/lobby/controls/native_last_stand_lobby.h"

#include <windows.h>
#include <sddl.h>

#include <climits>
#include <cstring>

namespace lss_network {
namespace {

constexpr DWORD kPipeRejectRemoteClients = 0x00000008u;
constexpr DWORD kPipeBufferBytes = 256u;
constexpr DWORD kPipeDefaultTimeoutMs = 2500u;
constexpr DWORD kServerReadTimeoutMs = 1500u;
constexpr DWORD kServerWriteTimeoutMs = 1000u;
constexpr DWORD kServerUiDispatchTimeoutMs = 2000u;
constexpr DWORD kServerUiInProgressGraceMs = 1000u;
constexpr DWORD kServerClientDrainTimeoutMs = 250u;
#ifdef LSS_ENABLE_DEVELOPMENT_PROFILE
constexpr uint8_t kDevOpcodePauseRelicLobbyId = 0xFEu;
constexpr uint8_t kDevOpcodeUnpauseRelicLobbyId = 0xFDu;
#endif

// Paired k*Va / k*Bytes constants discovered by tests/packaging/test_native_hooks.py.
const unsigned kOnInvitationEventPinnedVa = 0x0045CCFBu;
const unsigned char kOnInvitationEventPinnedBytes[25] = {
    0x8B, 0x43, 0x24,                         // mov eax, DWORD PTR [ebx+0x24]
    0x83, 0xF8, 0x02,                         // cmp eax, 2
    0x59,                                     // pop ecx
    0x0F, 0x84, 0x78, 0x02, 0x00, 0x00,       // je  0x0045CF80
    0x3B, 0xC7,                               // cmp eax, edi
    0x0F, 0x85, 0x70, 0x02, 0x00, 0x00,       // jne 0x0045CF80
    0x8D, 0x44, 0x24, 0x20,                   // lea eax, [esp+0x20]
};
static_assert(sizeof(kOnInvitationEventPinnedBytes) == kOnInvitationEventPinBytes,
              "kOnInvitationEventPinnedBytes length mismatch");

constexpr unsigned char kOnInvitationEventOriginalSteal[kOnInvitationEventStealBytes] = {
    0x8Bu, 0x43u, 0x24u,
    0x83u, 0xF8u, 0x02u,
};

enum class PendingRequestState : uint8_t {
    kIdle = 0,
    kQueued,
    kInProgress,
    kDone,
};

struct IpcServerState {
    CRITICAL_SECTION lock;
    volatile LONG lock_init_state = 0; // 0 = uninit, 1 = initing, 2 = ready
    bool running = false;
    InviteModTarget mod_target = InviteModTarget::kUnspecified;
    HANDLE pipe_handle = INVALID_HANDLE_VALUE;
    HANDLE stop_event = nullptr;
    HANDLE response_ready_event = nullptr;
    HANDLE worker_thread = nullptr;

    PendingRequestState pending_state = PendingRequestState::kIdle;
    uint32_t pending_lobby_id = 0u;
#ifdef LSS_ENABLE_DEVELOPMENT_PROFILE
    uint8_t pending_dev_opcode = 0u;
#endif
    LobbyJoinIpcStatus pending_status = LobbyJoinIpcStatus::kNotReady;
};

IpcServerState g_server{};

struct StaleHookState {
    bool installed = false;
    unsigned site_va = 0u;
    void* stub_page = nullptr;
    unsigned char saved_bytes[kOnInvitationEventStealBytes] = {};
};

StaleHookState g_stale_hook{};

volatile LONG g_has_pending_stale_error = 0;
volatile LONG g_pending_stale_error_code = 0;

void EnsureServerLock() {
    if (g_server.lock_init_state == 2) return;
    if (InterlockedCompareExchange(&g_server.lock_init_state, 1, 0) == 0) {
        InitializeCriticalSection(&g_server.lock);
        InterlockedExchange(&g_server.lock_init_state, 2);
        return;
    }
    while (InterlockedCompareExchange(&g_server.lock_init_state, 2, 2) != 2) {
        Sleep(0);
    }
}

unsigned ResolveImageBase(unsigned image_base) {
    if (image_base != 0u) return image_base;
    return static_cast<unsigned>(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)));
}

void WriteRel32(unsigned char* slot, unsigned from_next, unsigned target) {
    const unsigned rel = static_cast<unsigned>(
        static_cast<int>(static_cast<long long>(target) - static_cast<long long>(from_next)));
    for (unsigned i = 0u; i < 4u; ++i) {
        slot[i] = static_cast<unsigned char>((rel >> (8u * i)) & 0xFFu);
    }
}

bool FitsRel32(unsigned from_next, unsigned target) {
    const long long diff = static_cast<long long>(target) - static_cast<long long>(from_next);
    return diff >= -2147483647LL && diff <= 2147483647LL;
}

bool BytesMatch(unsigned va, const unsigned char* want, unsigned len) {
    if (!want || !lss::dow2::native_memory::RangeReadable(va, len)) return false;
    const unsigned char* p = reinterpret_cast<const unsigned char*>(va);
    for (unsigned i = 0u; i < len; ++i) {
        if (p[i] != want[i]) return false;
    }
    return true;
}

bool WriteCodeBytes(void* dst, const void* src, unsigned len) {
    DWORD old_protect = 0u;
    if (!VirtualProtect(dst, len, PAGE_EXECUTE_READWRITE, &old_protect)) return false;
    std::memcpy(dst, src, len);
    FlushInstructionCache(GetCurrentProcess(), dst, len);
    DWORD restore_ignored = 0u;
    VirtualProtect(dst, len, old_protect, &restore_ignored);
    return true;
}

bool BuildCurrentUserPipeSecurityDescriptor(PSECURITY_DESCRIPTOR* out_sd) {
    if (!out_sd) return false;
    *out_sd = nullptr;

    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    alignas(TOKEN_USER) unsigned char buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE] = {};
    DWORD needed = 0u;
    const BOOL got_user = GetTokenInformation(token, TokenUser, buffer, sizeof(buffer), &needed);
    CloseHandle(token);
    if (!got_user) return false;

    LPWSTR sid_string = nullptr;
    if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer)->User.Sid, &sid_string) ||
        !sid_string) {
        return false;
    }

    const std::wstring sddl =
        std::wstring(L"D:P(A;;GA;;;SY)(A;;GA;;;") + sid_string + L")";
    LocalFree(sid_string);

    return ConvertStringSecurityDescriptorToSecurityDescriptorW(
               sddl.c_str(), SDDL_REVISION_1, out_sd, nullptr) != 0 &&
           *out_sd != nullptr;
}

HANDLE CreateProtectedNamedPipe(const std::wstring& pipe_name) {
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!BuildCurrentUserPipeSecurityDescriptor(&sd)) {
        return INVALID_HANDLE_VALUE;
    }
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = sd;
    sa.bInheritHandle = FALSE;

    const DWORD open_mode =
        PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE;
    DWORD pipe_mode =
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | kPipeRejectRemoteClients;

    HANDLE pipe = CreateNamedPipeW(
        pipe_name.c_str(),
        open_mode,
        pipe_mode,
        1u,
        kPipeBufferBytes,
        kPipeBufferBytes,
        kPipeDefaultTimeoutMs,
        &sa);

    if (pipe == INVALID_HANDLE_VALUE && GetLastError() == ERROR_INVALID_PARAMETER) {
        pipe_mode = PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT;
        pipe = CreateNamedPipeW(
            pipe_name.c_str(),
            open_mode,
            pipe_mode,
            1u,
            kPipeBufferBytes,
            kPipeBufferBytes,
            kPipeDefaultTimeoutMs,
            &sa);
    }

    LocalFree(sd);
    return pipe;
}

bool WaitOverlappedOrStop(HANDLE pipe,
                          OVERLAPPED* ov,
                          HANDLE stop_event,
                          HANDLE io_event,
                          DWORD timeout_ms,
                          DWORD* out_bytes,
                          bool* out_stopped) {
    if (out_bytes) *out_bytes = 0u;
    if (out_stopped) *out_stopped = false;

    HANDLE handles[2] = {stop_event, io_event};
    const DWORD rc = WaitForMultipleObjects(2u, handles, FALSE, timeout_ms);
    if (rc == WAIT_OBJECT_0) {
        CancelIo(pipe);
        DWORD ignored = 0u;
        (void)GetOverlappedResult(pipe, ov, &ignored, TRUE);
        if (out_stopped) *out_stopped = true;
        return false;
    }
    if (rc == WAIT_OBJECT_0 + 1u) {
        DWORD transferred = 0u;
        const BOOL ok = GetOverlappedResult(pipe, ov, &transferred, FALSE);
        if (out_bytes) *out_bytes = transferred;
        return ok != 0;
    }
    CancelIo(pipe);
    DWORD ignored = 0u;
    (void)GetOverlappedResult(pipe, ov, &ignored, TRUE);
    return false;
}

LobbyJoinIpcStatus DispatchRequestToUiThread(uint32_t lobby_id,
#ifdef LSS_ENABLE_DEVELOPMENT_PROFILE
                                             uint8_t dev_opcode,
#endif
                                             HANDLE stop_event,
                                             HANDLE response_ready_event,
                                             bool* out_stopped) {
    if (out_stopped) *out_stopped = false;

    EnterCriticalSection(&g_server.lock);
    ResetEvent(response_ready_event);
    g_server.pending_lobby_id = lobby_id;
#ifdef LSS_ENABLE_DEVELOPMENT_PROFILE
    g_server.pending_dev_opcode = dev_opcode;
#endif
    g_server.pending_status = LobbyJoinIpcStatus::kNotReady;
    g_server.pending_state = PendingRequestState::kQueued;
    LeaveCriticalSection(&g_server.lock);

    HANDLE handles[2] = {stop_event, response_ready_event};
    const DWORD wait_rc = WaitForMultipleObjects(2u, handles, FALSE, kServerUiDispatchTimeoutMs);
    if (wait_rc == WAIT_OBJECT_0) {
        EnterCriticalSection(&g_server.lock);
        if (g_server.pending_state != PendingRequestState::kInProgress) {
            g_server.pending_state = PendingRequestState::kIdle;
            g_server.pending_lobby_id = 0u;
#ifdef LSS_ENABLE_DEVELOPMENT_PROFILE
            g_server.pending_dev_opcode = 0u;
#endif
        }
        LeaveCriticalSection(&g_server.lock);
        if (out_stopped) *out_stopped = true;
        return LobbyJoinIpcStatus::kNotReady;
    }

    if (wait_rc == WAIT_TIMEOUT) {
        bool in_progress = false;
        EnterCriticalSection(&g_server.lock);
        if (g_server.pending_state == PendingRequestState::kQueued) {
            g_server.pending_state = PendingRequestState::kIdle;
            g_server.pending_lobby_id = 0u;
#ifdef LSS_ENABLE_DEVELOPMENT_PROFILE
            g_server.pending_dev_opcode = 0u;
#endif
            LeaveCriticalSection(&g_server.lock);
            return LobbyJoinIpcStatus::kNotReady;
        }
        if (g_server.pending_state == PendingRequestState::kDone) {
            const LobbyJoinIpcStatus status = g_server.pending_status;
            g_server.pending_state = PendingRequestState::kIdle;
            g_server.pending_lobby_id = 0u;
#ifdef LSS_ENABLE_DEVELOPMENT_PROFILE
            g_server.pending_dev_opcode = 0u;
#endif
            LeaveCriticalSection(&g_server.lock);
            return status;
        }
        in_progress = (g_server.pending_state == PendingRequestState::kInProgress);
        LeaveCriticalSection(&g_server.lock);

        if (in_progress) {
            const DWORD grace_rc =
                WaitForMultipleObjects(2u, handles, FALSE, kServerUiInProgressGraceMs);
            if (grace_rc == WAIT_OBJECT_0) {
                if (out_stopped) *out_stopped = true;
                return LobbyJoinIpcStatus::kNotReady;
            }
            if (grace_rc != WAIT_OBJECT_0 + 1u) {
                return LobbyJoinIpcStatus::kTimeout;
            }
        }
    }

    EnterCriticalSection(&g_server.lock);
    const LobbyJoinIpcStatus status =
        (g_server.pending_state == PendingRequestState::kDone)
            ? g_server.pending_status
            : LobbyJoinIpcStatus::kInternalError;
    g_server.pending_state = PendingRequestState::kIdle;
    g_server.pending_lobby_id = 0u;
#ifdef LSS_ENABLE_DEVELOPMENT_PROFILE
    g_server.pending_dev_opcode = 0u;
#endif
    LeaveCriticalSection(&g_server.lock);
    return status;
}

void WriteIpcReplyAndDrain(HANDLE pipe,
                           HANDLE stop_event,
                           HANDLE io_event,
                           LobbyJoinIpcStatus status) {
    LobbyJoinIpcResponse response{};
    response.magic = kLobbyJoinIpcMagic;
    response.version = kLobbyJoinIpcVersion;
    response.reserved = 0u;
    response.status = static_cast<uint32_t>(status);

    ResetEvent(io_event);
    OVERLAPPED ov{};
    ov.hEvent = io_event;

    DWORD written = 0u;
    const BOOL write_now = WriteFile(
        pipe, &response, static_cast<DWORD>(sizeof(response)), &written, &ov);
    bool write_ok = (write_now != 0);
    if (!write_now) {
        if (GetLastError() == ERROR_IO_PENDING) {
            bool stopped = false;
            write_ok = WaitOverlappedOrStop(
                pipe, &ov, stop_event, io_event, kServerWriteTimeoutMs, &written, &stopped);
            if (stopped) return;
        }
    }
    if (!write_ok || written != sizeof(response)) {
        return;
    }

    // Wait briefly for the client to finish reading the reply and close its handle
    // so DisconnectNamedPipe never discards an unread response buffer.
    unsigned char drain_byte = 0u;
    ResetEvent(io_event);
    OVERLAPPED drain_ov{};
    drain_ov.hEvent = io_event;
    DWORD drain_read = 0u;
    if (!ReadFile(pipe, &drain_byte, 1u, &drain_read, &drain_ov) &&
        GetLastError() == ERROR_IO_PENDING) {
        bool stopped = false;
        (void)WaitOverlappedOrStop(
            pipe, &drain_ov, stop_event, io_event, kServerClientDrainTimeoutMs,
            &drain_read, &stopped);
    }
}

DWORD WINAPI IpcServerThreadProc(LPVOID) {
    HANDLE pipe = g_server.pipe_handle;
    HANDLE stop_event = g_server.stop_event;
    HANDLE response_ready_event = g_server.response_ready_event;
    const InviteModTarget expected_mod = g_server.mod_target;

    HANDLE io_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!io_event) {
        return 0u;
    }

    for (;;) {
        if (WaitForSingleObject(stop_event, 0u) == WAIT_OBJECT_0) {
            break;
        }

        ResetEvent(io_event);
        OVERLAPPED connect_ov{};
        connect_ov.hEvent = io_event;

        bool connected = false;
        if (ConnectNamedPipe(pipe, &connect_ov)) {
            connected = true;
        } else {
            const DWORD err = GetLastError();
            if (err == ERROR_PIPE_CONNECTED) {
                connected = true;
            } else if (err == ERROR_IO_PENDING) {
                bool stopped = false;
                DWORD ignored = 0u;
                connected = WaitOverlappedOrStop(
                    pipe, &connect_ov, stop_event, io_event, INFINITE, &ignored, &stopped);
                if (stopped) {
                    break;
                }
            } else {
                Sleep(10u);
                continue;
            }
        }

        if (!connected) {
            DisconnectNamedPipe(pipe);
            continue;
        }

        unsigned char raw_buf[64] = {};
        DWORD bytes_read = 0u;
        ResetEvent(io_event);
        OVERLAPPED read_ov{};
        read_ov.hEvent = io_event;

        bool read_ok = false;
        if (ReadFile(pipe, raw_buf, sizeof(raw_buf), &bytes_read, &read_ov)) {
            read_ok = true;
        } else if (GetLastError() == ERROR_IO_PENDING) {
            bool stopped = false;
            read_ok = WaitOverlappedOrStop(
                pipe, &read_ov, stop_event, io_event, kServerReadTimeoutMs, &bytes_read, &stopped);
            if (stopped) {
                DisconnectNamedPipe(pipe);
                break;
            }
        } else if (GetLastError() == ERROR_MORE_DATA) {
            // Oversized message from client -> treat as malformed packet.
            read_ok = true;
            bytes_read = static_cast<DWORD>(sizeof(raw_buf));
        }

        if (read_ok) {
            LobbyJoinIpcStatus reply_status = LobbyJoinIpcStatus::kInvalidArgs;
            if (bytes_read == sizeof(LobbyJoinIpcRequest)) {
                LobbyJoinIpcRequest req{};
                std::memcpy(&req, raw_buf, sizeof(req));
                if (req.magic != kLobbyJoinIpcMagic || req.version != kLobbyJoinIpcVersion) {
                    reply_status = LobbyJoinIpcStatus::kInvalidArgs;
#ifdef LSS_ENABLE_DEVELOPMENT_PROFILE
                } else if (req.mod_target == kDevOpcodePauseRelicLobbyId ||
                           req.mod_target == kDevOpcodeUnpauseRelicLobbyId) {
                    bool stopped = false;
                    reply_status = DispatchRequestToUiThread(
                        req.platform_lobby_id, req.mod_target, stop_event,
                        response_ready_event, &stopped);
                    if (stopped) {
                        WriteIpcReplyAndDrain(pipe, stop_event, io_event, reply_status);
                        DisconnectNamedPipe(pipe);
                        break;
                    }
#endif
                } else if (req.mod_target != static_cast<uint8_t>(InviteModTarget::kLss) &&
                           req.mod_target != static_cast<uint8_t>(InviteModTarget::kLssFs)) {
                    reply_status = LobbyJoinIpcStatus::kInvalidArgs;
                } else if (req.mod_target != static_cast<uint8_t>(expected_mod)) {
                    reply_status = LobbyJoinIpcStatus::kWrongMod;
                } else if (req.platform_lobby_id == 0u) {
                    reply_status = LobbyJoinIpcStatus::kInvalidArgs;
                } else {
                    bool stopped = false;
                    reply_status = DispatchRequestToUiThread(
                        req.platform_lobby_id,
#ifdef LSS_ENABLE_DEVELOPMENT_PROFILE
                        0u,
#endif
                        stop_event, response_ready_event, &stopped);
                    if (stopped) {
                        WriteIpcReplyAndDrain(pipe, stop_event, io_event, reply_status);
                        DisconnectNamedPipe(pipe);
                        break;
                    }
                }
            }
            WriteIpcReplyAndDrain(pipe, stop_event, io_event, reply_status);
        }

        DisconnectNamedPipe(pipe);
    }

    CloseHandle(io_event);
    return 0u;
}

extern "C" __attribute__((force_align_arg_pointer))
void __cdecl OnPlatformInvitationEventResult(int error_code) {
    RecordStaleInviteErrorForTest(error_code);
}

void* AllocateReachableStubPage(unsigned site_va, unsigned resume_va) {
    auto reachable = [&](void* candidate) -> bool {
        if (!candidate) return false;
        const unsigned stub_va = static_cast<unsigned>(reinterpret_cast<uintptr_t>(candidate));
        return FitsRel32(site_va + 5u, stub_va) &&
               FitsRel32(stub_va + kStaleInviteStubCodeBytes, resume_va);
    };

    void* page = VirtualAlloc(nullptr, 4096u, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (reachable(page)) {
        return page;
    }
    if (page) {
        VirtualFree(page, 0u, MEM_RELEASE);
    }

    constexpr unsigned kGranule = 0x10000u;
    const unsigned base_aligned = site_va & ~(kGranule - 1u);
    for (unsigned step = 1u; step <= 2048u; ++step) {
        const unsigned delta = step * kGranule;
        if (base_aligned > delta + kGranule) {
            const unsigned lo = base_aligned - delta;
            void* p = VirtualAlloc(reinterpret_cast<void*>(lo), 4096u,
                                   MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            if (reachable(p)) return p;
            if (p) VirtualFree(p, 0u, MEM_RELEASE);
        }
        if (base_aligned < 0x7FFE0000u - delta) {
            const unsigned hi = base_aligned + delta;
            void* p = VirtualAlloc(reinterpret_cast<void*>(hi), 4096u,
                                   MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            if (reachable(p)) return p;
            if (p) VirtualFree(p, 0u, MEM_RELEASE);
        }
    }
    return nullptr;
}

bool IsRelicOnlineAccountReady(unsigned base) {
    if (!base ||
        base > UINT_MAX - lss::dow2::kPartyManagerRva - sizeof(unsigned) ||
        base > UINT_MAX - lss::dow2::kPartyServiceVtableRva - sizeof(unsigned) ||
        base > UINT_MAX - lss::dow2::kAccountServiceVtableRva - sizeof(unsigned)) {
        return false;
    }

    unsigned manager = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(base + lss::dow2::kPartyManagerRva, &manager) ||
        !manager ||
        manager > UINT_MAX - kPlatformInviteManagerSubOffset - kPlatformInviteManagerSubBytes ||
        !lss::dow2::native_memory::RangeReadable(
            manager + kPlatformInviteManagerLockOffset, kPlatformInviteManagerLockBytes) ||
        !lss::dow2::native_memory::RangeReadable(
            manager + kPlatformInviteManagerSubOffset, kPlatformInviteManagerSubBytes) ||
        !lss::dow2::native_memory::RangeReadable(
            manager + kPlatformInviteManagerAuxOffset, kPlatformInviteManagerAuxBytes)) {
        return false;
    }

    const unsigned ps = manager + lss::dow2::kPartyServiceOffset;
    unsigned ps_vtable = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(ps, &ps_vtable) ||
        ps_vtable != base + lss::dow2::kPartyServiceVtableRva) {
        return false;
    }

    const unsigned acct = manager + lss::dow2::kAccountServiceOffset;
    unsigned acct_vtable = 0u;
    unsigned session = 0u;
    unsigned record = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(acct, &acct_vtable) ||
        acct_vtable != base + lss::dow2::kAccountServiceVtableRva ||
        !lss::dow2::native_memory::ReadNativeWord(acct + lss::dow2::kAccountSessionPtrOffset, &session) ||
        !session ||
        !lss::dow2::native_memory::ReadNativeWord(acct + lss::dow2::kAccountRecordPtrOffset, &record)) {
        return false;
    }
    if (record != 0u) {
        unsigned status = 0u;
        unsigned uid_lo = 0u;
        unsigned uid_hi = 0u;
        if (record > UINT_MAX - lss::dow2::kAccountRecordStatusOffset - sizeof(unsigned) ||
            !lss::dow2::native_memory::ReadNativeWord(record + lss::dow2::kAccountRecordStatusOffset, &status) ||
            status != 0u ||
            !lss::dow2::native_memory::ReadNativeWord(record + lss::dow2::kAccountRecordUidLoOffset, &uid_lo) ||
            !lss::dow2::native_memory::ReadNativeWord(record + lss::dow2::kAccountRecordUidHiOffset, &uid_hi) ||
            (uid_lo == 0u && uid_hi == 0u) ||
            (uid_lo == UINT_MAX && uid_hi == UINT_MAX)) {
            return false;
        }
    }
    return true;
}

bool FindActiveNativePartyRecord(unsigned base,
                                 unsigned* out_ps,
                                 unsigned* out_chosen_record,
                                 bool* out_local_is_host) {
    if (out_ps) *out_ps = 0u;
    if (out_chosen_record) *out_chosen_record = 0u;
    if (out_local_is_host) *out_local_is_host = false;

    if (!base || base > UINT_MAX - lss::dow2::kPartyManagerRva - sizeof(unsigned)) {
        return false;
    }

    unsigned manager = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(base + lss::dow2::kPartyManagerRva, &manager) ||
        !manager ||
        manager > UINT_MAX - lss::dow2::kPartyServiceOffset - kPartySteamLobbyHiOffset - 4u) {
        return false;
    }

    const unsigned ps = manager + lss::dow2::kPartyServiceOffset;
    unsigned ps_vtable = 0u;
    unsigned party_begin = 0u;
    unsigned party_count = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(ps, &ps_vtable) ||
        ps_vtable != base + lss::dow2::kPartyServiceVtableRva ||
        !lss::dow2::native_memory::ReadNativeWord(ps + lss::dow2::kPartyArrayOffset, &party_begin) ||
        !lss::dow2::native_memory::ReadNativeWord(ps + lss::dow2::kPartyRosterCountOffset, &party_count) ||
        party_count == 0u || party_count > 32u || !party_begin) {
        return false;
    }

    unsigned selected_uid_lo = 0u;
    unsigned selected_uid_hi = 0u;
    const bool has_selected_uid =
        base <= UINT_MAX - lss::dow2::kPartySelectedUidHiRva - sizeof(unsigned) &&
        lss::dow2::native_memory::ReadNativeWord(
            base + lss::dow2::kPartySelectedUidLoRva, &selected_uid_lo) &&
        lss::dow2::native_memory::ReadNativeWord(
            base + lss::dow2::kPartySelectedUidHiRva, &selected_uid_hi) &&
        (selected_uid_lo != 0u || selected_uid_hi != 0u);

    unsigned chosen_record = 0u;
    for (unsigned i = 0u; i < party_count; ++i) {
        const unsigned entry_off = i * lss::dow2::kPartyEntryStride;
        if (party_begin > UINT_MAX - entry_off - sizeof(unsigned)) break;
        unsigned record = 0u;
        unsigned state = 0u;
        unsigned uid_lo = 0u;
        unsigned uid_hi = 0u;
        if (!lss::dow2::native_memory::ReadNativeWord(party_begin + entry_off, &record) ||
            !record ||
            record > UINT_MAX - kPartyRecordLockStateOffset - sizeof(unsigned) ||
            !lss::dow2::native_memory::ReadNativeWord(
                record + lss::dow2::kPartyRecordStateOffset, &state) ||
            state != lss::dow2::kPartyRecordStateActive ||
            !lss::dow2::native_memory::ReadNativeWord(
                record + lss::dow2::kPartyRecordUidLoOffset, &uid_lo) ||
            !lss::dow2::native_memory::ReadNativeWord(
                record + lss::dow2::kPartyRecordUidHiOffset, &uid_hi)) {
            continue;
        }
        const bool selected_match =
            has_selected_uid && uid_lo == selected_uid_lo && uid_hi == selected_uid_hi;
        if (!chosen_record || selected_match) {
            chosen_record = record;
            if (selected_match) break;
        }
    }
    if (!chosen_record) return false;

    unsigned link = 0u;
    unsigned char local_host_byte = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(
            chosen_record + lss::dow2::kPartyRecordLinkOffset, &link) ||
        !link ||
        link > UINT_MAX - lss::dow2::kPartyLinkLocalIsHostOffset - 1u ||
        !lss::dow2::native_memory::ReadU8(
            link + lss::dow2::kPartyLinkLocalIsHostOffset, &local_host_byte)) {
        return false;
    }

    if (out_ps) *out_ps = ps;
    if (out_chosen_record) *out_chosen_record = chosen_record;
    if (out_local_is_host) *out_local_is_host = (local_host_byte != 0u);
    return true;
}

} // namespace

bool StartLobbyInviteIpcServer(InviteModTarget mod, uint32_t pid) {
    const std::wstring pipe_name = FormatLobbyJoinPipeName(mod, pid);
    if (pipe_name.empty()) return false;
    return StartLobbyInviteIpcServerOnPipe(pipe_name, mod);
}

bool StartLobbyInviteIpcServerOnPipe(const std::wstring& pipe_name, InviteModTarget mod) {
    if (pipe_name.empty() ||
        (mod != InviteModTarget::kLss && mod != InviteModTarget::kLssFs)) {
        return false;
    }

    EnsureServerLock();
    EnterCriticalSection(&g_server.lock);
    if (g_server.running) {
        LeaveCriticalSection(&g_server.lock);
        return false;
    }

    HANDLE pipe = CreateProtectedNamedPipe(pipe_name);
    if (pipe == INVALID_HANDLE_VALUE) {
        LeaveCriticalSection(&g_server.lock);
        return false;
    }

    HANDLE stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE response_ready_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stop_event || !response_ready_event) {
        if (stop_event) CloseHandle(stop_event);
        if (response_ready_event) CloseHandle(response_ready_event);
        CloseHandle(pipe);
        LeaveCriticalSection(&g_server.lock);
        return false;
    }

    g_server.mod_target = mod;
    g_server.pipe_handle = pipe;
    g_server.stop_event = stop_event;
    g_server.response_ready_event = response_ready_event;
    g_server.pending_state = PendingRequestState::kIdle;
    g_server.pending_lobby_id = 0u;
#ifdef LSS_ENABLE_DEVELOPMENT_PROFILE
    g_server.pending_dev_opcode = 0u;
#endif
    g_server.pending_status = LobbyJoinIpcStatus::kNotReady;

    HANDLE thread = CreateThread(nullptr, 0u, &IpcServerThreadProc, nullptr, 0u, nullptr);
    if (!thread) {
        CloseHandle(stop_event);
        CloseHandle(response_ready_event);
        CloseHandle(pipe);
        g_server.pipe_handle = INVALID_HANDLE_VALUE;
        g_server.stop_event = nullptr;
        g_server.response_ready_event = nullptr;
        g_server.mod_target = InviteModTarget::kUnspecified;
        LeaveCriticalSection(&g_server.lock);
        return false;
    }

    g_server.worker_thread = thread;
    g_server.running = true;
    LeaveCriticalSection(&g_server.lock);
    return true;
}

void StopLobbyInviteIpcServer() {
    EnsureServerLock();
    HANDLE thread = nullptr;
    HANDLE stop_event = nullptr;
    HANDLE response_ready_event = nullptr;
    HANDLE pipe = INVALID_HANDLE_VALUE;

    EnterCriticalSection(&g_server.lock);
    if (!g_server.running) {
        LeaveCriticalSection(&g_server.lock);
        return;
    }
    g_server.running = false;
    thread = g_server.worker_thread;
    stop_event = g_server.stop_event;
    response_ready_event = g_server.response_ready_event;
    pipe = g_server.pipe_handle;
    g_server.worker_thread = nullptr;
    g_server.stop_event = nullptr;
    g_server.response_ready_event = nullptr;
    g_server.pipe_handle = INVALID_HANDLE_VALUE;
    g_server.mod_target = InviteModTarget::kUnspecified;
    g_server.pending_state = PendingRequestState::kIdle;
    g_server.pending_lobby_id = 0u;
#ifdef LSS_ENABLE_DEVELOPMENT_PROFILE
    g_server.pending_dev_opcode = 0u;
#endif
    LeaveCriticalSection(&g_server.lock);

    if (stop_event) {
        SetEvent(stop_event);
    }
    if (thread) {
        WaitForSingleObject(thread, 5000u);
        CloseHandle(thread);
    }
    if (pipe != INVALID_HANDLE_VALUE) {
        CloseHandle(pipe);
    }
    if (response_ready_event) {
        CloseHandle(response_ready_event);
    }
    if (stop_event) {
        CloseHandle(stop_event);
    }
}

bool IsLobbyInviteIpcServerRunning() {
    EnsureServerLock();
    EnterCriticalSection(&g_server.lock);
    const bool running = g_server.running;
    LeaveCriticalSection(&g_server.lock);
    return running;
}

bool PollLobbyInviteIpcServer(const LobbyInviteJoinCallbacks& callbacks) {
    EnsureServerLock();
    uint32_t lobby_id = 0u;
#ifdef LSS_ENABLE_DEVELOPMENT_PROFILE
    uint8_t dev_opcode = 0u;
#endif
    HANDLE response_ready_event = nullptr;

    EnterCriticalSection(&g_server.lock);
    if (!g_server.running || g_server.pending_state != PendingRequestState::kQueued) {
        LeaveCriticalSection(&g_server.lock);
        return false;
    }
    g_server.pending_state = PendingRequestState::kInProgress;
    lobby_id = g_server.pending_lobby_id;
#ifdef LSS_ENABLE_DEVELOPMENT_PROFILE
    dev_opcode = g_server.pending_dev_opcode;
#endif
    response_ready_event = g_server.response_ready_event;
    LeaveCriticalSection(&g_server.lock);

    LobbyJoinIpcStatus status = LobbyJoinIpcStatus::kInternalError;
#ifdef LSS_ENABLE_DEVELOPMENT_PROFILE
    if (dev_opcode == kDevOpcodePauseRelicLobbyId || dev_opcode == kDevOpcodeUnpauseRelicLobbyId) {
        status = LobbyJoinIpcStatus::kNotReady;
        const unsigned base = ResolveImageBase(0u);
        unsigned ps = 0u;
        unsigned chosen_record = 0u;
        bool local_is_host = false;
        unsigned party_uid_lo = 0u;
        unsigned party_uid_hi = 0u;
        if (FindActiveNativePartyRecord(base, &ps, &chosen_record, &local_is_host) &&
            local_is_host &&
            lss::dow2::native_memory::ReadNativeWord(
                chosen_record + lss::dow2::kPartyRecordUidLoOffset, &party_uid_lo) &&
            lss::dow2::native_memory::ReadNativeWord(
                chosen_record + lss::dow2::kPartyRecordUidHiOffset, &party_uid_hi) &&
            (party_uid_lo != 0u || party_uid_hi != 0u)) {
            if (dev_opcode == kDevOpcodePauseRelicLobbyId) {
                uint32_t original_lo32 = 0u;
                if (ReadNativeHostInviteLobbyId(&original_lo32, base) &&
                    original_lo32 != 0u &&
                    lss::open_sync::NativeSetHostRelicPlatformLobbyId(
                        base, party_uid_lo, party_uid_hi, 0u)) {
                    status = LobbyJoinIpcStatus::kOkJoining;
                }
            } else {
                uint32_t restore_lo32 = lobby_id;
                if (restore_lo32 == 0u) {
                    (void)ReadNativeHostInviteLobbyId(&restore_lo32, base);
                }
                if (restore_lo32 != 0u &&
                    lss::open_sync::NativeSetHostRelicPlatformLobbyId(
                        base, party_uid_lo, party_uid_hi, restore_lo32)) {
                    status = LobbyJoinIpcStatus::kOkJoining;
                }
            }
        }
    } else
#endif
    if (lobby_id == 0u) {
        status = LobbyJoinIpcStatus::kInvalidArgs;
    } else if (!callbacks.can_join_now || !callbacks.execute_native_join) {
        status = LobbyJoinIpcStatus::kInternalError;
    } else {
        status = callbacks.can_join_now(callbacks.context);
        if (status == LobbyJoinIpcStatus::kOkJoining) {
            if (!callbacks.execute_native_join(callbacks.context, lobby_id)) {
                status = LobbyJoinIpcStatus::kNotReady;
            }
        }
    }

    EnterCriticalSection(&g_server.lock);
    g_server.pending_status = status;
    g_server.pending_state = PendingRequestState::kDone;
    if (response_ready_event && g_server.response_ready_event == response_ready_event) {
        SetEvent(response_ready_event);
    }
    LeaveCriticalSection(&g_server.lock);
    return true;
}

bool ReadNativeDow2InMatchFlag(unsigned image_base, bool* out_in_match) {
    if (out_in_match) *out_in_match = false;
    const unsigned base = ResolveImageBase(image_base);
    if (!base || base > UINT_MAX - kGameWorldStateGlobalRva - sizeof(unsigned)) {
        return false;
    }
    unsigned world_state = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(base + kGameWorldStateGlobalRva, &world_state) ||
        !world_state ||
        world_state > UINT_MAX - kGameInMatchFlagOffset - sizeof(unsigned)) {
        return false;
    }
    unsigned in_match_word = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(world_state + kGameInMatchFlagOffset,
                                                  &in_match_word)) {
        return false;
    }
    if (out_in_match) *out_in_match = (in_match_word != 0u);
    return true;
}

bool ExecuteNativeDow2PlatformLobbyJoin(unsigned image_base, uint32_t platform_lobby_id) {
    if (platform_lobby_id == 0u) return false;
    const unsigned base = ResolveImageBase(image_base);
    if (!base || base > UINT_MAX - kNativeOnlineRootRva - sizeof(unsigned)) {
        return false;
    }
    if (!IsRelicOnlineAccountReady(base)) {
        return false;
    }
    unsigned online_root = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(base + kNativeOnlineRootRva, &online_root) ||
        !online_root) {
        return false;
    }
    unsigned root_vtable = 0u;
    unsigned get_invite_svc_va = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(online_root, &root_vtable) ||
        root_vtable != base + kOnlineRootVtableRva ||
        root_vtable > UINT_MAX - kOnlineRootGetPlatformInviteSvcVtableOff - sizeof(unsigned) ||
        !lss::dow2::native_memory::ReadNativeWord(
            root_vtable + kOnlineRootGetPlatformInviteSvcVtableOff, &get_invite_svc_va) ||
        get_invite_svc_va != base + kOnlineRootGetPlatformInviteSvcRva ||
        !lss::dow2::native_memory::PageExecutableInImage(get_invite_svc_va, base)) {
        return false;
    }

    using GetPlatformInviteServiceFn = void* (__attribute__((thiscall)) *)(void*);
    void* const invite_svc = reinterpret_cast<GetPlatformInviteServiceFn>(get_invite_svc_va)(
        reinterpret_cast<void*>(online_root));
    if (!invite_svc) {
        return false;
    }

    const unsigned svc_addr = static_cast<unsigned>(reinterpret_cast<uintptr_t>(invite_svc));
    unsigned svc_vtable = 0u;
    unsigned join_fn_va = 0u;
    unsigned accepted_fn_va = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(svc_addr, &svc_vtable) ||
        svc_vtable != base + kPlatformInviteSvcVtableRva ||
        svc_vtable > UINT_MAX - kPlatformInviteSvcAcceptedVtableOff - sizeof(unsigned) ||
        !lss::dow2::native_memory::ReadNativeWord(
            svc_vtable + kPlatformInviteSvcJoinVtableOff, &join_fn_va) ||
        join_fn_va != base + kPlatformInviteSvcJoinRva ||
        !lss::dow2::native_memory::PageExecutableInImage(join_fn_va, base) ||
        !lss::dow2::native_memory::ReadNativeWord(
            svc_vtable + kPlatformInviteSvcAcceptedVtableOff, &accepted_fn_va) ||
        accepted_fn_va != base + kPlatformInviteSvcAcceptedRva ||
        !lss::dow2::native_memory::PageExecutableInImage(accepted_fn_va, base)) {
        return false;
    }

    // Verified at 0x0045B553..0x0045B563 -> 0x004C90A0 -> 0x005480E0 (manager+0x1C10,
    // vtable 0x010A963C) -> vtable[+0x18] = 0x005A8010 (ret 0x0C, void return):
    // locks manager+0x10C, dispatches vtable[+0x20] = 0x005A6D00
    // (WorldwidePlatformInvitationAccepted), unlocks manager+0x10C.
    using PlatformInviteJoinFn = void (__stdcall *)(void*, uint32_t, uint32_t);
    reinterpret_cast<PlatformInviteJoinFn>(join_fn_va)(invite_svc, platform_lobby_id, 0u);
    return true;
}

bool ReadNativeHostInviteLobbyId(uint32_t* out_lo32, unsigned image_base) {
    if (out_lo32) *out_lo32 = 0u;
    if (!out_lo32) return false;

    const unsigned base = ResolveImageBase(image_base);
    unsigned ps = 0u;
    unsigned chosen_record = 0u;
    bool local_is_host = false;
    if (!FindActiveNativePartyRecord(base, &ps, &chosen_record, &local_is_host)) {
        return false;
    }

    unsigned char create_pending_byte = 0u;
    if (!lss::dow2::native_memory::ReadU8(ps + kPartySteamCreatePendingOffset, &create_pending_byte) ||
        !lss::dow2::native_memory::RangeReadable(ps + kPartySteamLobbyLoOffset, 8u)) {
        return false;
    }

    uint32_t steam_lo32 = 0u;
    uint32_t steam_hi32 = 0u;
    std::memcpy(&steam_lo32, reinterpret_cast<const void*>(ps + kPartySteamLobbyLoOffset),
                sizeof(steam_lo32));
    std::memcpy(&steam_hi32, reinterpret_cast<const void*>(ps + kPartySteamLobbyHiOffset),
                sizeof(steam_hi32));

    unsigned record_platform_id = 0u;
    unsigned record_lock_state = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(
            chosen_record + kPartyRecordPlatformLobbyIdOffset, &record_platform_id) ||
        !lss::dow2::native_memory::ReadNativeWord(
            chosen_record + kPartyRecordLockStateOffset, &record_lock_state)) {
        return false;
    }

    LobbyInviteReadinessInput readiness{};
    readiness.service_valid = true;
    readiness.has_party = true;
    readiness.local_is_host = local_is_host;
    readiness.steam_create_pending = (create_pending_byte != 0u);
    readiness.steam_lobby_lo32 = steam_lo32;
    readiness.steam_lobby_hi32 = steam_hi32;
    readiness.record_platform_lobby_id = record_platform_id;
    readiness.record_lock_state = record_lock_state;

    if (!EvaluateLobbyInviteReadiness(readiness)) {
        return false;
    }

    *out_lo32 = steam_lo32;
    return true;
}

bool ReadNativeGuestInviteLobbyId(uint32_t* out_lo32, unsigned image_base) {
    if (out_lo32) *out_lo32 = 0u;
    if (!out_lo32) return false;

    const unsigned base = ResolveImageBase(image_base);
    unsigned ps = 0u;
    unsigned chosen_record = 0u;
    bool local_is_host = false;
    if (!FindActiveNativePartyRecord(base, &ps, &chosen_record, &local_is_host) ||
        local_is_host) {
        return false;
    }

    unsigned record_platform_id = 0u;
    unsigned record_lock_state = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(
            chosen_record + kPartyRecordPlatformLobbyIdOffset, &record_platform_id) ||
        !lss::dow2::native_memory::ReadNativeWord(
            chosen_record + kPartyRecordLockStateOffset, &record_lock_state) ||
        record_lock_state != 0u ||
        record_platform_id == 0u) {
        return false;
    }

    *out_lo32 = record_platform_id;
    return true;
}

bool ReadNativeHostPartyLocked(bool* out_locked, unsigned image_base) {
    if (out_locked) *out_locked = false;
    if (!out_locked) return false;

    const unsigned base = ResolveImageBase(image_base);
    unsigned ps = 0u;
    unsigned chosen_record = 0u;
    bool local_is_host = false;
    if (!FindActiveNativePartyRecord(base, &ps, &chosen_record, &local_is_host) ||
        !local_is_host) {
        return false;
    }

    unsigned record_lock_state = 0u;
    if (!lss::dow2::native_memory::ReadNativeWord(
            chosen_record + kPartyRecordLockStateOffset, &record_lock_state)) {
        return false;
    }
    *out_locked = (record_lock_state != 0u);
    return true;
}

unsigned BuildStaleInviteErrorStub(unsigned char* out,
                                   unsigned capacity,
                                   unsigned stub_va,
                                   unsigned handler_va,
                                   unsigned resume_va) {
    if (!out || capacity < kStaleInviteStubCodeBytes || !stub_va || !handler_va || !resume_va) {
        return 0u;
    }
    if (!FitsRel32(stub_va + kStaleInviteStubCodeBytes, resume_va)) {
        return 0u;
    }

    unsigned n = 0u;
    out[n++] = 0x9Cu; // pushfd
    out[n++] = 0x60u; // pushad
    out[n++] = 0x8Bu; out[n++] = 0x43u; out[n++] = 0x24u; // mov eax, DWORD PTR [ebx+0x24]
    out[n++] = 0x50u; // push eax
    out[n++] = 0xB8u; // mov eax, imm32 (handler_va)
    out[n++] = static_cast<unsigned char>(handler_va & 0xFFu);
    out[n++] = static_cast<unsigned char>((handler_va >> 8u) & 0xFFu);
    out[n++] = static_cast<unsigned char>((handler_va >> 16u) & 0xFFu);
    out[n++] = static_cast<unsigned char>((handler_va >> 24u) & 0xFFu);
    out[n++] = 0xFFu; out[n++] = 0xD0u; // call eax
    out[n++] = 0x83u; out[n++] = 0xC4u; out[n++] = 0x04u; // add esp, 4
    out[n++] = 0x61u; // popad
    out[n++] = 0x9Du; // popfd
    for (unsigned i = 0u; i < kOnInvitationEventStealBytes; ++i) {
        out[n++] = kOnInvitationEventOriginalSteal[i]; // mov eax, [ebx+0x24]; cmp eax, 2
    }
    out[n++] = 0xE9u; // jmp rel32 resume_va
    WriteRel32(out + n, stub_va + n + 4u, resume_va);
    n += 4u;
    return n;
}

bool StaleInviteErrorHookPinsOk(unsigned image_base) {
    const unsigned base = ResolveImageBase(image_base);
    if (!base || base > UINT_MAX - kOnInvitationEventSiteRva - kOnInvitationEventPinBytes) {
        return false;
    }
    const unsigned site_va = base + kOnInvitationEventSiteRva;
    return lss::dow2::native_memory::PageExecutableInImage(site_va, base) &&
           BytesMatch(site_va, kOnInvitationEventPinnedBytes, kOnInvitationEventPinBytes);
}

bool InstallStaleInviteErrorHook(unsigned image_base) {
    if (g_stale_hook.installed) return true;

    const unsigned base = ResolveImageBase(image_base);
    if (!StaleInviteErrorHookPinsOk(base)) {
        return false;
    }

    const unsigned site_va = base + kOnInvitationEventSiteRva;
    const unsigned resume_va = base + kOnInvitationEventResumeRva;
    const unsigned handler_va =
        static_cast<unsigned>(reinterpret_cast<uintptr_t>(&OnPlatformInvitationEventResult));

    void* stub_page = AllocateReachableStubPage(site_va, resume_va);
    if (!stub_page) {
        return false;
    }

    const unsigned stub_va = static_cast<unsigned>(reinterpret_cast<uintptr_t>(stub_page));
    unsigned char stub_code[kStaleInviteStubCodeBytes] = {};
    const unsigned built = BuildStaleInviteErrorStub(
        stub_code, sizeof(stub_code), stub_va, handler_va, resume_va);
    if (built != kStaleInviteStubCodeBytes || !FitsRel32(site_va + 5u, stub_va)) {
        VirtualFree(stub_page, 0u, MEM_RELEASE);
        return false;
    }

    std::memcpy(stub_page, stub_code, built);
    FlushInstructionCache(GetCurrentProcess(), stub_page, built);
    DWORD old_stub_protect = 0u;
    (void)VirtualProtect(stub_page, 4096u, PAGE_EXECUTE_READ, &old_stub_protect);

    unsigned char patch[kOnInvitationEventStealBytes] = {};
    std::memset(patch, 0x90, sizeof(patch));
    patch[0] = 0xE9u;
    WriteRel32(patch + 1u, site_va + 5u, stub_va);

    std::memcpy(g_stale_hook.saved_bytes, kOnInvitationEventOriginalSteal,
                sizeof(g_stale_hook.saved_bytes));
    if (!WriteCodeBytes(reinterpret_cast<void*>(site_va), patch, sizeof(patch)) ||
        !BytesMatch(site_va, patch, sizeof(patch))) {
        VirtualFree(stub_page, 0u, MEM_RELEASE);
        return false;
    }

    InterlockedExchange(&g_has_pending_stale_error, 0);
    InterlockedExchange(&g_pending_stale_error_code, 0);
    g_stale_hook.site_va = site_va;
    g_stale_hook.stub_page = stub_page;
    g_stale_hook.installed = true;
    return true;
}

bool RemoveStaleInviteErrorHook() {
    if (!g_stale_hook.installed) return true;
    if (!g_stale_hook.site_va) return false;

    if (!WriteCodeBytes(reinterpret_cast<void*>(g_stale_hook.site_va),
                        g_stale_hook.saved_bytes,
                        sizeof(g_stale_hook.saved_bytes)) ||
        !BytesMatch(g_stale_hook.site_va,
                    g_stale_hook.saved_bytes,
                    sizeof(g_stale_hook.saved_bytes))) {
        return false;
    }

    if (g_stale_hook.stub_page) {
        VirtualFree(g_stale_hook.stub_page, 0u, MEM_RELEASE);
    }
    g_stale_hook.stub_page = nullptr;
    g_stale_hook.site_va = 0u;
    g_stale_hook.installed = false;
    InterlockedExchange(&g_has_pending_stale_error, 0);
    InterlockedExchange(&g_pending_stale_error_code, 0);
    return true;
}

bool IsStaleInviteErrorHookInstalled() {
    return g_stale_hook.installed;
}

void RecordStaleInviteErrorForTest(int error_code) {
    if (error_code == 0) {
        InterlockedExchange(&g_has_pending_stale_error, 0);
        InterlockedExchange(&g_pending_stale_error_code, 0);
        return;
    }
    InterlockedExchange(&g_pending_stale_error_code, static_cast<LONG>(error_code));
    InterlockedExchange(&g_has_pending_stale_error, 1);
}

bool ConsumePendingStaleInviteError(int* out_error_code) {
    if (out_error_code) *out_error_code = 0;
    if (InterlockedExchange(&g_has_pending_stale_error, 0) == 0) {
        return false;
    }
    const LONG code = InterlockedExchange(&g_pending_stale_error_code, 0);
    if (code == 0) {
        return false;
    }
    if (out_error_code) *out_error_code = static_cast<int>(code);
    return true;
}

} // namespace lss_network
