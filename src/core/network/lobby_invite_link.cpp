#include "lobby_invite_link.h"

#ifdef LSS_USE_GENERATED_INVITE_URLS
#include "lss_invite_urls.generated.h"
#endif

namespace lss_network {
namespace {

constexpr char kHexLower[16] = {
    '0', '1', '2', '3', '4', '5', '6', '7',
    '8', '9', 'a', 'b', 'c', 'd', 'e', 'f',
};

bool IsAsciiWhitespace(char ch) {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

bool IsAsciiWhitespaceW(wchar_t ch) {
    return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n';
}

char AsciiLower(char ch) {
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch + ('a' - 'A')) : ch;
}

bool EqualsIgnoreCaseAscii(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0u; i < a.size(); ++i) {
        if (AsciiLower(a[i]) != AsciiLower(b[i])) return false;
    }
    return true;
}

bool StartsWithIgnoreCaseAscii(std::string_view text, std::string_view prefix) {
    if (text.size() < prefix.size()) return false;
    return EqualsIgnoreCaseAscii(text.substr(0u, prefix.size()), prefix);
}

std::string_view TrimAsciiWhitespace(std::string_view s) {
    std::size_t start = 0u;
    while (start < s.size() && IsAsciiWhitespace(s[start])) ++start;
    std::size_t end = s.size();
    while (end > start && IsAsciiWhitespace(s[end - 1u])) --end;
    return s.substr(start, end - start);
}

std::wstring_view TrimAsciiWhitespaceW(std::wstring_view s) {
    std::size_t start = 0u;
    while (start < s.size() && IsAsciiWhitespaceW(s[start])) ++start;
    std::size_t end = s.size();
    while (end > start && IsAsciiWhitespaceW(s[end - 1u])) --end;
    return s.substr(start, end - start);
}

bool ContainsForbiddenControlOrShellChar(std::string_view s) {
    for (char ch : s) {
        const unsigned char u = static_cast<unsigned char>(ch);
        if (u <= 0x20u || u >= 0x7Fu) return true;
        switch (ch) {
        case '"':
        case '\'':
        case ';':
        case '|':
        case '&':
        case '<':
        case '>':
        case '`':
        case '\\':
        case '$':
            return true;
        default:
            break;
        }
    }
    return false;
}

bool IsValidHostChar(char ch) {
    return (ch >= 'a' && ch <= 'z') ||
           (ch >= 'A' && ch <= 'Z') ||
           (ch >= '0' && ch <= '9') ||
           ch == '.' || ch == '-' || ch == ':' || ch == '[' || ch == ']';
}

bool IsValidUrlPathChar(char ch) {
    return (ch >= 'a' && ch <= 'z') ||
           (ch >= 'A' && ch <= 'Z') ||
           (ch >= '0' && ch <= '9') ||
           ch == '/' || ch == '.' || ch == '-' || ch == '_' || ch == '~' ||
           ch == '%' || ch == '?' || ch == '=';
}

int HexDigitValue(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return 10 + (ch - 'a');
    if (ch >= 'A' && ch <= 'F') return 10 + (ch - 'A');
    return -1;
}

InviteParseError ParseHexLobbyCode(std::string_view token, uint32_t* out_id) {
    if (out_id) *out_id = 0u;
    if (token.empty() || token.size() > 8u) {
        return InviteParseError::kInvalidHexCode;
    }
    uint32_t value = 0u;
    for (char ch : token) {
        const int digit = HexDigitValue(ch);
        if (digit < 0) {
            return InviteParseError::kInvalidHexCode;
        }
        value = (value << 4u) | static_cast<uint32_t>(digit);
    }
    if (value == 0u) {
        return InviteParseError::kZeroLobbyId;
    }
    if (out_id) *out_id = value;
    return InviteParseError::kNone;
}

bool ModMatchesExpectation(InviteModTarget parsed_mod, InviteModTarget expected_mod) {
    if (expected_mod == InviteModTarget::kUnspecified ||
        parsed_mod == InviteModTarget::kUnspecified) {
        return true;
    }
    return parsed_mod == expected_mod;
}

InviteModTarget DetectHttpPathModTarget(std::string_view path_and_query) {
    const std::size_t qpos = path_and_query.find('?');
    const std::string_view path = (qpos == std::string_view::npos)
        ? path_and_query
        : path_and_query.substr(0u, qpos);

    std::string_view prev_seg;
    std::string_view last_seg;
    std::size_t i = 0u;
    while (i < path.size()) {
        while (i < path.size() && path[i] == '/') ++i;
        const std::size_t start = i;
        while (i < path.size() && path[i] != '/') ++i;
        if (i > start) {
            const std::string_view seg = path.substr(start, i - start);
            if (EqualsIgnoreCaseAscii(seg, "index.html") ||
                EqualsIgnoreCaseAscii(seg, "index.htm")) {
                continue;
            }
            if (EqualsIgnoreCaseAscii(prev_seg, "join")) {
                if (EqualsIgnoreCaseAscii(seg, "lss")) return InviteModTarget::kLss;
                if (EqualsIgnoreCaseAscii(seg, "lssfs")) return InviteModTarget::kLssFs;
            }
            prev_seg = seg;
            last_seg = seg;
        }
    }
    if (EqualsIgnoreCaseAscii(last_seg, "lss")) return InviteModTarget::kLss;
    if (EqualsIgnoreCaseAscii(last_seg, "lssfs")) return InviteModTarget::kLssFs;
    return InviteModTarget::kUnspecified;
}

ParsedLobbyInvite ParseCustomUriBody(std::string_view body,
                                     InviteModTarget parsed_mod,
                                     InviteModTarget expected_mod) {
    ParsedLobbyInvite result{};
    result.parsed_mod = parsed_mod;

    if (!StartsWithIgnoreCaseAscii(body, "join/")) {
        result.error = InviteParseError::kInvalidFormat;
        return result;
    }
    std::string_view code = body.substr(5u);
    if (!code.empty() && code.back() == '/') {
        code.remove_suffix(1u);
    }
    if (code.empty() || code.find('/') != std::string_view::npos ||
        code.find('?') != std::string_view::npos ||
        code.find('#') != std::string_view::npos) {
        result.error = InviteParseError::kInvalidFormat;
        return result;
    }

    uint32_t lobby_id = 0u;
    const InviteParseError hex_err = ParseHexLobbyCode(code, &lobby_id);
    if (hex_err != InviteParseError::kNone) {
        result.error = hex_err;
        return result;
    }
    if (!ModMatchesExpectation(parsed_mod, expected_mod)) {
        result.error = InviteParseError::kWrongMod;
        return result;
    }
    result.error = InviteParseError::kNone;
    result.platform_lobby_id = lobby_id;
    return result;
}

} // namespace

