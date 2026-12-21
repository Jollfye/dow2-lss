#include "native_host_profile_identity.h"

#include <windows.h>

namespace lss { namespace dow2 {
namespace {

constexpr unsigned kImageBase = 0x00400000u;
constexpr unsigned kType7AccessorRva = 0x000458A4u; // GetGroup(7, 0), cdecl
constexpr unsigned char kType7AccessorBytes[] = {0x53, 0x56, 0x57, 0x8B, 0x3D, 0x30};
constexpr unsigned kType7AccessorRetRva = 0x000458DEu;
constexpr unsigned char kType7AccessorRetBytes[] = {0xC3};
constexpr unsigned kType7BeginOffset = 0x04u;
constexpr unsigned kType7EndOffset = 0x08u;
constexpr unsigned kType7PageStride = 0x880u;
constexpr unsigned kType7PageKeyOffset = 0x00u;

bool AddOffset(unsigned base, unsigned offset, unsigned* out) {
    if (!base || !out || base > 0xFFFFFFFFu - offset) return false;
    *out = base + offset;
    return true;
}

bool BytesMatch(unsigned address, const unsigned char* expected, unsigned length) {
    if (!LoadingRangeReadable(address, length)) return false;
    const auto* bytes = reinterpret_cast<const unsigned char*>(static_cast<ULONG_PTR>(address));
    for (unsigned i = 0; i < length; ++i) {
        if (bytes[i] != expected[i]) return false;
    }
    return true;
}

bool ReadDword(unsigned address, unsigned* out) {
    if (!LoadingRangeReadable(address, sizeof(*out))) return false;
    *out = *reinterpret_cast<const unsigned*>(static_cast<ULONG_PTR>(address));
    return true;
}

using GetGroup = unsigned (__cdecl *)(int, int);

struct Type7Pages {
    GetGroup getGroup;
    unsigned group;
    unsigned begin;
    unsigned end;
    unsigned count;

    bool StillCurrent() const {
        unsigned currentBegin = 0u, currentEnd = 0u;
        return getGroup(7, 0) == group &&
            ReadDword(group + kType7BeginOffset, &currentBegin) &&
            ReadDword(group + kType7EndOffset, &currentEnd) &&
            begin == currentBegin && end == currentEnd;
    }

