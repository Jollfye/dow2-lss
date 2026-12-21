#include "final_stand_profile.h"
#include "../../../utils/windows_sha256.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <string>
#include <string.h>
#include <wchar.h>

namespace lss {
namespace final_stand {
namespace {

#include "final_stand_mount_identity.h"

constexpr wchar_t kOriginalPatchPath[] = L"fsmods\\LastStandPatch.dll";
constexpr wchar_t kAddonArchivePath[] = L"LSSFS\\Archives\\LSSFS.sga";
constexpr char kSgaMagic[8] = {'_', 'A', 'R', 'C', 'H', 'I', 'V', 'E'};

bool BuildGameSiblingPath(const wchar_t* executable, const wchar_t* relative, wchar_t (&path)[MAX_PATH]) {
    if (!executable || !relative) return false;
    const wchar_t* separator = wcsrchr(executable, L'\\');
    if (!separator) return false;
    const size_t directoryLength = static_cast<size_t>(separator - executable + 1);
    const size_t relativeLength = wcslen(relative) + 1;
    if (directoryLength + relativeLength > ARRAYSIZE(path)) return false;
    wmemcpy(path, executable, directoryLength);
    wmemcpy(path + directoryLength, relative, relativeLength);
    return true;
}

struct VerifiedGameFileCacheEntry {
    bool used;
    DWORD volumeSerial;
    DWORD fileIndexHigh;
    DWORD fileIndexLow;
    DWORD fileSizeHigh;
    DWORD fileSizeLow;
    DWORD writeTimeLow;
    DWORD writeTimeHigh;
    char sha256[65];
};

constexpr unsigned kVerifiedGameFileCacheSlots = 16u;
constexpr DWORD kCachedGameFileMinBytes = 65536u;

volatile LONG g_verifiedGameFileCacheLock = 0L;
VerifiedGameFileCacheEntry g_verifiedGameFileCache[kVerifiedGameFileCacheSlots] = {};
unsigned g_verifiedGameFileCacheNext = 0u;

void AcquireVerifiedGameFileCacheLock() {
    while (InterlockedCompareExchange(&g_verifiedGameFileCacheLock, 1L, 0L) != 0L)
        Sleep(0);
}

void ReleaseVerifiedGameFileCacheLock() {
    InterlockedExchange(&g_verifiedGameFileCacheLock, 0L);
}

bool MatchesCachedVerifiedGameFile(const BY_HANDLE_FILE_INFORMATION& info, const char* expectedSha256) {
    AcquireVerifiedGameFileCacheLock();
    bool hit = false;
    for (unsigned i = 0u; i < kVerifiedGameFileCacheSlots; ++i) {
        const VerifiedGameFileCacheEntry& entry = g_verifiedGameFileCache[i];
        if (entry.used &&
            entry.volumeSerial == info.dwVolumeSerialNumber &&
            entry.fileIndexHigh == info.nFileIndexHigh &&
            entry.fileIndexLow == info.nFileIndexLow &&
            entry.fileSizeHigh == info.nFileSizeHigh &&
            entry.fileSizeLow == info.nFileSizeLow &&
            entry.writeTimeLow == info.ftLastWriteTime.dwLowDateTime &&
            entry.writeTimeHigh == info.ftLastWriteTime.dwHighDateTime &&
            lstrcmpA(entry.sha256, expectedSha256) == 0) {
            hit = true;
            break;
        }
    }
    ReleaseVerifiedGameFileCacheLock();
    return hit;
}

void StoreCachedVerifiedGameFile(const BY_HANDLE_FILE_INFORMATION& info, const char* sha256) {
    AcquireVerifiedGameFileCacheLock();
    unsigned slot = kVerifiedGameFileCacheSlots;
    for (unsigned i = 0u; i < kVerifiedGameFileCacheSlots; ++i) {
        const VerifiedGameFileCacheEntry& entry = g_verifiedGameFileCache[i];
        if (entry.used &&
            entry.volumeSerial == info.dwVolumeSerialNumber &&
            entry.fileIndexHigh == info.nFileIndexHigh &&
            entry.fileIndexLow == info.nFileIndexLow) {
            slot = i;
            break;
        }
    }
    if (slot == kVerifiedGameFileCacheSlots) {
        slot = g_verifiedGameFileCacheNext;
        g_verifiedGameFileCacheNext = (g_verifiedGameFileCacheNext + 1u) % kVerifiedGameFileCacheSlots;
    }
    VerifiedGameFileCacheEntry& target = g_verifiedGameFileCache[slot];
    target.used = true;
    target.volumeSerial = info.dwVolumeSerialNumber;
    target.fileIndexHigh = info.nFileIndexHigh;
    target.fileIndexLow = info.nFileIndexLow;
    target.fileSizeHigh = info.nFileSizeHigh;
    target.fileSizeLow = info.nFileSizeLow;
    target.writeTimeLow = info.ftLastWriteTime.dwLowDateTime;
    target.writeTimeHigh = info.ftLastWriteTime.dwHighDateTime;
    lstrcpynA(target.sha256, sha256, static_cast<int>(sizeof(target.sha256)));
    ReleaseVerifiedGameFileCacheLock();
}

HANDLE OpenRegularGameFile(const wchar_t* path) {
    return CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                       FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
}

bool GameFileMatches(const wchar_t* executable, const wchar_t* relative, const MountFileIdentity& expected) {
    wchar_t path[MAX_PATH];
    if (!BuildGameSiblingPath(executable, relative, path)) return false;

    const HANDLE file = OpenRegularGameFile(path);
    if (file == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info = {};
    const bool statValid = GetFileInformationByHandle(file, &info) &&
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == 0 &&
        info.nFileSizeHigh == 0 && info.nFileSizeLow == expected.bytes;
    if (!statValid) {
        CloseHandle(file);
        return false;
    }

    const bool cacheable = expected.bytes >= kCachedGameFileMinBytes;
    if (cacheable && MatchesCachedVerifiedGameFile(info, expected.sha256)) {
        CloseHandle(file);
        return true;
    }

    char actual[65];
    const bool matches = lss::ui::Sha256HexOfFile(file, actual) && lstrcmpA(actual, expected.sha256) == 0;
    CloseHandle(file);
    if (matches && cacheable) StoreCachedVerifiedGameFile(info, actual);
    return matches;
}

bool GameFileStructureValid(const wchar_t* executable, const wchar_t* relative, bool require_pe32_dll,
                            const char* required_magic = nullptr, unsigned magic_bytes = 0u) {
    wchar_t path[MAX_PATH];
    if (!BuildGameSiblingPath(executable, relative, path)) return false;

    const HANDLE file = OpenRegularGameFile(path);
    if (file == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info = {};
    LARGE_INTEGER length = {};
    bool valid = GetFileType(file) == FILE_TYPE_DISK && GetFileInformationByHandle(file, &info) &&
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == 0 &&
        GetFileSizeEx(file, &length) && length.QuadPart > 0;
    if (valid && require_pe32_dll) valid = IsValidPe32DllFile(file, nullptr);
    if (valid && required_magic && magic_bytes > 0u) {
        char header[32]{};
        LARGE_INTEGER zero = {};
        DWORD got = 0;
        valid = magic_bytes <= sizeof(header) && length.QuadPart >= static_cast<LONGLONG>(magic_bytes) &&
            SetFilePointerEx(file, zero, nullptr, FILE_BEGIN) &&
            ReadFile(file, header, magic_bytes, &got, nullptr) && got == magic_bytes &&
            memcmp(header, required_magic, magic_bytes) == 0;
    }
    CloseHandle(file);
    return valid;
}

} // namespace

bool IsValidPe32DllFile(HANDLE file, unsigned* byte_count_out) {
    if (file == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info = {};
    LARGE_INTEGER length = {};
    if (GetFileType(file) != FILE_TYPE_DISK || !GetFileInformationByHandle(file, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0 ||
        !GetFileSizeEx(file, &length) || length.QuadPart < 96 || length.QuadPart > 16LL * 1024LL * 1024LL)
        return false;

    const unsigned total = static_cast<unsigned>(length.QuadPart);
    IMAGE_DOS_HEADER dos = {};
    LARGE_INTEGER pos = {};
    DWORD read = 0;
    if (!SetFilePointerEx(file, pos, nullptr, FILE_BEGIN) ||
        !ReadFile(file, &dos, sizeof(dos), &read, nullptr) || read != sizeof(dos) ||
        dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < static_cast<LONG>(sizeof(dos)) ||
        static_cast<unsigned long long>(dos.e_lfanew) + 26u > total)
        return false;

    pos.QuadPart = dos.e_lfanew;
    DWORD signature = 0;
    IMAGE_FILE_HEADER coff = {};
    WORD optional_magic = 0;
    if (!SetFilePointerEx(file, pos, nullptr, FILE_BEGIN) ||
        !ReadFile(file, &signature, sizeof(signature), &read, nullptr) || read != sizeof(signature) ||
        signature != IMAGE_NT_SIGNATURE ||
        !ReadFile(file, &coff, sizeof(coff), &read, nullptr) || read != sizeof(coff) ||
        coff.Machine != IMAGE_FILE_MACHINE_I386 || coff.SizeOfOptionalHeader < sizeof(WORD) ||
        (coff.Characteristics & IMAGE_FILE_DLL) == 0 ||
        !ReadFile(file, &optional_magic, sizeof(optional_magic), &read, nullptr) ||
        read != sizeof(optional_magic) || optional_magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC)
        return false;

    if (byte_count_out) *byte_count_out = total;
    return true;
}

bool FilesMatchByContent(const wchar_t* first_path, const wchar_t* second_path, bool require_pe32_dll) {
    if (!first_path || !second_path) return false;
    const HANDLE first = OpenRegularGameFile(first_path);
    if (first == INVALID_HANDLE_VALUE) return false;
    const HANDLE second = OpenRegularGameFile(second_path);
    if (second == INVALID_HANDLE_VALUE) {
        CloseHandle(first);
        return false;
    }

    BY_HANDLE_FILE_INFORMATION first_info = {}, second_info = {};
    LARGE_INTEGER first_size = {}, second_size = {};
    bool same = GetFileType(first) == FILE_TYPE_DISK && GetFileType(second) == FILE_TYPE_DISK &&
        GetFileInformationByHandle(first, &first_info) && GetFileInformationByHandle(second, &second_info) &&
        (first_info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == 0 &&
        (second_info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == 0 &&
        GetFileSizeEx(first, &first_size) && GetFileSizeEx(second, &second_size) &&
        first_size.QuadPart > 0 && first_size.QuadPart == second_size.QuadPart;
    if (same && require_pe32_dll) {
        same = IsValidPe32DllFile(first, nullptr) && IsValidPe32DllFile(second, nullptr);
    }
    if (same) {
        char first_hash[65]{}, second_hash[65]{};
        same = lss::ui::Sha256HexOfFile(first, first_hash) && lss::ui::Sha256HexOfFile(second, second_hash) &&
            lstrcmpA(first_hash, second_hash) == 0;
    }
    CloseHandle(second);
    CloseHandle(first);
    return same;
}

FinalStandCompatibility InspectFinalStandInstallation(const wchar_t* executable,
                                                      char (*verifiedImageSha256)[65]) {
    if (!GameFileMatches(executable, L"DOW2.exe", kGameExecutable))
        return FinalStandCompatibility::UnsupportedGame;

    if (!GameFileStructureValid(executable, L"finalstand.module", false) ||
        !GameFileStructureValid(executable, kProfilerPath, true) ||
        !GameFileStructureValid(executable, kOriginalPatchPath, true) ||
        !std::all_of(std::begin(kFinalStandDataFiles), std::end(kFinalStandDataFiles),
                     [executable](const FinalStandDataFile& file) {
                         return GameFileStructureValid(executable, file.path, false);
                     })) {
        return FinalStandCompatibility::NotInstalled;
    }
    if (verifiedImageSha256) memcpy(*verifiedImageSha256, kGameExecutable.sha256, sizeof(*verifiedImageSha256));

    const bool all_exact = GameFileMatches(executable, L"finalstand.module", kOriginalDescriptor) &&
        GameFileMatches(executable, kProfilerPath, kProfiler) &&
        GameFileMatches(executable, kOriginalPatchPath, kLastStandPatch) &&
        std::all_of(std::begin(kFinalStandDataFiles), std::end(kFinalStandDataFiles),
                    [executable](const FinalStandDataFile& file) {
                        return GameFileMatches(executable, file.path, file.identity);
                    });
    return all_exact ? FinalStandCompatibility::Verified : FinalStandCompatibility::UpdatedVersion;
}

bool IsSupportedFinalStandBuild(const wchar_t* executable, char (*verifiedImageSha256)[65]) {
    const FinalStandCompatibility compat = InspectFinalStandInstallation(executable, verifiedImageSha256);
    return compat == FinalStandCompatibility::Verified || compat == FinalStandCompatibility::UpdatedVersion;
}

const char* FindLocalScenarioKey(const char* lobbyMapKey) {
    if (!lobbyMapKey) return nullptr;
    const auto* it = std::find_if(std::begin(kLocalScenarios), std::end(kLocalScenarios),
                                  [lobbyMapKey](const LocalScenario& scenario) {
                                      return lstrcmpA(lobbyMapKey, scenario.lobbyMapKey) == 0;
                                  });
    return it != std::end(kLocalScenarios) ? it->scenarioKey : nullptr;
}

const char* ResolveLocalScenario(const wchar_t* executable, const char* lobbyMapKey) {
    const char* scenario = FindLocalScenarioKey(lobbyMapKey);
    return executable && scenario &&
        GameFileStructureValid(executable, kLocalScenarioArchive.path, false, kSgaMagic, sizeof(kSgaMagic))
        ? scenario : nullptr;
}

bool HasLocalFinalStandMission(const wchar_t* executable) {
    return executable && GameFileMatches(executable, kAddonArchivePath, kLocalAddonArchive);
}

namespace {

constexpr unsigned kMaxModuleDescriptorBytes = 65536u;

bool AsciiEqualsIgnoreCase(const std::string& left, const char* right) {
    const size_t rightLength = std::strlen(right);
    if (left.size() != rightLength) return false;
    for (size_t i = 0; i < rightLength; ++i) {
        char a = left[i];
        char b = right[i];
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

std::string TrimAsciiCopy(std::string text) {
    size_t begin = 0;
    while (begin < text.size() &&
           (text[begin] == ' ' || text[begin] == '\t' || text[begin] == '\r' || text[begin] == '\n')) {
        ++begin;
    }
    size_t end = text.size();
    while (end > begin &&
           (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\r' || text[end - 1] == '\n')) {
        --end;
    }
    return text.substr(begin, end - begin);
}

bool ValidDescriptorVersionToken(const std::string& token, size_t maxLength) {
    if (token.empty() || token.size() > maxLength) return false;
    for (const char ch : token) {
        if (static_cast<unsigned char>(ch) < 0x21u || static_cast<unsigned char>(ch) > 0x7Eu) return false;
    }
    return true;
}

} // namespace

bool ReadFinalStandDescriptorVersion(const wchar_t* executable, char (&versionOut)[16]) {
    versionOut[0] = '\0';
    wchar_t path[MAX_PATH];
    if (!BuildGameSiblingPath(executable, L"finalstand.module", path)) return false;

    const HANDLE file = OpenRegularGameFile(path);
    if (file == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info = {};
    LARGE_INTEGER length = {};
    bool readable = GetFileType(file) == FILE_TYPE_DISK && GetFileInformationByHandle(file, &info) &&
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == 0 &&
        GetFileSizeEx(file, &length) && length.QuadPart > 0 &&
        length.QuadPart <= static_cast<LONGLONG>(kMaxModuleDescriptorBytes);

    std::string raw;
    if (readable) {
        raw.resize(static_cast<size_t>(length.QuadPart));
        DWORD offset = 0u;
        while (offset < static_cast<DWORD>(raw.size())) {
            DWORD got = 0u;
            if (!ReadFile(file, &raw[offset], static_cast<DWORD>(raw.size()) - offset, &got, nullptr) || got == 0u) {
                readable = false;
                break;
            }
            offset += got;
        }
    }
    CloseHandle(file);
    if (!readable) return false;

    if (raw.size() >= 3u &&
        static_cast<unsigned char>(raw[0]) == 0xEFu &&
        static_cast<unsigned char>(raw[1]) == 0xBBu &&
        static_cast<unsigned char>(raw[2]) == 0xBFu) {
        raw.erase(0u, 3u);
    }

    bool seenSection = false;
    bool inGlobal = false;
    size_t pos = 0u;
    while (pos <= raw.size()) {
        size_t nl = raw.find('\n', pos);
        if (nl == std::string::npos) nl = raw.size();
        const std::string line = TrimAsciiCopy(raw.substr(pos, nl - pos));
        pos = nl + 1u;

        if (line.empty() || line[0] == ';') continue;
        if (line.front() == '[' && line.back() == ']') {
            seenSection = true;
            const std::string section = TrimAsciiCopy(line.substr(1u, line.size() - 2u));
            inGlobal = AsciiEqualsIgnoreCase(section, "global");
            continue;
        }
        if (seenSection && !inGlobal) continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = TrimAsciiCopy(line.substr(0u, eq));
        if (!AsciiEqualsIgnoreCase(key, "ModVersion")) continue;
        std::string value = line.substr(eq + 1u);
        const size_t semi = value.find(';');
        if (semi != std::string::npos) value.resize(semi);
        value = TrimAsciiCopy(value);
        if (value.size() >= 2u && value.front() == '"' && value.back() == '"') {
            value = TrimAsciiCopy(value.substr(1u, value.size() - 2u));
        }
        if (ValidDescriptorVersionToken(value, sizeof(versionOut) - 1u)) {
            std::memcpy(versionOut, value.data(), value.size());
            versionOut[value.size()] = '\0';
            return true;
        }
    }
    return false;
}

HostStatus CheckFinalStandMount(const wchar_t* executable) {
    if (!GameFileMatches(executable, L"LSSFS.module", kDirectDescriptor))
        return HostStatus::AddOnDescriptorInactive;
    if (!GameFileMatches(executable, L"LSSFS.config", kDirectConfig))
        return HostStatus::AddOnConfigInactive;
    if (!GameFileMatches(executable, kAddonArchivePath, kLocalAddonArchive) &&
        !GameFileMatches(executable, kAddonArchivePath, kAddonArchive))
        return HostStatus::AddOnArchiveUnavailable;
    wchar_t mounted_patch[MAX_PATH], stock_patch[MAX_PATH];
    if (!BuildGameSiblingPath(executable, kLastStandPatchPath, mounted_patch) ||
        !BuildGameSiblingPath(executable, kOriginalPatchPath, stock_patch) ||
        !FilesMatchByContent(mounted_patch, stock_patch, true))
        return HostStatus::AddOnPatchUnavailable;
    return HostStatus::FinalStandHostObserved;
}

} // namespace final_stand
} // namespace lss
