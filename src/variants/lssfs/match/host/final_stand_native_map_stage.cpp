#include "final_stand_native_map_stage.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <zlib.h>

namespace lss::final_stand {
namespace {

constexpr wchar_t kDefaultFinalStandConfigPath[] = L"C:\\Users\\Public\\finalstand\\config.txt";
constexpr wchar_t kDefaultFinalStandPaksDir[] = L"C:\\Users\\Public\\finalstand\\finalstand-release-main\\paks";

constexpr unsigned kZipMaxEntries = 256u;
constexpr unsigned kZipMaxSingleFileBytes = 32u * 1024u * 1024u;
constexpr unsigned kZipMaxTotalBytes = 64u * 1024u * 1024u;
constexpr unsigned kZipMaxArchiveBytes = 64u * 1024u * 1024u;
constexpr unsigned kZipEocdMinBytes = 22u;
constexpr unsigned kZipEocdMaxScanBytes = 65535u + kZipEocdMinBytes;
constexpr unsigned kZipCentralDirHeaderBytes = 46u;
constexpr unsigned kZipLocalHeaderBytes = 30u;
constexpr unsigned kZipStreamChunkBytes = 64u * 1024u;
constexpr unsigned kMaxEntryPathChars = 200u;

constexpr uint32_t kZipEocdSignature = 0x06054B50u;
constexpr uint32_t kZipCentralDirSignature = 0x02014B50u;
constexpr uint32_t kZipLocalHeaderSignature = 0x04034B50u;

struct ScopedHandle {
    HANDLE handle = INVALID_HANDLE_VALUE;
    ScopedHandle() = default;
    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;
    ~ScopedHandle() { Close(); }
    void Close() {
        if (handle != INVALID_HANDLE_VALUE && handle != nullptr) {
            CloseHandle(handle);
        }
        handle = INVALID_HANDLE_VALUE;
    }
};

struct ScopedHeapBuffer {
    void* ptr = nullptr;
    explicit ScopedHeapBuffer(size_t bytes) {
        if (bytes > 0u) ptr = HeapAlloc(GetProcessHeap(), 0, bytes);
    }
    ScopedHeapBuffer(const ScopedHeapBuffer&) = delete;
    ScopedHeapBuffer& operator=(const ScopedHeapBuffer&) = delete;
    ~ScopedHeapBuffer() {
        if (ptr) HeapFree(GetProcessHeap(), 0, ptr);
    }
    unsigned char* Bytes() const { return static_cast<unsigned char*>(ptr); }
};

struct ZipEntryMeta {
    uint16_t method;
    uint32_t expectedCrc;
    uint32_t compressedSize;
    uint32_t uncompressedSize;
    uint32_t localHeaderOffset;
    bool isDirectory;
    wchar_t relativeUnderData[kMaxEntryPathChars + 1u];
};

uint16_t ReadLe16(const unsigned char* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8u);
}

uint32_t ReadLe32(const unsigned char* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8u) |
           (static_cast<uint32_t>(p[2]) << 16u) |
           (static_cast<uint32_t>(p[3]) << 24u);
}

char ToLowerAscii(char ch) {
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
}

bool StartsWithCaseInsensitiveAscii(const char* text, const char* prefix) {
    if (!text || !prefix) return false;
    while (*prefix) {
        if (!*text || ToLowerAscii(*text) != ToLowerAscii(*prefix)) return false;
        ++text;
        ++prefix;
    }
    return true;
}

bool EqualsCaseInsensitiveWide(const wchar_t* a, const wchar_t* b) {
    return a && b && _wcsicmp(a, b) == 0;
}