std::string_view DefaultLobbyInviteBaseUrl(InviteModTarget mod) {
    switch (mod) {
    case InviteModTarget::kLss:
#ifdef LSS_INVITE_BASE_URL
        return std::string_view(LSS_INVITE_BASE_URL);
#else
        return std::string_view{};
#endif
    case InviteModTarget::kLssFs:
#ifdef LSSFS_INVITE_BASE_URL
        return std::string_view(LSSFS_INVITE_BASE_URL);
#else
        return std::string_view{};
#endif
    default:
        return std::string_view{};
    }
}

std::string FormatLobbyCodeHex(uint32_t platform_lobby_id) {
    std::string out(8u, '0');
    for (int i = 7; i >= 0; --i) {
        out[static_cast<std::size_t>(i)] = kHexLower[platform_lobby_id & 0x0Fu];
        platform_lobby_id >>= 4u;
    }
    return out;
}

std::wstring FormatLobbyCodeHexW(uint32_t platform_lobby_id) {
    std::wstring out(8u, L'0');
    for (int i = 7; i >= 0; --i) {
        out[static_cast<std::size_t>(i)] = static_cast<wchar_t>(kHexLower[platform_lobby_id & 0x0Fu]);
        platform_lobby_id >>= 4u;
    }
    return out;
}

std::string FormatCustomJoinUri(InviteModTarget mod, uint32_t platform_lobby_id) {
    if (platform_lobby_id == 0u) return {};
    if (mod == InviteModTarget::kLss) {
        return std::string("dow2lss://join/") + FormatLobbyCodeHex(platform_lobby_id);
    }
    if (mod == InviteModTarget::kLssFs) {
        return std::string("dow2lssfs://join/") + FormatLobbyCodeHex(platform_lobby_id);
    }
    return {};
}

std::wstring FormatCustomJoinUriW(InviteModTarget mod, uint32_t platform_lobby_id) {
    if (platform_lobby_id == 0u) return {};
    if (mod == InviteModTarget::kLss) {
        return std::wstring(L"dow2lss://join/") + FormatLobbyCodeHexW(platform_lobby_id);
    }
    if (mod == InviteModTarget::kLssFs) {
        return std::wstring(L"dow2lssfs://join/") + FormatLobbyCodeHexW(platform_lobby_id);
    }
    return {};
}

