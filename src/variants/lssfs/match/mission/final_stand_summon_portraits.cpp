#include "final_stand_summon_portraits.h"

#include "../../../../adapters/dow2/runtime/game_image/native_memory_guard.h"
#include "../../../../adapters/dow2/runtime/game_image/verified_game_image.h"
#include "../../../../bootstrap/verification/supported_game.h"
#include "../../../../core/model/heroes/blueprint_identity.h"
#include "../../../../utils/windows_sha256.h"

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
const unsigned kSquadUiExtKeyCheckVa = 0x00412CC3u;
const unsigned char kSquadUiExtKeyCheckBytes[12] = {
    0x81, 0x38, 0xA4, 0x1A, 0x30, 0x01, 0x74, 0x07, 0x83, 0xC0, 0x08, 0x3B
};
const unsigned kSquadUiExtIconLoadVa = 0x007FF916u;
const unsigned char kSquadUiExtIconLoadBytes[29] = {
    0x68, 0x00, 0x01, 0x00, 0x00, 0x8D, 0x96, 0x78, 0x02, 0x00, 0x00, 0x52,
    0x68, 0x74, 0x5D, 0x08, 0x01, 0x68, 0xD0, 0x08, 0x0D, 0x01, 0x53, 0xFF,
    0x15, 0x64, 0x83, 0xF8, 0x00
};
const unsigned kSquadUiExtDecoratorLoadVa = 0x007FFB36u;
const unsigned char kSquadUiExtDecoratorLoadBytes[29] = {
    0x68, 0x00, 0x01, 0x00, 0x00, 0x8D, 0x8E, 0x78, 0x03, 0x00, 0x00, 0x51,
    0x68, 0x74, 0x5D, 0x08, 0x01, 0x68, 0xDC, 0x08, 0x0D, 0x01, 0x53, 0xFF,
    0x15, 0x64, 0x83, 0xF8, 0x00
};
const unsigned kSquadUiExtVtableStoreVa = 0x00800D56u;
const unsigned char kSquadUiExtVtableStoreBytes[6] = {
    0xC7, 0x06, 0xF8, 0x34, 0x0D, 0x01
};
const unsigned kSquadUiExtTypeKeyGetterVa = 0x00800A00u;
const unsigned char kSquadUiExtTypeKeyGetterBytes[6] = {
    0xB8, 0xA4, 0x1A, 0x30, 0x01, 0xC3
};
const unsigned kSquadUiExtKeySlotVa = 0x01301AA4u;
const unsigned char kSquadUiExtKeySlotBytes[4] = {
    0x84, 0x33, 0x0D, 0x01
};

constexpr unsigned kSquadUiExtKeyVa = 0x01301AA4u;
constexpr unsigned kSquadUiExtTypeNameVa = 0x010D3384u;
constexpr unsigned kSquadUiExtVtableVa = 0x010D34F8u;
constexpr unsigned kSquadUiExtSize = 0x5B0u;
constexpr unsigned kSquadUiExtIconNameOffset = 0x278u;
constexpr unsigned kSquadUiExtIconNameCapacity = 0x100u;
constexpr unsigned kSquadUiExtDecoratorNameOffset = 0x378u;
constexpr unsigned kSquadUiExtDecoratorNameCapacity = 0x100u;
constexpr unsigned kSquadUiExtTextureRootOffset = 0x47Cu;
constexpr unsigned kSquadUiExtChapterOverridesBeginOffset = 0x5A4u;
constexpr unsigned kSquadUiExtChapterOverridesEndOffset = 0x5A8u;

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
constexpr unsigned kSbpsGroupType = 1u;
constexpr unsigned kVectorBytes = 12u;
constexpr unsigned kMaxSbpsCount = 262144u;
constexpr unsigned kPbgStructBytes = 0x58u;
constexpr unsigned kPbgFilenameOffset = 0x00u;
constexpr unsigned kPbgPropertiesOffset = 0x0Cu;
constexpr unsigned kPbgPropertyCountOffset = 0x10u;
constexpr unsigned kPbgTypeOffset = 0x4Cu;
constexpr unsigned kPbgLoadedOffset = 0x55u;
constexpr unsigned kMaxBagProperties = 64u;

