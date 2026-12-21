#ifndef LSS_FINAL_STAND_NATIVE_MAP_STAGE_H
#define LSS_FINAL_STAND_NATIVE_MAP_STAGE_H

#include <windows.h>
#include <wchar.h>

namespace lss::final_stand {

inline constexpr unsigned kNativeMapPakMinIndex = 1u;
inline constexpr unsigned kNativeMapPakMaxIndex = 16u;
inline constexpr unsigned kNativeMapDropdownFirstPak = 2u;     // survive03 -> 01.pak
inline constexpr unsigned kNativeMapDropdownLastPak = 17u;     // survive18 -> 16.pak
inline constexpr unsigned kNativeMapDropdownLaunchTarget = 1u; // survive02 ("LOADING")

enum class NativeMapStageStatus : unsigned {
    kStaged = 0u,
    kAlreadyStaged = 1u,
    kPreservedLaunchTarget = 2u,
    kIgnoredSelection = 3u,
    kPakNotFound = 4u,
    kInvalidPakArchive = 5u,
    kUnsafePakEntry = 6u,
    kCrcMismatch = 7u,
    kIoFailed = 8u,
};

struct NativeMapStageResult {
    NativeMapStageStatus status;
    unsigned pakIndex;
    unsigned filesExtracted;
};

namespace detail {

inline constexpr unsigned kStagedDataCleanupMaxDepth = 12u;

inline bool IsMissingPathError(DWORD error) {
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

inline bool AppendWidePathSegment(wchar_t* dst, unsigned capacity, const wchar_t* base,
                                  const wchar_t* segment) {
    if (!dst || !capacity || !base || !base[0] || !segment || !segment[0]) return false;
    const size_t baseLen = wcslen(base);
    const size_t segLen = wcslen(segment);
    const bool hasSlash = base[baseLen - 1u] == L'\\' || base[baseLen - 1u] == L'/';
    const size_t needed = baseLen + (hasSlash ? 0u : 1u) + segLen + 1u;
    if (needed > capacity) return false;
    wmemcpy(dst, base, baseLen);
    size_t pos = baseLen;
    if (!hasSlash) dst[pos++] = L'\\';
    wmemcpy(dst + pos, segment, segLen);
    dst[pos + segLen] = L'\0';
    return true;
}

inline bool ClearDirectoryContentsRecursive(const wchar_t* dirPath, unsigned depth) {
    if (!dirPath || !dirPath[0] || depth > kStagedDataCleanupMaxDepth) return false;
    const DWORD dirAttr = GetFileAttributesW(dirPath);
    if (dirAttr == INVALID_FILE_ATTRIBUTES) return IsMissingPathError(GetLastError());
    if (!(dirAttr & FILE_ATTRIBUTE_DIRECTORY) || (dirAttr & FILE_ATTRIBUTE_REPARSE_POINT)) return false;

    wchar_t pattern[MAX_PATH * 2u];
    if (!AppendWidePathSegment(pattern, static_cast<unsigned>(ARRAYSIZE(pattern)), dirPath, L"*")) {
        return false;
    }

    WIN32_FIND_DATAW entry = {};
    HANDLE find = FindFirstFileW(pattern, &entry);
    if (find == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_NO_MORE_FILES;
    }

    bool ok = true;
    do {
        if (wcscmp(entry.cFileName, L".") == 0 || wcscmp(entry.cFileName, L"..") == 0) continue;
        wchar_t child[MAX_PATH * 2u];
        if (!AppendWidePathSegment(child, static_cast<unsigned>(ARRAYSIZE(child)), dirPath, entry.cFileName)) {
            ok = false;
            continue;
        }
        if (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
            ok = false;
            continue;
        }
        if (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!ClearDirectoryContentsRecursive(child, depth + 1u)) {
                ok = false;
                continue;
            }
            if ((entry.dwFileAttributes & FILE_ATTRIBUTE_READONLY) != 0u) {
                SetFileAttributesW(child, entry.dwFileAttributes & ~FILE_ATTRIBUTE_READONLY);
            }
            if (!RemoveDirectoryW(child) && !IsMissingPathError(GetLastError())) {
                ok = false;
            }
        } else {
            if ((entry.dwFileAttributes & FILE_ATTRIBUTE_READONLY) != 0u) {
                SetFileAttributesW(child, FILE_ATTRIBUTE_NORMAL);
            }
            if (!DeleteFileW(child) && !IsMissingPathError(GetLastError())) {
                ok = false;
            }
        }
    } while (FindNextFileW(find, &entry));

    const DWORD findError = GetLastError();
    FindClose(find);
    if (findError != ERROR_NO_MORE_FILES) ok = false;
    return ok;
}

inline bool CheckNonReparseDirectoryOrMissing(const wchar_t* path, bool* existsOut) {
    if (existsOut) *existsOut = false;
    if (!path || !path[0]) return false;
    const DWORD attr = GetFileAttributesW(path);
    if (attr == INVALID_FILE_ATTRIBUTES) return IsMissingPathError(GetLastError());
    if (!(attr & FILE_ATTRIBUTE_DIRECTORY) || (attr & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    if (existsOut) *existsOut = true;
    return true;
}

} // namespace detail

// Pure kernel32 cleanup helpers (header-only so LssFsLauncher.exe and installer tests
// can clean LSSFS\Data without linking zlib or LSSFS.dll runtime code).
inline bool ClearStagedNativeFinalStandDataDir(const wchar_t* dataDir) {
    return detail::ClearDirectoryContentsRecursive(dataDir, 0u);
}

inline bool ClearStagedNativeFinalStandMapForGameRoot(const wchar_t* gameRoot) {
    if (!gameRoot || !gameRoot[0]) return false;
    wchar_t modDir[MAX_PATH * 2u];
    wchar_t dataDir[MAX_PATH * 2u];
    if (!detail::AppendWidePathSegment(modDir, static_cast<unsigned>(ARRAYSIZE(modDir)), gameRoot, L"LSSFS") ||
        !detail::AppendWidePathSegment(dataDir, static_cast<unsigned>(ARRAYSIZE(dataDir)), modDir, L"Data")) {
        return false;
    }
    bool modExists = false;
    if (!detail::CheckNonReparseDirectoryOrMissing(modDir, &modExists)) return false;
    if (!modExists) return true;
    bool dataExists = false;
    if (!detail::CheckNonReparseDirectoryOrMissing(dataDir, &dataExists)) return false;
    if (!dataExists) return true;
    return detail::ClearDirectoryContentsRecursive(dataDir, 0u);
}

inline bool RemoveStagedNativeFinalStandDataTree(const wchar_t* gameRoot) {
    if (!gameRoot || !gameRoot[0]) return false;
    wchar_t modDir[MAX_PATH * 2u];
    wchar_t dataDir[MAX_PATH * 2u];
    if (!detail::AppendWidePathSegment(modDir, static_cast<unsigned>(ARRAYSIZE(modDir)), gameRoot, L"LSSFS") ||
        !detail::AppendWidePathSegment(dataDir, static_cast<unsigned>(ARRAYSIZE(dataDir)), modDir, L"Data")) {
        return false;
    }
    bool modExists = false;
    if (!detail::CheckNonReparseDirectoryOrMissing(modDir, &modExists)) return false;
    if (!modExists) return true;
    bool dataExists = false;
    if (!detail::CheckNonReparseDirectoryOrMissing(dataDir, &dataExists)) return false;
    if (!dataExists) return true;
    if (!detail::ClearDirectoryContentsRecursive(dataDir, 0u)) return false;
    const DWORD attr = GetFileAttributesW(dataDir);
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_READONLY) != 0u) {
        SetFileAttributesW(dataDir, attr & ~FILE_ATTRIBUTE_READONLY);
    }
    return RemoveDirectoryW(dataDir) != FALSE || detail::IsMissingPathError(GetLastError());
}

// Maps native Final Stand map dropdown index (2..17 -> 1..16).
// Returns false for 0 (select), 1 (survive02 launch target), 18+ (no pak).
bool NativeMapPakIndexFromDropdown(unsigned dropdownIndex, unsigned* pakIndexOut);

// Maps lobby scenario key ("survive03".."survive18" or "maps\\laststand\\survive03".."survive18",
// case-insensitive) to pak index (1..16). Returns false for survive01, survive02, survive19+, etc.
bool NativeMapPakIndexFromScenarioKey(const char* scenarioKey, unsigned* pakIndexOut);

// Parses Relic's PartyRecord+0x1c4 match-attributes string
// (e.g. "0 -1 2 1296127065 2 1396919873 maps\\laststand\\survive04 0 ")
// and extracts the scenario key token following "1396919873" (0x53434E41 = 'SCNA') or "ANCS"/"SCNA".
bool ParsePartyAttributesScenarioKey(const char* partyAttributes, char* scenarioKeyOut, unsigned capacity);

// Parses SOURCE_DIR=... from C:\Users\Public\finalstand\config.txt content.
bool ParseFinalStandConfigSourceDir(const char* configContent, wchar_t* sourceDirOut, unsigned capacity);

// Resolves <XX>.pak path given game root and optional config/default overrides.
// Search order:
//   1. SOURCE_DIR from configPath (default: C:\Users\Public\finalstand\config.txt)
//   2. C:\Users\Public\finalstand\finalstand-release-main\paks
//   3. <gameRoot>\finalstand\paks
bool ResolveFinalStandPakPath(unsigned pakIndex, const wchar_t* gameRoot,
                              wchar_t* pakPathOut, unsigned capacity,
                              const wchar_t* configPathOverride = nullptr,
                              const wchar_t* defaultPaksDirOverride = nullptr);

// Validates a ZIP member entry path from a Final Stand .pak and returns the normalized
// relative path under LSSFS\Data (with backslashes, stripping leading "Data/").
// Strict allowlist:
//   - "Data/maps/laststand/..."
//   - "Data/maps/atmospheres/..."
//   - "Data/ui/textures/generic/fe/loading/..."
bool ValidateAndNormalizePakEntryPath(const char* zipEntryName, wchar_t* relativeUnderDataOut, unsigned capacity);

// Extracts raw entries from pakPath into dataDir verbatim.
// ALWAYS clears dataDir before extracting so zero stale files from a prior map survive.
// Validates central directory, path allowlist, uncompressed sizes, and CRC32 for every entry.
// On any failure, clears dataDir (fail-closed) and returns the failure status.
NativeMapStageResult ExtractNativeFinalStandPakToDir(const wchar_t* pakPath, unsigned pakIndex,
                                                     const wchar_t* dataDir);

// Stateful process-wide runtime stager for LSSFS.dll (SRWLOCK-guarded).
NativeMapStageResult StageNativeFinalStandMapByPakIndex(unsigned pakIndex);
NativeMapStageResult StageNativeFinalStandMapByDropdown(unsigned dropdownIndex);
NativeMapStageResult StageNativeFinalStandMapByScenarioKey(const char* scenarioKey);
void ClearStagedNativeFinalStandMap();
void CleanupStagedNativeFinalStandMapOnProcessDetach(bool processTerminating);
unsigned CurrentStagedNativeFinalStandPakIndex();

} // namespace lss::final_stand

#endif
