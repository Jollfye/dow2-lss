#ifndef LSS_STORAGE_CONFIG_LOBBY_INVITE_BASE_URL_H
#define LSS_STORAGE_CONFIG_LOBBY_INVITE_BASE_URL_H

#include "../../core/model/rules/last_stand_settings.h"
#include "../../core/network/lobby_invite_link.h"

#include <cstddef>
#include <string>
#include <string_view>

namespace lss {

inline bool IsDevelopmentInviteBaseUrlProfileEnabled() {
#if defined(LSS_ENABLE_DEVELOPMENT_PROFILE)
    return true;
#else
    return false;
#endif
}

inline bool IsValidLobbyInviteBaseUrlOverride(std::string_view raw) {
    if (raw.empty() || raw.size() >= kLobbyInviteBaseUrlCapacity) return false;
    auto eq_ci = [](char a, char b) -> bool {
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
        return a == b;
    };
    auto starts_ci = [&](std::string_view prefix) -> bool {
        if (raw.size() < prefix.size()) return false;
        for (std::size_t i = 0u; i < prefix.size(); ++i) {
            if (!eq_ci(raw[i], prefix[i])) return false;
        }
        return true;
    };

    std::size_t scheme_len = 0u;
    if (starts_ci("http://")) {
        scheme_len = 7u;
    } else if (starts_ci("https://")) {
        scheme_len = 8u;
    } else {
        return false;
    }

    if (raw.size() <= scheme_len || raw[scheme_len] == '/') return false;
    for (char ch : raw) {
        const unsigned char u = static_cast<unsigned char>(ch);
        if (u <= 0x20u || u >= 0x7Fu) return false;
        if (ch == '#' || ch == '?' || ch == '\\' || ch == '"' ||
            ch == '<' || ch == '>' || ch == '\'' || ch == '`') {
            return false;
        }
    }
    return true;
}

// Resolves the effective shareable lobby invite base URL.
// In release builds (`development_profile_enabled == false`), `dev_override` is
// ignored and `lss_network::DefaultLobbyInviteBaseUrl(mod)` is always returned.
// In explicit development profile builds, a valid `http://` or `https://`
// override is normalized (trailing `/` stripped, `/join/lss` or `/join/lssfs`
// appended unless `/join/` is already present in the path).
std::string ResolveLobbyInviteBaseUrl(
    lss_network::InviteModTarget mod,
    std::string_view dev_override,
    bool development_profile_enabled = IsDevelopmentInviteBaseUrlProfileEnabled());

std::wstring ResolveLobbyInviteBaseUrlW(
    lss_network::InviteModTarget mod,
    std::string_view dev_override,
    bool development_profile_enabled = IsDevelopmentInviteBaseUrlProfileEnabled());

} // namespace lss

#endif // LSS_STORAGE_CONFIG_LOBBY_INVITE_BASE_URL_H
