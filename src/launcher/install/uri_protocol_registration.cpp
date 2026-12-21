#include "uri_protocol_registration.h"

#include <windows.h>

#include <vector>

namespace lss_launcher {
namespace {

class RegKeyHandle {
public:
    explicit RegKeyHandle(HKEY key = nullptr) : key_(key) {}
    ~RegKeyHandle() { Close(); }

    RegKeyHandle(const RegKeyHandle&) = delete;
    RegKeyHandle& operator=(const RegKeyHandle&) = delete;

    HKEY get() const { return key_; }
    HKEY* put() {
        Close();
        return &key_;
    }
    explicit operator bool() const { return key_ != nullptr; }

    void Close() {
        if (key_) {
            RegCloseKey(key_);
            key_ = nullptr;
        }
    }

private:
    HKEY key_;
};

bool IsSlash(wchar_t ch) {
    return ch == L'\\' || ch == L'/';
}

bool IsAsciiAlpha(wchar_t ch) {
    return (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z');
}

bool ValidClassesSubkey(const std::wstring& subkey) {
    if (subkey.empty() || subkey.size() >= 256u) return false;
    if (subkey.front() == L'\\' || subkey.back() == L'\\') return false;
    wchar_t prev = 0;
    for (wchar_t ch : subkey) {
        if (ch < 32 || ch == L'/') return false;
        if (ch == L'\\' && prev == L'\\') return false;
        prev = ch;
    }
    return true;
}

bool ReadRegStringValue(HKEY key, const wchar_t* value_name, std::wstring* out) {
    if (!key || !out) return false;
    DWORD type = 0u;
    DWORD bytes = 0u;
    LONG rc = RegQueryValueExW(key, value_name, nullptr, &type, nullptr, &bytes);
    if (rc != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) return false;
    if (bytes == 0u) {
        out->clear();
        return true;
    }
    if (bytes > 65536u || (bytes % sizeof(wchar_t)) != 0u) return false;
    std::wstring buffer(bytes / sizeof(wchar_t), L'\0');
    rc = RegQueryValueExW(key, value_name, nullptr, &type,
                          reinterpret_cast<LPBYTE>(&buffer[0]), &bytes);
    if (rc != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) return false;
    size_t len = bytes / sizeof(wchar_t);
    while (len > 0u && buffer[len - 1u] == L'\0') --len;
    buffer.resize(len);
    *out = std::move(buffer);
    return true;
}

bool WriteRegStringValue(HKEY key, const wchar_t* value_name, const std::wstring& value) {
    if (!key) return false;
    const DWORD bytes = static_cast<DWORD>((value.size() + 1u) * sizeof(wchar_t));
    return RegSetValueExW(key, value_name, 0u, REG_SZ,
                          reinterpret_cast<const BYTE*>(value.c_str()), bytes) == ERROR_SUCCESS;
}

bool CreateAndWriteString(const std::wstring& subkey, const wchar_t* value_name, const std::wstring& value) {
    RegKeyHandle key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, subkey.c_str(), 0u, nullptr, REG_OPTION_NON_VOLATILE,
                        KEY_SET_VALUE, nullptr, key.put(), nullptr) != ERROR_SUCCESS) {
        return false;
    }
    return WriteRegStringValue(key.get(), value_name, value);
}

bool CheckKeyStringEquals(const std::wstring& subkey, const wchar_t* value_name, const std::wstring& expected) {
    RegKeyHandle key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subkey.c_str(), 0u, KEY_QUERY_VALUE, key.put()) != ERROR_SUCCESS) {
        return false;
    }
    std::wstring actual;
    return ReadRegStringValue(key.get(), value_name, &actual) && actual == expected;
}

bool DeleteRegKeyTree(HKEY root, const std::wstring& subkey, unsigned depth) {
    if (depth > 8u || subkey.empty()) return false;
    RegKeyHandle key;
    const LONG open_rc = RegOpenKeyExW(root, subkey.c_str(), 0u, KEY_ENUMERATE_SUB_KEYS | DELETE, key.put());
    if (open_rc == ERROR_FILE_NOT_FOUND || open_rc == ERROR_PATH_NOT_FOUND) return false;
    if (open_rc != ERROR_SUCCESS) return false;

    for (;;) {
        wchar_t child_name[256] = {};
        DWORD child_len = ARRAYSIZE(child_name);
        const LONG enum_rc = RegEnumKeyExW(key.get(), 0u, child_name, &child_len,
                                           nullptr, nullptr, nullptr, nullptr);
        if (enum_rc == ERROR_NO_MORE_ITEMS) break;
        if (enum_rc != ERROR_SUCCESS) return false;
        const std::wstring child_path = subkey + L"\\" + std::wstring(child_name, child_len);
        if (!DeleteRegKeyTree(root, child_path, depth + 1u)) return false;
    }
    key.Close();
    return RegDeleteKeyW(root, subkey.c_str()) == ERROR_SUCCESS;
}

} // namespace