bool IsRegularFile(const wchar_t* path) {
    if (!path || !path[0]) return false;
    const DWORD attr = GetFileAttributesW(path);
    return attr != INVALID_FILE_ATTRIBUTES &&
           (attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == 0u;
}

bool IsRegularDiskFileHandle(HANDLE file) {
    if (file == INVALID_HANDLE_VALUE || file == nullptr) return false;
    if (GetFileType(file) != FILE_TYPE_DISK) return false;
    BY_HANDLE_FILE_INFORMATION info = {};
    if (!GetFileInformationByHandle(file, &info)) return false;
    return (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == 0u;
}

bool IsReservedWindowsDeviceComponent(const char* comp, unsigned compLen) {
    if (!comp || compLen == 0u) return false;
    unsigned stemLen = 0u;
    while (stemLen < compLen && comp[stemLen] != '.') ++stemLen;
    if (stemLen == 3u) {
        return _strnicmp(comp, "CON", 3u) == 0 ||
               _strnicmp(comp, "PRN", 3u) == 0 ||
               _strnicmp(comp, "AUX", 3u) == 0 ||
               _strnicmp(comp, "NUL", 3u) == 0;
    }
    if (stemLen == 4u && comp[3] >= '1' && comp[3] <= '9') {
        return _strnicmp(comp, "COM", 3u) == 0 ||
               _strnicmp(comp, "LPT", 3u) == 0;
    }
    return false;
}

bool ReadFileExactAt(HANDLE file, uint64_t offset, void* out, uint32_t bytes) {
    LARGE_INTEGER pos = {};
    pos.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(file, pos, nullptr, FILE_BEGIN)) return false;
    unsigned char* dst = static_cast<unsigned char*>(out);
    uint32_t remaining = bytes;
    while (remaining > 0u) {
        DWORD got = 0u;
        if (!ReadFile(file, dst, remaining, &got, nullptr) || got == 0u) return false;
        dst += got;
        remaining -= got;
    }
    return true;
}

bool WriteFileExact(HANDLE file, const void* data, uint32_t bytes) {
    const unsigned char* src = static_cast<const unsigned char*>(data);
    uint32_t remaining = bytes;
    while (remaining > 0u) {
        DWORD written = 0u;
        if (!WriteFile(file, src, remaining, &written, nullptr) || written == 0u) return false;
        src += written;
        remaining -= written;
    }
    return true;
}

bool EnsureDirectoryHierarchy(const wchar_t* rootDir, const wchar_t* relativePathWithFile) {
    if (!rootDir || !rootDir[0] || !relativePathWithFile || !relativePathWithFile[0]) return false;
    const DWORD rootAttr = GetFileAttributesW(rootDir);
    if (rootAttr == INVALID_FILE_ATTRIBUTES) {
        if (!detail::IsMissingPathError(GetLastError())) return false;
        if (!CreateDirectoryW(rootDir, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    } else if (!(rootAttr & FILE_ATTRIBUTE_DIRECTORY) || (rootAttr & FILE_ATTRIBUTE_REPARSE_POINT)) {
        return false;
    }

    wchar_t current[MAX_PATH * 2u];
    const size_t rootLen = wcslen(rootDir);
    if (rootLen + 2u >= ARRAYSIZE(current)) return false;
    wmemcpy(current, rootDir, rootLen + 1u);
    size_t pos = rootLen;
    if (pos > 0u && current[pos - 1u] != L'\\') {
        current[pos++] = L'\\';
        current[pos] = L'\0';
    }

    const wchar_t* p = relativePathWithFile;
    while (*p) {
        const wchar_t* sep = wcschr(p, L'\\');
        if (!sep) break; // Final component is the filename, not a directory.
        const size_t segLen = static_cast<size_t>(sep - p);
        if (!segLen || pos + segLen + 2u >= ARRAYSIZE(current)) return false;
        wmemcpy(current + pos, p, segLen);
        pos += segLen;
        current[pos] = L'\0';

        const DWORD attr = GetFileAttributesW(current);
        if (attr == INVALID_FILE_ATTRIBUTES) {
            if (!detail::IsMissingPathError(GetLastError())) return false;
            if (!CreateDirectoryW(current, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
        } else if (!(attr & FILE_ATTRIBUTE_DIRECTORY) || (attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
            return false;
        }

        current[pos++] = L'\\';
        current[pos] = L'\0';
        p = sep + 1;
    }
    return true;
}

bool ValidatePathCharactersAndComponents(const char* raw, bool allowTrailingSlash,
                                         char* normalizedOut, unsigned normalizedCap) {
    if (!raw || !raw[0] || !normalizedOut || normalizedCap < 2u) return false;
    size_t len = strlen(raw);
    if (allowTrailingSlash) {
        while (len > 0u && (raw[len - 1u] == '/' || raw[len - 1u] == '\\')) --len;
    }
    if (len == 0u || len > kMaxEntryPathChars || len >= normalizedCap) return false;
    if (raw[0] == '/' || raw[0] == '\\') return false;

    unsigned compLen = 0u;
    char comp[kMaxEntryPathChars + 1u];
    for (size_t i = 0u; i < len; ++i) {
        const unsigned char uc = static_cast<unsigned char>(raw[i]);
        if (uc < 0x20u || uc >= 0x7Fu) return false;
        const char ch = (raw[i] == '/') ? '\\' : raw[i];
        if (ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|') {
            return false;
        }
        if (ch == '\\') {
            if (compLen == 0u) return false;
            comp[compLen] = '\0';
            if ((compLen == 1u && comp[0] == '.') ||
                (compLen == 2u && comp[0] == '.' && comp[1] == '.') ||
                comp[compLen - 1u] == ' ' || comp[compLen - 1u] == '.' ||
                IsReservedWindowsDeviceComponent(comp, compLen)) {
                return false;
            }
            compLen = 0u;
        } else {
            if (compLen >= kMaxEntryPathChars) return false;
            comp[compLen++] = ch;
        }
        normalizedOut[i] = ch;
    }
    if (compLen == 0u) return false;
    comp[compLen] = '\0';
    if ((compLen == 1u && comp[0] == '.') ||
        (compLen == 2u && comp[0] == '.' && comp[1] == '.') ||
        comp[compLen - 1u] == ' ' || comp[compLen - 1u] == '.' ||
        IsReservedWindowsDeviceComponent(comp, compLen)) {
        return false;
    }
    normalizedOut[len] = '\0';
    return true;
}

bool ValidateDirectoryEntryPath(const char* zipEntryName) {
    if (!zipEntryName || !zipEntryName[0]) return false;
    char normalized[kMaxEntryPathChars + 1u];
    if (!ValidatePathCharactersAndComponents(zipEntryName, true, normalized, ARRAYSIZE(normalized))) {
        return false;
    }
    if (_stricmp(normalized, "Data") == 0) return true;
    if (!StartsWithCaseInsensitiveAscii(normalized, "Data\\")) return false;
    const char* rel = normalized + 5u;
    if (StartsWithCaseInsensitiveAscii(rel, "simulation\\")) return false;
    static const char* const kAllowedDirPrefixes[] = {
        "maps",
        "maps\\laststand",
        "maps\\atmospheres",
        "ui",
        "ui\\textures",
        "ui\\textures\\generic",
        "ui\\textures\\generic\\fe",
        "ui\\textures\\generic\\fe\\loading",
    };
    for (const char* allowed : kAllowedDirPrefixes) {
        if (_stricmp(rel, allowed) == 0) return true;
    }
    return StartsWithCaseInsensitiveAscii(rel, "maps\\laststand\\") ||
           StartsWithCaseInsensitiveAscii(rel, "maps\\atmospheres\\") ||
           StartsWithCaseInsensitiveAscii(rel, "ui\\textures\\generic\\fe\\loading\\");
}

bool FormatPakFilename(unsigned pakIndex, wchar_t (&out)[16]) {
    if (pakIndex < kNativeMapPakMinIndex || pakIndex > kNativeMapPakMaxIndex) return false;
    const int n = swprintf(out, ARRAYSIZE(out), L"%02u.pak", pakIndex);
    return n > 0 && static_cast<size_t>(n) < ARRAYSIZE(out);
}

bool TryBuildExistingPakPath(const wchar_t* dir, const wchar_t* pakFilename,
                             wchar_t* pakPathOut, unsigned capacity) {
    if (!dir || !dir[0] || !pakFilename || !pakFilename[0] || !pakPathOut || !capacity) return false;
    wchar_t candidate[MAX_PATH * 2u];
    if (!detail::AppendWidePathSegment(candidate, static_cast<unsigned>(ARRAYSIZE(candidate)), dir, pakFilename)) {
        return false;
    }
    if (!IsRegularFile(candidate)) return false;
    const size_t len = wcslen(candidate);
    if (len + 1u > capacity) return false;
    wmemcpy(pakPathOut, candidate, len + 1u);
    return true;
}

bool ReadTextFileLimited(const wchar_t* path, char* out, unsigned capacity) {
    if (!path || !path[0] || !out || capacity < 2u) return false;
    out[0] = '\0';
    ScopedHandle file;
    file.handle = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT,
                              nullptr);
    if (!IsRegularDiskFileHandle(file.handle)) return false;
    LARGE_INTEGER size = {};
    if (!GetFileSizeEx(file.handle, &size) || size.QuadPart <= 0 || size.QuadPart >= static_cast<LONGLONG>(capacity)) {
        return false;
    }
    const DWORD toRead = static_cast<DWORD>(size.QuadPart);
    DWORD got = 0u;
    if (!ReadFile(file.handle, out, toRead, &got, nullptr) || got != toRead) return false;
    out[got] = '\0';
    return true;
}

bool GetFileIdentity(const wchar_t* path, uint64_t* sizeOut, FILETIME* writeTimeOut) {
    if (!path || !path[0] || !sizeOut || !writeTimeOut) return false;
    WIN32_FILE_ATTRIBUTE_DATA data = {};
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &data)) return false;
    if ((data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u) return false;
    *sizeOut = (static_cast<uint64_t>(data.nFileSizeHigh) << 32u) | static_cast<uint64_t>(data.nFileSizeLow);
    *writeTimeOut = data.ftLastWriteTime;
    return true;
}

bool ParseZipCentralDirectory(HANDLE file, uint64_t archiveSize,
                              ZipEntryMeta* entriesOut, unsigned maxEntries,
                              unsigned* entryCountOut, NativeMapStageStatus* failStatusOut) {
    *entryCountOut = 0u;
    *failStatusOut = NativeMapStageStatus::kInvalidPakArchive;
    if (archiveSize < kZipEocdMinBytes || archiveSize > kZipMaxArchiveBytes) return false;

    const uint32_t scanBytes = static_cast<uint32_t>(
        archiveSize < kZipEocdMaxScanBytes ? archiveSize : kZipEocdMaxScanBytes);
    const uint64_t scanStart = archiveSize - scanBytes;
    ScopedHeapBuffer tail(scanBytes);
    if (!tail.ptr || !ReadFileExactAt(file, scanStart, tail.ptr, scanBytes)) {
        *failStatusOut = NativeMapStageStatus::kIoFailed;
        return false;
    }

    const unsigned char* tailBytes = tail.Bytes();
    int eocdPos = -1;
    for (int i = static_cast<int>(scanBytes) - static_cast<int>(kZipEocdMinBytes); i >= 0; --i) {
        if (ReadLe32(tailBytes + i) != kZipEocdSignature) continue;
        const uint16_t commentLen = ReadLe16(tailBytes + i + 20u);
        if (static_cast<uint32_t>(i) + kZipEocdMinBytes + commentLen == scanBytes) {
            eocdPos = i;
            break;
        }
    }
    if (eocdPos < 0) return false;

    const unsigned char* eocd = tailBytes + eocdPos;
    const uint16_t diskNumber = ReadLe16(eocd + 4u);
    const uint16_t cdDisk = ReadLe16(eocd + 6u);
    const uint16_t entriesOnDisk = ReadLe16(eocd + 8u);
    const uint16_t totalEntries = ReadLe16(eocd + 10u);
    const uint32_t cdSize = ReadLe32(eocd + 12u);
    const uint32_t cdOffset = ReadLe32(eocd + 16u);
    if (diskNumber != 0u || cdDisk != 0u || entriesOnDisk != totalEntries ||
        totalEntries == 0u || totalEntries > maxEntries ||
        cdSize == 0u || static_cast<uint64_t>(cdOffset) + static_cast<uint64_t>(cdSize) > archiveSize) {
        return false;
    }

    ScopedHeapBuffer cdBuf(cdSize);
    if (!cdBuf.ptr || !ReadFileExactAt(file, cdOffset, cdBuf.ptr, cdSize)) {
        *failStatusOut = NativeMapStageStatus::kIoFailed;
        return false;
    }

    const unsigned char* cd = cdBuf.Bytes();
    uint32_t pos = 0u;
    uint64_t totalUncompressed = 0u;
    bool sawScenario = false;
    bool sawScar = false;

    for (unsigned idx = 0u; idx < totalEntries; ++idx) {
        if (pos + kZipCentralDirHeaderBytes > cdSize) return false;
        const unsigned char* hdr = cd + pos;
        if (ReadLe32(hdr) != kZipCentralDirSignature) return false;

        const uint16_t flags = ReadLe16(hdr + 8u);
        const uint16_t method = ReadLe16(hdr + 10u);
        const uint32_t crc = ReadLe32(hdr + 16u);
        const uint32_t compSize = ReadLe32(hdr + 20u);
        const uint32_t uncompSize = ReadLe32(hdr + 24u);
        const uint16_t nameLen = ReadLe16(hdr + 28u);
        const uint16_t extraLen = ReadLe16(hdr + 30u);
        const uint16_t commentLen = ReadLe16(hdr + 32u);
        const uint32_t localOffset = ReadLe32(hdr + 42u);

        if ((flags & 0x0001u) != 0u) return false; // Encrypted entry refused.
        if (method != 0u && method != 8u) return false; // Only Store (0) and Deflate (8).
        if (compSize == 0xFFFFFFFFu || uncompSize == 0xFFFFFFFFu || localOffset == 0xFFFFFFFFu) return false;
        if (nameLen == 0u || nameLen > kMaxEntryPathChars) return false;

        const uint32_t recordSize = kZipCentralDirHeaderBytes + nameLen + extraLen + commentLen;
        if (pos + recordSize > cdSize) return false;

        char entryName[kMaxEntryPathChars + 1u];
        memcpy(entryName, hdr + kZipCentralDirHeaderBytes, nameLen);
        entryName[nameLen] = '\0';
        for (unsigned c = 0u; c < nameLen; ++c) {
            if (entryName[c] == '\0') {
                *failStatusOut = NativeMapStageStatus::kUnsafePakEntry;
                return false;
            }
        }

        const bool isDir = (entryName[nameLen - 1u] == '/' || entryName[nameLen - 1u] == '\\');
        ZipEntryMeta& meta = entriesOut[idx];
        meta = {};
        meta.method = method;
        meta.expectedCrc = crc;
        meta.compressedSize = compSize;
        meta.uncompressedSize = uncompSize;
        meta.localHeaderOffset = localOffset;
        meta.isDirectory = isDir;

        if (isDir) {
            if (uncompSize != 0u || !ValidateDirectoryEntryPath(entryName)) {
                *failStatusOut = NativeMapStageStatus::kUnsafePakEntry;
                return false;
            }
        } else {
            if (uncompSize > kZipMaxSingleFileBytes) return false;
            totalUncompressed += uncompSize;
            if (totalUncompressed > kZipMaxTotalBytes) return false;
            if (method == 0u && compSize != uncompSize) return false;
            if (!ValidateAndNormalizePakEntryPath(entryName, meta.relativeUnderData,
                                                  static_cast<unsigned>(ARRAYSIZE(meta.relativeUnderData)))) {
                *failStatusOut = NativeMapStageStatus::kUnsafePakEntry;
                return false;
            }
            for (unsigned prev = 0u; prev < idx; ++prev) {
                if (!entriesOut[prev].isDirectory &&
                    EqualsCaseInsensitiveWide(entriesOut[prev].relativeUnderData, meta.relativeUnderData)) {
                    *failStatusOut = NativeMapStageStatus::kUnsafePakEntry;
                    return false;
                }
            }
            if (EqualsCaseInsensitiveWide(meta.relativeUnderData, L"maps\\laststand\\survive02.scenario")) {
                sawScenario = true;
            } else if (EqualsCaseInsensitiveWide(meta.relativeUnderData, L"maps\\laststand\\survive02.scar")) {
                sawScar = true;
            }
        }

        if (static_cast<uint64_t>(localOffset) + kZipLocalHeaderBytes > archiveSize) return false;
        pos += recordSize;
    }

    if (!sawScenario || !sawScar) return false;
    *entryCountOut = totalEntries;
    return true;
}

NativeMapStageStatus ExtractSingleZipFile(HANDLE archiveFile, uint64_t archiveSize,
                                          const ZipEntryMeta& entry, const wchar_t* dataDir,
                                          unsigned char* inBuf, unsigned char* outBuf) {
    unsigned char localHdr[kZipLocalHeaderBytes];
    if (!ReadFileExactAt(archiveFile, entry.localHeaderOffset, localHdr, kZipLocalHeaderBytes)) {
        return NativeMapStageStatus::kIoFailed;
    }
    if (ReadLe32(localHdr) != kZipLocalHeaderSignature) {
        return NativeMapStageStatus::kInvalidPakArchive;
    }
    const uint16_t localNameLen = ReadLe16(localHdr + 26u);
    const uint16_t localExtraLen = ReadLe16(localHdr + 28u);
    const uint64_t dataOffset = static_cast<uint64_t>(entry.localHeaderOffset) +
                                kZipLocalHeaderBytes + localNameLen + localExtraLen;
    if (dataOffset + entry.compressedSize > archiveSize) {
        return NativeMapStageStatus::kInvalidPakArchive;
    }

    if (!EnsureDirectoryHierarchy(dataDir, entry.relativeUnderData)) {
        return NativeMapStageStatus::kIoFailed;
    }

    wchar_t outPath[MAX_PATH * 2u];
    if (!detail::AppendWidePathSegment(outPath, static_cast<unsigned>(ARRAYSIZE(outPath)),
                                       dataDir, entry.relativeUnderData)) {
        return NativeMapStageStatus::kIoFailed;
    }

    ScopedHandle outFile;
    outFile.handle = CreateFileW(outPath, GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                 FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT,
                                 nullptr);
    if (outFile.handle == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        if (err == ERROR_FILE_EXISTS || err == ERROR_ALREADY_EXISTS) {
            return NativeMapStageStatus::kUnsafePakEntry;
        }
        return NativeMapStageStatus::kIoFailed;
    }
    if (!IsRegularDiskFileHandle(outFile.handle)) {
        return NativeMapStageStatus::kUnsafePakEntry;
    }

    LARGE_INTEGER seekPos = {};
    seekPos.QuadPart = static_cast<LONGLONG>(dataOffset);
    if (!SetFilePointerEx(archiveFile, seekPos, nullptr, FILE_BEGIN)) {
        return NativeMapStageStatus::kIoFailed;
    }

    uLong runningCrc = crc32(0L, Z_NULL, 0);
    uint64_t totalWritten = 0u;

    if (entry.method == 0u) {
        uint32_t remaining = entry.compressedSize;
        while (remaining > 0u) {
            const uint32_t chunk = remaining < kZipStreamChunkBytes ? remaining : kZipStreamChunkBytes;
            DWORD got = 0u;
            if (!ReadFile(archiveFile, inBuf, chunk, &got, nullptr) || got == 0u) {
                return NativeMapStageStatus::kIoFailed;
            }
            if (!WriteFileExact(outFile.handle, inBuf, got)) {
                return NativeMapStageStatus::kIoFailed;
            }
            runningCrc = crc32(runningCrc, inBuf, got);
            totalWritten += got;
            remaining -= got;
        }
    } else {
        z_stream zs = {};
        if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
            return NativeMapStageStatus::kInvalidPakArchive;
        }
        uint32_t remainingIn = entry.compressedSize;
        int zret = Z_OK;
        NativeMapStageStatus status = NativeMapStageStatus::kStaged;

        while (zret != Z_STREAM_END) {
            if (zs.avail_in == 0u) {
                if (remainingIn == 0u) {
                    status = NativeMapStageStatus::kInvalidPakArchive;
                    break;
                }
                const uint32_t chunk = remainingIn < kZipStreamChunkBytes ? remainingIn : kZipStreamChunkBytes;
                DWORD got = 0u;
                if (!ReadFile(archiveFile, inBuf, chunk, &got, nullptr) || got == 0u) {
                    status = NativeMapStageStatus::kIoFailed;
                    break;
                }
                zs.next_in = inBuf;
                zs.avail_in = got;
                remainingIn -= got;
            }

            zs.next_out = outBuf;
            zs.avail_out = kZipStreamChunkBytes;
            zret = inflate(&zs, Z_NO_FLUSH);
            if (zret != Z_OK && zret != Z_STREAM_END) {
                status = NativeMapStageStatus::kInvalidPakArchive;
                break;
            }

            const uint32_t produced = kZipStreamChunkBytes - zs.avail_out;
            if (produced > 0u) {
                if (totalWritten + produced > entry.uncompressedSize) {
                    status = NativeMapStageStatus::kInvalidPakArchive;
                    break;
                }
                if (!WriteFileExact(outFile.handle, outBuf, produced)) {
                    status = NativeMapStageStatus::kIoFailed;
                    break;
                }
                runningCrc = crc32(runningCrc, outBuf, produced);
                totalWritten += produced;
            }
        }
        inflateEnd(&zs);
        if (status != NativeMapStageStatus::kStaged) return status;
        if (remainingIn != 0u || zs.avail_in != 0u) {
            return NativeMapStageStatus::kInvalidPakArchive;
        }
    }

    if (totalWritten != entry.uncompressedSize) {
        return NativeMapStageStatus::kInvalidPakArchive;
    }
    if (static_cast<uint32_t>(runningCrc) != entry.expectedCrc) {
        return NativeMapStageStatus::kCrcMismatch;
    }
    return NativeMapStageStatus::kStaged;
}

struct RuntimeStageState {
    SRWLOCK lock = SRWLOCK_INIT;
    unsigned stagedPakIndex = 0u;
    uint64_t stagedPakSize = 0u;
    FILETIME stagedPakWriteTime = {};
    wchar_t stagedPakPath[MAX_PATH * 2u] = {};
    wchar_t gameRoot[MAX_PATH * 2u] = {};
    wchar_t dataDir[MAX_PATH * 2u] = {};
};

RuntimeStageState g_stage;

bool EnsureRuntimePathsLocked() {
    if (g_stage.gameRoot[0] && g_stage.dataDir[0]) return true;
    wchar_t exePath[MAX_PATH * 2u] = {};
    const DWORD len = GetModuleFileNameW(nullptr, exePath, static_cast<DWORD>(ARRAYSIZE(exePath)));
    if (!len || len >= ARRAYSIZE(exePath)) return false;
    wchar_t* slash = wcsrchr(exePath, L'\\');
    if (!slash) return false;
    *slash = L'\0';
    wchar_t modDir[MAX_PATH * 2u] = {};
    wchar_t dataDir[MAX_PATH * 2u] = {};
    if (!detail::AppendWidePathSegment(modDir, static_cast<unsigned>(ARRAYSIZE(modDir)), exePath, L"LSSFS") ||
        !detail::AppendWidePathSegment(dataDir, static_cast<unsigned>(ARRAYSIZE(dataDir)), modDir, L"Data")) {
        return false;
    }
    wcsncpy(g_stage.gameRoot, exePath, ARRAYSIZE(g_stage.gameRoot) - 1u);
    g_stage.gameRoot[ARRAYSIZE(g_stage.gameRoot) - 1u] = L'\0';
    wcsncpy(g_stage.dataDir, dataDir, ARRAYSIZE(g_stage.dataDir) - 1u);
    g_stage.dataDir[ARRAYSIZE(g_stage.dataDir) - 1u] = L'\0';
    return true;
}

bool StagedScenarioFilesPresent(const wchar_t* dataDir) {
    wchar_t scenarioPath[MAX_PATH * 2u];
    wchar_t scarPath[MAX_PATH * 2u];
    return detail::AppendWidePathSegment(scenarioPath, static_cast<unsigned>(ARRAYSIZE(scenarioPath)),
                                         dataDir, L"maps\\laststand\\survive02.scenario") &&
           detail::AppendWidePathSegment(scarPath, static_cast<unsigned>(ARRAYSIZE(scarPath)),
                                         dataDir, L"maps\\laststand\\survive02.scar") &&
           IsRegularFile(scenarioPath) && IsRegularFile(scarPath);
}

void ResetStagedMetadataLocked() {
    g_stage.stagedPakIndex = 0u;
    g_stage.stagedPakSize = 0u;
    g_stage.stagedPakWriteTime = {};
    g_stage.stagedPakPath[0] = L'\0';
}

} // namespace

bool NativeMapPakIndexFromDropdown(unsigned dropdownIndex, unsigned* pakIndexOut) {
    if (pakIndexOut) *pakIndexOut = 0u;
    if (dropdownIndex < kNativeMapDropdownFirstPak || dropdownIndex > kNativeMapDropdownLastPak) {
        return false;
    }
    if (pakIndexOut) *pakIndexOut = dropdownIndex - 1u;
    return true;
}

bool NativeMapPakIndexFromScenarioKey(const char* scenarioKey, unsigned* pakIndexOut) {
    if (pakIndexOut) *pakIndexOut = 0u;
    if (!scenarioKey || !scenarioKey[0]) return false;

    const char* leaf = scenarioKey;
    for (const char* p = scenarioKey; *p; ++p) {
        if (*p == '\\' || *p == '/') leaf = p + 1;
    }
    if (!StartsWithCaseInsensitiveAscii(leaf, "survive")) return false;
    const char* digits = leaf + 7u;
    if (!digits[0]) return false;

    unsigned value = 0u;
    for (const char* p = digits; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
        value = value * 10u + static_cast<unsigned>(*p - '0');
        if (value > 99u) return false;
    }
    if (value < 3u || value > 18u) return false;
    if (pakIndexOut) *pakIndexOut = value - 2u;
    return true;
}

bool ParsePartyAttributesScenarioKey(const char* partyAttributes, char* scenarioKeyOut, unsigned capacity) {
    if (scenarioKeyOut && capacity) scenarioKeyOut[0] = '\0';
    if (!partyAttributes || !scenarioKeyOut || capacity < 2u) return false;

    const char* p = partyAttributes;
    bool nextIsScenario = false;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
        if (!*p) break;
        const char* start = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') ++p;
        const size_t len = static_cast<size_t>(p - start);
        if (nextIsScenario) {
            if (len == 0u || len >= capacity) return false;
            for (size_t i = 0u; i < len; ++i) {
                const unsigned char ch = static_cast<unsigned char>(start[i]);
                if (ch < 0x21u || ch > 0x7Eu) return false;
            }
            memcpy(scenarioKeyOut, start, len);
            scenarioKeyOut[len] = '\0';
            return true;
        }
        // DOW2.exe 0x4479bc serializes 'SCNA' (0x53434E41) as decimal "1396919873".
        if ((len == 10u && memcmp(start, "1396919873", 10u) == 0) ||
            (len == 4u && (memcmp(start, "SCNA", 4u) == 0 || memcmp(start, "ANCS", 4u) == 0))) {
            nextIsScenario = true;
        }
    }
    return false;
}

bool ParseFinalStandConfigSourceDir(const char* configContent, wchar_t* sourceDirOut, unsigned capacity) {
    if (sourceDirOut && capacity) sourceDirOut[0] = L'\0';
    if (!configContent || !sourceDirOut || capacity < 2u) return false;

    const char* p = configContent;
    if (static_cast<unsigned char>(p[0]) == 0xEFu &&
        static_cast<unsigned char>(p[1]) == 0xBBu &&
        static_cast<unsigned char>(p[2]) == 0xBFu) {
        p += 3;
    }
    while (*p) {
        const char* lineStart = p;
        while (*p && *p != '\r' && *p != '\n') ++p;
        const char* lineEnd = p;
        while (*p == '\r' || *p == '\n') ++p;

        while (lineStart < lineEnd && (*lineStart == ' ' || *lineStart == '\t')) ++lineStart;
        while (lineEnd > lineStart && (lineEnd[-1] == ' ' || lineEnd[-1] == '\t')) --lineEnd;
        if (lineStart == lineEnd || *lineStart == '#' || *lineStart == ';') continue;

        const char* eq = nullptr;
        for (const char* scan = lineStart; scan < lineEnd; ++scan) {
            if (*scan == '=') {
                eq = scan;
                break;
            }
        }
        if (!eq) continue;

        const char* keyEnd = eq;
        while (keyEnd > lineStart && (keyEnd[-1] == ' ' || keyEnd[-1] == '\t')) --keyEnd;
        if (static_cast<size_t>(keyEnd - lineStart) != 10u ||
            _strnicmp(lineStart, "SOURCE_DIR", 10u) != 0) {
            continue;
        }

        const char* valStart = eq + 1;
        while (valStart < lineEnd && (*valStart == ' ' || *valStart == '\t')) ++valStart;
        const char* valEnd = lineEnd;
        while (valEnd > valStart && (valEnd[-1] == ' ' || valEnd[-1] == '\t')) --valEnd;
        if (valEnd - valStart >= 2 &&
            ((valStart[0] == '"' && valEnd[-1] == '"') || (valStart[0] == '\'' && valEnd[-1] == '\''))) {
            ++valStart;
            --valEnd;
        }
        const int valLen = static_cast<int>(valEnd - valStart);
        if (valLen <= 0) return false;

        const int wideNeeded = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, valStart, valLen, nullptr, 0);
        if (wideNeeded <= 0 || static_cast<unsigned>(wideNeeded) >= capacity) return false;
        const int written = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, valStart, valLen,
                                                sourceDirOut, static_cast<int>(capacity - 1u));
        if (written <= 0) return false;
        sourceDirOut[written] = L'\0';
        for (int i = 0; i < written; ++i) {
            if (sourceDirOut[i] == L'/') sourceDirOut[i] = L'\\';
        }
        return true;
    }
    return false;
}

