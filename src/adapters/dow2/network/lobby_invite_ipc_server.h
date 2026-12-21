#ifndef LSS_ADAPTERS_DOW2_NETWORK_LOBBY_INVITE_IPC_SERVER_H
#define LSS_ADAPTERS_DOW2_NETWORK_LOBBY_INVITE_IPC_SERVER_H

#include "../../../core/network/lobby_invite_ipc_protocol.h"

#include <cstdint>
#include <string>

namespace lss_network {

// Verified DOW2.exe RVAs (base 0x00400000).
inline constexpr unsigned kGameWorldStateGlobalRva = 0x00F35A78u;
inline constexpr unsigned kGameInMatchFlagOffset = 0x114u;
inline constexpr unsigned kNativeOnlineRootRva = 0x00F35014u;
inline constexpr unsigned kOnlineRootVtableRva = 0x00C9BA44u;
inline constexpr unsigned kOnlineRootGetPlatformInviteSvcVtableOff = 0x40u;
inline constexpr unsigned kOnlineRootGetPlatformInviteSvcRva = 0x000C90A0u;
inline constexpr unsigned kPlatformInviteSvcVtableRva = 0x00CA963Cu;
inline constexpr unsigned kPlatformInviteSvcJoinVtableOff = 0x18u;
inline constexpr unsigned kPlatformInviteSvcJoinRva = 0x001A8010u;
inline constexpr unsigned kPlatformInviteSvcAcceptedVtableOff = 0x20u;
inline constexpr unsigned kPlatformInviteSvcAcceptedRva = 0x001A6D00u;
inline constexpr unsigned kPlatformInviteManagerLockOffset = 0x010Cu;
inline constexpr unsigned kPlatformInviteManagerLockBytes = 0x24u;
inline constexpr unsigned kPlatformInviteManagerSubOffset = 0x1C10u;
inline constexpr unsigned kPlatformInviteManagerSubBytes = 0x40u;
inline constexpr unsigned kPlatformInviteManagerAuxOffset = 0x0B10u;
inline constexpr unsigned kPlatformInviteManagerAuxBytes = 0x20u;

inline constexpr unsigned kPartySteamCreatePendingOffset = 0x5Cu;
inline constexpr unsigned kPartySteamLobbyLoOffset = 0x5Du;
inline constexpr unsigned kPartySteamLobbyHiOffset = 0x61u;
inline constexpr unsigned kPartyRecordPlatformLobbyIdOffset = 0x178u;
inline constexpr unsigned kPartyRecordLockStateOffset = 0x1D4u;

// Verified ScaleformFrontEnd::OnInvitationEvent non-zero error drop window:
//   0x0045CCFB: 8B 43 24                mov eax, DWORD PTR [ebx+0x24]
//   0x0045CCFE: 83 F8 02                cmp eax, 2
//   0x0045CD01: 59                      pop ecx
//   0x0045CD02: 0F 84 78 02 00 00       je  0x0045CF80
//   0x0045CD08: 3B C7                   cmp eax, edi
//   0x0045CD0A: 0F 85 70 02 00 00       jne 0x0045CF80
//   0x0045CD10: 8D 44 24 20             lea eax, [esp+0x20]
inline constexpr unsigned kOnInvitationEventSiteRva = 0x0005CCFBu;
inline constexpr unsigned kOnInvitationEventStealBytes = 6u;
inline constexpr unsigned kOnInvitationEventResumeRva = 0x0005CD01u;
inline constexpr unsigned kOnInvitationEventPinBytes = 25u;
inline constexpr unsigned kStaleInviteStubCodeBytes = 29u;

struct LobbyInviteJoinCallbacks {
    void* context = nullptr;
    // Returns kOkJoining when the engine can accept an invite right now, or a
    // refusal status such as kInMatch, kEditorActive, or kNotReady.
    LobbyJoinIpcStatus (*can_join_now)(void* context) = nullptr;
    // Dispatches the native join for a validated non-zero platformLobbyID.
    bool (*execute_native_join)(void* context, uint32_t platform_lobby_id) = nullptr;
};

// Local named-pipe server (current-user DACL, overlapped listener thread + UI poll).
bool StartLobbyInviteIpcServer(InviteModTarget mod, uint32_t pid);
bool StartLobbyInviteIpcServerOnPipe(const std::wstring& pipe_name, InviteModTarget mod);
void StopLobbyInviteIpcServer();
bool IsLobbyInviteIpcServerRunning();

// Called on the engine UI thread across Main Menu and Lobby.
// Returns true if a pending IPC join request was processed on this tick.
bool PollLobbyInviteIpcServer(const LobbyInviteJoinCallbacks& callbacks);

// Safe native DOW2 memory/vtable helpers (RVA + page-guarded, no raw unchecked derefs).
bool ReadNativeDow2InMatchFlag(unsigned image_base, bool* out_in_match);
bool ExecuteNativeDow2PlatformLobbyJoin(unsigned image_base, uint32_t platform_lobby_id);
bool ReadNativeHostInviteLobbyId(uint32_t* out_lo32, unsigned image_base = 0u);
bool ReadNativeGuestInviteLobbyId(uint32_t* out_lo32, unsigned image_base = 0u);
bool ReadNativeHostPartyLocked(bool* out_locked, unsigned image_base = 0u);

// Stale/expired invite error observation hook for ScaleformFrontEnd::OnInvitationEvent.
unsigned BuildStaleInviteErrorStub(unsigned char* out,
                                   unsigned capacity,
                                   unsigned stub_va,
                                   unsigned handler_va,
                                   unsigned resume_va);
bool StaleInviteErrorHookPinsOk(unsigned image_base = 0u);
bool InstallStaleInviteErrorHook(unsigned image_base = 0u);
bool RemoveStaleInviteErrorHook();
bool IsStaleInviteErrorHookInstalled();

// Clean testable helpers for stale-link error observation without DOW2.exe.
void RecordStaleInviteErrorForTest(int error_code);
bool ConsumePendingStaleInviteError(int* out_error_code);

} // namespace lss_network

#endif // LSS_ADAPTERS_DOW2_NETWORK_LOBBY_INVITE_IPC_SERVER_H
