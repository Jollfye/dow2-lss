#include "companion_loadout_resources.h"

#include <wincrypt.h>

#ifndef CALG_SHA_256
#define CALG_SHA_256 0x0000800Cu
#endif

namespace lss {
namespace runtime {
namespace {

#include "companion_resource_identity.inc"

bool OwnImage(HMODULE expected) {
    HMODULE actual = 0;
    const DWORD flags = GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                        GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT;
    return expected && GetModuleHandleExW(flags,
        reinterpret_cast<LPCWSTR>(&GetCompanionArtTable), &actual) && actual == expected;
}

bool ReadableImageRange(HMODULE image, const unsigned char* bytes, unsigned size) {
    if (!image || !bytes || !size) return false;
    ULONG_PTR cursor = reinterpret_cast<ULONG_PTR>(bytes);
    const ULONG_PTR end = cursor + static_cast<ULONG_PTR>(size);
    if (end < cursor) return false;
    while (cursor < end) {
        MEMORY_BASIC_INFORMATION memory = {};
        if (VirtualQuery(reinterpret_cast<const void*>(cursor), &memory, sizeof(memory)) !=
                sizeof(memory) || memory.State != MEM_COMMIT || memory.Type != MEM_IMAGE ||
            memory.AllocationBase != image ||
            (memory.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0u) return false;
        const DWORD protection = memory.Protect & 0xffu;
        if (protection != PAGE_READONLY && protection != PAGE_EXECUTE_READ) return false;
        const ULONG_PTR regionStart = reinterpret_cast<ULONG_PTR>(memory.BaseAddress);
        const ULONG_PTR regionEnd = regionStart + memory.RegionSize;
        if (regionEnd <= cursor || regionEnd < regionStart) return false;
        cursor = regionEnd < end ? regionEnd : end;
    }
    return true;
}

RequiredResourceStatus CheckHash(const unsigned char* bytes, unsigned size,
                                 const char* expected) {
    HCRYPTPROV provider = 0;
    HCRYPTHASH hash = 0;
    RequiredResourceStatus status = RequiredResourceStatus::HashUnavailable;
    if (CryptAcquireContextA(&provider, 0, 0, PROV_RSA_AES, CRYPT_VERIFYCONTEXT) &&
        CryptCreateHash(provider, CALG_SHA_256, 0, 0, &hash) &&
        CryptHashData(hash, bytes, size, 0)) {
        BYTE digest[32] = {};
        DWORD digestSize = sizeof(digest);
        if (CryptGetHashParam(hash, HP_HASHVAL, digest, &digestSize, 0) &&
            digestSize == sizeof(digest)) {
            static const char hex[] = "0123456789ABCDEF";
            char actual[65] = {};
            for (unsigned i = 0; i < sizeof(digest); ++i) {
                actual[2u * i] = hex[digest[i] >> 4u];
                actual[2u * i + 1u] = hex[digest[i] & 15u];
            }
            status = lstrcmpA(actual, expected) == 0 ? RequiredResourceStatus::Ready :
                                                       RequiredResourceStatus::HashMismatch;
        }
    }
    if (hash) CryptDestroyHash(hash);
    if (provider) CryptReleaseContext(provider, 0);
    return status;
}

RequiredResourceStatus GetTable(HMODULE image, const wchar_t* name, unsigned expectedSize,
                                const char* expectedHash, RequiredResourceView* out) {
    if (!out) return RequiredResourceStatus::InvalidArgument;
    out->bytes = 0;
    out->size = 0;
    if (!image) return RequiredResourceStatus::InvalidArgument;
    if (!OwnImage(image)) return RequiredResourceStatus::ImageMismatch;
    HRSRC resource = FindResourceW(image, name, MAKEINTRESOURCEW(10)); // RT_RCDATA
    if (!resource) return RequiredResourceStatus::Missing;
    const DWORD size = SizeofResource(image, resource);
    if (size != expectedSize) return RequiredResourceStatus::SizeMismatch;
    HGLOBAL loaded = LoadResource(image, resource);
    const unsigned char* bytes = loaded ? static_cast<const unsigned char*>(LockResource(loaded)) : 0;
    if (!ReadableImageRange(image, bytes, size)) return RequiredResourceStatus::UnreadableRegion;
    const RequiredResourceStatus hash = CheckHash(bytes, size, expectedHash);
    if (hash != RequiredResourceStatus::Ready) return hash;
    out->bytes = bytes;
    out->size = size;
    return RequiredResourceStatus::Ready;
}

} // namespace

RequiredResourceStatus GetCompanionArtTable(HMODULE image, RequiredResourceView* out) {
    return GetTable(image, LSS_COMPANION_ART_RESOURCE_NAME, kCompanionArtResourceSize,
                    kArtSha256, out);
}

RequiredResourceStatus GetCompanionCellTable(HMODULE image, RequiredResourceView* out) {
    return GetTable(image, LSS_COMPANION_CELL_RESOURCE_NAME, kCompanionCellResourceSize,
                    kCellSha256, out);
}

} // namespace runtime
} // namespace lss
