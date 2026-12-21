#include "steam_game_discovery.h"

#include "../../bootstrap/verification/runtime_image.h"
#include "../../bootstrap/verification/supported_game.h"

#include <wchar.h>

namespace lss_launcher {
namespace {

const DWORD kPathCapacity = 520u;
const size_t kMaximumDataBytes = 1024u * 1024u;
const size_t kMaximumNodes = 8192u;
const size_t kMaximumTokenChars = 4096u;
const unsigned kMaximumDepth = 16u;
const size_t kMaximumLibraries = 64u;

class ScopedHandle {
public:
    explicit ScopedHandle(HANDLE value = 0) : value_(value) {}
    ~ScopedHandle() { if (value_ && value_ != INVALID_HANDLE_VALUE) CloseHandle(value_); }
    HANDLE get() const { return value_; }
private:
    ScopedHandle(const ScopedHandle&);
    ScopedHandle& operator=(const ScopedHandle&);
    HANDLE value_;
};

bool Slash(wchar_t ch) { return ch == L'\\' || ch == L'/'; }
bool AbsolutePath(const wchar_t* path) {
    if (!path || !*path) return false;
    if (((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) &&
        path[1] == L':' && Slash(path[2])) return true;
    if (!Slash(path[0]) || !Slash(path[1]) || !path[2] || path[2] == L'?' || path[2] == L'.')
        return false;
    const wchar_t* p = path + 2;
    while (*p && !Slash(*p)) ++p;
    return *p && p[1] && !Slash(p[1]);
}

bool NormalPath(const wchar_t* input, std::wstring* result) {
    wchar_t full[kPathCapacity] = {};
    if (!result || !AbsolutePath(input) ||
        !lss_bootstrap::FullPath(input, full, kPathCapacity)) return false;
    *result = full;
    return true;
}

bool Join(const std::wstring& root, const wchar_t* tail, std::wstring* result) {
    if (root.empty() || !tail || !*tail) return false;
    std::wstring path = root;
    if (!Slash(path[path.size() - 1u])) path += L'\\';
    path += tail;
    return NormalPath(path.c_str(), result);
}

const wchar_t* Leaf(const std::wstring& path) {
    const size_t p = path.find_last_of(L"\\/");
    return path.c_str() + (p == std::wstring::npos ? 0 : p + 1u);
}

std::wstring Directory(const std::wstring& path) {
    const size_t p = path.find_last_of(L"\\/");
    if (p == std::wstring::npos) return std::wstring();
    return path.substr(0, p == 2u && path[1] == L':' ? 3u : p);
}

bool Equal(const std::wstring& a, const wchar_t* b) {
    return !lstrcmpiW(a.c_str(), b);
}

bool NumericKey(const std::wstring& key) {
    if (key.empty()) return false;
    for (size_t i = 0; i < key.size(); ++i)
        if (key[i] < L'0' || key[i] > L'9') return false;
    return true;
}

bool SafeLeaf(const std::wstring& leaf) {
    if (leaf.empty() || leaf == L"." || leaf == L".." || leaf[leaf.size() - 1u] == L'.' ||
        leaf[leaf.size() - 1u] == L' ') return false;
    for (size_t i = 0; i < leaf.size(); ++i) {
        const wchar_t ch = leaf[i];
        if (ch < 32 || ch == L'\\' || ch == L'/' || ch == L':' || ch == L'*' ||
            ch == L'?' || ch == L'"' || ch == L'<' || ch == L'>' || ch == L'|') return false;
    }
    std::wstring stem = leaf.substr(0, leaf.find(L'.'));
    if (Equal(stem, L"CON") || Equal(stem, L"PRN") || Equal(stem, L"AUX") ||
        Equal(stem, L"NUL")) return false;
    if (stem.size() == 4u && (stem[3] >= L'1' && stem[3] <= L'9')) {
        stem.resize(3u);
        if (Equal(stem, L"COM") || Equal(stem, L"LPT")) return false;
    }
    return true;
}

struct Node {
    std::wstring key;
    std::wstring value;
    std::vector<Node> children;
    bool object;
    Node() : object(false) {}
};

class KeyValuesReader {
public:
    explicit KeyValuesReader(const std::wstring& text)
        : text_(text), pos_(0), nodes_(0), too_large_(false) {}

    bool Read(std::vector<Node>* nodes) {
        return ReadEntries(nodes, 0u, false) && Skip() && pos_ == text_.size();
    }
    bool too_large() const { return too_large_; }

private:
    bool Skip() {
        while (pos_ < text_.size()) {
            const wchar_t ch = text_[pos_];
            if (ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n') { ++pos_; continue; }
            if (ch == L'/' && pos_ + 1u < text_.size() && text_[pos_ + 1u] == L'/') {
                pos_ += 2u;
                while (pos_ < text_.size() && text_[pos_] != L'\n') ++pos_;
                continue;
            }
            return ch != L'\0';
        }
        return true;
    }

    bool Token(std::wstring* token) {
        if (!Skip() || pos_ >= text_.size()) return false;
        token->clear();
        if (text_[pos_] == L'"') {
            ++pos_;
            bool closed = false;
            while (pos_ < text_.size()) {
                wchar_t ch = text_[pos_++];
                if (ch == L'"') { closed = true; break; }
                if (ch == L'\\') {
                    if (pos_ >= text_.size()) return false;
                    ch = text_[pos_++];
                    if (ch == L'n') ch = L'\n';
                    else if (ch == L'r') ch = L'\r';
                    else if (ch == L't') ch = L'\t';
                    else if (ch != L'\\' && ch != L'"') return false;
                }
                if (ch == L'\0' || (ch < 32 && ch != L'\n' && ch != L'\r' && ch != L'\t'))
                    return false;
                token->push_back(ch);
                if (token->size() > kMaximumTokenChars) { too_large_ = true; return false; }
            }
            return closed;
        }
        while (pos_ < text_.size()) {
            const wchar_t ch = text_[pos_];
            if (ch == L'{' || ch == L'}' || ch == L'"' || ch <= L' ' ||
                (ch == L'/' && pos_ + 1u < text_.size() && text_[pos_ + 1u] == L'/')) break;
            token->push_back(ch);
            ++pos_;
            if (token->size() > kMaximumTokenChars) { too_large_ = true; return false; }
        }
        return !token->empty();
    }

    bool ReadEntries(std::vector<Node>* entries, unsigned depth, bool inside) {
        if (depth > kMaximumDepth) { too_large_ = true; return false; }
        while (Skip() && pos_ < text_.size()) {
            if (text_[pos_] == L'}') {
                if (!inside) return false;
                ++pos_;
                return true;
            }
            if (++nodes_ > kMaximumNodes) { too_large_ = true; return false; }
            Node node;
            if (!Token(&node.key) || node.key.empty() || !Skip() || pos_ >= text_.size()) return false;
            if (text_[pos_] == L'{') {
                ++pos_;
                node.object = true;
                if (!ReadEntries(&node.children, depth + 1u, true)) return false;
            } else if (!Token(&node.value)) return false;
            entries->push_back(node);
        }
        return !inside && pos_ == text_.size();
    }

    const std::wstring& text_;
    size_t pos_;
    size_t nodes_;
    bool too_large_;
};

steam_data::ParseResult ParseNodes(const unsigned char* bytes, size_t size,
                                  std::vector<Node>* nodes) {
    using steam_data::ParseResult;
    if (!bytes || !nodes || !size) return ParseResult::Invalid;
    if (size > kMaximumDataBytes) return ParseResult::TooLarge;
    if (size >= 3u && bytes[0] == 0xef && bytes[1] == 0xbb && bytes[2] == 0xbf) {
        bytes += 3;
        size -= 3u;
    }
    if (!size) return ParseResult::Invalid;
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                           reinterpret_cast<const char*>(bytes),
                                           static_cast<int>(size), 0, 0);
    if (count <= 0) return ParseResult::Invalid;
    std::wstring text(static_cast<size_t>(count), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, reinterpret_cast<const char*>(bytes),
                            static_cast<int>(size), &text[0], count) != count) return ParseResult::Invalid;
    KeyValuesReader reader(text);
    if (!reader.Read(nodes)) return reader.too_large() ? ParseResult::TooLarge : ParseResult::Invalid;
    return ParseResult::Ok;
}

const Node* Unique(const std::vector<Node>& nodes, const wchar_t* key) {
    const Node* found = 0;
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (!Equal(nodes[i].key, key)) continue;
        if (found) return 0;
        found = &nodes[i];
    }
    return found;
}

enum class ReadResult { Ok, Missing, Error };

ReadResult ReadSteamData(const std::wstring& path, std::vector<unsigned char>* bytes) {
    ScopedHandle file(CreateFileW(path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, 0));
    if (file.get() == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ?
            ReadResult::Missing : ReadResult::Error;
    }
    BY_HANDLE_FILE_INFORMATION before = {}, after = {};
    if (GetFileType(file.get()) != FILE_TYPE_DISK ||
        !GetFileInformationByHandle(file.get(), &before) || before.nFileSizeHigh ||
        !before.nFileSizeLow || before.nFileSizeLow > kMaximumDataBytes ||
        (before.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        return ReadResult::Error;
    bytes->resize(before.nFileSizeLow);
    DWORD got = 0;
    if (!ReadFile(file.get(), &(*bytes)[0], before.nFileSizeLow, &got, 0) ||
        got != before.nFileSizeLow || !GetFileInformationByHandle(file.get(), &after) ||
        before.nFileSizeHigh != after.nFileSizeHigh || before.nFileSizeLow != after.nFileSizeLow ||
        CompareFileTime(&before.ftLastWriteTime, &after.ftLastWriteTime)) return ReadResult::Error;
    return ReadResult::Ok;
}

bool ReadRegistryString(const wchar_t* value_name, std::wstring* value) {
    HKEY key = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", 0,
                      KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return false;
    wchar_t buffer[kPathCapacity] = {};
    DWORD size = sizeof(buffer), type = 0;
    const LONG rc = RegQueryValueExW(key, value_name, 0, &type,
                                    reinterpret_cast<BYTE*>(buffer), &size);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) ||
        size < sizeof(wchar_t) || size > sizeof(buffer) || size % sizeof(wchar_t)) return false;
    const size_t length = size / sizeof(wchar_t);
    if (buffer[length - 1u] || wcslen(buffer) != length - 1u) return false;
    if (type == REG_EXPAND_SZ) {
        wchar_t expanded[kPathCapacity] = {};
        const DWORD count = ExpandEnvironmentStringsW(buffer, expanded, kPathCapacity);
        if (!count || count > kPathCapacity) return false;
        *value = expanded;
    } else *value = buffer;
    return !value->empty();
}

void AddLibrary(const std::wstring& candidate, std::vector<std::wstring>* libraries, bool* incomplete) {
    std::wstring path;
    if (!NormalPath(candidate.c_str(), &path)) { *incomplete = true; return; }
    for (size_t i = 0; i < libraries->size(); ++i)
        if (!lstrcmpiW((*libraries)[i].c_str(), path.c_str())) return;
    if (libraries->size() >= kMaximumLibraries) { *incomplete = true; return; }
    libraries->push_back(path);
}

} // namespace

