#include "native_last_stand_wargear.h"

#include "../../../../core/model/heroes/blueprint_identity.h"
#include "../../../../utils/windows_sha256.h"
#include "../../runtime/game_image/native_memory_guard.h"
#include "../hero_selection/roster/native_hero_roster.h"

#include <limits.h>
#include <string.h>

namespace lss::dow2 {
namespace {

using native_memory::RangeReadable;
using native_memory::ReadU32;

constexpr unsigned kImageBase = 0x00400000u;
constexpr char kSimSha256[] = LSS_SUPPORTED_SIM_ENGINE_SHA256;
constexpr unsigned kSimFilenameRva = 0xC840u;
constexpr unsigned kSimManagerRva = 0x897A4u;
constexpr unsigned kFallbackGroupId = 0x7FFFFFFFu;
constexpr unsigned kHeroType = 1u;
constexpr unsigned kTuningType = 7u;
constexpr unsigned kWargearType = 0x15u;
constexpr unsigned kCataloguePropertyRva = 0x00F01ACCu;
constexpr unsigned kWargearPropertyRva = 0x00F01A8Cu;
constexpr unsigned kCataloguePageStride = 0x880u;
constexpr unsigned kVectorBytes = 12u;
constexpr unsigned kTooltipRootRva = 0x00F35088u;
constexpr unsigned kTooltipManagerOffset = 0x28u;
constexpr unsigned kTooltipShowRva = 0x006E22E0u;
constexpr unsigned kTooltipHideRva = 0x006E2190u;
constexpr unsigned kEmptyLocStringImportRva = 0x00B874A4u;

struct NativeVector {
    unsigned begin;
    unsigned count;
};

struct NativeProperty {
    unsigned key;
    unsigned value;
};

bool VerifiedGame(unsigned image, const InventoryWargearImage* inventory = nullptr) {
    if (image != kImageBase) return false;
    if (inventory) return inventory->Matches(image);
    InventoryWargearImage current;
    return current.Bind(image, GetCurrentThreadId());
}

template <size_t N>
bool CodeMatches(unsigned image, unsigned address, const unsigned char (&bytes)[N]) {
    return native_memory::PageExecutableInImage(address, image) && native_memory::PageCovers(address, N) &&
        memcmp(reinterpret_cast<const void*>(address), bytes, N) == 0;
}

BOOL CALLBACK VerifySimImage(PINIT_ONCE, PVOID module, PVOID* result) {
    wchar_t path[MAX_PATH];
    const DWORD length = GetModuleFileNameW(static_cast<HMODULE>(module), path, ARRAYSIZE(path));
    if (!length || length >= ARRAYSIZE(path)) return FALSE;
    const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                    FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    BY_HANDLE_FILE_INFORMATION info = {};
    char sha[65];
    const bool matches = GetFileInformationByHandle(file, &info) &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
        lss::ui::Sha256HexOfFile(file, sha) && lstrcmpA(sha, kSimSha256) == 0;
    CloseHandle(file);
    if (matches) *result = module;
    return TRUE;
}

bool ReadSimManager(unsigned sim, unsigned* manager) {
    unsigned flags = 0u;
    return ReadU32(sim + kSimManagerRva + sizeof(unsigned), &flags) && (flags & 1u) &&
        ReadU32(sim + kSimManagerRva, manager) && RangeReadable(*manager, 0x40u);
}

bool ReadSimProvider(unsigned image, unsigned* sim, unsigned* manager, NativeBlueprintFilename* filename) {
    HMODULE module = GetModuleHandleW(L"SimEngine.dll");
    if (!module) return false;
    static INIT_ONCE verify = INIT_ONCE_STATIC_INIT;
    PVOID verified = nullptr;
    if (!InitOnceExecuteOnce(&verify, VerifySimImage, module, &verified) || verified != module) return false;

    *sim = reinterpret_cast<unsigned>(module);
    if (*sim > UINT_MAX - kSimManagerRva - 8u) return false;
    constexpr unsigned char filenameBytes[] = {0x8B, 0x01, 0xC3};
    *filename = ResolveNativeBlueprintFilename(image);
    return reinterpret_cast<unsigned>(*filename) == *sim + kSimFilenameRva &&
        CodeMatches(*sim, *sim + kSimFilenameRva, filenameBytes) && ReadSimManager(*sim, manager);
}

bool ReadVector(unsigned address, unsigned stride, unsigned limit, NativeVector* out) {
    unsigned begin = 0u, end = 0u, capacity = 0u;
    if (address > UINT_MAX - kVectorBytes || !ReadU32(address, &begin) ||
        !ReadU32(address + 4u, &end) || !ReadU32(address + 8u, &capacity) ||
        ((begin | end | capacity) & 3u) || end < begin || capacity < end || (!begin && capacity)) return false;
    const unsigned bytes = end - begin;
    if (bytes % stride || bytes / stride > limit || (bytes && !RangeReadable(begin, bytes))) return false;
    *out = {begin, bytes / stride};
    return true;
}

struct CachedWargearDefinition {
    unsigned manager;
    unsigned group;
    unsigned definition;
    char blueprint[lss::kBlueprintPathCapacity];
};

CachedWargearDefinition g_wargearDefinitionCache[256u] = {};
unsigned g_nextWargearCacheSlot = 0u;

// Mirror the verified SimEngine GetGroup(type, id) read through its already
// initialized manager. Instance() can initialize the manager and is avoided.
bool ReadOwnedGroup(unsigned manager, unsigned type, unsigned id, unsigned* group) {
    unsigned rows = 0u;
    const bool fallback = id >= kFallbackGroupId;
    if (!ReadU32(manager + (fallback ? 0x3Cu : 0x30u), &rows) || !rows ||
        rows > UINT_MAX - type * kVectorBytes) return false;
    NativeVector groups;
    if (!ReadVector(rows + type * kVectorBytes, sizeof(unsigned), 262144u, &groups)) return false;
    const unsigned index = fallback ? id - kFallbackGroupId : id;
    *group = 0u;
    return index >= groups.count || ReadU32(groups.begin + index * sizeof(unsigned), group);
}

bool ReadGroupIdentity(unsigned group, unsigned type, unsigned* id) {
    if (!RangeReadable(group, 0x58u)) return false;
    const unsigned nativeType = *reinterpret_cast<const unsigned*>(group + 0x4Cu);
    const unsigned char loaded = *reinterpret_cast<const unsigned char*>(group + 0x55u);
    return nativeType == type && loaded && ReadU32(group + 0x50u, id);
}

bool ReadGroupProperty(unsigned group, unsigned key, unsigned* value) {
    // Call only for an identity-checked, loaded PBG.
    unsigned properties = 0u, count = 0u;
    if (!ReadU32(group + 0x0Cu, &properties) || !ReadU32(group + 0x10u, &count) ||
        !count || count > 64u || !RangeReadable(properties, count * sizeof(NativeProperty))) return false;

    const auto* entries = reinterpret_cast<const NativeProperty*>(properties);
    unsigned found = 0u;
    for (unsigned index = 0u; index < count; ++index) {
        if (entries[index].key != key) continue;
        if (found || !RangeReadable(entries[index].value, sizeof(unsigned))) return false;
        found = entries[index].value;
    }
    *value = found;
    return found != 0u;
}

bool ReadCatalogue(unsigned image, unsigned manager, unsigned* catalogue) {
    unsigned tuning = 0u, id = 0u;
    if (!ReadOwnedGroup(manager, kTuningType, 0u, &tuning) ||
        (!tuning && !ReadOwnedGroup(manager, kTuningType, kFallbackGroupId, &tuning))) return false;
    return ReadGroupIdentity(tuning, kTuningType, &id) &&
        ReadGroupProperty(tuning, image + kCataloguePropertyRva, catalogue);
}

enum class WargearFamily : unsigned { Level = 4u, Prestige = 0x10u };

bool ReadWargearLevel(unsigned catalogue, unsigned heroPbg, unsigned level, NativeVector* items,
                      WargearFamily family = WargearFamily::Level) {
    NativeVector pages;
    if (catalogue > UINT_MAX - sizeof(unsigned) ||
        !ReadVector(catalogue + 4u, kCataloguePageStride, 256u, &pages)) return false;

    // Relative to this hero's matching pages, group zero is default gear.
    // Reward indices continue across all the hero's pages in native order.
    for (unsigned index = 0u; index < pages.count; ++index) {
        const unsigned page = pages.begin + index * kCataloguePageStride;
        unsigned pageHero = 0u;
        if (!ReadU32(page, &pageHero)) return false;
        if (pageHero != heroPbg) continue;

        NativeVector groups;
        if (!ReadVector(page + static_cast<unsigned>(family), kVectorBytes, 256u, &groups)) return false;
        if (level < groups.count) return ReadVector(groups.begin + level * kVectorBytes,
                                                    sizeof(unsigned), 256u, items);
        level -= groups.count;
    }
    return false;
}

struct NativeHeroCatalogue {
    unsigned image;
    unsigned sim;
    unsigned manager;
    unsigned catalogue;
    NativeBlueprintFilename filename;
};

bool ReadHeroCatalogue(unsigned image, unsigned heroPbg, NativeHeroCatalogue* out) {
    NativeHeroCatalogue source = {image, 0u, 0u, 0u, nullptr};
    unsigned id = 0u, owned = 0u;
    if (!ReadSimProvider(image, &source.sim, &source.manager, &source.filename) ||
        !ReadGroupIdentity(heroPbg, kHeroType, &id) ||
        !ReadOwnedGroup(source.manager, kHeroType, id, &owned) || owned != heroPbg ||
        !ReadCatalogue(image, source.manager, &source.catalogue)) return false;
    *out = source;
    return true;
}

bool ReadOwnedWargearByItem(const NativeHeroCatalogue& source, unsigned item, NativeLastStandReward* out) {
    NativeLastStandReward entry = {item, 0u, {}};
    unsigned owned = 0u, definition = 0u;
    if (!ReadGroupIdentity(item, kWargearType, &entry.itemId) || !entry.itemId ||
        !ReadOwnedGroup(source.manager, kWargearType, entry.itemId, &owned) || owned != item ||
        !ReadGroupProperty(item, source.image + kWargearPropertyRva, &definition)) return false;

    const char* path = source.filename(reinterpret_cast<void*>(item));
    unsigned currentManager = 0u;
    if (!CopyNativeHeroFilename(reinterpret_cast<unsigned>(path), entry.blueprint, sizeof(entry.blueprint)) ||
        !ReadSimManager(source.sim, &currentManager) || currentManager != source.manager) return false;
    *out = entry;
    return true;
}

bool ReadOwnedWargear(const NativeHeroCatalogue& source, unsigned item, const char* expectedBlueprint,
                     NativeLastStandReward* out) {
    return ReadOwnedWargearByItem(source, item, out) && SameBlueprint(out->blueprint, expectedBlueprint);
}

bool FindWargearInGroup(const NativeHeroCatalogue& source, unsigned heroPbg, unsigned unlockGroup,
                        const char* blueprint, unsigned* itemId, unsigned* nativeItem, bool* hasGroup,
                        WargearFamily family = WargearFamily::Level) {
    NativeVector items;
    if (!ReadWargearLevel(source.catalogue, heroPbg, unlockGroup, &items, family)) {
        if (hasGroup) *hasGroup = false;
        return false;
    }
    if (hasGroup) *hasGroup = true;
    for (unsigned index = 0u; index < items.count; ++index) {
        unsigned item = 0u;
        NativeLastStandReward matched;
        if (!ReadU32(items.begin + index * sizeof(unsigned), &item)) return false;
        if (ReadOwnedWargear(source, item, blueprint, &matched)) {
            if (itemId) *itemId = matched.itemId;
            *nativeItem = matched.nativeItem;
            return true;
        }
    }
    return false;
}

bool HeroMovieMatches(unsigned image, const NativeHeroMovieView& view) {
    NativeHeroMovieView current;
    return ReadCurrentNativeHeroSelection(image, &current) && current == view;
}

bool TooltipManager(unsigned image, unsigned* manager) {
    unsigned registry = 0u;
    return ReadU32(image + kTooltipRootRva, &registry) &&
        RangeReadable(registry, kTooltipManagerOffset + sizeof(unsigned)) &&
        ReadU32(registry + kTooltipManagerOffset, manager) && RangeReadable(*manager, 0x268u);
}

bool ReadEmptyLocString(unsigned image, unsigned* empty) {
    HMODULE module = GetModuleHandleW(L"Localizer.dll");
    const auto exported = module ? GetProcAddress(module, "?EmptyString@LocString@@2ABV1@B") : nullptr;
    unsigned imported = 0u, vtable = 0u, impl = 0u, references = 0u;
    const unsigned localizer = reinterpret_cast<unsigned>(module);
    return exported && localizer <= UINT_MAX - 0x8350u &&
        ReadU32(image + kEmptyLocStringImportRva, &imported) && imported == reinterpret_cast<unsigned>(exported) &&
        ReadU32(imported, empty) && RangeReadable(*empty, 8u) && ReadU32(*empty, &vtable) &&
        vtable == localizer + 0x8350u && ReadU32(*empty + 4u, &impl) && RangeReadable(impl, 12u) &&
        native_memory::PageWritable(impl + 4u, sizeof(unsigned)) && ReadU32(impl + 4u, &references) &&
        references && references < 0x7FFFFFFFu;
}

bool ShowWargearTooltip(unsigned image, unsigned item, bool equipped, unsigned slotIndex,
                        NativeLastStandWargearTooltip* tooltip) {
    constexpr unsigned char showBytes[] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8, 0x6A, 0xFF, 0x68, 0x9E, 0x02, 0xEE, 0x00};
    unsigned manager = 0u, empty = 0u;
    if (!CodeMatches(image, image + kTooltipShowRva, showBytes) || !TooltipManager(image, &manager) ||
        !ReadEmptyLocString(image, &empty)) return false;
    const DWORD thread = GetCurrentThreadId();
    if (tooltip->manager && (tooltip->manager != manager || tooltip->threadId != thread)) return false;