bool ResolveFinalStandPakPath(unsigned pakIndex, const wchar_t* gameRoot,
                              wchar_t* pakPathOut, unsigned capacity,
                              const wchar_t* configPathOverride,
                              const wchar_t* defaultPaksDirOverride) {
    if (pakPathOut && capacity) pakPathOut[0] = L'\0';
    wchar_t pakFilename[16];
    if (!pakPathOut || !capacity || !FormatPakFilename(pakIndex, pakFilename)) return false;

    const wchar_t* configPath = (configPathOverride && configPathOverride[0])
        ? configPathOverride
        : kDefaultFinalStandConfigPath;
    char configText[4096];
    wchar_t configuredDir[MAX_PATH * 2u] = {};
    if (ReadTextFileLimited(configPath, configText, static_cast<unsigned>(ARRAYSIZE(configText))) &&
        ParseFinalStandConfigSourceDir(configText, configuredDir, static_cast<unsigned>(ARRAYSIZE(configuredDir)))) {
        if (TryBuildExistingPakPath(configuredDir, pakFilename, pakPathOut, capacity)) return true;
        wchar_t configuredSubdir[MAX_PATH * 2u];
        if (detail::AppendWidePathSegment(configuredSubdir, static_cast<unsigned>(ARRAYSIZE(configuredSubdir)),
                                          configuredDir, L"paks") &&
            TryBuildExistingPakPath(configuredSubdir, pakFilename, pakPathOut, capacity)) {
            return true;
        }
    }

    const wchar_t* defaultDir = (defaultPaksDirOverride && defaultPaksDirOverride[0])
        ? defaultPaksDirOverride
        : kDefaultFinalStandPaksDir;
    if (TryBuildExistingPakPath(defaultDir, pakFilename, pakPathOut, capacity)) return true;

    if (gameRoot && gameRoot[0]) {
        wchar_t gameFsDir[MAX_PATH * 2u];
        wchar_t gamePaksDir[MAX_PATH * 2u];
        if (detail::AppendWidePathSegment(gameFsDir, static_cast<unsigned>(ARRAYSIZE(gameFsDir)),
                                          gameRoot, L"finalstand") &&
            detail::AppendWidePathSegment(gamePaksDir, static_cast<unsigned>(ARRAYSIZE(gamePaksDir)),
                                          gameFsDir, L"paks") &&
            TryBuildExistingPakPath(gamePaksDir, pakFilename, pakPathOut, capacity)) {
            return true;
        }
    }
    return false;
}

