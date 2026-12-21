#include "runtime_image.h"

#include <psapi.h>
#include <wincrypt.h>
#include <wchar.h>

#ifndef CALG_SHA_256
#define CALG_SHA_256 0x0000800Cu
#endif

namespace lss_bootstrap {
namespace {

const DWORD kPathCapacity = 520u;

const wchar_t* Leaf(const wchar_t* path) {
    const wchar_t* leaf = path;
    for (const wchar_t* p = path; *p; ++p) if (*p == L'\\' || *p == L'/') leaf = p + 1;
    return leaf;
}

bool ReadExact(HANDLE file, void* data, DWORD count) {
    DWORD got = 0;
    return ReadFile(file, data, count, &got, 0) && got == count;
}

bool Seek(HANDLE file, DWORD offset) {
    LARGE_INTEGER position = {};
    position.QuadPart = offset;
    return SetFilePointerEx(file, position, 0, FILE_BEGIN) != 0;
}

bool FileIdentity(HANDLE file, BY_HANDLE_FILE_INFORMATION* info) {
    return GetFileType(file) == FILE_TYPE_DISK && GetFileInformationByHandle(file, info) &&
           !(info->dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
}

bool SameIdentity(const BY_HANDLE_FILE_INFORMATION& a, const BY_HANDLE_FILE_INFORMATION& b) {
    return a.dwVolumeSerialNumber == b.dwVolumeSerialNumber &&
           a.nFileIndexHigh == b.nFileIndexHigh && a.nFileIndexLow == b.nFileIndexLow;
}

bool FilePe32(HANDLE file, const BY_HANDLE_FILE_INFORMATION& info, bool require_dll) {
    IMAGE_DOS_HEADER dos = {};
    IMAGE_NT_HEADERS32 nt = {};
    if (!Seek(file, 0) || !ReadExact(file, &dos, sizeof(dos)) ||
        dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0 ||
        info.nFileSizeHigh != 0 || static_cast<DWORD>(dos.e_lfanew) > info.nFileSizeLow ||
        info.nFileSizeLow - static_cast<DWORD>(dos.e_lfanew) < sizeof(nt) ||
        !Seek(file, static_cast<DWORD>(dos.e_lfanew)) || !ReadExact(file, &nt, sizeof(nt))) return false;
    return nt.Signature == IMAGE_NT_SIGNATURE && nt.FileHeader.Machine == IMAGE_FILE_MACHINE_I386 &&
           nt.OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC &&
           ((nt.FileHeader.Characteristics & IMAGE_FILE_DLL) != 0) == require_dll;
}

bool HashMatches(HANDLE file, const char* expected) {
    if (!expected || lstrlenA(expected) != 64) return false;
    for (unsigned i = 0; i < 64u; ++i)
        if (!((expected[i] >= '0' && expected[i] <= '9') ||
              (expected[i] >= 'A' && expected[i] <= 'F'))) return false;
    if (!Seek(file, 0)) return false;
    HCRYPTPROV provider = 0;
    HCRYPTHASH hash = 0;
    bool ok = false;
    if (CryptAcquireContextW(&provider, 0, 0, PROV_RSA_AES, CRYPT_VERIFYCONTEXT) &&
        CryptCreateHash(provider, CALG_SHA_256, 0, 0, &hash)) {
        unsigned char buffer[16384];
        bool complete = false;
        for (;;) {
            DWORD got = 0;
            if (!ReadFile(file, buffer, sizeof(buffer), &got, 0)) break;
            if (!got) { complete = true; break; }
            if (!CryptHashData(hash, buffer, got, 0)) break;
        }
        BYTE digest[32] = {};
        DWORD digest_size = sizeof(digest);
        if (complete && CryptGetHashParam(hash, HP_HASHVAL, digest, &digest_size, 0) &&
            digest_size == sizeof(digest)) {
            static const char hex[] = "0123456789ABCDEF";
            ok = true;
            for (unsigned i = 0; i < sizeof(digest); ++i)
                if (expected[i * 2u] != hex[digest[i] >> 4u] ||
                    expected[i * 2u + 1u] != hex[digest[i] & 15u]) ok = false;
        }
    }
    if (hash) CryptDestroyHash(hash);
    if (provider) CryptReleaseContext(provider, 0);
    return ok;
}

} // namespace

VerifiedImage::VerifiedImage() : file_(INVALID_HANDLE_VALUE), identity_() {}
VerifiedImage::~VerifiedImage() { if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_); }

bool VerifiedImage::Open(const wchar_t* path, const char* sha256, unsigned expected_size,
                         bool require_dll) {
    if (file_ != INVALID_HANDLE_VALUE || !path || !*path) return false;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, 0);
    if (file == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info = {};
    if (!FileIdentity(file, &info) || (expected_size &&
        (info.nFileSizeHigh != 0 || info.nFileSizeLow != expected_size)) ||
        !FilePe32(file, info, require_dll) || !HashMatches(file, sha256)) {
        CloseHandle(file);
        return false;
    }
    file_ = file;
    identity_ = info;
    return true;
}

bool VerifiedImage::MatchesPath(const wchar_t* path) const {
    if (file_ == INVALID_HANDLE_VALUE || !path || !*path) return false;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, 0);
    if (file == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info = {};
    const bool same = FileIdentity(file, &info) && SameIdentity(identity_, info);
    CloseHandle(file);
    return same;
}

bool VerifiedImage::MatchesMappedImage(HANDLE process, HMODULE module) const {
    if (file_ == INVALID_HANDLE_VALUE || !process || !module) return false;
    wchar_t held_name[kPathCapacity] = {};
    wchar_t mapped_name[kPathCapacity] = {};
    const DWORD held_length = GetFinalPathNameByHandleW(file_, held_name, kPathCapacity,
                                                        FILE_NAME_NORMALIZED | VOLUME_NAME_NT);
    const DWORD mapped_length = GetMappedFileNameW(process, module, mapped_name, kPathCapacity);
    return held_length && held_length < kPathCapacity && mapped_length &&
           mapped_length < kPathCapacity - 1u && lstrcmpiW(held_name, mapped_name) == 0;
}

bool FullPath(const wchar_t* input, wchar_t* output, DWORD capacity) {
    if (!input || !*input || !output || !capacity) return false;
    const DWORD length = GetFullPathNameW(input, capacity, output, 0);
    if (!length || length >= capacity) return false;
    for (DWORD i = 0; i < length; ++i) if (output[i] == L'/') output[i] = L'\\';
    // Runtime paths are converted to strict UTF-8 in buffers of this size.
    const int utf8_size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, output,
                                               -1, 0, 0, 0, 0);
    return utf8_size > 0 && utf8_size <= static_cast<int>(kPathCapacity);
}