constexpr SummonPortraitOverride kSummonPortraitOverrides[] = {
    {"sbps\\core\\race_necron\\survive\\necron_nightbringer", "necron_overlord", "fs_nightbringer", nullptr, nullptr},
    {"sbps\\core\\race_tau\\kroot_protector", "eld_banshee", "tau_kroot", nullptr, nullptr},
    {"sbps\\core\\race_necron\\survive\\immortals", "necron_flayedone", "necron_immortal", nullptr, nullptr},
    {"sbps\\core\\race_necron\\survive\\warriors", "necron_flayedone", "necron_warrior", nullptr, nullptr},
    {"sbps\\core\\race_eldar\\ranger_elite", "eld_ranger", "eld_ranger", "", "eld_ranger"},
    {"sbps\\core\\race_eldar\\survive\\ranger_protector", "eld_ranger", "eld_ranger", "", "eld_ranger"},
    {"sbps\\core\\race_eldar\\ranger", "eld_ranger", "eld_ranger", "", "eld_ranger"},
};
constexpr unsigned kSummonPortraitOverrideCount =
    static_cast<unsigned>(sizeof(kSummonPortraitOverrides) / sizeof(kSummonPortraitOverrides[0]));

struct NativePropertyEntry {
    unsigned key;
    unsigned value;
};

struct NativePtrVector {
    unsigned begin;
    unsigned count;
};

struct VerifiedCandidate {
    unsigned squadUiExt;
    bool patchIcon;
    bool patchDecorator;
    bool alreadyDesired;
};

SRWLOCK g_portraitLock = SRWLOCK_INIT;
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

bool HasValidatedTextureRootPrefix(const char* text) {
    if (!text) return false;
    const size_t len = std::strlen(text);
    if (len < 6u) return false;
    return _strnicmp(text, "DATA:", 5u) == 0 && text[len - 1u] == '/';
}

bool RangesOverlap(unsigned offsetA, unsigned sizeA, unsigned offsetB, unsigned sizeB) {
    return offsetA < offsetB + sizeB && offsetB < offsetA + sizeA;
}

bool ValidateLayoutConfig(const SummonPortraitLayout& layout) {
    if (!layout.squadUiExtKey || !layout.squadUiExtVtable || layout.squadUiExtSize < 0x10u) return false;
    if (!layout.iconNameCapacity || layout.iconNameCapacity > 0x400u) return false;
    if (layout.decoratorNameCapacity < 2u || layout.decoratorNameCapacity > 0x400u) return false;
    if (layout.iconNameOffset > layout.squadUiExtSize ||
        layout.iconNameCapacity > layout.squadUiExtSize - layout.iconNameOffset) return false;
    if (layout.decoratorNameOffset > layout.squadUiExtSize ||
        layout.decoratorNameCapacity > layout.squadUiExtSize - layout.decoratorNameOffset) return false;
    if (RangesOverlap(layout.iconNameOffset, layout.iconNameCapacity,
                      layout.decoratorNameOffset, layout.decoratorNameCapacity)) return false;
    if (layout.textureRootOffset >= layout.squadUiExtSize) return false;
    if (layout.chapterOverridesBeginOffset > layout.squadUiExtSize - sizeof(unsigned) ||
        layout.chapterOverridesEndOffset > layout.squadUiExtSize - sizeof(unsigned)) return false;
    return true;
}