bool ValidateAndNormalizePakEntryPath(const char* zipEntryName, wchar_t* relativeUnderDataOut, unsigned capacity) {
    if (relativeUnderDataOut && capacity) relativeUnderDataOut[0] = L'\0';
    if (!zipEntryName || !relativeUnderDataOut || capacity < 2u) return false;

    char normalized[kMaxEntryPathChars + 1u];
    if (!ValidatePathCharactersAndComponents(zipEntryName, false, normalized, ARRAYSIZE(normalized))) {
        return false;
    }
    if (!StartsWithCaseInsensitiveAscii(normalized, "Data\\")) return false;
    const char* rel = normalized + 5u;
    if (!rel[0]) return false;

    // Defense-in-depth: lobby dataCRC hashes data:simulation\scar\survive\*.*
    if (StartsWithCaseInsensitiveAscii(rel, "simulation\\")) return false;

    const bool allowed =
        StartsWithCaseInsensitiveAscii(rel, "maps\\laststand\\") ||
        StartsWithCaseInsensitiveAscii(rel, "maps\\atmospheres\\") ||
        StartsWithCaseInsensitiveAscii(rel, "ui\\textures\\generic\\fe\\loading\\");
    if (!allowed) return false;

    const size_t relLen = strlen(rel);
    if (relLen + 1u > capacity) return false;
    for (size_t i = 0u; i <= relLen; ++i) {
        relativeUnderDataOut[i] = static_cast<wchar_t>(static_cast<unsigned char>(rel[i]));
    }
    return true;
}

