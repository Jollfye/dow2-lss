#include "launcher_version.h"

#include "final_stand_version.generated.h"

#include <windows.h>

#include <string>

namespace lss_launcher {
namespace {

constexpr size_t kMaxModuleBytes = 65536u;
constexpr size_t kMaxVersionChars = 31u;
constexpr wchar_t kDefaultDow2Version[] = L"3.19";
constexpr wchar_t kDefaultFinalStandVersion[] = LSS_PINNED_FINAL_STAND_VERSION_W;

bool IsAsciiSpace(char ch) {
    return ch == ' ' || ch == '\t' || ch == '\r';
}

std::string TrimAscii(const std::string& input) {
    size_t start = 0u;
    while (start < input.size() && IsAsciiSpace(input[start])) ++start;
    size_t end = input.size();
    while (end > start && IsAsciiSpace(input[end - 1u])) --end;
    return input.substr(start, end - start);
}

bool EqualsIgnoreCaseAscii(const std::string& a, const char* b) {
    if (!b) return false;
    size_t i = 0u;
    while (i < a.size() && b[i]) {
        char ca = a[i];
        char cb = b[i];
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
        if (ca != cb) return false;
        ++i;
    }
    return i == a.size() && b[i] == '\0';
}

bool ValidVersionToken(const std::string& value) {
    if (value.empty() || value.size() > kMaxVersionChars) return false;
    for (unsigned char ch : value) {
        if (ch < 0x21u || ch > 0x7Eu) return false;
    }
    return true;
}

std::wstring AsciiToWide(const char* text) {
    if (!text) return {};
    std::wstring out;
    for (size_t i = 0u; text[i]; ++i) {
        const unsigned char ch = static_cast<unsigned char>(text[i]);
        if (ch >= 0x20u && ch <= 0x7Eu) out.push_back(static_cast<wchar_t>(ch));
    }
    return out;
}

std::wstring JoinChildPath(const std::wstring& root, const wchar_t* child) {
    if (root.empty() || !child || !child[0]) return {};
    std::wstring path = root;
    if (path.back() != L'\\' && path.back() != L'/') path.push_back(L'\\');
    path.append(child);
    return path;
}

} // namespace

std::wstring ReadDescriptorModVersion(const std::wstring& module_path) {
    if (module_path.empty()) return {};
    HANDLE file = CreateFileW(module_path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};

    std::string raw;
    char buf[4096];
    DWORD read = 0u;
    while (raw.size() < kMaxModuleBytes &&
           ReadFile(file, buf, static_cast<DWORD>(sizeof(buf)), &read, nullptr) &&
           read > 0u) {
        const size_t take = (raw.size() + read > kMaxModuleBytes)
            ? (kMaxModuleBytes - raw.size()) : static_cast<size_t>(read);
        raw.append(buf, take);
        if (raw.size() >= kMaxModuleBytes) break;
    }
    CloseHandle(file);

    if (raw.size() >= 3u &&
        static_cast<unsigned char>(raw[0]) == 0xEFu &&
        static_cast<unsigned char>(raw[1]) == 0xBBu &&
        static_cast<unsigned char>(raw[2]) == 0xBFu) {
        raw.erase(0u, 3u);
    }

    bool seen_section = false;
    bool in_global = false;
    size_t pos = 0u;
    while (pos <= raw.size()) {
        size_t nl = raw.find('\n', pos);
        if (nl == std::string::npos) nl = raw.size();
        std::string line = TrimAscii(raw.substr(pos, nl - pos));
        pos = nl + 1u;

        if (line.empty() || line[0] == ';') continue;
        if (line.front() == '[' && line.back() == ']') {
            seen_section = true;
            const std::string sec = TrimAscii(line.substr(1u, line.size() - 2u));
            in_global = EqualsIgnoreCaseAscii(sec, "global");
            continue;
        }
        if (seen_section && !in_global) continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = TrimAscii(line.substr(0u, eq));
        if (!EqualsIgnoreCaseAscii(key, "ModVersion")) continue;
        std::string value = line.substr(eq + 1u);
        const size_t semi = value.find(';');
        if (semi != std::string::npos) value.resize(semi);
        value = TrimAscii(value);
        if (value.size() >= 2u && value.front() == '"' && value.back() == '"') {
            value = TrimAscii(value.substr(1u, value.size() - 2u));
        }
        if (ValidVersionToken(value)) return AsciiToWide(value.c_str());
    }
    return {};
}

std::wstring ResolveDow2DisplayVersion(const std::wstring& game_root) {
    if (!game_root.empty()) {
        const std::wstring ver = ReadDescriptorModVersion(JoinChildPath(game_root, L"DOW2.module"));
        if (!ver.empty()) return ver;
    }
    return kDefaultDow2Version;
}

std::wstring ResolveFinalStandDisplayVersion(const std::wstring& game_root) {
    if (!game_root.empty()) {
        const std::wstring ver = ReadDescriptorModVersion(JoinChildPath(game_root, L"finalstand.module"));
        if (!ver.empty()) return ver;
    }
    return kDefaultFinalStandVersion;
}

std::wstring FormatLauncherVersionLine(const std::wstring& game_root,
                                       bool is_final_stand,
                                       const wchar_t* mod_name,
                                       const char* mod_semver) {
    const std::wstring dow2_ver = ResolveDow2DisplayVersion(game_root);
    const std::wstring semver = AsciiToWide(mod_semver && mod_semver[0] ? mod_semver : "1.0.0");
    const std::wstring name = (mod_name && mod_name[0]) ? mod_name : L"LSS";
    const wchar_t* sep = L"  \u2022  ";

    std::wstring line = L"DoW II ";
    line += dow2_ver;
    if (is_final_stand) {
        line += sep;
        line += L"Final Stand ";
        line += ResolveFinalStandDisplayVersion(game_root);
    }
    line += sep;
    line += name;
    line += L" ";
    line += semver;
    return line;
}

} // namespace lss_launcher