const wchar_t* UriProtocolScheme(lss_network::InviteModTarget mod) {
    switch (mod) {
    case lss_network::InviteModTarget::kLss: return L"dow2lss";
    case lss_network::InviteModTarget::kLssFs: return L"dow2lssfs";
    default: return nullptr;
    }
}

const wchar_t* UriProtocolDescription(lss_network::InviteModTarget mod) {
    switch (mod) {
    case lss_network::InviteModTarget::kLss: return L"URL:Last Stand Solo Lobby Invite";
    case lss_network::InviteModTarget::kLssFs: return L"URL:Last Stand Solo for Final Stand Lobby Invite";
    default: return nullptr;
    }
}

bool NormalizeUriRegistrationExePath(const std::wstring& exe_path, std::wstring* normalized_out) {
    if (!normalized_out) return false;
    normalized_out->clear();
    if (exe_path.empty() || exe_path.size() >= MAX_PATH * 2u) return false;

    for (wchar_t ch : exe_path) {
        if (ch < 32 || ch == L'"') return false;
    }

    std::wstring candidate = exe_path;
    if (candidate.size() > 6u &&
        candidate[0] == L'\\' && candidate[1] == L'\\' && candidate[2] == L'?' && candidate[3] == L'\\' &&
        IsAsciiAlpha(candidate[4]) && candidate[5] == L':' && IsSlash(candidate[6])) {
        candidate.erase(0u, 4u);
    }

    const bool drive_absolute = candidate.size() >= 4u &&
        IsAsciiAlpha(candidate[0]) && candidate[1] == L':' && IsSlash(candidate[2]);
    bool unc_absolute = false;
    if (!drive_absolute && candidate.size() >= 5u && IsSlash(candidate[0]) && IsSlash(candidate[1]) &&
        !IsSlash(candidate[2]) && candidate[2] != L'?' && candidate[2] != L'.') {
        size_t pos = 2u;
        while (pos < candidate.size() && !IsSlash(candidate[pos])) ++pos;
        if (pos + 1u < candidate.size() && IsSlash(candidate[pos]) && !IsSlash(candidate[pos + 1u])) {
            unc_absolute = true;
        }
    }
    if (!drive_absolute && !unc_absolute) return false;

    wchar_t full[MAX_PATH * 2u] = {};
    const DWORD len = GetFullPathNameW(candidate.c_str(), ARRAYSIZE(full), full, nullptr);
    if (len == 0u || len >= ARRAYSIZE(full)) return false;

    std::wstring normalized(full, len);
    if (normalized.empty() || normalized.back() == L'\\') return false;
    *normalized_out = std::move(normalized);
    return true;
}

std::wstring FormatUriProtocolIcon(const std::wstring& normalized_exe_path) {
    return L"\"" + normalized_exe_path + L"\",0";
}

std::wstring FormatUriProtocolCommand(const std::wstring& normalized_exe_path) {
    return L"\"" + normalized_exe_path + L"\" --join-uri \"%1\"";
}

bool ExtractUriProtocolCommandExePath(const std::wstring& command_line, std::wstring* normalized_exe_out) {
    if (!normalized_exe_out) return false;
    normalized_exe_out->clear();
    const size_t start = command_line.find_first_not_of(L" \t\r\n");
    if (start == std::wstring::npos) return false;

    std::wstring raw_exe;
    if (command_line[start] == L'"') {
        const size_t end_quote = command_line.find(L'"', start + 1u);
        if (end_quote == std::wstring::npos || end_quote <= start + 1u) return false;
        raw_exe = command_line.substr(start + 1u, end_quote - start - 1u);
    } else {
        const size_t end_space = command_line.find_first_of(L" \t\r\n", start);
        raw_exe = end_space == std::wstring::npos
            ? command_line.substr(start)
            : command_line.substr(start, end_space - start);
    }
    return NormalizeUriRegistrationExePath(raw_exe, normalized_exe_out);
}