NativeMapStageResult ExtractNativeFinalStandPakToDir(const wchar_t* pakPath, unsigned pakIndex,
                                                     const wchar_t* dataDir) {
    if (!dataDir || !dataDir[0]) {
        return {NativeMapStageStatus::kIoFailed, pakIndex, 0u};
    }
    const auto failClosed = [&](NativeMapStageStatus status) -> NativeMapStageResult {
        (void)ClearStagedNativeFinalStandDataDir(dataDir);
        return {status, pakIndex, 0u};
    };
    if (!pakPath || !pakPath[0]) {
        return failClosed(NativeMapStageStatus::kIoFailed);
    }

    ScopedHandle archive;
    archive.handle = CreateFileW(pakPath, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT,
                                 nullptr);
    if (archive.handle == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        return failClosed(detail::IsMissingPathError(err)
                              ? NativeMapStageStatus::kPakNotFound
                              : NativeMapStageStatus::kIoFailed);
    }
    if (!IsRegularDiskFileHandle(archive.handle)) {
        return failClosed(NativeMapStageStatus::kIoFailed);
    }

    LARGE_INTEGER archiveSizeLi = {};
    if (!GetFileSizeEx(archive.handle, &archiveSizeLi) || archiveSizeLi.QuadPart <= 0) {
        return failClosed(NativeMapStageStatus::kInvalidPakArchive);
    }
    const uint64_t archiveSize = static_cast<uint64_t>(archiveSizeLi.QuadPart);

    ScopedHeapBuffer entriesBuf(sizeof(ZipEntryMeta) * kZipMaxEntries);
    ScopedHeapBuffer inBuf(kZipStreamChunkBytes);
    ScopedHeapBuffer outBuf(kZipStreamChunkBytes);
    if (!entriesBuf.ptr || !inBuf.ptr || !outBuf.ptr) {
        return failClosed(NativeMapStageStatus::kIoFailed);
    }

    ZipEntryMeta* entries = static_cast<ZipEntryMeta*>(entriesBuf.ptr);
    unsigned entryCount = 0u;
    NativeMapStageStatus parseFailure = NativeMapStageStatus::kInvalidPakArchive;
    if (!ParseZipCentralDirectory(archive.handle, archiveSize, entries, kZipMaxEntries,
                                  &entryCount, &parseFailure)) {
        return failClosed(parseFailure);
    }

    // Mandatory isolation: ALWAYS clear stale files in LSSFS\Data BEFORE extracting the new pak
    // so leftover .nis / .atmospherepreset / survive02_mm.dds from a prior map never bleed over.
    if (!ClearStagedNativeFinalStandDataDir(dataDir)) {
        return {NativeMapStageStatus::kIoFailed, pakIndex, 0u};
    }

    unsigned extracted = 0u;
    for (unsigned i = 0u; i < entryCount; ++i) {
        if (entries[i].isDirectory) continue;
        const NativeMapStageStatus status = ExtractSingleZipFile(
            archive.handle, archiveSize, entries[i], dataDir, inBuf.Bytes(), outBuf.Bytes());
        if (status != NativeMapStageStatus::kStaged) {
            return failClosed(status);
        }
        ++extracted;
    }

    return {NativeMapStageStatus::kStaged, pakIndex, extracted};
}

