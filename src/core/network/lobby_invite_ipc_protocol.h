#ifndef LSS_CORE_NETWORK_LOBBY_INVITE_IPC_PROTOCOL_H
#define LSS_CORE_NETWORK_LOBBY_INVITE_IPC_PROTOCOL_H

#include "lobby_invite_link.h"

#include <cstdint>
#include <string>

namespace lss_network {

inline constexpr uint32_t kLobbyJoinIpcMagic = 0x4C534A4Eu;
inline constexpr uint16_t kLobbyJoinIpcVersion = 1u;

enum class LobbyJoinIpcStatus : uint32_t {
    kOkJoining = 0u,
    kInMatch = 1u,
    kEditorActive = 2u,
    kNotReady = 3u,
    kWrongMod = 4u,
    kInvalidArgs = 5u,
    kPipeUnavailable = 6u,
    kTimeout = 7u,
    kInternalError = 8u,
};

#pragma pack(push, 1)
struct LobbyJoinIpcRequest {
    uint32_t magic = kLobbyJoinIpcMagic;
    uint16_t version = kLobbyJoinIpcVersion;
    uint8_t mod_target = static_cast<uint8_t>(InviteModTarget::kUnspecified);
    uint8_t reserved = 0u;
    uint32_t platform_lobby_id = 0u;
};

struct LobbyJoinIpcResponse {
    uint32_t magic = kLobbyJoinIpcMagic;
    uint16_t version = kLobbyJoinIpcVersion;
    uint16_t reserved = 0u;
    uint32_t status = static_cast<uint32_t>(LobbyJoinIpcStatus::kInternalError);
};
#pragma pack(pop)

static_assert(sizeof(LobbyJoinIpcRequest) == 12u, "LobbyJoinIpcRequest must be 12 bytes");
static_assert(sizeof(LobbyJoinIpcResponse) == 12u, "LobbyJoinIpcResponse must be 12 bytes");

std::wstring FormatLobbyJoinPipeName(InviteModTarget mod, uint32_t process_id);

LobbyJoinIpcStatus SendLobbyJoinIpcRequest(InviteModTarget mod,
                                           uint32_t process_id,
                                           uint32_t platform_lobby_id,
                                           uint32_t timeout_ms = 2500u);

LobbyJoinIpcStatus SendLobbyJoinIpcRequestToPipe(const std::wstring& pipe_name,
                                                 InviteModTarget mod,
                                                 uint32_t platform_lobby_id,
                                                 uint32_t timeout_ms = 2500u);

} // namespace lss_network

#endif // LSS_CORE_NETWORK_LOBBY_INVITE_IPC_PROTOCOL_H
