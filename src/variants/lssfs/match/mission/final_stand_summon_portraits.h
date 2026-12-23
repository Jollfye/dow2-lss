#ifndef LSS_FINAL_STAND_SUMMON_PORTRAITS_H
#define LSS_FINAL_STAND_SUMMON_PORTRAITS_H

namespace lss::final_stand {

struct SummonPortraitOverride {
    const char* blueprint;
    const char* stockIcon;
    const char* targetIcon;
    const char* stockDecorator;
    const char* targetDecorator;
};

struct SummonPortraitLayout {
    unsigned pbgmImpl;
    unsigned squadUiExtKey;
    unsigned squadUiExtVtable;
    unsigned squadUiExtSize;
    unsigned iconNameOffset;
    unsigned iconNameCapacity;
    unsigned decoratorNameOffset;
    unsigned decoratorNameCapacity;
    unsigned textureRootOffset;
    unsigned chapterOverridesBeginOffset;
    unsigned chapterOverridesEndOffset;
};

enum class SummonPortraitStatus : unsigned {
    kApplied = 0u,
    kDeferredLoading = 1u,
    kRefusedGuards = 2u,
    kRefusedLayout = 3u,
};

struct SummonPortraitSummary {
    SummonPortraitStatus status;
    unsigned matchedCount;
    unsigned patchedCount;
    unsigned alreadyDesiredCount;
};

const SummonPortraitOverride* AuthoredSummonPortraitOverrides(unsigned* count);

SummonPortraitSummary ApplyFinalStandSummonPortraitsInMemory(const SummonPortraitLayout& layout);
SummonPortraitSummary RestoreFinalStandSummonPortraitsInMemory(const SummonPortraitLayout& layout);

bool EnsureFinalStandSummonPortraits(unsigned image);
bool RestoreFinalStandSummonPortraits(unsigned image);

} // namespace lss::final_stand

#endif