namespace steam_data {

ParseResult ParseLibraryFolders(const unsigned char* bytes, size_t size,
                                std::vector<std::wstring>* paths) {
    if (!paths) return ParseResult::Invalid;
    paths->clear();
    std::vector<Node> root;
    const ParseResult parsed = ParseNodes(bytes, size, &root);
    if (parsed != ParseResult::Ok) return parsed;
    const Node* folders = Unique(root, L"libraryfolders");
    if (!folders || !folders->object) return ParseResult::Invalid;
    std::vector<std::wstring> result;
    for (size_t i = 0; i < folders->children.size(); ++i) {
        const Node& item = folders->children[i];
        if (!NumericKey(item.key)) continue;
        for (size_t j = 0; j < i; ++j)
            if (Equal(folders->children[j].key, item.key.c_str())) return ParseResult::Invalid;
        const Node* path = item.object ? Unique(item.children, L"path") : &item;
        if (!path || path->object || path->value.empty()) return ParseResult::Invalid;
        if (result.size() >= kMaximumLibraries) return ParseResult::TooLarge;
        result.push_back(path->value);
    }
    paths->swap(result);
    return ParseResult::Ok;
}

ParseResult ParseGameManifest(const unsigned char* bytes, size_t size, std::wstring* install_leaf) {
    if (!install_leaf) return ParseResult::Invalid;
    install_leaf->clear();
    std::vector<Node> root;
    const ParseResult parsed = ParseNodes(bytes, size, &root);
    if (parsed != ParseResult::Ok) return parsed;
    const Node* app = Unique(root, L"AppState");
    if (!app || !app->object) return ParseResult::Invalid;
    const Node* id = Unique(app->children, L"appid");
    const Node* folder = Unique(app->children, L"installdir");
    if (!id || id->object || id->value != kRetributionAppId || !folder || folder->object ||
        !SafeLeaf(folder->value)) return ParseResult::Invalid;
    *install_leaf = folder->value;
    return ParseResult::Ok;
}

} // namespace steam_data

