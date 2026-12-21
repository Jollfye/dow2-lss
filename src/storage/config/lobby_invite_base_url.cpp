#include "lobby_invite_base_url.h"

#include <cstddef>

namespace lss {
namespace {

char ToLowerAscii(char ch) {
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
}

bool ContainsIgnoreCaseAscii(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) return true;
    if (haystack.size() < needle.size()) return false;
    for (std::size_t i = 0u; i + needle.size() <= haystack.size(); ++i) {
        bool match = true;
        for (std::size_t j = 0u; j < needle.size(); ++j) {
            if (ToLowerAscii(haystack[i + j]) != ToLowerAscii(needle[j])) {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}

bool EndsWithIgnoreCaseAscii(std::string_view text, std::string_view suffix) {
    if (text.size() < suffix.size()) return false;
    const std::size_t offset = text.size() - suffix.size();
    for (std::size_t i = 0u; i < suffix.size(); ++i) {
        if (ToLowerAscii(text[offset + i]) != ToLowerAscii(suffix[i])) return false;
    }
    return true;
}

const char* ModJoinSlug(lss_network::InviteModTarget mod) {
    switch (mod) {
    case lss_network::InviteModTarget::kLss:
        return "lss";
    case lss_network::InviteModTarget::kLssFs:
        return "lssfs";
    default:
        return nullptr;
    }
}

} // namespace

std::string ResolveLobbyInviteBaseUrl(lss_network::InviteModTarget mod,
                                      std::string_view dev_override,
                                      bool development_profile_enabled) {
    const char* slug = ModJoinSlug(mod);
    if (!slug) return {};

    if (!development_profile_enabled || !IsValidLobbyInviteBaseUrlOverride(dev_override)) {
        const std::string_view def = lss_network::DefaultLobbyInviteBaseUrl(mod);
        return std::string(def.data(), def.size());
    }

    std::string_view normalized = dev_override;
    while (!normalized.empty() && normalized.back() == '/') {
        normalized.remove_suffix(1u);
    }
    if (normalized.size() < 8u) {
        const std::string_view def = lss_network::DefaultLobbyInviteBaseUrl(mod);
        return std::string(def.data(), def.size());
    }

    const std::size_t scheme_len = (ToLowerAscii(normalized[4]) == 's') ? 8u : 7u;
    const std::size_t path_pos = normalized.find('/', scheme_len);
    const std::string_view path = (path_pos == std::string_view::npos)
                                      ? std::string_view{}
                                      : normalized.substr(path_pos);

    std::string out(normalized.data(), normalized.size());
    if (ContainsIgnoreCaseAscii(path, "/join/")) {
        return out;
    }
    if (EndsWithIgnoreCaseAscii(path, "/join")) {
        out.push_back('/');
        out.append(slug);
        return out;
    }
    out.append("/join/");
    out.append(slug);
    return out;
}

std::wstring ResolveLobbyInviteBaseUrlW(lss_network::InviteModTarget mod,
                                        std::string_view dev_override,
                                        bool development_profile_enabled) {
    const std::string narrow = ResolveLobbyInviteBaseUrl(mod, dev_override, development_profile_enabled);
    std::wstring out;
    out.reserve(narrow.size());
    for (char ch : narrow) {
        out.push_back(static_cast<wchar_t>(static_cast<unsigned char>(ch)));
    }
    return out;
}

} // namespace lss