NativeMapStageResult StageNativeFinalStandMapByPakIndex(unsigned pakIndex) {
    if (pakIndex < kNativeMapPakMinIndex || pakIndex > kNativeMapPakMaxIndex) {
        return {NativeMapStageStatus::kIgnoredSelection, 0u, 0u};
    }

    AcquireSRWLockExclusive(&g_stage.lock);
    if (!EnsureRuntimePathsLocked()) {
        ReleaseSRWLockExclusive(&g_stage.lock);
        return {NativeMapStageStatus::kIoFailed, pakIndex, 0u};
    }

    wchar_t pakPath[MAX_PATH * 2u] = {};
    if (!ResolveFinalStandPakPath(pakIndex, g_stage.gameRoot, pakPath,
                                  static_cast<unsigned>(ARRAYSIZE(pakPath)))) {
        if (g_stage.stagedPakIndex != 0u) {
            (void)ClearStagedNativeFinalStandDataDir(g_stage.dataDir);
            ResetStagedMetadataLocked();
        }
        ReleaseSRWLockExclusive(&g_stage.lock);
        return {NativeMapStageStatus::kPakNotFound, pakIndex, 0u};
    }

    uint64_t pakSize = 0u;
    FILETIME pakWriteTime = {};
    const bool haveIdentity = GetFileIdentity(pakPath, &pakSize, &pakWriteTime);
    if (haveIdentity &&
        g_stage.stagedPakIndex == pakIndex &&
        g_stage.stagedPakSize == pakSize &&
        CompareFileTime(&g_stage.stagedPakWriteTime, &pakWriteTime) == 0 &&
        EqualsCaseInsensitiveWide(g_stage.stagedPakPath, pakPath) &&
        StagedScenarioFilesPresent(g_stage.dataDir)) {
        ReleaseSRWLockExclusive(&g_stage.lock);
        return {NativeMapStageStatus::kAlreadyStaged, pakIndex, 0u};
    }

    const NativeMapStageResult result = ExtractNativeFinalStandPakToDir(pakPath, pakIndex, g_stage.dataDir);
    if (result.status == NativeMapStageStatus::kStaged && haveIdentity) {
        g_stage.stagedPakIndex = pakIndex;
        g_stage.stagedPakSize = pakSize;
        g_stage.stagedPakWriteTime = pakWriteTime;
        wcsncpy(g_stage.stagedPakPath, pakPath, ARRAYSIZE(g_stage.stagedPakPath) - 1u);
        g_stage.stagedPakPath[ARRAYSIZE(g_stage.stagedPakPath) - 1u] = L'\0';
    } else {
        ResetStagedMetadataLocked();
    }
    ReleaseSRWLockExclusive(&g_stage.lock);
    return result;
}

