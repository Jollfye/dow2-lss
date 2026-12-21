#include "native_hero_roster.h"

#include "../../../runtime/game_image/native_memory_guard.h"
#include <limits.h>
#include <string.h>

namespace lss::dow2 {
namespace {

constexpr unsigned kPopulateHeroRosterRva = 0x00047250u;
constexpr unsigned kReleaseHeroRosterRva = 0x0004A721u;
constexpr unsigned kReleaseUnwindRva = 0x00AD01D9u;
constexpr unsigned kHeroCatalogueGetterRva = 0x000458A4u;
constexpr unsigned kHeroCatalogueGetterRetRva = 0x000458DEu;

using GetHeroCatalogue = unsigned (__cdecl *)();

struct NativeRosterRange {
    unsigned begin;
    unsigned end;
    unsigned limit;
};

using PopulateRoster = bool (__thiscall *)(NativeRosterRange*);
using ReleaseRoster = void (__stdcall *)(NativeRosterRange*);

struct ScopedNativeRoster {
    ReleaseRoster release;
    NativeRosterRange range = {};

    explicit ScopedNativeRoster(ReleaseRoster r) : release(r) {}
    ~ScopedNativeRoster() { release(&range); }
    ScopedNativeRoster(const ScopedNativeRoster&) = delete;
    ScopedNativeRoster& operator=(const ScopedNativeRoster&) = delete;
};

bool MatchesRosterRoutine(unsigned image, unsigned address, const unsigned char* bytes, unsigned length) {
    return address <= UINT_MAX - length && native_memory::PageExecutableInImage(address, image) &&
        native_memory::PageCovers(address, length) &&
        memcmp(reinterpret_cast<const void*>(address), bytes, length) == 0;
}

} // namespace

NativeBlueprintFilename ResolveNativeBlueprintFilename(unsigned imageBase) {
    if (!imageBase || imageBase > UINT_MAX - kNativeHeroGetFilenameIatRva - sizeof(unsigned)) return nullptr;
    unsigned address = 0u;
    const unsigned sim = reinterpret_cast<unsigned>(GetModuleHandleW(L"SimEngine.dll"));
    if (!native_memory::ReadU32(imageBase + kNativeHeroGetFilenameIatRva, &address) ||
        !native_memory::PageExecutableInImage(address, sim)) return nullptr;
    return reinterpret_cast<NativeBlueprintFilename>(address);
}

bool CopyNativeHeroFilename(unsigned address, char* out, unsigned capacity) {
    return native_memory::CopyCString(address, out, capacity, false);
}

lss::ui::HeroSelectionRowRead ReadNativeHeroSelectorRow(void* context, unsigned index,
                                                    lss::ui::HeroSelectionCopiedRow* row) {
    using lss::ui::HeroSelectionRowRead;
    if (!context || !row || index >= kNativeHeroSelectorCapacity)
        return HeroSelectionRowRead::SelectorRowUnreadable;
    *row = {};
    const auto& source = *static_cast<const NativeHeroSelectorRows*>(context);
    const unsigned offset = index * kNativeHeroSelectorRecordStride + kNativeHeroSelectorPbgOffset;
    unsigned pbg = 0u;
    if (!source.begin || source.begin > UINT_MAX - offset - sizeof(pbg) ||
        !native_memory::ReadU32(source.begin + offset, &pbg)) return HeroSelectionRowRead::SelectorRowUnreadable;
    if (!pbg || !source.filenameGetter || pbg > UINT_MAX - sizeof(pbg) ||
        !native_memory::PageCovers(pbg, sizeof(pbg)))
        return HeroSelectionRowRead::FilenamePbgUnreadable;

    row->pbg = pbg;
    const auto filename = reinterpret_cast<NativeBlueprintFilename>(source.filenameGetter)(reinterpret_cast<void*>(pbg));
    row->filenameAddress = reinterpret_cast<unsigned>(filename);
    return CopyNativeHeroFilename(row->filenameAddress, row->filename, sizeof(row->filename))
        ? HeroSelectionRowRead::Copied : HeroSelectionRowRead::FilenameCopyFailed;
}

bool CopyNativeHeroRoster(unsigned imageBase, lss::ui::HeroSelectionCopiedRow* rows,
                          unsigned capacity, unsigned* count) {
    if (!count) return false;
    *count = 0u;
    if (!rows || !capacity || capacity > kNativeHeroSelectorCapacity || !imageBase ||
        imageBase > UINT_MAX - kNativeHeroGetFilenameIatRva - sizeof(unsigned)) return false;

    constexpr unsigned char populateBytes[] = {
        0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8, 0x64, 0xA1, 0, 0, 0, 0, 0x6A, 0xFF, 0x68
    };
    unsigned char releaseBytes[] = {0xB8, 0, 0, 0, 0, 0xE8, 0xA9, 0x07, 0x96, 0, 0x56, 0x8B};
    const unsigned unwind = imageBase + kReleaseUnwindRva;
    memcpy(releaseBytes + 1, &unwind, sizeof(unwind));
    const unsigned populate = imageBase + kPopulateHeroRosterRva;
    const unsigned release = imageBase + kReleaseHeroRosterRva;
    if (!MatchesRosterRoutine(imageBase, populate, populateBytes, sizeof(populateBytes)) ||
        !MatchesRosterRoutine(imageBase, release, releaseBytes, sizeof(releaseBytes))) return false;

    const auto filenameGetter = ResolveNativeBlueprintFilename(imageBase);
    if (!filenameGetter) return false;

    constexpr unsigned char catalogueBytes[] = {0x53u, 0x56u, 0x57u, 0x8Bu, 0x3Du, 0x30u};
    constexpr unsigned char catalogueRetByte[] = {0xC3u};
    const unsigned catalogueGetter = imageBase + kHeroCatalogueGetterRva;
    const unsigned catalogueRet = imageBase + kHeroCatalogueGetterRetRva;
    if (!MatchesRosterRoutine(imageBase, catalogueGetter, catalogueBytes, sizeof(catalogueBytes)) ||
        !MatchesRosterRoutine(imageBase, catalogueRet, catalogueRetByte, sizeof(catalogueRetByte))) {
        return false;
    }
    const unsigned catalogue = reinterpret_cast<GetHeroCatalogue>(catalogueGetter)();
    unsigned catBegin = 0u;
    unsigned catEnd = 0u;
    if (!catalogue || !native_memory::PageCovers(catalogue, 12u) ||
        !native_memory::ReadU32(catalogue + 4u, &catBegin) ||
        !native_memory::ReadU32(catalogue + 8u, &catEnd) ||
        !catBegin || catBegin >= catEnd) {
        return false;
    }

    ScopedNativeRoster native{reinterpret_cast<ReleaseRoster>(release)};
    if (!reinterpret_cast<PopulateRoster>(populate)(&native.range)) return false;
    const auto& range = native.range;
    if (!range.begin || range.begin >= range.end || range.end > range.limit) return false;
    const unsigned bytes = range.end - range.begin;
    const unsigned nativeCount = bytes / kNativeHeroSelectorRecordStride;
    if ((bytes % kNativeHeroSelectorRecordStride) || nativeCount > capacity) return false;

    NativeHeroSelectorRows source = {range.begin, reinterpret_cast<unsigned>(filenameGetter)};
    for (unsigned index = 0u; index < nativeCount; ++index) {
        if (ReadNativeHeroSelectorRow(&source, index, &rows[index]) != lss::ui::HeroSelectionRowRead::Copied)
            return false;
    }
    *count = nativeCount;
    return true;
}

} // namespace lss::dow2