    // Stock item renderer takes six stack arguments and uses no actor view.
    using Show = void (__stdcall *)(void*, unsigned, unsigned, unsigned, unsigned, unsigned);
    *tooltip = {manager, thread};
    reinterpret_cast<Show>(image + kTooltipShowRva)(
        reinterpret_cast<void*>(manager), 0u, item, equipped ? 1u : 0u, empty, slotIndex);
    return true;
}

} // namespace

bool ReadNativeLastStandReward(unsigned image, const NativeHeroMovieView& view,
                              unsigned heroPbg, unsigned nextLevel, const char* expectedBlueprint,
                              NativeLastStandReward* out) {
    if (!out) return false;
    *out = {};
    unsigned nativeLevel = 0u;
    if (nextLevel < 2u || nextLevel >= 256u || !expectedBlueprint || !*expectedBlueprint ||
        !VerifiedGame(image) || !ReadNativeHeroMovieLevel(image, view, heroPbg, &nativeLevel)) return false;

    NativeHeroCatalogue source;
    NativeVector items;
    unsigned item = 0u;
    NativeLastStandReward reward = {};
    if (!ReadHeroCatalogue(image, heroPbg, &source) ||
        !ReadWargearLevel(source.catalogue, heroPbg, nextLevel, &items) || !items.count ||
        !ReadU32(items.begin, &item) || !ReadOwnedWargear(source, item, expectedBlueprint, &reward) ||
        !HeroMovieMatches(image, view)) return false;
    *out = reward;
    return true;
}