bool SameGame(const GameInstallation& a, const GameInstallation& b) {
    return a.volume_serial == b.volume_serial && a.file_index_high == b.file_index_high &&
           a.file_index_low == b.file_index_low;
}

bool ValidateSteamExecutable(const wchar_t* path, std::wstring* normalized) {
    std::wstring full;
    if (!normalized || !NormalPath(path, &full) || lstrcmpiW(Leaf(full), L"steam.exe")) return false;
    const DWORD attributes = GetFileAttributesW(full.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES ||
        (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) return false;
    *normalized = full;
    return true;
}

bool ValidateGameFolder(const wchar_t* root, GameInstallation* game) {
    std::wstring full, exe;
    if (!game || !NormalPath(root, &full) || !Join(full, L"DOW2.exe", &exe)) return false;
    lss_bootstrap::VerifiedImage image;
    if (!image.Open(exe.c_str(), LSS_SUPPORTED_GAME_SHA256, 0, false)) return false;
    ScopedHandle file(CreateFileW(exe.c_str(), GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, 0));
    BY_HANDLE_FILE_INFORMATION info = {};
    if (file.get() == INVALID_HANDLE_VALUE || GetFileType(file.get()) != FILE_TYPE_DISK ||
        !GetFileInformationByHandle(file.get(), &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
        !image.MatchesPath(exe.c_str())) return false;
    wchar_t file_path[kPathCapacity] = {};
    const DWORD length = GetFinalPathNameByHandleW(file.get(), file_path, kPathCapacity,
                                                    FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (!length || length >= kPathCapacity || !image.MatchesPath(file_path)) return false;
    // Recover the spelling on disk without changing the selected location.
    if (wcsncmp(file_path, L"\\\\?\\", 4u) == 0) {
        const std::wstring named_file = wcsncmp(file_path + 4, L"UNC\\", 4u) == 0
            ? std::wstring(L"\\\\") + (file_path + 8) : std::wstring(file_path + 4);
        const std::wstring named_root = Directory(named_file);
        if (CompareStringOrdinal(named_root.c_str(), -1, full.c_str(), -1, TRUE) == CSTR_EQUAL)
            full = named_root;
    }
    game->root = full;
    game->volume_serial = info.dwVolumeSerialNumber;
    game->file_index_high = info.nFileIndexHigh;
    game->file_index_low = info.nFileIndexLow;
    return true;
}

SteamDiscoveryResult DiscoverSteamGamesFromExe(const wchar_t* steam_exe) {
    SteamDiscoveryResult result = {};
    result.state = DiscoveryState::SteamNotFound;
    if (!ValidateSteamExecutable(steam_exe, &result.steam_exe)) return result;

    bool incomplete = false;
    std::vector<std::wstring> libraries;
    const std::wstring steam_root = Directory(result.steam_exe);
    AddLibrary(steam_root, &libraries, &incomplete);
    std::wstring folders_path;
    if (!Join(steam_root, L"steamapps\\libraryfolders.vdf", &folders_path)) incomplete = true;
    else {
        std::vector<unsigned char> bytes;
        const ReadResult read = ReadSteamData(folders_path, &bytes);
        if (read == ReadResult::Ok) {
            std::vector<std::wstring> parsed;
            if (steam_data::ParseLibraryFolders(&bytes[0], bytes.size(), &parsed) != steam_data::ParseResult::Ok)
                incomplete = true;
            else for (size_t i = 0; i < parsed.size(); ++i) AddLibrary(parsed[i], &libraries, &incomplete);
        } else incomplete = true;
    }
    const std::wstring manifest_path = std::wstring(L"steamapps\\appmanifest_") + kRetributionAppId + L".acf";
    for (size_t i = 0; i < libraries.size(); ++i) {
        std::wstring manifest;
        if (!Join(libraries[i], manifest_path.c_str(), &manifest)) {
            incomplete = true;
            continue;
        }
        std::vector<unsigned char> bytes;
        const ReadResult read = ReadSteamData(manifest, &bytes);
        if (read == ReadResult::Missing) continue;
        if (read != ReadResult::Ok) { incomplete = true; continue; }
        std::wstring leaf, common, root;
        if (steam_data::ParseGameManifest(&bytes[0], bytes.size(), &leaf) != steam_data::ParseResult::Ok ||
            !Join(libraries[i], L"steamapps\\common", &common) || !Join(common, leaf.c_str(), &root)) {
            incomplete = true;
            continue;
        }
        GameInstallation game = {};
        if (!ValidateGameFolder(root.c_str(), &game)) { incomplete = true; continue; }
        bool duplicate = false;
        for (size_t j = 0; j < result.games.size(); ++j)
            if (SameGame(result.games[j], game)) { duplicate = true; break; }
        if (!duplicate) result.games.push_back(game);
    }
    result.state = incomplete ? DiscoveryState::Incomplete : DiscoveryState::Complete;
    return result;
}

SteamDiscoveryResult DiscoverSteamGames() {
    std::wstring value, steam;
    if (ReadRegistryString(L"SteamExe", &value) && ValidateSteamExecutable(value.c_str(), &steam))
        return DiscoverSteamGamesFromExe(steam.c_str());
    if (ReadRegistryString(L"SteamPath", &value) && Join(value, L"steam.exe", &steam) &&
        ValidateSteamExecutable(steam.c_str(), &value)) return DiscoverSteamGamesFromExe(value.c_str());
    SteamDiscoveryResult result = {};
    result.state = DiscoveryState::SteamNotFound;
    return result;
}

} // namespace lss_launcher