bool RuntimePathForGame(const wchar_t* game, const wchar_t* runtime) {
    wchar_t expected[kPathCapacity] = {};
    const wchar_t* leaf = Leaf(game);
    if (lstrcmpiW(leaf, L"DOW2.exe") || leaf == game || lstrcmpiW(Leaf(runtime), L"LSS.dll"))
        return false;
    const size_t root_length = static_cast<size_t>(leaf - game);
    if (root_length + 12u >= kPathCapacity) return false;
    for (size_t i = 0; i < root_length; ++i) expected[i] = game[i];
    lstrcpyW(expected + root_length, L"LSS\\LSS.dll");
    return lstrcmpiW(expected, runtime) == 0;
}

bool RunningGameMatches(HANDLE process, const wchar_t* expected_path,
                        const VerifiedImage& image) {
    wchar_t observed[kPathCapacity] = {};
    DWORD length = kPathCapacity;
    if (!QueryFullProcessImageNameW(process, 0, observed, &length) || !length ||
        length >= kPathCapacity) return false;
    wchar_t full[kPathCapacity] = {};
    if (!FullPath(observed, full, kPathCapacity) || lstrcmpiW(full, expected_path) ||
        !image.MatchesPath(full)) return false;
    HMODULE main_module = 0;
    DWORD needed = 0;
    if (!EnumProcessModules(process, &main_module, sizeof(main_module), &needed) ||
        needed < sizeof(main_module) || !main_module) return false;
    wchar_t module_path[kPathCapacity] = {};
    const DWORD module_length = GetModuleFileNameExW(process, main_module, module_path, kPathCapacity);
    wchar_t module_full[kPathCapacity] = {};
    return module_length && module_length < kPathCapacity - 1u &&
           FullPath(module_path, module_full, kPathCapacity) &&
           lstrcmpiW(module_full, expected_path) == 0 &&
           image.MatchesMappedImage(process, main_module);
}

bool FindRuntimeModule(HANDLE process, unsigned* count, HMODULE* module,
                       wchar_t* actual_path, DWORD capacity) {
    if (!count || !module || !actual_path || !capacity) return false;
    *count = 0; *module = 0; actual_path[0] = L'\0';
    HMODULE modules[4096];
    DWORD needed = 0;
    if (!EnumProcessModules(process, modules, sizeof(modules), &needed) ||
        needed > sizeof(modules) || needed % sizeof(HMODULE)) return false;
    const DWORD n = needed / sizeof(HMODULE);
    if (!n) return false;
    for (DWORD i = 0; i < n; ++i) {
        wchar_t path[kPathCapacity] = {};
        const DWORD length = GetModuleFileNameExW(process, modules[i], path, kPathCapacity);
        if (!length || length >= kPathCapacity - 1u) return false;
        if (lstrcmpiW(Leaf(path), L"LSS.dll")) continue;
        if (++*count != 1u || length >= capacity) return false;
        *module = modules[i];
        lstrcpynW(actual_path, path, static_cast<int>(capacity));
    }
    return true;
}

} // namespace lss_bootstrap