bool ShowNativeLastStandRewardTooltip(unsigned image, const NativeHeroMovieView& view,
                                     unsigned heroPbg, unsigned nextLevel, const NativeLastStandReward& reward,
                                     NativeLastStandWargearTooltip* tooltip) {
    if (!tooltip || !reward.nativeItem || !reward.itemId || !memchr(reward.blueprint, '\0', sizeof(reward.blueprint)))
        return false;

    NativeLastStandReward current;
    return ReadNativeLastStandReward(image, view, heroPbg, nextLevel, reward.blueprint, &current) &&
        current.nativeItem == reward.nativeItem && current.itemId == reward.itemId &&
        ShowWargearTooltip(image, current.nativeItem, false, 0u, tooltip);
}

unsigned FindNativeLastStandEquippedWargear(unsigned image, unsigned heroPbg, unsigned unlockGroup,
                                           const char* blueprint, unsigned* itemId) {
    if (itemId) *itemId = 0u;
    if (!blueprint || !*blueprint || unlockGroup >= 256u || !VerifiedGame(image)) return 0u;
    NativeHeroCatalogue source;
    unsigned matched = 0u;
    if (!ReadHeroCatalogue(image, heroPbg, &source)) return 0u;
    return FindWargearInGroup(source, heroPbg, unlockGroup, blueprint, itemId, &matched, nullptr) ? matched : 0u;
}

