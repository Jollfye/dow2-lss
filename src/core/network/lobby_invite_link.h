#ifndef LSS_CORE_NETWORK_LOBBY_INVITE_LINK_H
#define LSS_CORE_NETWORK_LOBBY_INVITE_LINK_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace lss_network {

inline constexpr std::size_t kMaxLobbyInviteInputLength = 128u;

enum class InviteModTarget : uint8_t {
    kUnspecified = 0,
    kLss = 1,
    kLssFs = 2,
};

enum class InviteParseError : uint8_t {
    kNone = 0,
    kEmpty,
    kTooLong,
    kInvalidFormat,
    kInvalidHexCode,
    kZeroLobbyId,
    kWrongMod,
};

struct ParsedLobbyInvite {
    InviteParseError error = InviteParseError::kNone;
    InviteModTarget parsed_mod = InviteModTarget::kUnspecified;
    uint32_t platform_lobby_id = 0u;

    bool ok() const {
        return error == InviteParseError::kNone && platform_lobby_id != 0u;
    }
};

struct LobbyInviteReadinessInput {
    bool service_valid = false;
    bool has_party = false;
    bool local_is_host = false;
    bool steam_create_pending = false;
    uint32_t steam_lobby_lo32 = 0u;
    uint32_t steam_lobby_hi32 = 0u;
    uint32_t record_platform_lobby_id = 0u;
    uint32_t record_lock_state = 0u;
};

struct LobbyInvitePauseInput {
    bool local_is_host = false;
    bool is_ai_mode = false;
    bool is_vanilla_or_fs_mode = false;
    int member_count = 1;
    int open_slot_count = 0;
};

struct LobbyInviteRotationInput {
    bool invite_shared_for_party = false;
    bool local_is_host = false;
    bool is_ai_mode = false;
    bool is_solo_mode = false;
    bool is_vanilla_or_fs_mode = false;
    bool local_start_requested = false;
    int member_count = 0;
    int open_slot_count = 0;
};

std::string_view DefaultLobbyInviteBaseUrl(InviteModTarget mod);

std::string FormatLobbyCodeHex(uint32_t platform_lobby_id);
std::wstring FormatLobbyCodeHexW(uint32_t platform_lobby_id);

std::string FormatCustomJoinUri(InviteModTarget mod, uint32_t platform_lobby_id);
std::wstring FormatCustomJoinUriW(InviteModTarget mod, uint32_t platform_lobby_id);

std::string FormatShareableLobbyInvite(InviteModTarget mod,
                                       uint32_t platform_lobby_id,
                                       std::string_view base_url = {});
std::wstring FormatShareableLobbyInviteW(InviteModTarget mod,
                                         uint32_t platform_lobby_id,
                                         std::wstring_view base_url = {});

ParsedLobbyInvite ParseLobbyInviteInput(std::string_view raw,
                                        InviteModTarget expected_mod = InviteModTarget::kUnspecified);
ParsedLobbyInvite ParseLobbyInviteInputW(std::wstring_view raw,
                                         InviteModTarget expected_mod = InviteModTarget::kUnspecified);

ParsedLobbyInvite ParseStrictJoinUriW(std::wstring_view uri,
                                      InviteModTarget expected_mod);

inline bool EvaluateLobbyInviteReadiness(const LobbyInviteReadinessInput& input) {
    constexpr uint32_t kSteamLobbyAccountTypeMask = 0x00F00000u;
    constexpr uint32_t kSteamLobbyAccountTypeChat = 0x00800000u;
    constexpr uint32_t kSteamLobbyChatInstanceFlag = 0x00040000u;
    return input.service_valid &&
           input.has_party &&
           input.local_is_host &&
           !input.steam_create_pending &&
           input.steam_lobby_lo32 != 0u &&
           (input.steam_lobby_hi32 & kSteamLobbyAccountTypeMask) == kSteamLobbyAccountTypeChat &&
           (input.steam_lobby_hi32 & kSteamLobbyChatInstanceFlag) != 0u &&
           input.record_platform_lobby_id == input.steam_lobby_lo32 &&
           input.record_lock_state == 0u;
}

inline bool ShouldPauseLobbyInviteId(const LobbyInvitePauseInput& input) {
    if (!input.local_is_host || input.member_count < 2) {
        return false;
    }
    if (input.is_ai_mode) {
        return input.member_count >= 1 + input.open_slot_count;
    }
    if (input.is_vanilla_or_fs_mode) {
        return input.member_count >= 3;
    }
    return false;
}

inline bool ShouldRotateLobbyInviteId(const LobbyInviteRotationInput& input) {
    return input.local_is_host && input.local_start_requested;
}

} // namespace lss_network

#endif // LSS_CORE_NETWORK_LOBBY_INVITE_LINK_H