NativeMapStageResult StageNativeFinalStandMapByDropdown(unsigned dropdownIndex) {
    if (dropdownIndex == kNativeMapDropdownLaunchTarget) {
        return {NativeMapStageStatus::kPreservedLaunchTarget, CurrentStagedNativeFinalStandPakIndex(), 0u};
    }
    unsigned pakIndex = 0u;
    if (!NativeMapPakIndexFromDropdown(dropdownIndex, &pakIndex)) {
        return {NativeMapStageStatus::kIgnoredSelection, 0u, 0u};
    }
    return StageNativeFinalStandMapByPakIndex(pakIndex);
}

NativeMapStageResult StageNativeFinalStandMapByScenarioKey(const char* scenarioKey) {
    if (scenarioKey) {
        const char* leaf = scenarioKey;
        for (const char* p = scenarioKey; *p; ++p) {
            if (*p == '\\' || *p == '/') leaf = p + 1;
        }
        if (_stricmp(leaf, "survive02") == 0) {
            return {NativeMapStageStatus::kPreservedLaunchTarget, CurrentStagedNativeFinalStandPakIndex(), 0u};
        }
    }
    unsigned pakIndex = 0u;
    if (!NativeMapPakIndexFromScenarioKey(scenarioKey, &pakIndex)) {
        return {NativeMapStageStatus::kIgnoredSelection, 0u, 0u};
    }
    return StageNativeFinalStandMapByPakIndex(pakIndex);
}

