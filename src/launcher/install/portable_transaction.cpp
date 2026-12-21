// Bounded package transaction used by setup. Paths come from its compiled
// allowlist; the on-disk journal contains indices, never caller-chosen paths.
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include "portable_transaction.h"
#include "install_manifest.h"
#include "wide_path_encoding.h"
#include <wincrypt.h>
#include <winternl.h>
#include <new>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#ifndef CALG_SHA_256
#define CALG_SHA_256 0x0000800Cu
#endif

#if defined(LSS_LAUNCHER_FINAL_STAND)
#include "../../variants/lssfs/runtime/final_stand_profile.h"
#endif

namespace lss_install {

static void CloseContext(Context* c);

namespace {

#if defined(LSS_LAUNCHER_FINAL_STAND)
#include "final_stand_mount_identity.h"
#endif

using lss_package_install::kJournalMagic;
using lss_package_install::kLegacyReceiptMagic;
using lss_package_install::kLegacyStateLeaf;
using lss_package_install::kModDirLeaf;
using lss_package_install::kStateLeaf;
using lss_package_install::kStateOwner;
const unsigned kCurrentFormat = 1u;
const unsigned kMaxFileBytes = 128u * 1024u * 1024u;
const unsigned kMaxDirectories = 256u;
const DWORD kBadAttributes = FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT |
    FILE_ATTRIBUTE_ENCRYPTED | FILE_ATTRIBUTE_SPARSE_FILE | FILE_ATTRIBUTE_OFFLINE |
    FILE_ATTRIBUTE_TEMPORARY;

struct CreatedDirectory {
    unsigned path_index;
    unsigned prefix_length;
    DWORD volume_serial;
    DWORD file_index_high;
    DWORD file_index_low;
};

struct Journal {
    char magic[16];
    unsigned format;
    unsigned path_count;
    unsigned action_count;
    unsigned directory_count;
    int deferred_index;
    char tag[kTagChars];
    char allowlist_hash[kHashChars];
    Action actions[kMaxFiles + 1];
    CreatedDirectory directories[kMaxDirectories];
    char checksum[kHashChars];
};
static_assert(sizeof(Action) == 148, "journal action wire layout");
static_assert(offsetof(Journal, checksum) == 14876, "journal checksum offset");
static_assert(sizeof(Journal) == 14944, "journal wire size");

struct JournalState {
    Journal journal;
    bool committed;
    bool archived;
    char journal_path[MAX_PATH * 2];
};

void Fault(const char* name, unsigned index);
#if defined(LSS_LAUNCHER_FINAL_STAND)
bool ReadHandleExact(HANDLE h, void* bytes, unsigned size) {
    LARGE_INTEGER length, zero;
    zero.QuadPart = 0;
    DWORD got = 0;
    return GetFileSizeEx(h, &length) && length.QuadPart == size &&
        SetFilePointerEx(h, zero, 0, FILE_BEGIN) &&
        ReadFile(h, bytes, size, &got, 0) && got == size;
}
#endif

void Why(char* out, unsigned cap, const char* reason) {
    if (out && cap) lstrcpynA(out, reason, (int)cap);
}

// Win32 mutex ownership is thread-affine. A real thread handle, rather than a
// bare thread ID, also detects owner exit and prevents accepting a recycled ID.
bool CheckCompiledOwner(Context* c, char* why, unsigned cap) {
    if (!c) { Why(why, cap, "INSTALL_ARGUMENT_INVALID"); return false; }
    if (!c->mutex || (c->compiled_recovery && c->compiled_closed)) {
        Why(why, cap, "INSTALL_CONTEXT_CLOSED"); return false;
    }
    if (!c->compiled_recovery) return true;
    if (!c->compiled_owner_thread ||
        WaitForSingleObject(c->compiled_owner_thread, 0) != WAIT_TIMEOUT ||
        GetThreadId(c->compiled_owner_thread) != GetCurrentThreadId()) {
        Why(why, cap, "INSTALL_CONTEXT_THREAD_MISMATCH"); return false;
    }
    return true;
}

bool CheckInspectionReady(Context* c, char* why, unsigned cap) {
    if (!CheckCompiledOwner(c, why, cap)) return false;
    if (c->compiled_recovery && !c->compiled_recovered) {
        Why(why, cap, "INSTALL_RECOVERY_NOT_CHECKED"); return false;
    }
    return true;
}

bool Join(char* out, unsigned cap, const char* base, const char* leaf) {
    const unsigned a = (unsigned)lstrlenA(base), b = (unsigned)lstrlenA(leaf);
    const bool sep = a && base[a - 1u] != '\\' && base[a - 1u] != '/';
    if (!a || a + (sep ? 1u : 0u) + b + 1u > cap) return false;
    memcpy(out, base, a);
    unsigned n = a;
    if (sep) out[n++] = '\\';
    memcpy(out + n, leaf, b + 1u);
    return true;
}

// Internal paths are strict UTF-8, never ACP. A conversion error must not be
// mistaken for a missing path by callers that inspect GetLastError().
bool WidePath(const char* path, wchar_t out[MAX_PATH * 2]) {
    if (StrictUtf8ToWide(path, out, MAX_PATH * 2)) return true;
    SetLastError(ERROR_NO_UNICODE_TRANSLATION);
    return false;
}

DWORD PathAttributes(const char* path) {
    wchar_t wide[MAX_PATH * 2];
    return WidePath(path, wide) ? GetFileAttributesW(wide) : INVALID_FILE_ATTRIBUTES;
}

HANDLE OpenPath(const char* path, DWORD access, DWORD sharing, DWORD creation, DWORD flags) {
    wchar_t wide[MAX_PATH * 2];
    return WidePath(path, wide) ? CreateFileW(wide, access, sharing, 0, creation, flags, 0) :
                                  INVALID_HANDLE_VALUE;
}

bool CreateDirectoryPath(const char* path) {
    wchar_t wide[MAX_PATH * 2];
    return WidePath(path, wide) && CreateDirectoryW(wide, 0) != 0;
}

bool ComparePaths(const char* left, const char* right, bool* equal) {
    wchar_t wide_left[MAX_PATH * 2], wide_right[MAX_PATH * 2];
    if (!equal || !WidePath(left, wide_left) || !WidePath(right, wide_right)) return false;
    const int result = CompareStringOrdinal(wide_left, -1, wide_right, -1, TRUE);
    if (!result) return false;
    *equal = result == CSTR_EQUAL;
    return true;
}

bool IsTag(const char* tag) {
    if (!tag || tag[32] != 0) return false;
    for (unsigned i = 0; i < 32u; ++i)
        if (!((tag[i] >= '0' && tag[i] <= '9') || (tag[i] >= 'A' && tag[i] <= 'F'))) return false;
    return true;
}

bool IsHash(const char* hash) {
    if (!hash || hash[64] != 0) return false;
    for (unsigned i = 0; i < 64u; ++i)
        if (!((hash[i] >= '0' && hash[i] <= '9') || (hash[i] >= 'A' && hash[i] <= 'F'))) return false;
    return true;
}

bool RelativeOK(const char* path) {
    if (!path || !*path || *path == '\\' || *path == '/') return false;
    const char* part = path;
    for (const char* p = path;; ++p) {
        const unsigned char c = (unsigned char)*p;
        if (c == ':' || c == '"' || (c && c < 32u)) return false;
        if (c == '\\' || c == '/' || !c) {
            const unsigned n = (unsigned)(p - part);
            if (!n || (n == 1u && part[0] == '.') ||
                (n == 2u && part[0] == '.' && part[1] == '.') ||
                part[n - 1u] == '.' || part[n - 1u] == ' ') return false;
            if (!c) break;
            part = p + 1;
        }
    }
    return true;
}

bool Path(Context* c, unsigned index, char out[MAX_PATH * 2]) {
    if (index >= c->path_count || !RelativeOK(c->relative_paths[index])) return false;
    char relative[MAX_PATH * 2];
    if (!StrictAcpToUtf8(c->relative_paths[index], relative, sizeof(relative)) ||
        !RelativeOK(relative) || !Join(out, MAX_PATH * 2, c->root_utf8, relative)) return false;
    for (char* p = out; *p; ++p) if (*p == '/') *p = '\\';
    return true;
}

bool ModDirPath(Context* c, char out[MAX_PATH * 2]) {
    return Join(out, MAX_PATH * 2, c->root_utf8, kModDirLeaf);
}

bool StatePath(Context* c, const char* name, char out[MAX_PATH * 2]) {
    return Join(out, MAX_PATH * 2, c->state_utf8, name);
}

bool SlotPath(Context* c, const char* prefix, const char* tag, unsigned index,
              char out[MAX_PATH * 2]) {
    if (!IsTag(tag) || index > kMaxFiles) return false;
    char name[128];
    const int n = _snprintf(name, sizeof(name), "%s_%s_%02u", prefix, tag, index);
    if (n < 0 || (unsigned)n >= sizeof(name)) return false;
    return StatePath(c, name, out);
}

bool TaggedPath(Context* c, const char* prefix, const char* tag, const char* suffix,
                char out[MAX_PATH * 2]) {
    if (!IsTag(tag)) return false;
    char name[128];
    const int n = _snprintf(name, sizeof(name), "%s_%s%s", prefix, tag, suffix);
    if (n < 0 || (unsigned)n >= sizeof(name)) return false;
    return StatePath(c, name, out);
}

bool DirectorySlotPath(Context* c, const char* tag, unsigned index, char out[MAX_PATH * 2]) {
    if (!IsTag(tag) || index >= kMaxDirectories) return false;
    char name[128];
    const int n = _snprintf(name, sizeof(name), "directory_%s_%03u", tag, index);
    return n > 0 && (unsigned)n < sizeof(name) && StatePath(c, name, out);
}

bool DirectoryTarget(Context* c, const Journal& journal, const CreatedDirectory& d, char out[MAX_PATH * 2]) {
    if (!Path(c, d.path_index, out)) return false;
    if (journal.format != kCurrentFormat) return false;
    // Offsets are relative to the fixed ASCII path table.
    const char* relative = c->relative_paths[d.path_index];
    unsigned relative_length = 0;
    while (relative[relative_length]) {
        if ((unsigned char)relative[relative_length] > 127u) return false;
        ++relative_length;
    }
    if (d.prefix_length >= relative_length ||
        (relative[d.prefix_length] != '\\' && relative[d.prefix_length] != '/')) return false;
    const unsigned offset = (unsigned)lstrlenA(c->root_utf8) + 1u + d.prefix_length;
    if (offset >= (unsigned)lstrlenA(out) || out[offset] != '\\') return false;
    out[offset] = 0;
    char mod_dir[MAX_PATH * 2];
    if (!ModDirPath(c, mod_dir)) return false;
    bool is_state = false, is_mod_dir = false;
    return ComparePaths(out, c->state_utf8, &is_state) && !is_state &&
           ComparePaths(out, mod_dir, &is_mod_dir) && !is_mod_dir;
}

bool HashHandle(HANDLE file, char out[kHashChars], unsigned long long* size) {
    HCRYPTPROV prov = 0;
    HCRYPTHASH hash = 0;
    LARGE_INTEGER zero, length;
    zero.QuadPart = 0;
    if (!GetFileSizeEx(file, &length) || length.QuadPart < 0 || length.QuadPart > kMaxFileBytes ||
        !SetFilePointerEx(file, zero, 0, FILE_BEGIN) ||
        !CryptAcquireContextA(&prov, 0, 0, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) return false;
    bool ok = CryptCreateHash(prov, CALG_SHA_256, 0, 0, &hash) != 0;
    BYTE buf[65536];
    DWORD got = 0;
    while (ok) {
        if (!ReadFile(file, buf, sizeof(buf), &got, 0)) { ok = false; break; }
        if (!got) break;
        if (!CryptHashData(hash, buf, got, 0)) ok = false;
    }
    BYTE digest[32];
    DWORD n = sizeof(digest);
    if (ok) ok = CryptGetHashParam(hash, HP_HASHVAL, digest, &n, 0) != 0 && n == sizeof(digest);
    if (ok) {
        const char* hex = "0123456789ABCDEF";
        for (unsigned i = 0; i < sizeof(digest); ++i) {
            out[i * 2u] = hex[digest[i] >> 4];
            out[i * 2u + 1u] = hex[digest[i] & 15u];
        }
        out[64] = 0;
        if (size) *size = (unsigned long long)length.QuadPart;
    }
    if (hash) CryptDestroyHash(hash);
    CryptReleaseContext(prov, 0);
    return ok;
}

bool FinalPathIs(HANDLE h, const char* path) {
    wchar_t input[MAX_PATH * 2], normalized[MAX_PATH * 2];
    wchar_t final_path[MAX_PATH * 2 + 8], expected[MAX_PATH * 2 + 8];
    if (!WidePath(path, input)) return false;
    const DWORD normalized_len = GetFullPathNameW(input, MAX_PATH * 2, normalized, 0);
    if (!normalized_len || normalized_len >= MAX_PATH * 2) return false;
    for (wchar_t* p = normalized; *p; ++p) if (*p == L'/') *p = L'\\';
    const DWORD n = GetFinalPathNameByHandleW(h, final_path, MAX_PATH * 2 + 8,
                                             FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (!n || n >= MAX_PATH * 2 + 8 || normalized_len + 5u > MAX_PATH * 2 + 8) return false;
    expected[0] = L'\\'; expected[1] = L'\\'; expected[2] = L'?'; expected[3] = L'\\';
    memcpy(expected + 4, normalized, (normalized_len + 1u) * sizeof(wchar_t));
    return CompareStringOrdinal(final_path, -1, expected, -1, TRUE) == CSTR_EQUAL;
}

bool NoNamedStreams(const char* path, bool allow_zone_identifier = false) {
    wchar_t wide[MAX_PATH * 2];
    if (!WidePath(path, wide)) return false;
    WIN32_FIND_STREAM_DATA data;
    HANDLE h = FindFirstStreamW(wide, FindStreamInfoStandard, &data, 0);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool saw_default = false;
    bool ok = true;
    do {
        if (lstrcmpW(data.cStreamName, L"::$DATA") == 0) {
            saw_default = true;
        } else if (allow_zone_identifier &&
                   lstrcmpiW(data.cStreamName, L":Zone.Identifier:$DATA") == 0) {
            // Tolerate browser Mark-of-the-Web metadata on copied user files.
        } else {
            ok = false;
            break;
        }
    } while (FindNextStreamW(h, &data));
    if (ok && GetLastError() != ERROR_HANDLE_EOF) ok = false;
    FindClose(h);
    return ok && saw_default;
}

// The caller retains this handle through rename.  Omitting share-write and
// share-delete prevents another cooperating opener from changing the object.
HANDLE OpenPlain(const char* path, bool for_move, bool allow_zone_identifier = false) {
    HANDLE h = OpenPath(path, GENERIC_READ | (for_move ? (DELETE | FILE_WRITE_ATTRIBUTES) : 0),
                        FILE_SHARE_READ, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT);
    if (h == INVALID_HANDLE_VALUE) return h;
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(h, &info) || info.nNumberOfLinks != 1u ||
        (info.dwFileAttributes & kBadAttributes) || !FinalPathIs(h, path) ||
        !NoNamedStreams(path, allow_zone_identifier)) {
        CloseHandle(h);
        SetLastError(ERROR_INVALID_DATA);
        return INVALID_HANDLE_VALUE;
    }
    if (for_move && (info.dwFileAttributes & FILE_ATTRIBUTE_READONLY)) {
        FILE_BASIC_INFO basic = {};
        basic.FileAttributes = info.dwFileAttributes & ~FILE_ATTRIBUTE_READONLY;
        if (!basic.FileAttributes) basic.FileAttributes = FILE_ATTRIBUTE_NORMAL;
        if (!SetFileInformationByHandle(h, FileBasicInfo, &basic, sizeof(basic))) {
            CloseHandle(h);
            SetLastError(ERROR_ACCESS_DENIED);
            return INVALID_HANDLE_VALUE;
        }
    }
    return h;
}

bool MissingError(DWORD e) { return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND; }

bool InspectPath(const char* path, bool* exists, char hash[kHashChars],
                 unsigned long long* size, bool allow_zone_identifier = false) {
    *exists = false;
    hash[0] = 0;
    const DWORD attr = PathAttributes(path);
    if (attr == INVALID_FILE_ATTRIBUTES) return MissingError(GetLastError());
    if (attr & kBadAttributes) return false;
    HANDLE h = OpenPlain(path, false, allow_zone_identifier);
    if (h == INVALID_HANDLE_VALUE) return false;
    const bool ok = HashHandle(h, hash, size);
    CloseHandle(h);
    if (ok) *exists = true;
    return ok;
}

bool HashInternalPath(const char* path, char hash[kHashChars], unsigned long long* size) {
    bool exists = false;
    return InspectPath(path, &exists, hash, size) && exists;
}

bool SameDirectoryIdentity(const BY_HANDLE_FILE_INFORMATION& a, const BY_HANDLE_FILE_INFORMATION& b) {
    return a.dwVolumeSerialNumber == b.dwVolumeSerialNumber &&
           a.nFileIndexHigh == b.nFileIndexHigh && a.nFileIndexLow == b.nFileIndexLow;
}

bool HoldDirectory(Context* c, const char* path) {
    // LIST makes the non-delete-sharing handle pin the directory name; an
    // attributes-only handle does not reliably prevent a rename on NTFS.
    HANDLE h = OpenPath(path, FILE_READ_ATTRIBUTES | FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT);
    if (h == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(h, &info) || !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || !FinalPathIs(h, path)) {
        CloseHandle(h);
        return false;
    }
    // Case aliases on ordinary NTFS are the same held object; case-sensitive
    // siblings with different file IDs remain separately held.
    for (unsigned i = 0; i < c->directory_count; ++i) {
        BY_HANDLE_FILE_INFORMATION prior;
        if (!GetFileInformationByHandle(c->directories[i], &prior)) { CloseHandle(h); return false; }
        if (SameDirectoryIdentity(info, prior)) { CloseHandle(h); return true; }
    }
    if (c->directory_count >= sizeof(c->directories) / sizeof(c->directories[0])) {
        CloseHandle(h); return false;
    }
    c->directories[c->directory_count] = h;
    lstrcpynA(c->directory_paths[c->directory_count], path, sizeof(c->directory_paths[0]));
    ++c->directory_count;
    return true;
}

bool ReleaseDirectory(Context* c, const char* path, const CreatedDirectory& expected) {
    HANDLE h = OpenPath(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT);
    if (h == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info;
    const bool valid = GetFileInformationByHandle(h, &info) &&
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
        !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && FinalPathIs(h, path) &&
        expected.volume_serial == info.dwVolumeSerialNumber &&
        expected.file_index_high == info.nFileIndexHigh && expected.file_index_low == info.nFileIndexLow;
    CloseHandle(h);
    if (!valid) return false;
    bool matching[256] = {};
    for (unsigned i = 0; i < c->directory_count; ++i) {
        BY_HANDLE_FILE_INFORMATION held;
        if (!GetFileInformationByHandle(c->directories[i], &held)) return false;
        matching[i] = SameDirectoryIdentity(info, held);
    }
    for (unsigned rev = c->directory_count; rev > 0u; --rev) {
        const unsigned i = rev - 1u;
        if (matching[i]) {
            CloseHandle(c->directories[i]);
            --c->directory_count;
            if (i != c->directory_count) {
                c->directories[i] = c->directories[c->directory_count];
                lstrcpynA(c->directory_paths[i], c->directory_paths[c->directory_count],
                          sizeof(c->directory_paths[i]));
            }
        }
    }
    return true;
}

HANDLE OpenDirectoryObject(const char* path, bool move, BY_HANDLE_FILE_INFORMATION* info) {
    HANDLE h = OpenPath(path, FILE_READ_ATTRIBUTES | (move ? DELETE : 0),
        FILE_SHARE_READ | (move ? 0 : FILE_SHARE_WRITE), OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT);
    if (h == INVALID_HANDLE_VALUE) return h;
    if (!GetFileInformationByHandle(h, info) || !(info->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (info->dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || !FinalPathIs(h, path)) {
        CloseHandle(h); SetLastError(ERROR_INVALID_DATA); return INVALID_HANDLE_VALUE;
    }
    return h;
}

bool SameDirectory(const CreatedDirectory& d, const BY_HANDLE_FILE_INFORMATION& info) {
    return d.volume_serial == info.dwVolumeSerialNumber && d.file_index_high == info.nFileIndexHigh &&
           d.file_index_low == info.nFileIndexLow;
}

bool DirectoryNoNamedStreams(const char* path) {
    wchar_t wide[MAX_PATH * 2];
    if (!WidePath(path, wide)) return false;
    WIN32_FIND_STREAM_DATA data;
    HANDLE h = FindFirstStreamW(wide, FindStreamInfoStandard, &data, 0);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_HANDLE_EOF;
    FindClose(h);
    return false; // Directories have no unnamed $DATA stream.
}

bool DeleteCreatedDirectory(Context* c, const char* path, const CreatedDirectory& d) {
    if (!ReleaseDirectory(c, path, d)) return false;
    BY_HANDLE_FILE_INFORMATION info;
    HANDLE h = OpenDirectoryObject(path, true, &info);
    if (h == INVALID_HANDLE_VALUE) return false;
    FILE_DISPOSITION_INFO disposition;
    disposition.DeleteFile = TRUE;
    const bool ok = SameDirectory(d, info) && DirectoryNoNamedStreams(path) &&
        SetFileInformationByHandle(h, FileDispositionInfo, &disposition, sizeof(disposition));
    CloseHandle(h);
    return ok && PathAttributes(path) == INVALID_FILE_ATTRIBUTES && MissingError(GetLastError());
}

// Lock every already-existing ancestor; missing names are staged separately.
bool Parents(Context* c, const char* path) {
    char p[MAX_PATH * 2];
    lstrcpynA(p, path, sizeof(p));
    for (char* s = p + 3; *s; ++s) {
        if (*s != '\\' && *s != '/') continue;
        const char saved = *s;
        *s = 0;
        DWORD attr = PathAttributes(p);
        if (attr == INVALID_FILE_ATTRIBUTES) {
            if (!MissingError(GetLastError())) return false;
            *s = saved; continue;
        }
        if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY) ||
            (attr & FILE_ATTRIBUTE_REPARSE_POINT) || !HoldDirectory(c, p)) return false;
        *s = saved;
    }
    return true;
}

bool MoveOpenHandle(HANDLE h, const char* destination) {
    wchar_t wide[MAX_PATH * 2 + 8];
    wchar_t input[MAX_PATH * 2], normalized[MAX_PATH * 2];
    if (!WidePath(destination, input)) return false;
    const DWORD full = GetFullPathNameW(input, MAX_PATH * 2, normalized, 0);
    if (!full || full >= MAX_PATH * 2 || full + 5u > MAX_PATH * 2 + 8) return false;
    for (wchar_t* p = normalized; *p; ++p) if (*p == L'/') *p = L'\\';
    wide[0] = L'\\'; wide[1] = L'\\'; wide[2] = L'?'; wide[3] = L'\\';
    memcpy(wide + 4, normalized, (full + 1u) * sizeof(wchar_t));
    const DWORD name_bytes = (full + 4u) * sizeof(wchar_t);
    const DWORD bytes = (DWORD)offsetof(FILE_RENAME_INFO, FileName) + name_bytes + sizeof(wchar_t);
    FILE_RENAME_INFO* info = (FILE_RENAME_INFO*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes);
    if (!info) return false;
    info->ReplaceIfExists = FALSE;
    info->RootDirectory = 0;
    info->FileNameLength = name_bytes;
    memcpy(info->FileName, wide, name_bytes);
    const bool ok = SetFileInformationByHandle(h, FileRenameInfo, info, bytes) != 0 &&
                    FinalPathIs(h, destination);
    HeapFree(GetProcessHeap(), 0, info);
    return ok;
}

bool MoveChecked(const char* source, const char* destination, const char* expected_hash,
                 bool allow_zone_identifier = false) {
    HANDLE h = OpenPlain(source, true, allow_zone_identifier);
    if (h == INVALID_HANDLE_VALUE) return false;
    char actual[kHashChars];
    const bool ok = HashHandle(h, actual, 0) && lstrcmpA(actual, expected_hash) == 0 &&
                    MoveOpenHandle(h, destination);
    CloseHandle(h);
    return ok;
}

bool DeleteChecked(const char* path, const char* expected_hash, bool allow_zone_identifier = false) {
    HANDLE h = OpenPlain(path, true, allow_zone_identifier);
    if (h == INVALID_HANDLE_VALUE) return false;
    char actual[kHashChars];
    FILE_DISPOSITION_INFO disposition;
    disposition.DeleteFile = TRUE;
    const bool ok = HashHandle(h, actual, 0) && lstrcmpA(actual, expected_hash) == 0 &&
                    SetFileInformationByHandle(h, FileDispositionInfo, &disposition, sizeof(disposition));
    CloseHandle(h);
    return ok && PathAttributes(path) == INVALID_FILE_ATTRIBUTES && MissingError(GetLastError());
}

bool WriteFresh(const char* path, const void* bytes, unsigned size, unsigned fault_index = 0xFFFFFFFFu) {
    if (size > kMaxFileBytes) return false;
    HANDLE f = OpenPath(path, GENERIC_WRITE, 0, CREATE_NEW,
                        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH);
    if (f == INVALID_HANDLE_VALUE) return false;
    const BYTE* p = (const BYTE*)bytes;
    unsigned done = 0;
    bool ok = true;
    while (done < size) {
        DWORD wrote = 0;
        const DWORD request = size - done > 16384u ? 16384u : size - done;
        if (fault_index != 0xFFFFFFFFu) Fault("before_write_chunk", fault_index);
        if (!WriteFile(f, p + done, request, &wrote, 0) || !wrote) { ok = false; break; }
        done += wrote;
        if (fault_index != 0xFFFFFFFFu) Fault("after_write_chunk", fault_index);
    }
    if (ok) ok = FlushFileBuffers(f) != 0;
    CloseHandle(f);
    return ok;
}

bool ReadExact(const char* path, void* bytes, unsigned size) {
    HANDLE h = OpenPlain(path, false);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER len;
    DWORD got = 0;
    const bool ok = GetFileSizeEx(h, &len) && len.QuadPart == size &&
                    ReadFile(h, bytes, size, &got, 0) && got == size;
    CloseHandle(h);
    return ok;
}

} // namespace

bool HashBytes(const void* bytes, unsigned size, char out[kHashChars]) {
    HCRYPTPROV prov = 0;
    HCRYPTHASH hash = 0;
    if (!CryptAcquireContextA(&prov, 0, 0, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) return false;
    bool ok = CryptCreateHash(prov, CALG_SHA_256, 0, 0, &hash) != 0;
    if (ok && size) ok = CryptHashData(hash, (const BYTE*)bytes, size, 0) != 0;
    BYTE digest[32];
    DWORD n = sizeof(digest);
    if (ok) ok = CryptGetHashParam(hash, HP_HASHVAL, digest, &n, 0) != 0 && n == sizeof(digest);
    if (ok) {
        const char* hex = "0123456789ABCDEF";
        for (unsigned i = 0; i < sizeof(digest); ++i) {
            out[i * 2u] = hex[digest[i] >> 4];
            out[i * 2u + 1u] = hex[digest[i] & 15u];
        }
        out[64] = 0;
    }
    if (hash) CryptDestroyHash(hash);
    CryptReleaseContext(prov, 0);
    return ok;
}

static bool NewTag(char tag[kTagChars]) {
    HCRYPTPROV prov = 0;
    BYTE bytes[16];
    if (!CryptAcquireContextA(&prov, 0, 0, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) return false;
    const bool ok = CryptGenRandom(prov, sizeof(bytes), bytes) != 0;
    CryptReleaseContext(prov, 0);
    if (!ok) return false;
    const char* hex = "0123456789ABCDEF";
    for (unsigned i = 0; i < sizeof(bytes); ++i) {
        tag[i * 2u] = hex[bytes[i] >> 4];
        tag[i * 2u + 1u] = hex[bytes[i] & 15u];
    }
    tag[32] = 0;
    return true;
}

bool OpenContextWInternal(Context* c, const wchar_t* root, const char* const* paths,
                          unsigned count, char* why, unsigned cap) {
    if (!c) { Why(why, cap, "INSTALL_ARGUMENT_INVALID"); return false; }
    ZeroMemory(c, sizeof(*c));
    if (!root || !paths || !count || count > kMaxFiles + 1u) {
        Why(why, cap, "INSTALL_ARGUMENT_INVALID"); return false;
    }
    // Validate the supplied W string itself, before lexical normalization can
    // discard a malformed component, and bound both its UTF-16 and UTF-8 size.
    char checked_input[MAX_PATH * 2];
    if (!StrictWideToUtf8(root, checked_input, sizeof(checked_input))) {
        Why(why, cap, "INSTALL_PATH_UNSUPPORTED"); return false;
    }
    wchar_t normalized[MAX_PATH * 2];
    const DWORD len = GetFullPathNameW(root, MAX_PATH * 2, normalized, 0);
    if (!len || len >= MAX_PATH * 2 || len < 3u || normalized[1] != L':' ||
        normalized[2] != L'\\' || normalized[3] == 0) {
        Why(why, cap, "INSTALL_PATH_UNSUPPORTED"); return false;
    }
    unsigned root_chars = (unsigned)lstrlenW(normalized);
    while (root_chars > 3u && normalized[root_chars - 1u] == L'\\') normalized[--root_chars] = 0;
    if (!StrictWideToUtf8(normalized, c->root_utf8, sizeof(c->root_utf8))) {
        Why(why, cap, "INSTALL_PATH_UNSUPPORTED"); return false;
    }
    for (unsigned i = 0; i < count; ++i) {
        char relative[MAX_PATH * 2];
        if (!RelativeOK(paths[i]) || !StrictAcpToUtf8(paths[i], relative, sizeof(relative)) ||
            !RelativeOK(relative)) { Why(why, cap, "INSTALL_ALLOWLIST_INVALID"); return false; }
        for (unsigned j = 0; j < i; ++j)
            if (lstrcmpiA(paths[i], paths[j]) == 0) {
                Why(why, cap, "INSTALL_ALLOWLIST_DUPLICATE"); return false;
            }
    }
    c->relative_paths = paths;
    c->path_count = count;
    if (!Join(c->state_utf8, sizeof(c->state_utf8), c->root_utf8, kStateLeaf)) {
        Why(why, cap, "INSTALL_PATH_TOO_LONG"); return false;
    }
    wchar_t volume[MAX_PATH], fs[64];
    if (!GetVolumePathNameW(normalized, volume, MAX_PATH) ||
        !GetVolumeInformationW(volume, 0, 0, 0, 0, 0, fs, 64) ||
        lstrcmpiW(fs, L"NTFS") != 0) {
        Why(why, cap, "INSTALL_FILESYSTEM_UNSUPPORTED"); return false;
    }
    char drive[4] = { c->root_utf8[0], ':', '\\', 0 };
    char probe[MAX_PATH * 2];
    if (!HoldDirectory(c, drive) || !Join(probe, sizeof(probe), c->root_utf8, "_lss_probe") ||
        !Parents(c, probe) || !HoldDirectory(c, c->root_utf8)) {
        Why(why, cap, "INSTALL_ROOT_UNSAFE"); CloseContext(c); return false;
    }
    BY_HANDLE_FILE_INFORMATION root_info;
    bool have_root_info = false;
    for (unsigned i = 0; i < c->directory_count; ++i)
        if (strcmp(c->directory_paths[i], c->root_utf8) == 0) {
            have_root_info = GetFileInformationByHandle(c->directories[i], &root_info) != 0;
            break;
        }
    if (!have_root_info) {
        Why(why, cap, "INSTALL_ROOT_IDENTITY_UNAVAILABLE"); CloseContext(c); return false;
    }
    char mutex_name[128];
    _snprintf(mutex_name, sizeof(mutex_name), "Global\\LSSPortable_%08lX_%08lX%08lX",
              (unsigned long)root_info.dwVolumeSerialNumber, (unsigned long)root_info.nFileIndexHigh,
              (unsigned long)root_info.nFileIndexLow);
    c->mutex = CreateMutexA(0, FALSE, mutex_name);
    const DWORD mutex_result = c->mutex ? WaitForSingleObject(c->mutex, 0) : WAIT_FAILED;
    if (!c->mutex || (mutex_result != WAIT_OBJECT_0 && mutex_result != WAIT_ABANDONED)) {
        if (c->mutex) CloseHandle(c->mutex);
        c->mutex = 0;
        Why(why, cap, "INSTALL_BUSY"); CloseContext(c); return false;
    }
    return true;
}

bool OpenCompiledContextW(Context* c, const wchar_t* root, char* why, unsigned cap) {
    using namespace lss_package_install;
    if (!c) { Why(why, cap, "INSTALL_ARGUMENT_INVALID"); return false; }
    const char* paths[kPathCount];
    for (unsigned i = 0; i < kPathCount; ++i) paths[i] = InstallPath(i);
    if (!OpenContextWInternal(c, root, paths, kPathCount, why, cap)) return false;
    HANDLE owner = 0;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &owner,
                         0, FALSE, DUPLICATE_SAME_ACCESS)) {
        Why(why, cap, "INSTALL_THREAD_IDENTITY_UNAVAILABLE"); CloseContext(c); return false;
    }
    for (unsigned i = 0; i < kPathCount; ++i) c->compiled_paths[i] = paths[i];
    c->relative_paths = c->compiled_paths;
    c->compiled_owner_thread = owner;
    c->compiled_recovery = true;
    return true;
}

static void CloseContext(Context* c) {
    if (!c) return;
    if (c->compiled_recovery && !CheckCompiledOwner(c, 0, 0)) return;
    const bool compiled = c->compiled_recovery;
    while (c->protected_count) CloseHandle(c->protected_files[--c->protected_count]);
    while (c->directory_count) CloseHandle(c->directories[--c->directory_count]);
    if (c->mutex) { ReleaseMutex(c->mutex); CloseHandle(c->mutex); c->mutex = 0; }
    if (c->compiled_owner_thread) { CloseHandle(c->compiled_owner_thread); c->compiled_owner_thread = 0; }
    // Preserve a closed tombstone so no operation can use the released mutex.
    c->compiled_recovery = compiled;
    c->compiled_recovered = false;
    c->compiled_consumer_manifest = false;
    c->compiled_closed = compiled;
}

bool CloseCompiledContext(Context* c, char* why, unsigned cap) {
    if (!c || !c->compiled_recovery) {
        Why(why, cap, "INSTALL_COMPILED_CONTEXT_REQUIRED"); return false;
    }
    if (!CheckCompiledOwner(c, why, cap)) return false;
    CloseContext(c);
    return true;
}

bool ProtectUnchanged(Context* c, unsigned index, const char expected[kHashChars],
                      char* why, unsigned cap) {
    if (!CheckInspectionReady(c, why, cap)) return false;
    char path[MAX_PATH * 2], actual[kHashChars];
    if (c->protected_count >= kMaxFiles + 1u || !IsHash(expected) ||
        !Path(c, index, path) || !Parents(c, path)) {
        Why(why, cap, "INSTALL_UNCHANGED_TARGET_UNSAFE"); return false;
    }
    HANDLE h = OpenPlain(path, false, true);
    if (h == INVALID_HANDLE_VALUE || !HashHandle(h, actual, 0) || lstrcmpA(actual, expected) != 0) {
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        Why(why, cap, "INSTALL_UNCHANGED_TARGET_DRIFT"); return false;
    }
    c->protected_files[c->protected_count++] = h;
    return true;
}

bool Inspect(Context* c, unsigned index, bool* exists, char hash[kHashChars],
             unsigned long long* size, char* why, unsigned cap) {
    if (!CheckInspectionReady(c, why, cap)) return false;
    char path[MAX_PATH * 2];
    if (!Path(c, index, path) || !Parents(c, path) ||
        !InspectPath(path, exists, hash, size, true)) {
        Why(why, cap, "INSTALL_TARGET_UNSAFE_OR_INACCESSIBLE"); return false;
    }
    return true;
}

#if defined(LSS_LAUNCHER_FINAL_STAND)
namespace {

HANDLE OpenStockInput(Context* c, const wchar_t* relative) {
    char relative_utf8[MAX_PATH * 2], path[MAX_PATH * 2];
    if (!StrictWideToUtf8(relative, relative_utf8, sizeof(relative_utf8)) ||
        !Join(path, sizeof(path), c->root_utf8, relative_utf8)) return INVALID_HANDLE_VALUE;
    for (char* p = path; *p; ++p) if (*p == '/') *p = '\\';
    if (!Parents(c, path)) return INVALID_HANDLE_VALUE;
    const HANDLE file = OpenPath(path, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING,
                                 FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN);
    if (file == INVALID_HANDLE_VALUE) return file;
    BY_HANDLE_FILE_INFORMATION info = {};
    if (GetFileType(file) == FILE_TYPE_DISK && GetFileInformationByHandle(file, &info) &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
        FinalPathIs(file, path)) return file;
    CloseHandle(file);
    return INVALID_HANDLE_VALUE;
}

bool HoldStockInput(Context* c, const wchar_t* path, const MountFileIdentity& pin,
                    void* snapshot = nullptr) {
    if (c->protected_count >= ARRAYSIZE(c->protected_files)) return false;
    const HANDLE file = OpenStockInput(c, path);
    if (file == INVALID_HANDLE_VALUE) return false;
    char actual[kHashChars] = {};
    unsigned long long size = 0;
    const bool matches = snapshot ?
        ReadHandleExact(file, snapshot, pin.bytes) && HashBytes(snapshot, pin.bytes, actual) :
        HashHandle(file, actual, &size) && size == pin.bytes;
    if (!matches || strcmp(actual, pin.sha256)) {
        CloseHandle(file);
        return false;
    }
    c->protected_files[c->protected_count++] = file;
    return true;
}

bool HoldExistingStockFile(Context* c, const wchar_t* path, bool require_pe32_dll) {
    if (c->protected_count >= ARRAYSIZE(c->protected_files)) return false;
    const HANDLE file = OpenStockInput(c, path);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER length = {};
    const bool valid = GetFileSizeEx(file, &length) && length.QuadPart > 0 &&
        (!require_pe32_dll || lss::final_stand::IsValidPe32DllFile(file, nullptr));
    if (!valid) {
        CloseHandle(file);
        return false;
    }
    c->protected_files[c->protected_count++] = file;
    return true;
}

} // namespace

StockPatchIdentity FinalStandStockPatch() {
    StockPatchIdentity pin{};
    pin.size = kLastStandPatch.bytes;
    lstrcpynA(pin.sha256, kLastStandPatch.sha256, kHashChars);
    return pin;
}

bool ProbeFinalStandStockPatch(const wchar_t* game_root, StockPatchIdentity* out) {
    if (!game_root || !*game_root || !out) return false;
    *out = {};
    static const wchar_t kSuffix[] = L"fsmods\\LastStandPatch.dll";
    const int root_len = lstrlenW(game_root);
    const int suffix_len = static_cast<int>(ARRAYSIZE(kSuffix) - 1);
    const bool needs_sep = root_len > 0 && game_root[root_len - 1] != L'\\' && game_root[root_len - 1] != L'/';
    wchar_t path[1024] = {};
    if (root_len <= 0 || root_len + (needs_sep ? 1 : 0) + suffix_len >= static_cast<int>(ARRAYSIZE(path))) {
        return false;
    }
    memcpy(path, game_root, static_cast<size_t>(root_len) * sizeof(wchar_t));
    int pos = root_len;
    if (needs_sep) path[pos++] = L'\\';
    memcpy(path + pos, kSuffix, static_cast<size_t>(suffix_len + 1) * sizeof(wchar_t));
    const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING,
                                    FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, 0);
    if (file == INVALID_HANDLE_VALUE) return false;
    unsigned size = 0u;
    unsigned long long actual_size = 0u;
    const bool valid = lss::final_stand::IsValidPe32DllFile(file, &size) &&
        HashHandle(file, out->sha256, &actual_size) && actual_size == size;
    CloseHandle(file);
    if (!valid) {
        *out = {};
        return false;
    }
    out->size = size;
    return true;
}

bool SnapshotFinalStandInputs(Context* c, void* patch, unsigned size, const char* expected_sha256) {
    if (!CheckInspectionReady(c, nullptr, 0) || !c->compiled_consumer_manifest ||
        !patch || !size || !expected_sha256 || !IsHash(expected_sha256)) return false;
    if (!HoldStockInput(c, L"DOW2.exe", kGameExecutable) ||
        !HoldExistingStockFile(c, L"finalstand.module", false) ||
        !HoldExistingStockFile(c, L"Profiler.dll", true)) return false;
    if (c->protected_count >= ARRAYSIZE(c->protected_files)) return false;
    const HANDLE patch_file = OpenStockInput(c, L"fsmods\\LastStandPatch.dll");
    if (patch_file == INVALID_HANDLE_VALUE) return false;
    unsigned actual_bytes = 0u;
    char actual[kHashChars] = {};
    const bool valid_patch = lss::final_stand::IsValidPe32DllFile(patch_file, &actual_bytes) &&
        actual_bytes == size && ReadHandleExact(patch_file, patch, size) &&
        HashBytes(patch, size, actual) && !strcmp(actual, expected_sha256);
    if (!valid_patch) {
        CloseHandle(patch_file);
        return false;
    }
    c->protected_files[c->protected_count++] = patch_file;
    for (const auto& input : kFinalStandDataFiles) {
        if (!HoldExistingStockFile(c, input.path, false)) return false;
    }
    return true;
}

bool RemoveFinalStandSettings(Context* c) {
    if (!CheckInspectionReady(c, nullptr, 0) || !c->compiled_consumer_manifest) return false;
    char path[MAX_PATH * 2];
    if (!Path(c, lss_package_install::kConfigIndex, path) || !Parents(c, path)) return false;
    const HANDLE file = OpenPlain(path, true, true);
    if (file == INVALID_HANDLE_VALUE) return MissingError(GetLastError());
    char digest[kHashChars];
    FILE_DISPOSITION_INFO disposition{TRUE};
    const bool removed = HashHandle(file, digest, nullptr) &&
        SetFileInformationByHandle(file, FileDispositionInfo, &disposition, sizeof(disposition));
    return CloseHandle(file) && removed && PathAttributes(path) == INVALID_FILE_ATTRIBUTES &&
        MissingError(GetLastError());
}
#endif

namespace {

bool AllowlistsHash(Context* c, char out[kHashChars]) {
    char joined[(kMaxFiles + 1) * (MAX_PATH + 1)];
    unsigned pos = 0;
    for (unsigned i = 0; i < c->path_count; ++i) {
        const unsigned n = (unsigned)lstrlenA(c->relative_paths[i]);
        if (n > MAX_PATH || pos + n + 1u > sizeof(joined)) return false;
        memcpy(joined + pos, c->relative_paths[i], n);
        pos += n;
        joined[pos++] = '\0';
    }
    return HashBytes(joined, pos, out);
}

bool DirectoryEmpty(const char* path, const wchar_t* permitted_leaf = nullptr) {
    char pattern[MAX_PATH * 2];
    if (!Join(pattern, sizeof(pattern), path, "*")) return false;
    wchar_t wide[MAX_PATH * 2];
    if (!WidePath(pattern, wide)) return false;
    WIN32_FIND_DATAW data;
    HANDLE h = FindFirstFileW(wide, &data);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
    bool empty = true;
    do {
        if (lstrcmpW(data.cFileName, L".") && lstrcmpW(data.cFileName, L"..") &&
            (!permitted_leaf || CompareStringOrdinal(data.cFileName, -1, permitted_leaf, -1, TRUE) != CSTR_EQUAL)) {
            empty = false; break;
        }
    } while (FindNextFileW(h, &data));
    if (empty && GetLastError() != ERROR_NO_MORE_FILES) empty = false;
    FindClose(h);
    return empty;
}

bool ReleaseHeldPath(Context* c, const char* path) {
    bool is_root = false;
    if (!ComparePaths(path, c->root_utf8, &is_root) || is_root) return false;
    const size_t root_len = strlen(c->root_utf8);
    const size_t path_len = strlen(path);
    if (path_len <= root_len + 1u) return false;
    HANDLE h = OpenPath(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT);
    if (h == INVALID_HANDLE_VALUE) return MissingError(GetLastError());
    BY_HANDLE_FILE_INFORMATION info = {};
    const bool valid = GetFileInformationByHandle(h, &info) &&
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
        !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && FinalPathIs(h, path);
    CloseHandle(h);
    if (!valid) return false;
    bool matching[256] = {};
    for (unsigned i = 0; i < c->directory_count; ++i) {
        BY_HANDLE_FILE_INFORMATION held;
        if (!GetFileInformationByHandle(c->directories[i], &held)) return false;
        matching[i] = SameDirectoryIdentity(info, held);
    }
    for (unsigned rev = c->directory_count; rev > 0u; --rev) {
        const unsigned i = rev - 1u;
        if (matching[i]) {
            CloseHandle(c->directories[i]);
            --c->directory_count;
            if (i != c->directory_count) {
                c->directories[i] = c->directories[c->directory_count];
                lstrcpynA(c->directory_paths[i], c->directory_paths[c->directory_count],
                          sizeof(c->directory_paths[i]));
            }
        }
    }
    return true;
}

bool DeleteEmptyDirectory(const char* path) {
    BY_HANDLE_FILE_INFORMATION info;
    HANDLE h = OpenDirectoryObject(path, true, &info);
    if (h == INVALID_HANDLE_VALUE) return MissingError(GetLastError());
    FILE_DISPOSITION_INFO disposition;
    disposition.DeleteFile = TRUE;
    const bool ok = DirectoryEmpty(path) && DirectoryNoNamedStreams(path) &&
        SetFileInformationByHandle(h, FileDispositionInfo, &disposition, sizeof(disposition));
    CloseHandle(h);
    return ok && PathAttributes(path) == INVALID_FILE_ATTRIBUTES && MissingError(GetLastError());
}

bool StartsWithOrdinalInsensitive(const wchar_t* text, const wchar_t* prefix) {
    const size_t n = wcslen(prefix);
    return wcslen(text) >= n &&
        CompareStringOrdinal(text, static_cast<int>(n), prefix, static_cast<int>(n), TRUE) == CSTR_EQUAL;
}

bool KnownTxEntry(const wchar_t* name, bool is_dir, bool include_controls) {
    if (is_dir) return StartsWithOrdinalInsensitive(name, L"directory_");
    if (StartsWithOrdinalInsensitive(name, L"undo_") ||
        StartsWithOrdinalInsensitive(name, L"new_") ||
        StartsWithOrdinalInsensitive(name, L"done_") ||
        StartsWithOrdinalInsensitive(name, L"commit_") ||
        StartsWithOrdinalInsensitive(name, L"journal_")) return true;
    return include_controls &&
        (CompareStringOrdinal(name, -1, L"journal", -1, TRUE) == CSTR_EQUAL ||
         CompareStringOrdinal(name, -1, L"committed", -1, TRUE) == CSTR_EQUAL);
}

bool DeleteTxFile(const char* path) {
    HANDLE h = OpenPlain(path, true, true);
    if (h == INVALID_HANDLE_VALUE) return MissingError(GetLastError());
    FILE_DISPOSITION_INFO disposition;
    disposition.DeleteFile = TRUE;
    const bool ok = SetFileInformationByHandle(h, FileDispositionInfo, &disposition, sizeof(disposition));
    CloseHandle(h);
    return ok && PathAttributes(path) == INVALID_FILE_ATTRIBUTES && MissingError(GetLastError());
}

bool HasValidOwnerOrEmpty(Context* c) {
    char owner[MAX_PATH * 2];
    if (!StatePath(c, "owner", owner)) return false;
    const DWORD owner_attr = PathAttributes(owner);
    if (owner_attr == INVALID_FILE_ATTRIBUTES) {
        return MissingError(GetLastError()) && DirectoryEmpty(c->state_utf8);
    }
    char content[sizeof(kStateOwner) - 1u];
    return ReadExact(owner, content, sizeof(content)) && memcmp(content, kStateOwner, sizeof(content)) == 0;
}

bool StateReady(Context* c, bool create) {
    char mod_dir[MAX_PATH * 2];
    if (!ModDirPath(c, mod_dir)) return false;
    DWORD mod_attr = PathAttributes(mod_dir);
    if (mod_attr == INVALID_FILE_ATTRIBUTES) {
        if (!MissingError(GetLastError())) return false;
        if (!create) return true;
        if (!CreateDirectoryPath(mod_dir)) return false;
        mod_attr = PathAttributes(mod_dir);
    }
    if (mod_attr == INVALID_FILE_ATTRIBUTES || !(mod_attr & FILE_ATTRIBUTE_DIRECTORY) ||
        (mod_attr & FILE_ATTRIBUTE_REPARSE_POINT) || !HoldDirectory(c, mod_dir)) return false;

    DWORD attr = PathAttributes(c->state_utf8);
    if (attr == INVALID_FILE_ATTRIBUTES) {
        if (!MissingError(GetLastError())) return false;
        if (!create) return true;
        if (!CreateDirectoryPath(c->state_utf8)) return false;
        wchar_t wide_state[MAX_PATH * 2];
        if (WidePath(c->state_utf8, wide_state)) {
            SetFileAttributesW(wide_state, FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN);
        }
        attr = PathAttributes(c->state_utf8);
    }
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY) ||
        (attr & FILE_ATTRIBUTE_REPARSE_POINT) || !HoldDirectory(c, c->state_utf8)) return false;
    char owner[MAX_PATH * 2];
    if (!StatePath(c, "owner", owner)) return false;
    DWORD owner_attr = PathAttributes(owner);
    if (owner_attr == INVALID_FILE_ATTRIBUTES) {
        if (!MissingError(GetLastError()) || !DirectoryEmpty(c->state_utf8)) return false;
        if (!create) return true;
        if (!WriteFresh(owner, kStateOwner, sizeof(kStateOwner) - 1u)) return false;
    }
    char content[sizeof(kStateOwner) - 1u];
    return ReadExact(owner, content, sizeof(content)) && memcmp(content, kStateOwner, sizeof(content)) == 0;
}

bool ValidJournal(Context* c, Journal* j) {
    const bool current = c->compiled_recovery &&
        !memcmp(j->magic, kJournalMagic, sizeof(j->magic)) &&
        j->format == kCurrentFormat && j->path_count == lss_package_install::kPathCount;
    if (!current ||
        j->path_count != c->path_count || !j->action_count ||
        j->action_count > kMaxFiles + 1u || j->directory_count > kMaxDirectories ||
        !IsTag(j->tag) || !IsHash(j->allowlist_hash) ||
        !IsHash(j->checksum)) return false;
    char expected[kHashChars];
    if (!HashBytes(j, (unsigned)offsetof(Journal, checksum), expected) ||
        lstrcmpA(expected, j->checksum) || !AllowlistsHash(c, expected) ||
        lstrcmpA(expected, j->allowlist_hash)) return false;
    bool used[kMaxFiles + 1] = {};
    for (unsigned i = 0; i < j->action_count; ++i) {
        const Action& a = j->actions[i];
        if (!lss_package_install::PayloadIndex(a.index) ||
            (a.kind != kReplace && a.kind != kRemove) || a.before_store != kUndo)
            return false;
        if (a.index >= c->path_count || used[a.index] ||
            a.before_exists > 1u ||
            (a.before_exists ? !IsHash(a.before_hash) : a.before_hash[0] != 0) ||
            (a.kind == kRemove ? a.after_hash[0] != 0 : !IsHash(a.after_hash)))
            return false;
        used[a.index] = true;
    }
    if (j->deferred_index != -1) return false;
    for (unsigned i = 0; i < j->directory_count; ++i) {
        const unsigned index = j->directories[i].path_index;
        if (!lss_package_install::PayloadIndex(index)) return false;
        char path[MAX_PATH * 2];
        if (!DirectoryTarget(c, *j, j->directories[i], path)) return false;
        for (unsigned k = 0; k < i; ++k) {
            char other[MAX_PATH * 2];
            bool equal = false;
            if (!DirectoryTarget(c, *j, j->directories[k], other) ||
                !ComparePaths(path, other, &equal) || equal) return false;
        }
    }
    return true;
}

// Settings are managed separately from package actions.
bool HasReservedSettingsAction(const Journal& journal) {
    if (journal.format != kCurrentFormat) return false;
    for (unsigned i = 0; i < journal.action_count; ++i)
        if (journal.actions[i].index == lss_package_install::kConfigIndex) return true;
    return false;
}

// Only the candidate's fixed header selects among compiled tables. Full
// checksum, actions and directories are validated by ValidJournal afterwards.
// Neither this header nor any other journal field supplies a filesystem path.
bool SelectCompiledJournal(Context* c, const Journal& journal) {
    if (memcmp(journal.magic, kJournalMagic, sizeof(journal.magic)) ||
        journal.format != kCurrentFormat || journal.path_count != lss_package_install::kPathCount ||
        !IsHash(journal.allowlist_hash)) return false;
    const char* expected = lss_package_install::kPathsSha256;
    if (lstrcmpA(journal.allowlist_hash, expected)) return false;
    c->relative_paths = c->compiled_paths;
    c->path_count = journal.path_count;
    char actual[kHashChars];
    return AllowlistsHash(c, actual) && !lstrcmpA(actual, expected);
}

bool BeforePath(Context* c, const Journal& j, const Action& a, char out[MAX_PATH * 2]) {
    return SlotPath(c, "undo", j.tag, a.index, out);
}

bool AfterPath(Context* c, const Journal& j, const Action& a, char out[MAX_PATH * 2]) {
    return SlotPath(c, "new", j.tag, a.index, out);
}

bool Same(const char* a, const char* b) { return lstrcmpA(a, b) == 0; }

bool StateInspect(Context* c, const char* path, bool* exists, char hash[kHashChars],
                  bool allow_zone_identifier = false) {
    return Parents(c, path) && InspectPath(path, exists, hash, 0, allow_zone_identifier);
}

bool Marker(const Journal& j, char out[96]) {
    if (!IsTag(j.tag) || !IsHash(j.checksum)) return false;
    memcpy(out, j.tag, 32u);
    memcpy(out + 32u, j.checksum, 64u);
    return true;
}

bool LoadJournal(Context* c, JournalState* state, bool* present, char* why, unsigned cap) {
    ZeroMemory(state, sizeof(*state));
    *present = false;
    if (!StateReady(c, false)) { Why(why, cap, "INSTALL_STATE_UNSAFE"); return false; }
    // Unknown coordinated state is never consumed, including a lone marker.
    const char* const final_names[] = { "final_journal", "final_committed", "final_completed" };
    for (unsigned i = 0; i < sizeof(final_names) / sizeof(final_names[0]); ++i) {
        char path[MAX_PATH * 2], hash[kHashChars];
        bool exists = false;
        if (!StatePath(c, final_names[i], path) || !StateInspect(c, path, &exists, hash)) {
            Why(why, cap, "RECOVERY_FINAL_CONTROL_UNSAFE"); return false;
        }
        if (exists) { Why(why, cap, "RECOVERY_FINAL_COORDINATION_REQUIRED"); return false; }
    }
    char journal_path[MAX_PATH * 2], commit_path[MAX_PATH * 2];
    if (!StatePath(c, "journal", journal_path) || !StatePath(c, "committed", commit_path)) {
        Why(why, cap, "INSTALL_PATH_TOO_LONG"); return false;
    }
    bool have_journal = false, have_commit = false;
    char ignored[kHashChars];
    if (!StateInspect(c, journal_path, &have_journal, ignored) ||
        !StateInspect(c, commit_path, &have_commit, ignored)) {
        Why(why, cap, "RECOVERY_CONTROL_UNSAFE"); return false;
    }
    if (!have_journal && !have_commit) {
        if (c->compiled_recovery)
            c->path_count = lss_package_install::kPathCount;
        return true;
    }
    char marker[96];
    if (have_commit && !ReadExact(commit_path, marker, sizeof(marker))) {
        Why(why, cap, "RECOVERY_COMMIT_MARKER_INVALID"); return false;
    }
    if (!have_journal) {
        char tag[kTagChars];
        memcpy(tag, marker, 32u); tag[32] = 0;
        if (!IsTag(tag) || !TaggedPath(c, "done", tag, "", journal_path)) {
            Why(why, cap, "RECOVERY_COMMIT_MARKER_INVALID"); return false;
        }
        state->archived = true;
    }
    if (!ReadExact(journal_path, &state->journal, sizeof(state->journal)) ||
        (c->compiled_recovery && !SelectCompiledJournal(c, state->journal))) {
        Why(why, cap, "RECOVERY_JOURNAL_INVALID"); return false;
    }
    if (!ValidJournal(c, &state->journal)) {
        Why(why, cap, "RECOVERY_JOURNAL_INVALID"); return false;
    }
    if (have_commit) {
        char expected[96];
        if (!Marker(state->journal, expected) || memcmp(expected, marker, sizeof(marker))) {
            Why(why, cap, "RECOVERY_COMMIT_MARKER_MISMATCH"); return false;
        }
    }
    lstrcpynA(state->journal_path, journal_path, sizeof(state->journal_path));
    state->committed = have_commit;
    *present = true;
    return true;
}

struct Observed {
    bool target;
    bool before;
    bool after_source;
    char target_hash[kHashChars];
};

bool Observe(Context* c, const JournalState& state, const Action& a, Observed* o,
             char* why, unsigned cap) {
    const Journal& j = state.journal;
    char target[MAX_PATH * 2], before[MAX_PATH * 2], after[MAX_PATH * 2];
    char before_hash[kHashChars], after_hash[kHashChars];
    if (!Path(c, a.index, target) || !BeforePath(c, j, a, before) || !AfterPath(c, j, a, after) ||
        !StateInspect(c, target, &o->target, o->target_hash, true) ||
        !StateInspect(c, before, &o->before, before_hash, true) ||
        !StateInspect(c, after, &o->after_source, after_hash)) {
        Why(why, cap, "RECOVERY_PATH_UNSAFE"); return false;
    }
    if (o->before && (!a.before_exists || !Same(before_hash, a.before_hash))) {
        Why(why, cap, "RECOVERY_PREIMAGE_CONFLICT"); return false;
    }
    if (o->after_source &&
        (a.kind == kRemove || !Same(after_hash, a.after_hash))) {
        Why(why, cap, "RECOVERY_PREPARED_CONFLICT"); return false;
    }
    const bool is_before = o->target && a.before_exists && Same(o->target_hash, a.before_hash);
    const bool is_after = o->target && a.kind != kRemove && Same(o->target_hash, a.after_hash);
    if (o->target && !is_before && !is_after) {
        Why(why, cap, "RECOVERY_TARGET_DRIFT"); return false;
    }
    if (state.committed) {
        if ((a.kind == kRemove && o->target) || (a.kind != kRemove && !is_after)) {
            Why(why, cap, "RECOVERY_COMMITTED_STATE_CONFLICT"); return false;
        }
        return true;
    }
    if (a.before_exists) {
        if (!((is_before && !o->before) || (!o->target && o->before) || (is_after && o->before))) {
            Why(why, cap, "RECOVERY_BEFORE_STATE_CONFLICT"); return false;
        }
    } else if (o->before || (o->target && !is_after)) {
        Why(why, cap, "RECOVERY_NEW_STATE_CONFLICT"); return false;
    }
    return true;
}

bool DeleteIfPresent(Context* c, const char* path, const char* expected,
                     bool allow_zone_identifier = false) {
    bool exists = false;
    char hash[kHashChars];
    if (!StateInspect(c, path, &exists, hash, allow_zone_identifier)) return false;
    return !exists || (Same(hash, expected) && DeleteChecked(path, expected, allow_zone_identifier));
}

bool ObserveDirectories(Context* c, const JournalState& state, char* why, unsigned cap) {
    const Journal& j = state.journal;
    for (unsigned i = 0; i < j.directory_count; ++i) {
        char target[MAX_PATH * 2], staged[MAX_PATH * 2];
        if (!DirectoryTarget(c, j, j.directories[i], target) ||
            !DirectorySlotPath(c, j.tag, i, staged) || !Parents(c, target)) {
            Why(why, cap, "RECOVERY_DIRECTORY_PATH_UNSAFE"); return false;
        }
        const DWORD target_attr = PathAttributes(target);
        const DWORD target_error = target_attr == INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_SUCCESS;
        const DWORD staged_attr = PathAttributes(staged);
        const DWORD staged_error = staged_attr == INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_SUCCESS;
        const bool target_exists = target_attr != INVALID_FILE_ATTRIBUTES;
        const bool staged_exists = staged_attr != INVALID_FILE_ATTRIBUTES;
        if ((!target_exists && !MissingError(target_error)) ||
            (!staged_exists && !MissingError(staged_error)) || (target_exists && staged_exists) ||
            (state.committed && (!target_exists || staged_exists))) {
            Why(why, cap, "RECOVERY_DIRECTORY_STATE_CONFLICT"); return false;
        }
        if (target_exists || staged_exists) {
            const char* path = target_exists ? target : staged;
            BY_HANDLE_FILE_INFORMATION info;
            HANDLE h = OpenDirectoryObject(path, false, &info);
            const bool good = h != INVALID_HANDLE_VALUE && SameDirectory(j.directories[i], info);
            if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
            if (!good) { Why(why, cap, "RECOVERY_DIRECTORY_IDENTITY_CONFLICT"); return false; }
        }
    }
    return true;
}

bool RollbackDirectories(Context* c, const Journal& j, char* why, unsigned cap) {
    for (unsigned rev = j.directory_count; rev > 0u; --rev) {
        const unsigned i = rev - 1u;
        char target[MAX_PATH * 2], staged[MAX_PATH * 2];
        if (!DirectoryTarget(c, j, j.directories[i], target) || !DirectorySlotPath(c, j.tag, i, staged)) {
            Why(why, cap, "RECOVERY_DIRECTORY_PATH_UNSAFE"); return false;
        }
        const DWORD target_attr = PathAttributes(target);
        const DWORD target_error = target_attr == INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_SUCCESS;
        const DWORD staged_attr = PathAttributes(staged);
        const DWORD staged_error = staged_attr == INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_SUCCESS;
        if ((target_attr == INVALID_FILE_ATTRIBUTES && !MissingError(target_error)) ||
            (staged_attr == INVALID_FILE_ATTRIBUTES && !MissingError(staged_error))) {
            Why(why, cap, "RECOVERY_DIRECTORY_INACCESSIBLE"); return false;
        }
        const char* path = target_attr != INVALID_FILE_ATTRIBUTES ? target :
                           (staged_attr != INVALID_FILE_ATTRIBUTES ? staged : 0);
        if (path && !DeleteCreatedDirectory(c, path, j.directories[i])) {
            Why(why, cap, "RECOVERY_DIRECTORY_NOT_EMPTY_OR_LOCKED"); return false;
        }
    }
    return true;
}

bool CleanupCommitted(Context* c, JournalState* state, char* why, unsigned cap) {
    const Journal& j = state->journal;
    for (unsigned i = 0; i < j.action_count; ++i) {
        const Action& a = j.actions[i];
        char p[MAX_PATH * 2];
        if (a.before_exists && a.before_store == kUndo) {
            if (!BeforePath(c, j, a, p) || !DeleteIfPresent(c, p, a.before_hash, true)) {
                Why(why, cap, "RECOVERY_CLEANUP_PREIMAGE_BLOCKED"); return false;
            }
        }
        if (a.kind == kReplace &&
            (!AfterPath(c, j, a, p) || !DeleteIfPresent(c, p, a.after_hash))) {
            Why(why, cap, "RECOVERY_CLEANUP_STAGE_BLOCKED"); return false;
        }
    }
    char journal_hash[kHashChars], archive[MAX_PATH * 2], marker_path[MAX_PATH * 2];
    if (!HashBytes(&j, sizeof(j), journal_hash) ||
        !TaggedPath(c, "done", j.tag, "", archive) || !StatePath(c, "committed", marker_path)) {
        Why(why, cap, "RECOVERY_CLEANUP_CONTROL_BLOCKED"); return false;
    }
    if (!state->archived && !MoveChecked(state->journal_path, archive, journal_hash)) {
        Why(why, cap, "RECOVERY_ARCHIVE_BLOCKED"); return false;
    }
    char marker[96], marker_hash[kHashChars];
    if (!Marker(j, marker) || !HashBytes(marker, sizeof(marker), marker_hash) ||
        !DeleteChecked(marker_path, marker_hash)) {
        Why(why, cap, "RECOVERY_COMMIT_CLEANUP_BLOCKED"); return false;
    }
    // If this last deletion is interrupted, the inert archived journal remains
    // as evidence; it is never mistaken for an active transaction.
    if (!DeleteIfPresent(c, archive, journal_hash)) {
        Why(why, cap, "RECOVERY_ARCHIVE_CLEANUP_BLOCKED"); return false;
    }
    return true;
}

bool CleanStateDebris(Context* c, bool include_controls) {
    const DWORD state_attr = PathAttributes(c->state_utf8);
    if (state_attr == INVALID_FILE_ATTRIBUTES) return MissingError(GetLastError());
    if (!(state_attr & FILE_ATTRIBUTE_DIRECTORY) || (state_attr & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    if (!HasValidOwnerOrEmpty(c)) return false;

    char pattern[MAX_PATH * 2];
    if (!Join(pattern, sizeof(pattern), c->state_utf8, "*")) return false;
    wchar_t wide[MAX_PATH * 2];
    if (!WidePath(pattern, wide)) return false;
    WIN32_FIND_DATAW data;
    HANDLE h = FindFirstFileW(wide, &data);
    if (h == INVALID_HANDLE_VALUE) return MissingError(GetLastError());
    bool ok = true;
    do {
        if (!lstrcmpW(data.cFileName, L".") || !lstrcmpW(data.cFileName, L"..") ||
            CompareStringOrdinal(data.cFileName, -1, L"owner", -1, TRUE) == CSTR_EQUAL) {
            continue;
        }
        const bool is_dir = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if ((data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            !KnownTxEntry(data.cFileName, is_dir, include_controls)) {
            continue;
        }
        char leaf_utf8[MAX_PATH * 2], child[MAX_PATH * 2];
        if (!StrictWideToUtf8(data.cFileName, leaf_utf8, sizeof(leaf_utf8)) ||
            !StatePath(c, leaf_utf8, child)) {
            ok = false; break;
        }
        if (is_dir) {
            if (!DeleteEmptyDirectory(child)) ok = false;
        } else {
            if (!DeleteTxFile(child)) ok = false;
        }
    } while (FindNextFileW(h, &data));
    if (GetLastError() != ERROR_NO_MORE_FILES) ok = false;
    FindClose(h);
    return ok;
}

void RemoveEmptyOwnedModDirs(Context* c) {
    static const char* const kOwnedDirs[] = {
#if defined(LSS_LAUNCHER_FINAL_STAND)
        "LSSFS\\Archives",
        "LSSFS\\fsmods",
        "LSSFS"
#else
        "LSS\\Archives",
        "LSS"
#endif
    };
    for (unsigned i = 0; i < ARRAYSIZE(kOwnedDirs); ++i) {
        char dir[MAX_PATH * 2];
        if (!Join(dir, sizeof(dir), c->root_utf8, kOwnedDirs[i])) continue;
        const DWORD attr = PathAttributes(dir);
        if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY) ||
            (attr & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        if (DirectoryEmpty(dir) && ReleaseHeldPath(c, dir)) {
            DeleteEmptyDirectory(dir);
        }
    }
}

bool CleanupIdleState(Context* c, bool remove_empty_mod_dirs) {
    const DWORD state_attr = PathAttributes(c->state_utf8);
    if (state_attr != INVALID_FILE_ATTRIBUTES) {
        if (!(state_attr & FILE_ATTRIBUTE_DIRECTORY) || (state_attr & FILE_ATTRIBUTE_REPARSE_POINT))
            return false;
        if (!HasValidOwnerOrEmpty(c)) return false;
        char journal_path[MAX_PATH * 2], commit_path[MAX_PATH * 2], ignored[kHashChars];
        bool have_journal = false, have_commit = false;
        if (!StatePath(c, "journal", journal_path) || !StatePath(c, "committed", commit_path) ||
            !InspectPath(journal_path, &have_journal, ignored, 0) ||
            !InspectPath(commit_path, &have_commit, ignored, 0))
            return false;
        if (!have_journal && !have_commit) {
            CleanStateDebris(c, false);
            if (DirectoryEmpty(c->state_utf8, L"owner")) {
                char owner[MAX_PATH * 2], owner_hash[kHashChars];
                if (!StatePath(c, "owner", owner) ||
                    !HashBytes(kStateOwner, sizeof(kStateOwner) - 1u, owner_hash) ||
                    !DeleteIfPresent(c, owner, owner_hash))
                    return false;
                if (DirectoryEmpty(c->state_utf8)) {
                    if (!ReleaseHeldPath(c, c->state_utf8) || !DeleteEmptyDirectory(c->state_utf8))
                        return false;
                }
            }
        }
    } else if (!MissingError(GetLastError())) {
        return false;
    }
    if (remove_empty_mod_dirs) RemoveEmptyOwnedModDirs(c);
    return true;
}

} // namespace

bool ClearIdleStateMarker(Context* c, char* why, unsigned cap) {
    if (!CheckInspectionReady(c, why, cap) || !c->compiled_consumer_manifest) return false;
    if (!StateReady(c, false)) {
        Why(why, cap, "INSTALL_STATE_UNSAFE"); return false;
    }
    if (!CleanupIdleState(c, true)) {
        Why(why, cap, "INSTALL_STATE_MARKER_CLEANUP_BLOCKED"); return false;
    }
    return true;
}

static bool Recover(Context* c, bool dry_run, char* why, unsigned cap) {
    JournalState state;
    bool present = false;
    if (why && cap) why[0] = 0;
    if (!CheckCompiledOwner(c, why, cap)) return false;
    if (c->compiled_recovery) c->compiled_recovered = false;
    if (!LoadJournal(c, &state, &present, why, cap)) return false;
    if (!present) return true;
    if (dry_run) { Why(why, cap, "RECOVERY_REQUIRED_DRY_RUN"); return false; }
    if (c->compiled_recovery && HasReservedSettingsAction(state.journal)) {
        Why(why, cap, "RECOVERY_RESERVED_SETTINGS_OWNER"); return false;
    }
    Observed observed[kMaxFiles + 1];
    ZeroMemory(observed, sizeof(observed));
    // Validate every affected name and every preimage before the first write.
    for (unsigned i = 0; i < state.journal.action_count; ++i)
        if (!Observe(c, state, state.journal.actions[i], &observed[i], why, cap)) return false;
    if (!ObserveDirectories(c, state, why, cap)) return false;
    char prep[MAX_PATH * 2], commit[MAX_PATH * 2];
    if (!TaggedPath(c, "commit", state.journal.tag, ".pending", prep) ||
        !StatePath(c, "committed", commit)) {
        Why(why, cap, "RECOVERY_PATH_TOO_LONG"); return false;
    }
    char marker[96], marker_hash[kHashChars], prep_hash[kHashChars];
    bool prep_exists = false;
    if (!Marker(state.journal, marker) || !HashBytes(marker, sizeof(marker), marker_hash) ||
        !StateInspect(c, prep, &prep_exists, prep_hash) ||
        (!state.committed && prep_exists && !Same(prep_hash, marker_hash)) ||
        (state.committed && prep_exists)) {
        Why(why, cap, "RECOVERY_COMMIT_PREPARATION_CONFLICT"); return false;
    }
    if (state.committed) return CleanupCommitted(c, &state, why, cap);
    for (unsigned rev = state.journal.action_count; rev > 0u; --rev) {
        const unsigned i = rev - 1u;
        const Action& a = state.journal.actions[i];
        const Observed& o = observed[i];
        const bool is_after = o.target && a.kind != kRemove && Same(o.target_hash, a.after_hash);
        char target[MAX_PATH * 2], before[MAX_PATH * 2], after[MAX_PATH * 2];
        if (!Path(c, a.index, target) || !BeforePath(c, state.journal, a, before) ||
            !AfterPath(c, state.journal, a, after)) {
            Why(why, cap, "RECOVERY_PATH_TOO_LONG"); return false;
        }
        if (is_after) {
            if (!DeleteChecked(target, a.after_hash, true)) {
                Why(why, cap, "RECOVERY_AFTER_ROLLBACK_BLOCKED"); return false;
            }
        }
        if (o.before && !MoveChecked(before, target, a.before_hash, true)) {
            Why(why, cap, "RECOVERY_PREIMAGE_RESTORE_BLOCKED"); return false;
        }
        if (a.kind == kReplace && !DeleteIfPresent(c, after, a.after_hash)) {
            Why(why, cap, "RECOVERY_STAGE_CLEANUP_BLOCKED"); return false;
        }
    }
    if (!RollbackDirectories(c, state.journal, why, cap)) return false;
    char journal_hash[kHashChars];
    if (!DeleteIfPresent(c, prep, marker_hash) || !HashBytes(&state.journal, sizeof(state.journal), journal_hash) ||
        !DeleteChecked(state.journal_path, journal_hash)) {
        Why(why, cap, "RECOVERY_CONTROL_CLEANUP_BLOCKED"); return false;
    }
    return true;
}

bool RecoverCompiled(Context* c, bool dry_run, char* why, unsigned cap) {
    if (!c || !c->compiled_recovery) {
        Why(why, cap, "INSTALL_COMPILED_CONTEXT_REQUIRED"); return false;
    }
    if (!CheckCompiledOwner(c, why, cap)) return false;
    c->compiled_recovered = false;
    c->compiled_consumer_manifest = false;
    if (!Recover(c, dry_run, why, cap)) return false;
    if (!dry_run && !CleanupIdleState(c, true)) {
        Why(why, cap, "INSTALL_STATE_MARKER_CLEANUP_BLOCKED"); return false;
    }
    c->path_count = lss_package_install::kPathCount;
    c->compiled_recovered = true;
    return true;
}

bool ResetAbortedTransaction(Context* c, char* why, unsigned cap) {
    if (!c || !c->compiled_recovery) {
        Why(why, cap, "INSTALL_COMPILED_CONTEXT_REQUIRED"); return false;
    }
    if (!CheckCompiledOwner(c, why, cap)) return false;
    c->compiled_recovered = false;
    c->compiled_consumer_manifest = false;
    if (!StateReady(c, false)) {
        Why(why, cap, "INSTALL_STATE_UNSAFE"); return false;
    }
    if (!CleanStateDebris(c, true) || !CleanupIdleState(c, true)) {
        Why(why, cap, "RECOVERY_CONTROL_CLEANUP_BLOCKED"); return false;
    }
    JournalState check;
    bool present = false;
    if (!LoadJournal(c, &check, &present, why, cap) || present) {
        if (present) Why(why, cap, "RECOVERY_CONTROL_CLEANUP_BLOCKED");
        return false;
    }
    c->path_count = lss_package_install::kPathCount;
    c->compiled_recovered = true;
    return true;
}

bool CleanupLegacyStateDirectory(Context* c) {
    if (!CheckCompiledOwner(c, nullptr, 0)) return false;
    char legacy_dir[MAX_PATH * 2];
    if (!Join(legacy_dir, sizeof(legacy_dir), c->root_utf8, kLegacyStateLeaf)) return false;
    const DWORD attr = PathAttributes(legacy_dir);
    if (attr == INVALID_FILE_ATTRIBUTES) return MissingError(GetLastError());
    if (!(attr & FILE_ATTRIBUTE_DIRECTORY) || (attr & FILE_ATTRIBUTE_REPARSE_POINT)) return true;

    char journal_path[MAX_PATH * 2], commit_path[MAX_PATH * 2], owner_path[MAX_PATH * 2], receipt_path[MAX_PATH * 2];
    if (!Join(journal_path, sizeof(journal_path), legacy_dir, "journal") ||
        !Join(commit_path, sizeof(commit_path), legacy_dir, "committed") ||
        !Join(owner_path, sizeof(owner_path), legacy_dir, "owner") ||
        !Join(receipt_path, sizeof(receipt_path), legacy_dir, "receipt"))
        return false;

    bool have_journal = false, have_commit = false;
    char ignored[kHashChars];
    if (!InspectPath(journal_path, &have_journal, ignored, 0) ||
        !InspectPath(commit_path, &have_commit, ignored, 0) ||
        have_journal || have_commit)
        return true;

    bool owner_verified = false;
    const DWORD owner_attr = PathAttributes(owner_path);
    if (owner_attr != INVALID_FILE_ATTRIBUTES) {
        if (owner_attr & kBadAttributes) return true;
        char content[sizeof(kStateOwner) - 1u];
        if (!ReadExact(owner_path, content, sizeof(content)) ||
            memcmp(content, kStateOwner, sizeof(content)) != 0)
            return true;
        owner_verified = true;
    } else if (!MissingError(GetLastError())) {
        return false;
    }

    const DWORD receipt_attr = PathAttributes(receipt_path);
    if (receipt_attr != INVALID_FILE_ATTRIBUTES) {
        if (receipt_attr & kBadAttributes) return true;
        HANDLE rh = OpenPlain(receipt_path, true, true);
        if (rh == INVALID_HANDLE_VALUE) return true;
        LARGE_INTEGER len = {};
        char receipt_hash[kHashChars] = {};
        bool can_remove_receipt = owner_verified;
        if (!GetFileSizeEx(rh, &len) || len.QuadPart < 0 || len.QuadPart > 4096) {
            CloseHandle(rh);
            return true;
        }
        const unsigned size = static_cast<unsigned>(len.QuadPart);
        unsigned char buf[4096] = {};
        DWORD got = 0;
        if (size && (!ReadFile(rh, buf, size, &got, 0) || got != size)) {
            CloseHandle(rh);
            return true;
        }
        if (!can_remove_receipt && size >= sizeof(kLegacyReceiptMagic) &&
            !memcmp(buf, kLegacyReceiptMagic, sizeof(kLegacyReceiptMagic)))
            can_remove_receipt = true;
        const bool hashed = HashBytes(buf, size, receipt_hash) != 0;
        CloseHandle(rh);
        if (!can_remove_receipt || !hashed) return true;
        DeleteChecked(receipt_path, receipt_hash, true);
    } else if (!MissingError(GetLastError())) {
        return false;
    }

    if (owner_verified) {
        char owner_hash[kHashChars];
        if (HashBytes(kStateOwner, sizeof(kStateOwner) - 1u, owner_hash))
            DeleteChecked(owner_path, owner_hash, true);
    }
    if (DirectoryEmpty(legacy_dir)) DeleteEmptyDirectory(legacy_dir);
    return true;
}

bool SelectConsumerManifest(Context* c, char* why, unsigned cap) {
    if (!c || !c->compiled_recovery) {
        Why(why, cap, "INSTALL_COMPILED_CONTEXT_REQUIRED"); return false;
    }
    if (!CheckCompiledOwner(c, why, cap)) return false;
    if (!c->compiled_recovered) {
        Why(why, cap, "INSTALL_RECOVERY_NOT_CHECKED"); return false;
    }
    char hash[kHashChars];
    if (!lss_package_install::HashInstallPaths(HashBytes, hash) ||
        lstrcmpA(hash, lss_package_install::kPathsSha256)) {
        Why(why, cap, "INSTALL_CONSUMER_MANIFEST_INVALID"); return false;
    }
    for (unsigned i = 0; i < lss_package_install::kPathCount; ++i)
        c->compiled_paths[i] = lss_package_install::InstallPath(i);
    c->relative_paths = c->compiled_paths;
    c->path_count = lss_package_install::kPathCount;
    c->compiled_consumer_manifest = true;
    if (why && cap) why[0] = 0;
    return true;
}

namespace {

#ifdef LSS_INSTALL_TESTING
FaultHook g_fault_hook = 0;
void Fault(const char* name, unsigned i) { if (g_fault_hook) g_fault_hook(name, i); }
#else
void Fault(const char*, unsigned) {}
#endif

bool CollectMissingDirectories(Context* c, Journal* j, char* why, unsigned cap) {
    char mod_dir[MAX_PATH * 2];
    if (!ModDirPath(c, mod_dir)) return false;
    for (unsigned i = 0; i < j->action_count; ++i) {
        char full[MAX_PATH * 2];
        if (!Path(c, j->actions[i].index, full)) return false;
        for (unsigned at = (unsigned)lstrlenA(c->root_utf8) + 1u; full[at]; ++at) {
            if (full[at] != '\\') continue;
            const char saved = full[at]; full[at] = 0;
            const DWORD attr = PathAttributes(full);
            const DWORD error = attr == INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_SUCCESS;
            if (attr == INVALID_FILE_ATTRIBUTES && !MissingError(error)) {
                Why(why, cap, "INSTALL_DIRECTORY_INACCESSIBLE"); return false;
            }
            bool is_state = false, is_mod_dir = false;
            if (!ComparePaths(full, c->state_utf8, &is_state) ||
                !ComparePaths(full, mod_dir, &is_mod_dir)) {
                Why(why, cap, "INSTALL_DIRECTORY_COMPARISON_UNAVAILABLE"); return false;
            }
            if (attr == INVALID_FILE_ATTRIBUTES && !is_state && !is_mod_dir) {
                bool seen = false;
                for (unsigned n = 0; n < j->directory_count; ++n) {
                    char prior[MAX_PATH * 2];
                    if (!DirectoryTarget(c, *j, j->directories[n], prior)) return false;
                    bool equal = false;
                    if (!ComparePaths(prior, full, &equal)) return false;
                    if (equal) { seen = true; break; }
                }
                if (!seen) {
                    if (j->directory_count >= kMaxDirectories) {
                        Why(why, cap, "INSTALL_DIRECTORY_PLAN_TOO_LARGE"); return false;
                    }
                    CreatedDirectory& d = j->directories[j->directory_count++];
                    d.path_index = j->actions[i].index;
                    d.prefix_length = at - ((unsigned)lstrlenA(c->root_utf8) + 1u);
                }
            } else if (attr != INVALID_FILE_ATTRIBUTES &&
                       (!(attr & FILE_ATTRIBUTE_DIRECTORY) || (attr & FILE_ATTRIBUTE_REPARSE_POINT))) {
                Why(why, cap, "INSTALL_DIRECTORY_UNSAFE"); return false;
            }
            full[at] = saved;
        }
    }
    return true;
}

bool PrepareDirectories(Context* c, Journal* j, char* why, unsigned cap) {
    for (unsigned i = 0; i < j->directory_count; ++i) {
        char stage[MAX_PATH * 2];
        Fault("before_directory_prepare", i);
        if (!DirectorySlotPath(c, j->tag, i, stage) || !CreateDirectoryPath(stage)) {
            Why(why, cap, "INSTALL_DIRECTORY_PREPARATION_FAILED"); return false;
        }
        BY_HANDLE_FILE_INFORMATION info;
        HANDLE h = OpenDirectoryObject(stage, false, &info);
        if (h == INVALID_HANDLE_VALUE) { Why(why, cap, "INSTALL_DIRECTORY_ID_UNAVAILABLE"); return false; }
        CloseHandle(h);
        j->directories[i].volume_serial = info.dwVolumeSerialNumber;
        j->directories[i].file_index_high = info.nFileIndexHigh;
        j->directories[i].file_index_low = info.nFileIndexLow;
        Fault("after_directory_prepare", i);
    }
    return true;
}

bool PublishDirectories(Context* c, const Journal& j) {
    for (unsigned i = 0; i < j.directory_count; ++i) {
        char stage[MAX_PATH * 2], target[MAX_PATH * 2];
        if (!DirectorySlotPath(c, j.tag, i, stage) || !DirectoryTarget(c, j, j.directories[i], target) ||
            !Parents(c, target)) return false;
        const DWORD attr = PathAttributes(target);
        if (attr != INVALID_FILE_ATTRIBUTES || !MissingError(GetLastError())) return false;
        BY_HANDLE_FILE_INFORMATION info;
        HANDLE h = OpenDirectoryObject(stage, true, &info);
        if (h == INVALID_HANDLE_VALUE) return false;
        Fault("before_directory_publish", i);
        const bool moved = SameDirectory(j.directories[i], info) && MoveOpenHandle(h, target);
        CloseHandle(h);
        if (!moved || !HoldDirectory(c, target)) return false;
        Fault("after_directory_publish", i);
    }
    return true;
}

bool PlanValid(Context* c, const Plan* plan, Journal* j, char* why, unsigned cap) {
    if (!plan || !plan->action_count || plan->action_count > kMaxFiles + 1u) {
        Why(why, cap, "INSTALL_PLAN_INVALID"); return false;
    }
    ZeroMemory(j, sizeof(*j));
    if (!c->compiled_recovery || !c->compiled_consumer_manifest ||
        c->path_count != lss_package_install::kPathCount) {
        Why(why, cap, "INSTALL_COMPILED_MANIFEST_NOT_SELECTED"); return false;
    }
    memcpy(j->magic, kJournalMagic, sizeof(j->magic));
    j->format = kCurrentFormat;
    j->path_count = c->path_count;
    j->action_count = plan->action_count;
    j->deferred_index = -1;
    if (!NewTag(j->tag) || !AllowlistsHash(c, j->allowlist_hash)) {
        Why(why, cap, "INSTALL_RANDOM_OR_HASH_UNAVAILABLE"); return false;
    }
    if (c->compiled_consumer_manifest &&
        lstrcmpA(j->allowlist_hash, lss_package_install::kPathsSha256)) {
        Why(why, cap, "INSTALL_CONSUMER_MANIFEST_INVALID"); return false;
    }
    for (unsigned i = 0; i < plan->action_count; ++i) j->actions[i] = plan->action[i];
    if (!HashBytes(j, (unsigned)offsetof(Journal, checksum), j->checksum) || !ValidJournal(c, j)) {
        Why(why, cap, "INSTALL_PLAN_INVALID"); return false;
    }
    if (c->compiled_recovery && HasReservedSettingsAction(*j)) {
        Why(why, cap, "INSTALL_RESERVED_SETTINGS_OWNER"); return false;
    }
    for (unsigned i = 0; i < plan->action_count; ++i) {
        const Action& a = plan->action[i];
        if ((a.kind == kRemove && !a.before_exists) ||
            (a.before_exists && a.kind != kRemove && Same(a.before_hash, a.after_hash))) {
            Why(why, cap, "INSTALL_PLAN_REDUNDANT_OR_INVALID"); return false;
        }
        bool exists = false;
        char hash[kHashChars];
        if (!Inspect(c, a.index, &exists, hash, 0, why, cap)) return false;
        if (exists != (a.before_exists != 0u) || (exists && !Same(hash, a.before_hash))) {
            Why(why, cap, "INSTALL_TARGET_DRIFT"); return false;
        }
        char before[MAX_PATH * 2], after[MAX_PATH * 2];
        if (!BeforePath(c, *j, a, before) || !AfterPath(c, *j, a, after) ||
            !StateInspect(c, before, &exists, hash) || exists) {
            Why(why, cap, "INSTALL_PREIMAGE_COLLISION"); return false;
        }
        if (a.kind == kReplace) {
            if (!StateInspect(c, after, &exists, hash) || exists) {
                Why(why, cap, "INSTALL_STAGE_COLLISION"); return false;
            }
            const Payload& p = plan->payload[i];
            if (!p.bytes) { Why(why, cap, "INSTALL_PAYLOAD_INVALID"); return false; }
            if (p.byte_count > kMaxFileBytes || !HashBytes(p.bytes, p.byte_count, hash) ||
                !Same(hash, a.after_hash)) {
                Why(why, cap, "INSTALL_PAYLOAD_DRIFT"); return false;
            }
        }
    }
    if (!CollectMissingDirectories(c, j, why, cap) ||
        !HashBytes(j, (unsigned)offsetof(Journal, checksum), j->checksum) || !ValidJournal(c, j)) {
        if (!why || !why[0]) Why(why, cap, "INSTALL_DIRECTORY_PLAN_INVALID");
        return false;
    }
    return true;
}

void CloseFiles(HANDLE* files, unsigned count) {
    for (unsigned i = 0; i < count; ++i)
        if (files[i] != INVALID_HANDLE_VALUE) { CloseHandle(files[i]); files[i] = INVALID_HANDLE_VALUE; }
}

bool OpenExpected(const char* path, const char* hash, bool move, HANDLE* result) {
    HANDLE h = OpenPlain(path, move, true);
    if (h == INVALID_HANDLE_VALUE) return false;
    char got[kHashChars];
    if (!HashHandle(h, got, 0) || !Same(got, hash)) { CloseHandle(h); return false; }
    *result = h;
    return true;
}

} // namespace

#ifdef LSS_INSTALL_TESTING
void SetFaultHook(FaultHook hook) { g_fault_hook = hook; }
#endif

bool Apply(Context* c, const Plan* plan, bool dry_run, char* why, unsigned cap) {
    if (why && cap) why[0] = 0;
    if (!CheckCompiledOwner(c, why, cap)) return false;
    if (c->compiled_recovery && !c->compiled_recovered) {
        Why(why, cap, "INSTALL_RECOVERY_NOT_CHECKED"); return false;
    }
    JournalState pending;
    bool present = false;
    if (!LoadJournal(c, &pending, &present, why, cap)) {
        if (c->compiled_recovery) c->compiled_recovered = false;
        return false;
    }
    if (present) {
        if (c->compiled_recovery) c->compiled_recovered = false;
        Why(why, cap, "RECOVERY_REQUIRED"); return false;
    }
    Journal j;
    if (!PlanValid(c, plan, &j, why, cap)) return false;
    if (dry_run) return true;
    if (c->compiled_recovery) c->compiled_recovered = false;
    if (!StateReady(c, true)) { Why(why, cap, "INSTALL_STATE_UNSAFE"); return false; }
    if (!PrepareDirectories(c, &j, why, cap) ||
        !HashBytes(&j, (unsigned)offsetof(Journal, checksum), j.checksum) || !ValidJournal(c, &j)) {
        CleanupIdleState(c, true);
        if (!why || !why[0]) Why(why, cap, "INSTALL_DIRECTORY_PREPARATION_FAILED");
        return false;
    }
    for (unsigned i = 0; i < plan->action_count; ++i) {
        const Action& a = j.actions[i];
        if (a.kind != kReplace) continue;
        char prepared[MAX_PATH * 2], actual[kHashChars];
        unsigned long long prepared_size = 0;
        if (!AfterPath(c, j, a, prepared)) {
            CleanupIdleState(c, true);
            Why(why, cap, "INSTALL_PATH_TOO_LONG"); return false;
        }
        Fault("before_prepare", i);
        const Payload& p = plan->payload[i];
        const bool written = WriteFresh(prepared, p.bytes, p.byte_count, i);
        if (!written || !HashInternalPath(prepared, actual, &prepared_size) ||
            prepared_size != p.byte_count || !Same(actual, a.after_hash)) {
            CleanupIdleState(c, true);
            Why(why, cap, "INSTALL_PREPARATION_FAILED"); return false;
        }
        Fault("after_prepare", i);
    }
    HANDLE targets[kMaxFiles + 1];
    for (unsigned i = 0; i < kMaxFiles + 1u; ++i) targets[i] = INVALID_HANDLE_VALUE;
    bool locked = true;
    for (unsigned i = 0; i < j.action_count && locked; ++i) {
        const Action& a = j.actions[i];
        char target[MAX_PATH * 2], hash[kHashChars];
        bool exists = false;
        if (!Path(c, a.index, target) || !Parents(c, target)) { locked = false; break; }
        if (a.before_exists) {
            locked = OpenExpected(target, a.before_hash, true, &targets[i]);
        } else {
            locked = InspectPath(target, &exists, hash, 0, true) && !exists;
        }
    }
    if (!locked) {
        CloseFiles(targets, j.action_count);
        CleanupIdleState(c, true);
        Why(why, cap, "INSTALL_RECHECK_OR_LOCK_FAILED"); return false;
    }
    char prep[MAX_PATH * 2], journal[MAX_PATH * 2], temp[MAX_PATH * 2], commit[MAX_PATH * 2];
    char marker[96], marker_hash[kHashChars], journal_hash[kHashChars];
    const bool paths = TaggedPath(c, "commit", j.tag, ".pending", prep) &&
                       TaggedPath(c, "journal", j.tag, ".pending", temp) &&
                       StatePath(c, "journal", journal) && StatePath(c, "committed", commit);
    bool published = false;
    if (paths && Marker(j, marker) && HashBytes(marker, sizeof(marker), marker_hash) &&
        HashBytes(&j, sizeof(j), journal_hash) && WriteFresh(prep, marker, sizeof(marker)) &&
        WriteFresh(temp, &j, sizeof(j))) {
        Fault("before_journal_publish", 0);
        published = MoveChecked(temp, journal, journal_hash);
        Fault("after_journal_publish", 0);
    }
    if (!published) {
        CloseFiles(targets, j.action_count);
        // The rename may have succeeded even if its identity check failed.
        char recovery_why[128] = {};
        if (!Recover(c, false, recovery_why, sizeof(recovery_why)))
            Why(why, cap, recovery_why);
        else {
            CleanupIdleState(c, true);
            Why(why, cap, "INSTALL_JOURNAL_PUBLISH_FAILED");
        }
        return false;
    }
    bool applied = PublishDirectories(c, j);
    for (unsigned i = 0; applied && i < j.action_count; ++i) {
        const Action& a = j.actions[i];
        char target[MAX_PATH * 2], before[MAX_PATH * 2], after[MAX_PATH * 2];
        if (!Path(c, a.index, target) || !BeforePath(c, j, a, before) || !AfterPath(c, j, a, after)) {
            applied = false; break;
        }
        Fault("before_preimage_move", i);
        if (a.before_exists && !MoveOpenHandle(targets[i], before)) { applied = false; break; }
        if (targets[i] != INVALID_HANDLE_VALUE) { CloseHandle(targets[i]); targets[i] = INVALID_HANDLE_VALUE; }
        Fault("after_preimage_move", i);
        if (a.kind == kReplace) {
            Fault("before_file_publish", i);
            if (!MoveChecked(after, target, a.after_hash)) { applied = false; break; }
            Fault("after_file_publish", i);
        }
    }
    CloseFiles(targets, j.action_count);
    if (!applied) {
        char recovery_why[128] = {};
        if (!Recover(c, false, recovery_why, sizeof(recovery_why))) Why(why, cap, recovery_why);
        else {
            CleanupIdleState(c, true);
            Why(why, cap, "INSTALL_APPLY_FAILED_ROLLED_BACK");
        }
        return false;
    }
    Fault("before_commit", 0);
    if (!MoveChecked(prep, commit, marker_hash)) {
        char recovery_why[128] = {};
        JournalState after_failure;
        bool still_present = false;
        const bool known = LoadJournal(c, &after_failure, &still_present, recovery_why, sizeof(recovery_why));
        const bool committed = known && still_present && after_failure.committed;
        if (!known || !Recover(c, false, recovery_why, sizeof(recovery_why))) Why(why, cap, recovery_why);
        else if (committed) {
            CleanupIdleState(c, true);
            if (c->compiled_recovery) c->compiled_recovered = true;
            return true;
        }
        else {
            CleanupIdleState(c, true);
            Why(why, cap, "INSTALL_COMMIT_FAILED");
        }
        return false;
    }
    Fault("after_commit", 0);
    const bool recovered = Recover(c, false, why, cap);
    if (recovered) {
        CleanupIdleState(c, true);
        if (c->compiled_recovery) c->compiled_recovered = true;
    }
    return recovered;
}

} // namespace lss_install