unsigned FindNativeLastStandHeroWargear(unsigned imageBase, unsigned heroPbg, unsigned hintGroup,
                                       const char* blueprint, unsigned* itemId, const InventoryWargearImage* inventory) {
    if (itemId) *itemId = 0u;
    if (!blueprint || !*blueprint || !VerifiedGame(imageBase, inventory)) return 0u;
    NativeHeroCatalogue source;
    if (!ReadHeroCatalogue(imageBase, heroPbg, &source)) return 0u;
    unsigned matched = 0u;
    if (hintGroup < 256u && FindWargearInGroup(source, heroPbg, hintGroup, blueprint, itemId, &matched, nullptr))
        return matched;
    for (unsigned group = 0u; group < 256u; ++group) {
        if (group == hintGroup) continue;
        bool hasGroup = false;
        if (FindWargearInGroup(source, heroPbg, group, blueprint, itemId, &matched, &hasGroup))
            return matched;
        if (!hasGroup && group >= 20u) break;
    }
    return 0u;
}

unsigned FindNativeLastStandPrestigeWargear(unsigned image, unsigned heroPbg, unsigned prestigeGroup,
                                           const char* blueprint, const InventoryWargearImage* inventory) {
    if (!blueprint || !*blueprint || !prestigeGroup || prestigeGroup >= 256u || !VerifiedGame(image, inventory)) return 0u;
    NativeHeroCatalogue source;
    unsigned matched = 0u;
    return ReadHeroCatalogue(image, heroPbg, &source) &&
        FindWargearInGroup(source, heroPbg, prestigeGroup, blueprint, nullptr, &matched, nullptr,
                          WargearFamily::Prestige) ? matched : 0u;
}