bool EnsureUriProtocolRegistered(lss_network::InviteModTarget mod,
                                 const std::wstring& exe_path,
                                 const std::wstring& classes_subkey) {
    const wchar_t* scheme = UriProtocolScheme(mod);
    const wchar_t* description = UriProtocolDescription(mod);
    if (!scheme || !description || !ValidClassesSubkey(classes_subkey)) return false;

    std::wstring normalized_exe;
    if (!NormalizeUriRegistrationExePath(exe_path, &normalized_exe)) return false;

    const std::wstring scheme_key = classes_subkey + L"\\" + scheme;
    const std::wstring icon_key = scheme_key + L"\\DefaultIcon";
    const std::wstring cmd_key = scheme_key + L"\\shell\\open\\command";

    const std::wstring expected_desc(description);
    const std::wstring expected_empty;
    const std::wstring expected_icon = FormatUriProtocolIcon(normalized_exe);
    const std::wstring expected_cmd = FormatUriProtocolCommand(normalized_exe);

    if (CheckKeyStringEquals(scheme_key, nullptr, expected_desc) &&
        CheckKeyStringEquals(scheme_key, L"URL Protocol", expected_empty) &&
        CheckKeyStringEquals(icon_key, nullptr, expected_icon) &&
        CheckKeyStringEquals(cmd_key, nullptr, expected_cmd)) {
        return true;
    }

    RegKeyHandle root_key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, scheme_key.c_str(), 0u, nullptr, REG_OPTION_NON_VOLATILE,
                        KEY_SET_VALUE, nullptr, root_key.put(), nullptr) != ERROR_SUCCESS) {
        return false;
    }
    if (!WriteRegStringValue(root_key.get(), nullptr, expected_desc) ||
        !WriteRegStringValue(root_key.get(), L"URL Protocol", expected_empty)) {
        return false;
    }
    root_key.Close();

    if (!CreateAndWriteString(icon_key, nullptr, expected_icon)) return false;
    if (!CreateAndWriteString(cmd_key, nullptr, expected_cmd)) return false;
    return true;
}

bool UnregisterUriProtocolIfOwned(lss_network::InviteModTarget mod,
                                  const std::wstring& exe_path,
                                  const std::wstring& classes_subkey) {
    const wchar_t* scheme = UriProtocolScheme(mod);
    if (!scheme || !ValidClassesSubkey(classes_subkey)) return false;

    std::wstring normalized_exe;
    if (!NormalizeUriRegistrationExePath(exe_path, &normalized_exe)) return false;

    const std::wstring scheme_key = classes_subkey + L"\\" + scheme;
    const std::wstring cmd_key = scheme_key + L"\\shell\\open\\command";

    RegKeyHandle key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, cmd_key.c_str(), 0u, KEY_QUERY_VALUE, key.put()) != ERROR_SUCCESS) {
        return false;
    }
    std::wstring registered_command;
    if (!ReadRegStringValue(key.get(), nullptr, &registered_command)) return false;
    key.Close();

    std::wstring registered_exe;
    if (!ExtractUriProtocolCommandExePath(registered_command, &registered_exe)) return false;

    if (CompareStringOrdinal(registered_exe.c_str(), -1, normalized_exe.c_str(), -1, TRUE) != CSTR_EQUAL) {
        return false;
    }

    return DeleteRegKeyTree(HKEY_CURRENT_USER, scheme_key, 0u);
}

bool DeleteUriProtocolTestRoot(const std::wstring& classes_subkey) {
    static constexpr wchar_t kPrefix[] = L"Software\\LssUriTest_";
    constexpr size_t kPrefixLen = ARRAYSIZE(kPrefix) - 1u;
    if (!ValidClassesSubkey(classes_subkey) || classes_subkey.size() <= kPrefixLen) return false;
    if (CompareStringOrdinal(classes_subkey.c_str(), static_cast<int>(kPrefixLen),
                             kPrefix, static_cast<int>(kPrefixLen), TRUE) != CSTR_EQUAL) {
        return false;
    }
    return DeleteRegKeyTree(HKEY_CURRENT_USER, classes_subkey, 0u);
}

} // namespace lss_launcher
