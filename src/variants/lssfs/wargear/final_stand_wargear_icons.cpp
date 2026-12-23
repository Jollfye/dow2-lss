#include "final_stand_wargear_icons.h"

#include "../../../adapters/dow2/runtime/game_image/native_memory_guard.h"
#include "../../../adapters/dow2/runtime/game_image/verified_game_image.h"
#include "../../../bootstrap/verification/supported_game.h"
#include "../../../core/model/heroes/blueprint_identity.h"
#include "../../../utils/windows_sha256.h"

#include <cstring>
#include <cwchar>
#include <limits.h>
#include <windows.h>

namespace lss::final_stand {
namespace {

using dow2::native_memory::CopyCString;
using dow2::native_memory::PageCovers;
using dow2::native_memory::PageExecutableInImage;
using dow2::native_memory::PageWritable;
using dow2::native_memory::RangeReadable;
using dow2::native_memory::ReadU32;
using dow2::native_memory::ReadU8;

static_assert(sizeof(void*) == 4u, "LSSFS native runtime targets 32-bit x86 DOW2.exe.");

constexpr unsigned kGameImageBase = 0x00400000u;
constexpr char kGameSha256[] = LSS_SUPPORTED_GAME_SHA256;
constexpr wchar_t kSimEngineDll[] = L"SimEngine.dll";
constexpr char kSimEngineSha256[] = LSS_SUPPORTED_SIM_ENGINE_SHA256;

// Pinned read-only DOW2.exe code/data anchors (zero .text writes).
// Verified automatically against DOW2.exe by tests/packaging/test_native_hooks.py.
const unsigned kWargearTypeIndexGetterVa = 0x007F6C20u;
const unsigned char kWargearTypeIndexGetterBytes[6] = {
    0xB8, 0x15, 0x00, 0x00, 0x00, 0xC3
};
const unsigned kWargearTypeKeyGetterVa = 0x007F6C00u;
const unsigned char kWargearTypeKeyGetterBytes[6] = {
    0xB8, 0x8C, 0x1A, 0x30, 0x01, 0xC3
};
const unsigned kWargearAllocSizeVa = 0x007F6D77u;
const unsigned char kWargearAllocSizeBytes[5] = {
    0x68, 0x44, 0x04, 0x00, 0x00
};
const unsigned kWargearVtableStoreVa = 0x007EE6A2u;
const unsigned char kWargearVtableStoreBytes[6] = {
    0xC7, 0x06, 0xC8, 0x12, 0x0D, 0x01
};
const unsigned kWargearIconInitVa = 0x007F0190u;
const unsigned char kWargearIconInitBytes[12] = {
    0x81, 0xC6, 0x5C, 0x02, 0x00, 0x00, 0x81, 0xFE, 0x74, 0x5D, 0x08, 0x01
};
const unsigned kWargearIconCapVa = 0x007F01D1u;
const unsigned char kWargearIconCapBytes[5] = {
    0xB9, 0xFF, 0x00, 0x00, 0x00
};
const unsigned kWargearIconFieldLoadVa = 0x007F0207u;
const unsigned char kWargearIconFieldLoadBytes[30] = {
    0x68, 0x00, 0x02, 0x00, 0x00, 0x8D, 0x84, 0x24, 0x94, 0x01, 0x00, 0x00,
    0x50, 0x68, 0x74, 0x5D, 0x08, 0x01, 0x68, 0xD0, 0x08, 0x0D, 0x01, 0x53,
    0xFF, 0x15, 0x64, 0x83, 0xF8, 0x00
};
const unsigned kWargearKeySlotVa = 0x01301A8Cu;
const unsigned char kWargearKeySlotBytes[4] = {
    0xF8, 0xF9, 0x0C, 0x01
};

constexpr unsigned kWargearKeyVa = 0x01301A8Cu;
constexpr unsigned kWargearTypeNameVa = 0x010CF9F8u;
constexpr unsigned kWargearIconPrefixVa = 0x010D08C0u;
constexpr unsigned kWargearIconFieldNameVa = 0x010D08D0u;
constexpr unsigned kWargearTextureRootVa = 0x010D333Cu;
constexpr unsigned kWargearVtableVa = 0x010D12C8u;
constexpr unsigned kWargearSize = 0x444u;
constexpr unsigned kWargearIconNameOffset = 0x25Cu;
constexpr unsigned kWargearIconNameCapacity = 0x100u;

// Pinned SimEngine.dll RVAs and relocation-free instruction signatures.
constexpr unsigned kSimManagerRva = 0x000897A4u;
constexpr unsigned kSimManagerInitFlagRva = 0x000897A8u;
constexpr unsigned kSimLoadAllClearFlagRva = 0x000061A9u;
constexpr unsigned char kSimLoadAllClearFlagBytes[10] = {
    0x8Bu, 0x07u, 0x8Du, 0x4Cu, 0x24u, 0x30u, 0xC6u, 0x40u, 0x28u, 0x00u
};
constexpr unsigned kSimGetGroupCountRva = 0x00004F00u;
constexpr unsigned char kSimGetGroupCountBytes[26] = {
    0x8Bu, 0x44u, 0x24u, 0x04u, 0x8Bu, 0x09u, 0x8Du, 0x14u, 0x40u, 0x8Bu, 0x41u, 0x30u,
    0x8Du, 0x0Cu, 0x90u, 0x8Bu, 0x41u, 0x04u, 0x2Bu, 0x01u, 0xC1u, 0xF8u, 0x02u, 0xC2u,
    0x04u, 0x00u
};
constexpr unsigned kSimGetFilenameRva = 0x0000C840u;
constexpr unsigned char kSimGetFilenameBytes[3] = {0x8Bu, 0x01u, 0xC3u};
constexpr unsigned kSimInstanceFlagTestRva = 0x00006AAAu;
constexpr unsigned kSimInstancePtrLoadRva = 0x00006AB8u;

// Verified PropertyBagGroupManager / PropertyBagGroup offsets.
constexpr unsigned kPbgmImplMinBytes = 0x40u;
constexpr unsigned kPbgmIsLoadingOffset = 0x28u;
constexpr unsigned kPbgmGroupsTableOffset = 0x30u;
constexpr unsigned kWargearGroupType = 0x15u;
constexpr unsigned kVectorBytes = 12u;
constexpr unsigned kMaxWargearCount = 262144u;
constexpr unsigned kPbgStructBytes = 0x58u;
constexpr unsigned kPbgFilenameOffset = 0x00u;
constexpr unsigned kPbgPropertiesOffset = 0x0Cu;
constexpr unsigned kPbgPropertyCountOffset = 0x10u;
constexpr unsigned kPbgTypeOffset = 0x4Cu;
constexpr unsigned kPbgLoadedOffset = 0x55u;
constexpr unsigned kMaxBagProperties = 128u;

constexpr char kTexturePathPrefix[] = "DATA:UI/textures/";
constexpr unsigned kTexturePathPrefixLength = sizeof(kTexturePathPrefix) - 1u;
constexpr char kBrokenNecronOldItem[] =
    "DATA:UI/textures/necron/icon_wargear/space_marines\\icon_wargear\\old_item";

constexpr WargearIconOverride kWargearIconOverrides[] = {
    {
        "wargear\\wargear\\core\\race_necron\\armor\\survive\\nec_crown_1",
        kBrokenNecronOldItem,
        "DATA:UI/textures/necron/icon_wargear/Necron_Overlord_Headdress_00",
    },
    {
        "wargear\\wargear\\core\\race_necron\\armor\\survive\\nec_crown_fire",
        kBrokenNecronOldItem,
        "DATA:UI/textures/necron/icon_wargear/Necron_Overlord_Headdress_01",
    },
    {
        "wargear\\wargear\\core\\race_necron\\armor\\survive\\nec_crown_tachyon",
        kBrokenNecronOldItem,
        "DATA:UI/textures/necron/icon_wargear/Necron_Overlord_Headdress_02",
    },
    {
        "wargear\\wargear\\core\\race_necron\\armor\\survive\\nec_crown_2",
        kBrokenNecronOldItem,
        "DATA:UI/textures/necron/icon_wargear/Necron_Overlord_Headdress_03",
    },
    {
        "wargear\\wargear\\core\\race_necron\\armor\\survive\\nec_crown_reanimation",
        kBrokenNecronOldItem,
        "DATA:UI/textures/necron/icon_wargear/Necron_Overlord_Headdress_04",
    },
    {
        "wargear\\wargear\\core\\race_necron\\accessories_cmd\\survive\\nec_cmd_default",
        "DATA:UI/textures/necron/icon_wargear/nec_cmd_default",
        "DATA:UI/textures/necron/icon_wargear/Raiment_of_the_Overlord_Default",
    },
    {
        "wargear\\wargear\\core\\race_necron\\armor\\survive\\nec_flayed_mantle",
        kBrokenNecronOldItem,
        "DATA:UI/textures/space_marines/icon_wargear/old_item",
    },
};
constexpr unsigned kWargearIconOverrideCount =
    static_cast<unsigned>(sizeof(kWargearIconOverrides) / sizeof(kWargearIconOverrides[0]));

struct NativePropertyEntry {
    unsigned key;
    unsigned value;
};

struct NativePtrVector {
    unsigned begin;
    unsigned count;
};

struct VerifiedCandidate {
    unsigned wargear;
    bool alreadyDesired;
};

SRWLOCK g_wargearIconLock = SRWLOCK_INIT;
unsigned g_appliedPbgmImpl = 0u;

template <size_t N>
bool MatchesExecutableBytes(unsigned image, unsigned address, const unsigned char (&expected)[N]) {
    return PageExecutableInImage(address, image) && PageCovers(address, N) &&
        std::memcmp(reinterpret_cast<const void*>(address), expected, N) == 0;
}

template <size_t N>
bool MatchesReadableBytes(unsigned address, const unsigned char (&expected)[N]) {
    return PageCovers(address, N) &&
        std::memcmp(reinterpret_cast<const void*>(address), expected, N) == 0;
}

bool SameGameSiblingPath(const wchar_t* executable, const wchar_t* candidate, const wchar_t* basename) {
    if (!executable || !candidate || !basename) return false;
    const wchar_t* separator = std::wcsrchr(executable, L'\\');
    if (!separator) return false;
    const size_t dirLen = static_cast<size_t>(separator - executable + 1);
    return std::wcslen(candidate) > dirLen &&
        _wcsnicmp(executable, candidate, dirLen) == 0 &&
        _wcsicmp(candidate + dirLen, basename) == 0;
}

bool HasTexturePathPrefix(const char* text) {
    return text && std::strlen(text) > kTexturePathPrefixLength &&
        _strnicmp(text, kTexturePathPrefix, kTexturePathPrefixLength) == 0;
}

bool ValidateLayoutConfig(const WargearIconLayout& layout) {
    if (!layout.wargearKey || !layout.wargearVtable || layout.wargearSize < 0x10u) return false;
    if (!layout.iconNameCapacity || layout.iconNameCapacity > 0x400u) return false;
    if (layout.iconNameOffset > layout.wargearSize ||
        layout.iconNameCapacity > layout.wargearSize - layout.iconNameOffset) return false;
    return true;
}

bool ReadWargearVector(unsigned pbgmImpl, NativePtrVector* out, bool* emptyOut) {
    if (out) *out = {0u, 0u};
    if (emptyOut) *emptyOut = false;

    unsigned rows = 0u;
    if (!ReadU32(pbgmImpl + kPbgmGroupsTableOffset, &rows)) return false;
    if (!rows) {
        if (emptyOut) *emptyOut = true;
        return true;
    }
    if (rows > UINT_MAX - (kWargearGroupType + 1u) * kVectorBytes) return false;

    const unsigned vecAddr = rows + kWargearGroupType * kVectorBytes;
    unsigned begin = 0u, end = 0u, capacity = 0u;
    if (!ReadU32(vecAddr, &begin) || !ReadU32(vecAddr + 4u, &end) || !ReadU32(vecAddr + 8u, &capacity))
        return false;
    if (((begin | end | capacity) & 3u) != 0u || end < begin || capacity < end || (!begin && capacity))
        return false;

    const unsigned bytes = end - begin;
    if (!bytes) {
        if (emptyOut) *emptyOut = true;
        return true;
    }
    if ((bytes % sizeof(unsigned)) != 0u) return false;
    const unsigned count = bytes / sizeof(unsigned);
    if (count > kMaxWargearCount || !RangeReadable(begin, bytes)) return false;
    if (out) *out = {begin, count};
    return true;
}

bool FindUniqueGroupProperty(unsigned group, unsigned key, unsigned* valueOut) {
    if (!valueOut) return false;
    *valueOut = 0u;
    unsigned props = 0u, count = 0u;
    if (!ReadU32(group + kPbgPropertiesOffset, &props) ||
        !ReadU32(group + kPbgPropertyCountOffset, &count) ||
        !count || count > kMaxBagProperties ||
        !RangeReadable(props, count * static_cast<unsigned>(sizeof(NativePropertyEntry)))) {
        return false;
    }

    const auto* entries = reinterpret_cast<const NativePropertyEntry*>(props);
    unsigned found = 0u;
    for (unsigned i = 0u; i < count; ++i) {
        if (entries[i].key != key) continue;
        if (found || !entries[i].value) return false;
        found = entries[i].value;
    }
    if (!found) return false;
    *valueOut = found;
    return true;
}

WargearIconSummary MutateWargearIconsInMemory(const WargearIconLayout& layout, bool restore) {
    WargearIconSummary summary = {WargearIconStatus::kRefusedLayout, 0u, 0u, 0u};
    if (!ValidateLayoutConfig(layout)) return summary;
    if (!layout.pbgmImpl) {
        summary.status = WargearIconStatus::kDeferredLoading;
        return summary;
    }
    if (!RangeReadable(layout.pbgmImpl, kPbgmImplMinBytes)) return summary;

    unsigned char isLoading = 1u;
    if (!ReadU8(layout.pbgmImpl + kPbgmIsLoadingOffset, &isLoading)) return summary;
    if (isLoading != 0u) {
        summary.status = WargearIconStatus::kDeferredLoading;
        return summary;
    }

    NativePtrVector wargearGroups = {};
    bool wargearEmpty = false;
    if (!ReadWargearVector(layout.pbgmImpl, &wargearGroups, &wargearEmpty)) return summary;
    if (wargearEmpty) {
        summary.status = WargearIconStatus::kDeferredLoading;
        return summary;
    }

    VerifiedCandidate candidates[kWargearIconOverrideCount] = {};
    bool matched[kWargearIconOverrideCount] = {};
    unsigned matchedCount = 0u;

    for (unsigned i = 0u; i < wargearGroups.count; ++i) {
        unsigned group = 0u;
        if (!ReadU32(wargearGroups.begin + i * sizeof(unsigned), &group) || !group ||
            !RangeReadable(group, kPbgStructBytes)) {
            return summary;
        }
        unsigned type = 0u;
        unsigned char loaded = 0u;
        if (!ReadU32(group + kPbgTypeOffset, &type) || type != kWargearGroupType ||
            !ReadU8(group + kPbgLoadedOffset, &loaded)) {
            return summary;
        }
        if (loaded == 0u) continue;

        unsigned filenameAddr = 0u;
        char filename[kBlueprintPathCapacity] = {};
        if (!ReadU32(group + kPbgFilenameOffset, &filenameAddr) ||
            !CopyCString(filenameAddr, filename, static_cast<unsigned>(sizeof(filename)), false)) {
            return summary;
        }

        unsigned matchIndex = kWargearIconOverrideCount;
        for (unsigned k = 0u; k < kWargearIconOverrideCount; ++k) {
            if (SameBlueprint(filename, kWargearIconOverrides[k].blueprint)) {
                matchIndex = k;
                break;
            }
        }
        if (matchIndex == kWargearIconOverrideCount) continue;
        if (matched[matchIndex]) return summary; // duplicate Wargear blueprint

        unsigned wargear = 0u;
        if (!FindUniqueGroupProperty(group, layout.wargearKey, &wargear) ||
            !PageWritable(wargear, layout.wargearSize)) {
            return summary;
        }

        unsigned vtable = 0u;
        if (!ReadU32(wargear, &vtable) || vtable != layout.wargearVtable) return summary;

        char currentIcon[0x100] = {};
        const unsigned iconCap = layout.iconNameCapacity < sizeof(currentIcon)
            ? layout.iconNameCapacity
            : static_cast<unsigned>(sizeof(currentIcon));
        if (!CopyCString(wargear + layout.iconNameOffset, currentIcon, iconCap, false) ||
            !HasTexturePathPrefix(currentIcon)) {
            return summary;
        }

        const WargearIconOverride& spec = kWargearIconOverrides[matchIndex];
        const char* desired = restore ? spec.stockIcon : spec.targetIcon;
        const char* other = restore ? spec.targetIcon : spec.stockIcon;
        const size_t desiredLen = std::strlen(desired);
        if (!HasTexturePathPrefix(desired) || desiredLen >= layout.iconNameCapacity) return summary;

        bool alreadyDesired = false;
        if (std::strcmp(currentIcon, desired) == 0) {
            alreadyDesired = true;
        } else if (std::strcmp(currentIcon, other) != 0) {
            return summary; // unexpected stock icon -> fail closed
        }

        matched[matchIndex] = true;
        candidates[matchIndex] = {wargear, alreadyDesired};
        ++matchedCount;
    }

    summary.matchedCount = matchedCount;
    if (matchedCount != kWargearIconOverrideCount) return summary;

    // Atomic commit phase: all 7 blueprints & Wargear structs passed every guard.
    for (unsigned k = 0u; k < kWargearIconOverrideCount; ++k) {
        if (candidates[k].alreadyDesired) {
            ++summary.alreadyDesiredCount;
            continue;
        }
        const char* desired = restore ? kWargearIconOverrides[k].stockIcon
                                      : kWargearIconOverrides[k].targetIcon;
        const size_t desiredLen = std::strlen(desired);
        auto* dst = reinterpret_cast<char*>(candidates[k].wargear + layout.iconNameOffset);
        std::memset(dst, 0, layout.iconNameCapacity);
        std::memcpy(dst, desired, desiredLen);
        ++summary.patchedCount;
    }

    summary.status = WargearIconStatus::kApplied;
    return summary;
}

BOOL CALLBACK VerifySimEngineOnce(PINIT_ONCE, PVOID moduleParam, PVOID* result) {
    auto module = static_cast<HMODULE>(moduleParam);
    if (!module) return TRUE;
    wchar_t gamePath[MAX_PATH] = {};
    wchar_t simPath[MAX_PATH] = {};
    const DWORD gameLen = GetModuleFileNameW(nullptr, gamePath, ARRAYSIZE(gamePath));
    const DWORD simLen = GetModuleFileNameW(module, simPath, ARRAYSIZE(simPath));
    if (!gameLen || gameLen >= ARRAYSIZE(gamePath) || !simLen || simLen >= ARRAYSIZE(simPath) ||
        !SameGameSiblingPath(gamePath, simPath, kSimEngineDll)) {
        return TRUE;
    }

    const HANDLE file = CreateFileW(simPath, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                    FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return TRUE;
    BY_HANDLE_FILE_INFORMATION info = {};
    char sha[65] = {};
    const bool valid = GetFileInformationByHandle(file, &info) &&
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == 0u &&
        lss::ui::Sha256HexOfFile(file, sha) && lstrcmpA(sha, kSimEngineSha256) == 0;
    CloseHandle(file);
    if (valid && result) *result = module;
    return TRUE;
}

bool VerifyGameCodeGuards(unsigned image) {
    runtime::VerifiedGameImage verified = {};
    if (!runtime::GetVerifiedGameImage(&verified) || image != kGameImageBase ||
        verified.image_base != image || std::strcmp(verified.sha256, kGameSha256) != 0) {
        return false;
    }
    if (!MatchesExecutableBytes(image, kWargearTypeIndexGetterVa, kWargearTypeIndexGetterBytes) ||
        !MatchesExecutableBytes(image, kWargearTypeKeyGetterVa, kWargearTypeKeyGetterBytes) ||
        !MatchesExecutableBytes(image, kWargearAllocSizeVa, kWargearAllocSizeBytes) ||
        !MatchesExecutableBytes(image, kWargearVtableStoreVa, kWargearVtableStoreBytes) ||
        !MatchesExecutableBytes(image, kWargearIconInitVa, kWargearIconInitBytes) ||
        !MatchesExecutableBytes(image, kWargearIconCapVa, kWargearIconCapBytes) ||
        !MatchesExecutableBytes(image, kWargearIconFieldLoadVa, kWargearIconFieldLoadBytes) ||
        !MatchesReadableBytes(kWargearKeySlotVa, kWargearKeySlotBytes)) {
        return false;
    }
    char typeName[32] = {};
    char iconPrefix[32] = {};
    char iconFieldName[32] = {};
    char textureRoot[32] = {};
    return CopyCString(kWargearTypeNameVa, typeName, static_cast<unsigned>(sizeof(typeName)), false) &&
        std::strcmp(typeName, "wargear") == 0 &&
        CopyCString(kWargearIconPrefixVa, iconPrefix, static_cast<unsigned>(sizeof(iconPrefix)), false) &&
        std::strcmp(iconPrefix, "icon_wargear/") == 0 &&
        CopyCString(kWargearIconFieldNameVa, iconFieldName, static_cast<unsigned>(sizeof(iconFieldName)), false) &&
        std::strcmp(iconFieldName, "icon_name") == 0 &&
        CopyCString(kWargearTextureRootVa, textureRoot, static_cast<unsigned>(sizeof(textureRoot)), false) &&
        std::strcmp(textureRoot, kTexturePathPrefix) == 0;
}

bool VerifySimEngineAndReadImpl(unsigned* simOut, unsigned* implOut, bool* initializedOut) {
    if (simOut) *simOut = 0u;
    if (implOut) *implOut = 0u;
    if (initializedOut) *initializedOut = false;

    const HMODULE module = GetModuleHandleW(kSimEngineDll);
    if (!module) return false;
    static INIT_ONCE simVerify = INIT_ONCE_STATIC_INIT;
    PVOID verifiedModule = nullptr;
    if (!InitOnceExecuteOnce(&simVerify, VerifySimEngineOnce, module, &verifiedModule) ||
        verifiedModule != module) {
        return false;
    }

    const unsigned sim = reinterpret_cast<unsigned>(module);
    if (!sim || sim > UINT_MAX - kSimManagerInitFlagRva - sizeof(unsigned)) return false;

    if (!MatchesExecutableBytes(sim, sim + kSimLoadAllClearFlagRva, kSimLoadAllClearFlagBytes) ||
        !MatchesExecutableBytes(sim, sim + kSimGetGroupCountRva, kSimGetGroupCountBytes) ||
        !MatchesExecutableBytes(sim, sim + kSimGetFilenameRva, kSimGetFilenameBytes)) {
        return false;
    }

    // Relocation-safe checks for PropertyBagGroupManager::Instance singleton addresses.
    unsigned char op0 = 0u, op1 = 0u, movOp = 0u;
    unsigned flagTarget = 0u, mgrTarget = 0u;
    if (!PageExecutableInImage(sim + kSimInstanceFlagTestRva, sim) ||
        !ReadU8(sim + kSimInstanceFlagTestRva, &op0) || op0 != 0x84u ||
        !ReadU8(sim + kSimInstanceFlagTestRva + 1u, &op1) || op1 != 0x05u ||
        !ReadU32(sim + kSimInstanceFlagTestRva + 2u, &flagTarget) ||
        flagTarget != sim + kSimManagerInitFlagRva ||
        !ReadU8(sim + kSimInstancePtrLoadRva, &movOp) || movOp != 0xB9u ||
        !ReadU32(sim + kSimInstancePtrLoadRva + 1u, &mgrTarget) ||
        mgrTarget != sim + kSimManagerRva) {
        return false;
    }

    unsigned initFlags = 0u;
    if (!ReadU32(sim + kSimManagerInitFlagRva, &initFlags)) return false;
    if (simOut) *simOut = sim;
    if ((initFlags & 1u) == 0u) return true; // not yet constructed; caller defers

    unsigned impl = 0u;
    if (!ReadU32(sim + kSimManagerRva, &impl)) return false;
    if (initializedOut) *initializedOut = true;
    if (implOut) *implOut = impl;
    return true;
}

WargearIconLayout MakeNativeLayout(unsigned pbgmImpl) {
    return {
        pbgmImpl,
        kWargearKeyVa,
        kWargearVtableVa,
        kWargearSize,
        kWargearIconNameOffset,
        kWargearIconNameCapacity,
    };
}

} // namespace

const WargearIconOverride* AuthoredWargearIconOverrides(unsigned* count) {
    if (count) *count = kWargearIconOverrideCount;
    return kWargearIconOverrides;
}

WargearIconSummary ApplyFinalStandWargearIconsInMemory(const WargearIconLayout& layout) {
    return MutateWargearIconsInMemory(layout, false);
}

WargearIconSummary RestoreFinalStandWargearIconsInMemory(const WargearIconLayout& layout) {
    return MutateWargearIconsInMemory(layout, true);
}

bool EnsureFinalStandWargearIcons(unsigned image) {
    AcquireSRWLockExclusive(&g_wargearIconLock);

    unsigned sim = 0u, impl = 0u;
    bool initialized = false;
    if (!VerifySimEngineAndReadImpl(&sim, &impl, &initialized)) {
        ReleaseSRWLockExclusive(&g_wargearIconLock);
        return false;
    }
    if (!initialized || !impl) {
        ReleaseSRWLockExclusive(&g_wargearIconLock);
        return false;
    }
    if (g_appliedPbgmImpl == impl) {
        ReleaseSRWLockExclusive(&g_wargearIconLock);
        return true;
    }
    if (!VerifyGameCodeGuards(image)) {
        ReleaseSRWLockExclusive(&g_wargearIconLock);
        return false;
    }

    const WargearIconSummary result = ApplyFinalStandWargearIconsInMemory(MakeNativeLayout(impl));
    if (result.status == WargearIconStatus::kApplied) {
        g_appliedPbgmImpl = impl;
        ReleaseSRWLockExclusive(&g_wargearIconLock);
        return true;
    }
    ReleaseSRWLockExclusive(&g_wargearIconLock);
    return false;
}

bool RestoreFinalStandWargearIcons(unsigned image) {
    AcquireSRWLockExclusive(&g_wargearIconLock);

    unsigned sim = 0u, impl = 0u;
    bool initialized = false;
    if (!VerifyGameCodeGuards(image) || !VerifySimEngineAndReadImpl(&sim, &impl, &initialized) ||
        !initialized || !impl) {
        g_appliedPbgmImpl = 0u;
        ReleaseSRWLockExclusive(&g_wargearIconLock);
        return false;
    }

    const WargearIconSummary result = RestoreFinalStandWargearIconsInMemory(MakeNativeLayout(impl));
    if (result.status == WargearIconStatus::kApplied) {
        g_appliedPbgmImpl = 0u;
        ReleaseSRWLockExclusive(&g_wargearIconLock);
        return true;
    }
    ReleaseSRWLockExclusive(&g_wargearIconLock);
    return false;
}

} // namespace lss::final_stand