    bool ReadKey(unsigned index, unsigned* key) const {
        return index < count && ReadDword(begin + index * kType7PageStride + kType7PageKeyOffset, key);
    }
};

const char* ReadType7Pages(unsigned image, Type7Pages* pages, HostCardType7Diagnostics* diagnostics) {
    if (image != kImageBase) return "type7_image_base_mismatch";
    if (!BytesMatch(image + kType7AccessorRva, kType7AccessorBytes, sizeof(kType7AccessorBytes)) ||
        !BytesMatch(image + kType7AccessorRetRva, kType7AccessorRetBytes, sizeof(kType7AccessorRetBytes)))
        return "type7_accessor_signature";

    pages->getGroup = reinterpret_cast<GetGroup>(image + kType7AccessorRva);
    pages->group = pages->getGroup(7, 0);
    unsigned beginVa = 0u, endVa = 0u;
    if (!AddOffset(pages->group, kType7BeginOffset, &beginVa) ||
        !AddOffset(pages->group, kType7EndOffset, &endVa) ||
        !ReadDword(beginVa, &pages->begin) || !ReadDword(endVa, &pages->end))
        return "type7_group_header_unreadable";
    if (diagnostics) {
        diagnostics->group = pages->group;
        diagnostics->pageBegin = pages->begin;
        diagnostics->pageEnd = pages->end;
    }
    if (pages->begin < 0x10000u || pages->end <= pages->begin ||
        (pages->end - pages->begin) % kType7PageStride != 0u)
        return "type7_group_bounds_invalid";
    const unsigned span = pages->end - pages->begin;
    pages->count = span / kType7PageStride;
    if (diagnostics) diagnostics->pageCount = pages->count;
    if (pages->count > kHostCardType7MaxPages) return "type7_page_cap";
    return LoadingRangeReadable(pages->begin, span) ? nullptr : "type7_group_span_unreadable";
}

} // namespace

bool LoadingRangeReadable(unsigned address, unsigned length) {
    if (!address || !length) return false;
    while (length > 0u) {
        MEMORY_BASIC_INFORMATION page;
        const auto* location = reinterpret_cast<const void*>(static_cast<ULONG_PTR>(address));
        if (VirtualQuery(location, &page, sizeof(page)) != sizeof(page))
            return false;
        if (page.State != MEM_COMMIT) return false;
        const DWORD protection = page.Protect;
        if (protection & (PAGE_NOACCESS | PAGE_GUARD)) return false;
        if (!(protection & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                            PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
            return false;
        const unsigned available = static_cast<unsigned>(page.RegionSize) -
            (address - static_cast<unsigned>(reinterpret_cast<ULONG_PTR>(page.BaseAddress)));
        if (available == 0u) return false;
        if (available >= length) return true;
        address += available;
        length -= available;
    }
    return true;
}

// 0x004A06A5 reads the row slot's hero ID and 0x004A06C1 indexes the type-7
// page array with it. The selected record supplies the PBG pointer that matches
// [page+0] (GameState's CwPageSample::key). The gear-item ordinal lookup at
// 0x00835720 uses a different catalogue.
bool ResolveNativeType7HeroId(unsigned verifiedImageBase, unsigned nativePbg,
                              unsigned* heroIdOut, unsigned* groupCountOut,
                              HostCardType7Diagnostics* diagnostics,
                              const char** reasonOut) {
    if (diagnostics) ZeroMemory(diagnostics, sizeof(*diagnostics));
    if (reasonOut) *reasonOut = "type7_mapping_unavailable";
    if (!heroIdOut || !groupCountOut || nativePbg < 0x10000u) {
        if (reasonOut) *reasonOut = "type7_mapping_arguments_invalid";
        return false;
    }
    Type7Pages pages = {};
    if (const char* reason = ReadType7Pages(verifiedImageBase, &pages, diagnostics)) {
        if (reasonOut) *reasonOut = reason;
        return false;
    }

    unsigned matches = 0u, heroId = 0xFFFFFFFFu;
    for (unsigned pageIndex = 0u; pageIndex < pages.count; ++pageIndex) {
        unsigned pageKey = 0u;
        if (!pages.ReadKey(pageIndex, &pageKey)) {
            if (diagnostics) {
                diagnostics->pageKeysRead = pageIndex;
                diagnostics->matches = matches;
            }
            if (reasonOut) *reasonOut = "type7_page_key_unreadable";
            return false;
        }
        if (diagnostics) {
            ++diagnostics->pageKeysRead;
            if (diagnostics->sampleCount < kHostCardType7MaxPages) {
                HostCardType7PageSample* sample =
                    &diagnostics->samples[diagnostics->sampleCount++];
                sample->pageIndex = pageIndex;
                sample->pageKey = pageKey;
            } else {
                ++diagnostics->samplesOmitted;
            }
        }
        if (pageKey == nativePbg) {
            ++matches;
            heroId = pageIndex;
            if (matches > 1u) {
                if (diagnostics) diagnostics->matches = matches;
                if (reasonOut) *reasonOut = "type7_sbp_ambiguous";
                return false;
            }
        }
    }
    if (diagnostics) diagnostics->matches = matches;

    if (!pages.StillCurrent()) {
        if (reasonOut) *reasonOut = "type7_group_changed_during_read";
        return false;
    }
    if (matches != 1u || heroId >= pages.count) {
        if (reasonOut) *reasonOut = matches == 0u ? "type7_sbp_no_match" : "type7_sbp_ambiguous";
        return false;
    }

    unsigned matchedPageKeyAgain = 0u;
    if (!pages.ReadKey(heroId, &matchedPageKeyAgain)) {
        if (reasonOut) *reasonOut = "type7_page_key_unreadable";
        return false;
    }
    if (matchedPageKeyAgain != nativePbg) {
        if (reasonOut) *reasonOut = "type7_page_key_changed_during_read";
        return false;
    }
    if (!pages.StillCurrent()) {
        if (reasonOut) *reasonOut = "type7_group_changed_during_read";
        return false;
    }
    *heroIdOut = heroId;
    *groupCountOut = pages.count;
    if (reasonOut) *reasonOut = "native_type7_page_key_match";
    return true;
}

unsigned ReadNativeType7HeroPbg(unsigned image, unsigned heroId) {
    Type7Pages pages = {};
    unsigned pbg = 0u;
    return !ReadType7Pages(image, &pages, nullptr) && pages.ReadKey(heroId, &pbg) &&
        pages.StillCurrent() ? pbg : 0u;
}

bool CopyNativeType7HeroPages(unsigned image, unsigned (&keys)[kHostCardType7MaxPages], unsigned* count) {
    if (!count) return false;
    *count = 0u;
    Type7Pages pages = {};
    if (ReadType7Pages(image, &pages, nullptr)) return false;
    for (unsigned i = 0u; i < pages.count; ++i)
        if (!pages.ReadKey(i, &keys[i])) return false;
    if (!pages.StillCurrent()) return false;
    *count = pages.count;
    return true;
}

} } // namespace lss::dow2