std::string FormatShareableLobbyInvite(InviteModTarget mod,
                                       uint32_t platform_lobby_id,
                                       std::string_view base_url) {
    if (platform_lobby_id == 0u || mod == InviteModTarget::kUnspecified) {
        return {};
    }
    std::string_view effective = TrimAsciiWhitespace(base_url);
    if (effective.empty()) {
        effective = TrimAsciiWhitespace(DefaultLobbyInviteBaseUrl(mod));
    }
    while (!effective.empty() && effective.back() == '#') {
        effective.remove_suffix(1u);
    }
    if (effective.empty()) {
        return FormatCustomJoinUri(mod, platform_lobby_id);
    }
    std::string out;
    out.reserve(effective.size() + 9u);
    out.append(effective.data(), effective.size());
    out.push_back('#');
    out.append(FormatLobbyCodeHex(platform_lobby_id));
    return out;
}

std::wstring FormatShareableLobbyInviteW(InviteModTarget mod,
                                         uint32_t platform_lobby_id,
                                         std::wstring_view base_url) {
    if (platform_lobby_id == 0u || mod == InviteModTarget::kUnspecified) {
        return {};
    }
    std::wstring_view effective = TrimAsciiWhitespaceW(base_url);
    while (!effective.empty() && effective.back() == L'#') {
        effective.remove_suffix(1u);
    }
    if (!effective.empty()) {
        std::wstring out;
        out.reserve(effective.size() + 9u);
        out.append(effective.data(), effective.size());
        out.push_back(L'#');
        out.append(FormatLobbyCodeHexW(platform_lobby_id));
        return out;
    }

    std::string_view def = TrimAsciiWhitespace(DefaultLobbyInviteBaseUrl(mod));
    while (!def.empty() && def.back() == '#') {
        def.remove_suffix(1u);
    }
    if (def.empty()) {
        return FormatCustomJoinUriW(mod, platform_lobby_id);
    }
    std::wstring out;
    out.reserve(def.size() + 9u);
    for (char ch : def) {
        out.push_back(static_cast<wchar_t>(static_cast<unsigned char>(ch)));
    }
    out.push_back(L'#');
    out.append(FormatLobbyCodeHexW(platform_lobby_id));
    return out;
}

ParsedLobbyInvite ParseLobbyInviteInput(std::string_view raw, InviteModTarget expected_mod) {
    ParsedLobbyInvite result{};
    if (raw.size() > kMaxLobbyInviteInputLength) {
        result.error = InviteParseError::kTooLong;
        return result;
    }

    const std::string_view trimmed = TrimAsciiWhitespace(raw);
    if (trimmed.empty()) {
        result.error = InviteParseError::kEmpty;
        return result;
    }

    if (ContainsForbiddenControlOrShellChar(trimmed)) {
        result.error = InviteParseError::kInvalidFormat;
        return result;
    }

    // 1. Custom join URI: dow2lss://join/<hex> or dow2lssfs://join/<hex>
    if (StartsWithIgnoreCaseAscii(trimmed, "dow2lss://")) {
        return ParseCustomUriBody(trimmed.substr(10u), InviteModTarget::kLss, expected_mod);
    }
    if (StartsWithIgnoreCaseAscii(trimmed, "dow2lssfs://")) {
        return ParseCustomUriBody(trimmed.substr(12u), InviteModTarget::kLssFs, expected_mod);
    }

    // 2. HTTP / HTTPS bounce URL: https://host/...#<hex> or http://host/...#<hex>
    std::size_t scheme_len = 0u;
    if (StartsWithIgnoreCaseAscii(trimmed, "https://")) {
        scheme_len = 8u;
    } else if (StartsWithIgnoreCaseAscii(trimmed, "http://")) {
        scheme_len = 7u;
    }
    if (scheme_len > 0u) {
        const std::string_view after_scheme = trimmed.substr(scheme_len);
        const std::size_t hash_pos = after_scheme.find('#');
        if (hash_pos == std::string_view::npos || hash_pos == 0u) {
            result.error = InviteParseError::kInvalidFormat;
            return result;
        }
        const std::string_view authority_and_path = after_scheme.substr(0u, hash_pos);
        const std::string_view fragment = after_scheme.substr(hash_pos + 1u);
        if (fragment.find('#') != std::string_view::npos) {
            result.error = InviteParseError::kInvalidFormat;
            return result;
        }

        const std::size_t slash_pos = authority_and_path.find('/');
        const std::size_t query_pos = authority_and_path.find('?');
        std::size_t host_end = authority_and_path.size();
        if (slash_pos != std::string_view::npos && slash_pos < host_end) host_end = slash_pos;
        if (query_pos != std::string_view::npos && query_pos < host_end) host_end = query_pos;
        const std::string_view host = authority_and_path.substr(0u, host_end);
        if (host.empty() || host.front() == ':' || host.front() == '.') {
            result.error = InviteParseError::kInvalidFormat;
            return result;
        }
        for (char ch : host) {
            if (!IsValidHostChar(ch)) {
                result.error = InviteParseError::kInvalidFormat;
                return result;
            }
        }
        const std::string_view path_and_query = authority_and_path.substr(host_end);
        for (char ch : path_and_query) {
            if (!IsValidUrlPathChar(ch)) {
                result.error = InviteParseError::kInvalidFormat;
                return result;
            }
        }

        result.parsed_mod = DetectHttpPathModTarget(path_and_query);
        uint32_t lobby_id = 0u;
        const InviteParseError hex_err = ParseHexLobbyCode(fragment, &lobby_id);
        if (hex_err != InviteParseError::kNone) {
            result.error = hex_err;
            return result;
        }
        if (!ModMatchesExpectation(result.parsed_mod, expected_mod)) {
            result.error = InviteParseError::kWrongMod;
            return result;
        }
        result.error = InviteParseError::kNone;
        result.platform_lobby_id = lobby_id;
        return result;
    }

    // 3. Reject any unknown URI scheme or path/flag-like tokens cleanly.
    if (trimmed.find("://") != std::string_view::npos) {
        result.error = InviteParseError::kInvalidFormat;
        return result;
    }

    // 4. Bare code: optional leading '#' followed by 1..8 hex digits.
    std::string_view code = trimmed;
    if (code.front() == '#') {
        code.remove_prefix(1u);
    }
    if (code.empty()) {
        result.error = InviteParseError::kInvalidHexCode;
        return result;
    }
    for (char ch : code) {
        const bool is_alnum = (ch >= '0' && ch <= '9') ||
                              (ch >= 'a' && ch <= 'z') ||
                              (ch >= 'A' && ch <= 'Z');
        if (!is_alnum) {
            result.error = InviteParseError::kInvalidFormat;
            return result;
        }
    }

    uint32_t lobby_id = 0u;
    const InviteParseError hex_err = ParseHexLobbyCode(code, &lobby_id);
    if (hex_err != InviteParseError::kNone) {
        result.error = hex_err;
        return result;
    }
    result.error = InviteParseError::kNone;
    result.parsed_mod = InviteModTarget::kUnspecified;
    result.platform_lobby_id = lobby_id;
    return result;
}