void ClearStagedNativeFinalStandMap() {
    AcquireSRWLockExclusive(&g_stage.lock);
    if (EnsureRuntimePathsLocked()) {
        (void)ClearStagedNativeFinalStandDataDir(g_stage.dataDir);
    }
    ResetStagedMetadataLocked();
    ReleaseSRWLockExclusive(&g_stage.lock);
}

void CleanupStagedNativeFinalStandMapOnProcessDetach(bool processTerminating) {
    // Pure kernel32 cleanup; avoid blocking on locks during process termination when
    // sibling threads may already have been frozen by the OS loader.
    if (!processTerminating) {
        ClearStagedNativeFinalStandMap();
        return;
    }
    if (g_stage.dataDir[0]) {
        (void)ClearStagedNativeFinalStandDataDir(g_stage.dataDir);
    } else {
        wchar_t exePath[MAX_PATH * 2u] = {};
        const DWORD len = GetModuleFileNameW(nullptr, exePath, static_cast<DWORD>(ARRAYSIZE(exePath)));
        if (len > 0u && len < ARRAYSIZE(exePath)) {
            wchar_t* slash = wcsrchr(exePath, L'\\');
            if (slash) {
                *slash = L'\0';
                (void)ClearStagedNativeFinalStandMapForGameRoot(exePath);
            }
        }
    }
    ResetStagedMetadataLocked();
}

unsigned CurrentStagedNativeFinalStandPakIndex() {
    AcquireSRWLockShared(&g_stage.lock);
    const unsigned current = g_stage.stagedPakIndex;
    ReleaseSRWLockShared(&g_stage.lock);
    return current;
}

} // namespace lss::final_stand
