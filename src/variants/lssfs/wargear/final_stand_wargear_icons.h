#ifndef LSS_FINAL_STAND_WARGEAR_ICONS_H
#define LSS_FINAL_STAND_WARGEAR_ICONS_H

namespace lss::final_stand {

struct WargearIconOverride {
    const char* blueprint;
    const char* stockIcon;
    const char* targetIcon;
};

struct WargearIconLayout {
    unsigned pbgmImpl;
    unsigned wargearKey;
    unsigned wargearVtable;
    unsigned wargearSize;
    unsigned iconNameOffset;
    unsigned iconNameCapacity;
};

enum class WargearIconStatus : unsigned {
    kApplied = 0u,
    kDeferredLoading = 1u,
    kRefusedGuards = 2u,
    kRefusedLayout = 3u,
};

struct WargearIconSummary {
    WargearIconStatus status;
    unsigned matchedCount;
    unsigned patchedCount;
    unsigned alreadyDesiredCount;
};

const WargearIconOverride* AuthoredWargearIconOverrides(unsigned* count);

WargearIconSummary ApplyFinalStandWargearIconsInMemory(const WargearIconLayout& layout);
WargearIconSummary RestoreFinalStandWargearIconsInMemory(const WargearIconLayout& layout);

bool EnsureFinalStandWargearIcons(unsigned image);
bool RestoreFinalStandWargearIcons(unsigned image);

} // namespace lss::final_stand

#endif