bool ReadNativeLastStandWargearBlueprint(unsigned imageBase, unsigned itemPbg,
                                         char* blueprintOut, size_t capacity) {
    if (blueprintOut && capacity) blueprintOut[0] = '\0';
    if (!blueprintOut || capacity < 2u || !itemPbg || !VerifiedGame(imageBase)) return false;
    unsigned sim = 0u, manager = 0u, itemId = 0u, owned = 0u, currentManager = 0u;
    NativeBlueprintFilename filename = nullptr;
    if (!ReadSimProvider(imageBase, &sim, &manager, &filename) ||
        !ReadGroupIdentity(itemPbg, kWargearType, &itemId) || !itemId ||
        !ReadOwnedGroup(manager, kWargearType, itemId, &owned) || owned != itemPbg)
        return false;
    static_assert(sizeof(size_t) == sizeof(unsigned));
    const char* path = filename(reinterpret_cast<void*>(itemPbg));
    const unsigned cap = static_cast<unsigned>(capacity);
    if (!CopyNativeHeroFilename(reinterpret_cast<unsigned>(path), blueprintOut, cap) ||
        !ReadSimManager(sim, &currentManager) || currentManager != manager) {
        blueprintOut[0] = '\0';
        return false;
    }
    return true;
}

unsigned FindNativeLastStandWargearDefinitionByBlueprint(unsigned imageBase, const char* blueprint) {
    if (!blueprint || !*blueprint || !VerifiedGame(imageBase)) return 0u;
    unsigned sim = 0u, manager = 0u;
    NativeBlueprintFilename filename = nullptr;
    if (!ReadSimProvider(imageBase, &sim, &manager, &filename)) return 0u;

    for (unsigned i = 0u; i < ARRAYSIZE(g_wargearDefinitionCache); ++i) {
        auto& entry = g_wargearDefinitionCache[i];
        if (entry.manager != manager || !entry.group || !SameBlueprint(entry.blueprint, blueprint)) continue;
        unsigned id = 0u, owned = 0u, definition = 0u, currentManager = 0u;
        if (ReadGroupIdentity(entry.group, kWargearType, &id) && id &&
            ReadOwnedGroup(manager, kWargearType, id, &owned) && owned == entry.group &&
            ReadGroupProperty(entry.group, imageBase + kWargearPropertyRva, &definition) &&
            definition == entry.definition && RangeReadable(definition, 0x80u) &&
            ReadSimManager(sim, &currentManager) && currentManager == manager) {
            return definition;
        }
        entry = {};
    }

    constexpr unsigned kTableOffsets[2] = {0x30u, 0x3Cu};
    for (unsigned table = 0u; table < ARRAYSIZE(kTableOffsets); ++table) {
        unsigned rows = 0u;
        if (!ReadU32(manager + kTableOffsets[table], &rows) || !rows ||
            rows > UINT_MAX - kWargearType * kVectorBytes)
            continue;
        NativeVector groups = {};
        if (!ReadVector(rows + kWargearType * kVectorBytes, sizeof(unsigned), 262144u, &groups))
            continue;
        for (unsigned index = 0u; index < groups.count; ++index) {
            unsigned group = 0u, id = 0u, definition = 0u, currentManager = 0u;
            if (!ReadU32(groups.begin + index * sizeof(unsigned), &group) || !group ||
                !ReadGroupIdentity(group, kWargearType, &id) || !id)
                continue;
            const char* path = filename(reinterpret_cast<void*>(group));
            char copied[lss::kBlueprintPathCapacity] = {};
            if (!CopyNativeHeroFilename(reinterpret_cast<unsigned>(path), copied, sizeof(copied)) ||
                !SameBlueprint(copied, blueprint))
                continue;
            if (!ReadGroupProperty(group, imageBase + kWargearPropertyRva, &definition) ||
                !RangeReadable(definition, 0x80u) ||
                !ReadSimManager(sim, &currentManager) || currentManager != manager)
                return 0u;

            auto& slot = g_wargearDefinitionCache[g_nextWargearCacheSlot++ % ARRAYSIZE(g_wargearDefinitionCache)];
            slot.manager = manager;
            slot.group = group;
            slot.definition = definition;
            memcpy(slot.blueprint, copied, sizeof(slot.blueprint));
            return definition;
        }
    }
    return 0u;
}

