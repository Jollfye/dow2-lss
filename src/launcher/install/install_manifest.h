#ifndef LSS_INSTALL_MANIFEST_H
#define LSS_INSTALL_MANIFEST_H

#include <stddef.h>
#include <string.h>

namespace lss_package_install {
enum { kLauncherIndex = 11, kInstallHashChars = 65 };
#if defined(LSS_LAUNCHER_FINAL_STAND)
enum { kBorrowedPatchIndex = 15, kPayloadCount = 16, kConfigIndex = 16, kPathCount = 17 };
static const char kModDirLeaf[] = "LSSFS";
static const char kStateLeaf[] = "LSSFS\\.lssfs-tx";
static const char kLegacyStateLeaf[] = "LSSFS-Install-State";
static const char kLegacyReceiptMagic[16] = "LSSFS-RECEIPT1";
static const char kJournalMagic[16] = "LSSFS-JOURNAL2";
static const char kStateOwner[] = "LSSFS portable installation state v1\r\n";
static const char kPathsSha256[] = "2E03F8F2BAA8DCCE882FB14A451243533AE48C62F762BE9DC36157EBDCD36230";
#else
enum { kPayloadCount = 14, kConfigIndex = 14, kPathCount = 15 };
static const char kModDirLeaf[] = "LSS";
static const char kStateLeaf[] = "LSS\\.lss-tx";
static const char kLegacyStateLeaf[] = "LSS-Install-State";
static const char kLegacyReceiptMagic[16] = "LSS-RECEIPT-L1";
static const char kJournalMagic[16] = "LSS-JOURNAL-L2";
static const char kStateOwner[] = "LSS portable installation state v1\r\n";
static const char kPathsSha256[] = "93E136D962155A81C400FDC9FD90BF9253D3F9B96D67CFFB07F70ED5AEA92689";
#endif
typedef bool (*HashBytesFn)(const void*, unsigned, char*);

inline bool IsUpperHex(const char* text, unsigned count) {
    if (!text) return false;
    unsigned i = 0u;
    for (; text[i] != '\0'; ++i) {
        if (i == count) return false;
        const char ch = text[i];
        if (!((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'F'))) return false;
    }
    return i == count;
}
inline const char* InstallPath(unsigned index) {
    static const char* const paths[kPathCount] = {
#if defined(LSS_LAUNCHER_FINAL_STAND)
        "GameAssets/Locale/English/LSSFS.ucs",
        "GameAssets/Locale/French/LSSFS.ucs",
        "GameAssets/Locale/German/LSSFS.ucs",
        "GameAssets/Locale/Russian/LSSFS.ucs",
        "GameAssets/Locale/Spanish/LSSFS.ucs",
        "GameAssets/Locale/Italian/LSSFS.ucs",
        "GameAssets/Locale/Czech/LSSFS.ucs",
        "GameAssets/Locale/TChinese/LSSFS.ucs",
        "GameAssets/Locale/Polish/LSSFS.ucs",
        "GameAssets/Locale/hungarian/LSSFS.ucs",
        "LSSFS\\Archives\\LSSFS.sga",
        "LSSFS\\LssFsLauncher.exe",
        "LSSFS\\fsmods\\LSSFS.dll",
        "LSSFS.module",
        "LSSFS.config",
        "LSSFS\\fsmods\\LastStandPatch.dll",
        "LSSFS\\LSSFS.ini"
#else
        "GameAssets/Locale/English/LSS.ucs",
        "GameAssets/Locale/French/LSS.ucs",
        "GameAssets/Locale/German/LSS.ucs",
        "GameAssets/Locale/Russian/LSS.ucs",
        "GameAssets/Locale/Spanish/LSS.ucs",
        "GameAssets/Locale/Italian/LSS.ucs",
        "GameAssets/Locale/Czech/LSS.ucs",
        "GameAssets/Locale/TChinese/LSS.ucs",
        "GameAssets/Locale/Polish/LSS.ucs",
        "GameAssets/Locale/hungarian/LSS.ucs",
        "LSS\\Archives\\LSS.sga",
        "LSS\\LssLauncher.exe",
        "LSS\\LSS.dll",
        "LSS.module",
        "LSS\\LSS.ini"
#endif
    };
    return index < kPathCount ? paths[index] : 0;
}
inline bool PayloadIndex(unsigned index) { return index < kPayloadCount; }
inline bool HashInstallPaths(HashBytesFn hash_bytes, char out[kInstallHashChars]) {
    if (!hash_bytes || !out) return false;
    char joined[kPathCount * 256u];
    unsigned used = 0u;
    for (unsigned i = 0; i < kPathCount; ++i) {
        const char* path = InstallPath(i);
        const size_t n = strlen(path);
        if (n + 1u > sizeof(joined) - used) return false;
        memcpy(joined + used, path, n + 1u);
        used += static_cast<unsigned>(n + 1u);
    }
    return hash_bytes(joined, used, out) && IsUpperHex(out, 64u);
}
} // namespace lss_package_install
#endif