ParsedLobbyInvite ParseLobbyInviteInputW(std::wstring_view raw, InviteModTarget expected_mod) {
    ParsedLobbyInvite result{};
    if (raw.size() > kMaxLobbyInviteInputLength) {
        result.error = InviteParseError::kTooLong;
        return result;
    }
    const std::wstring_view trimmed = TrimAsciiWhitespaceW(raw);
    if (trimmed.empty()) {
        result.error = InviteParseError::kEmpty;
        return result;
    }
    std::string narrow;
    narrow.reserve(trimmed.size());
    for (wchar_t ch : trimmed) {
        if (ch == L'\0' || static_cast<uint32_t>(ch) > 0x7Fu) {
            result.error = InviteParseError::kInvalidFormat;
            return result;
        }
        narrow.push_back(static_cast<char>(ch));
    }
    return ParseLobbyInviteInput(narrow, expected_mod);
}

ParsedLobbyInvite ParseStrictJoinUriW(std::wstring_view uri, InviteModTarget expected_mod) {
    ParsedLobbyInvite result{};
    if (uri.empty()) {
        result.error = InviteParseError::kEmpty;
        return result;
    }
    if (uri.size() > kMaxLobbyInviteInputLength) {
        result.error = InviteParseError::kTooLong;
        return result;
    }

    std::string narrow;
    narrow.reserve(uri.size());
    for (wchar_t ch : uri) {
        const uint32_t u = static_cast<uint32_t>(ch);
        if (u <= 0x20u || u >= 0x7Fu) {
            result.error = InviteParseError::kInvalidFormat;
            return result;
        }
        narrow.push_back(static_cast<char>(ch));
    }

    if (ContainsForbiddenControlOrShellChar(narrow)) {
        result.error = InviteParseError::kInvalidFormat;
        return result;
    }
    if (StartsWithIgnoreCaseAscii(narrow, "dow2lss://")) {
        return ParseCustomUriBody(std::string_view(narrow).substr(10u),
                                  InviteModTarget::kLss, expected_mod);
    }
    if (StartsWithIgnoreCaseAscii(narrow, "dow2lssfs://")) {
        return ParseCustomUriBody(std::string_view(narrow).substr(12u),
                                  InviteModTarget::kLssFs, expected_mod);
    }

    result.error = InviteParseError::kInvalidFormat;
    return result;
}

} // namespace lss_network