bool ShowNativeLastStandEquippedWargearTooltip(unsigned image, unsigned heroPbg, unsigned unlockGroup,
                                             const char* blueprint, NativeLastStandWargearTooltip* tooltip) {
    if (!tooltip) return false;
    const unsigned item = FindNativeLastStandEquippedWargear(image, heroPbg, unlockGroup, blueprint);
    return item && ShowWargearTooltip(image, item, false, 0u, tooltip);
}

bool ShowNativeLastStandInventoryWargearTooltip(unsigned imageBase, unsigned itemPbg, bool equipped,
                                              unsigned slotIndex, NativeLastStandWargearTooltip* tooltip,
                                              const InventoryWargearImage* inventory) {
    if (!tooltip || !itemPbg || slotIndex > 3u || !VerifiedGame(imageBase, inventory)) return false;
    unsigned sim = 0u, manager = 0u, itemId = 0u, owned = 0u, definition = 0u;
    NativeBlueprintFilename filename = nullptr;
    if (!ReadSimProvider(imageBase, &sim, &manager, &filename) ||
        !ReadGroupIdentity(itemPbg, kWargearType, &itemId) || !itemId ||
        !ReadOwnedGroup(manager, kWargearType, itemId, &owned) || owned != itemPbg ||
        !ReadGroupProperty(itemPbg, imageBase + kWargearPropertyRva, &definition))
        return false;
    return ShowWargearTooltip(imageBase, itemPbg, equipped, slotIndex, tooltip);
}

void HideNativeLastStandWargearTooltip(unsigned image, NativeLastStandWargearTooltip* tooltip,
                                      const InventoryWargearImage* inventory) {
    if (!tooltip) return;
    const auto owned = *tooltip;
    *tooltip = {};

    constexpr unsigned char hideBytes[] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8, 0x6A, 0xFF, 0x68, 0x48, 0x87, 0xEC, 0x00};
    unsigned manager = 0u;
    if (!owned.manager || owned.threadId != GetCurrentThreadId() || !VerifiedGame(image, inventory) ||
        !TooltipManager(image, &manager) || manager != owned.manager ||
        !CodeMatches(image, image + kTooltipHideRva, hideBytes)) return;

    using Hide = void (__thiscall *)(void*, unsigned);
    reinterpret_cast<Hide>(image + kTooltipHideRva)(reinterpret_cast<void*>(manager), 3u);
}

} // namespace lss::dow2