bool ValidateStringFieldPatch(unsigned structBase,
                              unsigned offset,
                              unsigned capacity,
                              const char* stockValue,
                              const char* targetValue,
                              bool restore,
                              bool allowEmpty,
                              bool* needsPatchOut) {
    if (needsPatchOut) *needsPatchOut = false;
    if (!stockValue || !targetValue) return false;

    char current[0x100] = {};
    const unsigned cap = capacity < sizeof(current) ? capacity : static_cast<unsigned>(sizeof(current));
    if (!CopyCString(structBase + offset, current, cap, allowEmpty)) return false;

    const char* desired = restore ? stockValue : targetValue;
    const char* other = restore ? targetValue : stockValue;
    const size_t desiredLen = std::strlen(desired);
    if ((!allowEmpty && desiredLen == 0u) || desiredLen >= capacity) return false;

    if (std::strcmp(current, desired) == 0) {
        return true;
    }
    if (std::strcmp(current, other) != 0) {
        return false; // unexpected stock value -> fail closed
    }
    if (needsPatchOut) *needsPatchOut = true;
    return true;
}

void WriteFixedCString(unsigned structBase, unsigned offset, unsigned capacity, const char* value) {
    auto* dst = reinterpret_cast<char*>(structBase + offset);
    const size_t len = std::strlen(value);
    std::memset(dst, 0, capacity);
    if (len > 0u) {
        std::memcpy(dst, value, len);
    }
}

bool ReadSbpsVector(unsigned pbgmImpl, NativePtrVector* out, bool* emptyOut) {
    if (out) *out = {0u, 0u};
    if (emptyOut) *emptyOut = false;

    unsigned rows = 0u;
    if (!ReadU32(pbgmImpl + kPbgmGroupsTableOffset, &rows)) return false;
    if (!rows) {
        if (emptyOut) *emptyOut = true;
        return true;
    }
    if (rows > UINT_MAX - (kSbpsGroupType + 1u) * kVectorBytes) return false;

    const unsigned vecAddr = rows + kSbpsGroupType * kVectorBytes;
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
    if (count > kMaxSbpsCount || !RangeReadable(begin, bytes)) return false;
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

SummonPortraitSummary MutateSummonPortraitsInMemory(const SummonPortraitLayout& layout, bool restore) {
    SummonPortraitSummary summary = {SummonPortraitStatus::kRefusedLayout, 0u, 0u, 0u};
    if (!ValidateLayoutConfig(layout)) return summary;
    if (!layout.pbgmImpl) {
        summary.status = SummonPortraitStatus::kDeferredLoading;
        return summary;
    }
    if (!RangeReadable(layout.pbgmImpl, kPbgmImplMinBytes)) return summary;

    unsigned char isLoading = 1u;
    if (!ReadU8(layout.pbgmImpl + kPbgmIsLoadingOffset, &isLoading)) return summary;
    if (isLoading != 0u) {
        summary.status = SummonPortraitStatus::kDeferredLoading;
        return summary;
    }

    NativePtrVector sbps = {};
    bool sbpsEmpty = false;
    if (!ReadSbpsVector(layout.pbgmImpl, &sbps, &sbpsEmpty)) return summary;
    if (sbpsEmpty) {
        summary.status = SummonPortraitStatus::kDeferredLoading;
        return summary;
    }

    VerifiedCandidate candidates[kSummonPortraitOverrideCount] = {};
    bool matched[kSummonPortraitOverrideCount] = {};
    unsigned matchedCount = 0u;

    for (unsigned i = 0u; i < sbps.count; ++i) {
        unsigned group = 0u;
        if (!ReadU32(sbps.begin + i * sizeof(unsigned), &group) || !group ||
            !RangeReadable(group, kPbgStructBytes)) {
            return summary;
        }
        unsigned type = 0u;
        unsigned char loaded = 0u;
        if (!ReadU32(group + kPbgTypeOffset, &type) || type != kSbpsGroupType ||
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

        unsigned matchIndex = kSummonPortraitOverrideCount;
        for (unsigned k = 0u; k < kSummonPortraitOverrideCount; ++k) {
            if (SameBlueprint(filename, kSummonPortraitOverrides[k].blueprint)) {
                matchIndex = k;
                break;
            }
        }
        if (matchIndex == kSummonPortraitOverrideCount) continue;
        if (matched[matchIndex]) return summary; // duplicate SBPs blueprint

        unsigned ext = 0u;
        if (!FindUniqueGroupProperty(group, layout.squadUiExtKey, &ext) ||
            !PageWritable(ext, layout.squadUiExtSize)) {
            return summary;
        }

        unsigned vtable = 0u;
        unsigned chapterBegin = 0u;
        unsigned chapterEnd = 0u;
        if (!ReadU32(ext, &vtable) || vtable != layout.squadUiExtVtable ||
            !ReadU32(ext + layout.chapterOverridesBeginOffset, &chapterBegin) ||
            !ReadU32(ext + layout.chapterOverridesEndOffset, &chapterEnd) ||
            chapterBegin != chapterEnd) {
            return summary;
        }

        char textureRoot[0x100] = {};
        const unsigned textureRootCap = (layout.squadUiExtSize - layout.textureRootOffset) < sizeof(textureRoot)
            ? (layout.squadUiExtSize - layout.textureRootOffset)
            : static_cast<unsigned>(sizeof(textureRoot));
        if (!CopyCString(ext + layout.textureRootOffset, textureRoot, textureRootCap, false) ||
            !HasValidatedTextureRootPrefix(textureRoot)) {
            return summary;
        }

        const SummonPortraitOverride& spec = kSummonPortraitOverrides[matchIndex];
        bool patchIcon = false;
        if (!ValidateStringFieldPatch(ext, layout.iconNameOffset, layout.iconNameCapacity,
                                      spec.stockIcon, spec.targetIcon, restore, false, &patchIcon)) {
            return summary;
        }

        bool patchDecorator = false;
        if (spec.stockDecorator || spec.targetDecorator) {
            if (!ValidateStringFieldPatch(ext, layout.decoratorNameOffset, layout.decoratorNameCapacity,
                                          spec.stockDecorator, spec.targetDecorator, restore, true, &patchDecorator)) {
                return summary;
            }
        }

        matched[matchIndex] = true;
        candidates[matchIndex] = {ext, patchIcon, patchDecorator, !patchIcon && !patchDecorator};
        ++matchedCount;
    }

    summary.matchedCount = matchedCount;
    if (matchedCount != kSummonPortraitOverrideCount) return summary;

    // Atomic commit phase: all target blueprints & SquadUIExt structs passed every guard.
    for (unsigned k = 0u; k < kSummonPortraitOverrideCount; ++k) {
        if (candidates[k].alreadyDesired) {
            ++summary.alreadyDesiredCount;
            continue;
        }
        const SummonPortraitOverride& spec = kSummonPortraitOverrides[k];
        if (candidates[k].patchIcon) {
            const char* desiredIcon = restore ? spec.stockIcon : spec.targetIcon;
            WriteFixedCString(candidates[k].squadUiExt, layout.iconNameOffset, layout.iconNameCapacity, desiredIcon);
        }
        if (candidates[k].patchDecorator) {
            const char* desiredDecorator = restore ? spec.stockDecorator : spec.targetDecorator;
            WriteFixedCString(candidates[k].squadUiExt, layout.decoratorNameOffset,
                              layout.decoratorNameCapacity, desiredDecorator);
        }
        ++summary.patchedCount;
    }

    summary.status = SummonPortraitStatus::kApplied;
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
    if (!MatchesExecutableBytes(image, kSquadUiExtKeyCheckVa, kSquadUiExtKeyCheckBytes) ||
        !MatchesExecutableBytes(image, kSquadUiExtIconLoadVa, kSquadUiExtIconLoadBytes) ||
        !MatchesExecutableBytes(image, kSquadUiExtDecoratorLoadVa, kSquadUiExtDecoratorLoadBytes) ||
        !MatchesExecutableBytes(image, kSquadUiExtVtableStoreVa, kSquadUiExtVtableStoreBytes) ||
        !MatchesExecutableBytes(image, kSquadUiExtTypeKeyGetterVa, kSquadUiExtTypeKeyGetterBytes) ||
        !MatchesReadableBytes(kSquadUiExtKeySlotVa, kSquadUiExtKeySlotBytes)) {
        return false;
    }
    char typeName[32] = {};
    return CopyCString(kSquadUiExtTypeNameVa, typeName, static_cast<unsigned>(sizeof(typeName)), false) &&
        std::strcmp(typeName, "squad_ui_ext") == 0;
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

SummonPortraitLayout MakeNativeLayout(unsigned pbgmImpl) {
    return {
        pbgmImpl,
        kSquadUiExtKeyVa,
        kSquadUiExtVtableVa,
        kSquadUiExtSize,
        kSquadUiExtIconNameOffset,
        kSquadUiExtIconNameCapacity,
        kSquadUiExtDecoratorNameOffset,
        kSquadUiExtDecoratorNameCapacity,
        kSquadUiExtTextureRootOffset,
        kSquadUiExtChapterOverridesBeginOffset,
        kSquadUiExtChapterOverridesEndOffset,
    };
}

} // namespace

const SummonPortraitOverride* AuthoredSummonPortraitOverrides(unsigned* count) {
    if (count) *count = kSummonPortraitOverrideCount;
    return kSummonPortraitOverrides;
}

SummonPortraitSummary ApplyFinalStandSummonPortraitsInMemory(const SummonPortraitLayout& layout) {
    return MutateSummonPortraitsInMemory(layout, false);
}

SummonPortraitSummary RestoreFinalStandSummonPortraitsInMemory(const SummonPortraitLayout& layout) {
    return MutateSummonPortraitsInMemory(layout, true);
}

bool EnsureFinalStandSummonPortraits(unsigned image) {
    AcquireSRWLockExclusive(&g_portraitLock);

    unsigned sim = 0u, impl = 0u;
    bool initialized = false;
    if (!VerifySimEngineAndReadImpl(&sim, &impl, &initialized)) {
        ReleaseSRWLockExclusive(&g_portraitLock);
        return false;
    }
    if (!initialized || !impl) {
        ReleaseSRWLockExclusive(&g_portraitLock);
        return false;
    }
    if (g_appliedPbgmImpl == impl) {
        ReleaseSRWLockExclusive(&g_portraitLock);
        return true;
    }
    if (!VerifyGameCodeGuards(image)) {
        ReleaseSRWLockExclusive(&g_portraitLock);
        return false;
    }

    const SummonPortraitSummary result = ApplyFinalStandSummonPortraitsInMemory(MakeNativeLayout(impl));
    if (result.status == SummonPortraitStatus::kApplied) {
        g_appliedPbgmImpl = impl;
        ReleaseSRWLockExclusive(&g_portraitLock);
        return true;
    }
    ReleaseSRWLockExclusive(&g_portraitLock);
    return false;
}

bool RestoreFinalStandSummonPortraits(unsigned image) {
    AcquireSRWLockExclusive(&g_portraitLock);

    unsigned sim = 0u, impl = 0u;
    bool initialized = false;
    if (!VerifyGameCodeGuards(image) || !VerifySimEngineAndReadImpl(&sim, &impl, &initialized) ||
        !initialized || !impl) {
        g_appliedPbgmImpl = 0u;
        ReleaseSRWLockExclusive(&g_portraitLock);
        return false;
    }

    const SummonPortraitSummary result = RestoreFinalStandSummonPortraitsInMemory(MakeNativeLayout(impl));
    if (result.status == SummonPortraitStatus::kApplied) {
        g_appliedPbgmImpl = 0u;
        ReleaseSRWLockExclusive(&g_portraitLock);
        return true;
    }
    ReleaseSRWLockExclusive(&g_portraitLock);
    return false;
}

} // namespace lss::final_stand
