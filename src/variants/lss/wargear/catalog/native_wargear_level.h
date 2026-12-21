#pragma once

#include "../../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"

namespace lss { struct HeroGear; }

namespace lss::ui {

struct HostNativeEditorIdentity;
struct NativeHeroCatalogueView;
using lss::dow2::NativeLastStandInventoryRecord;

bool QueryNativeHeroExperienceCore(unsigned heroPbg, unsigned level, unsigned maxLevel,
                                   bool handoff, float* currentOut, float* requiredOut,
                                   float* previousOut);

bool NativeDefaultSetLocalLevel(const NativeHeroCatalogueView& env, unsigned level,
                                 NativeLastStandInventoryRecord* record, const char** refusalOut = 0);

bool BuildNativeAiDownlevelExpectedPairs(unsigned hero, unsigned sourceLevel,
        unsigned targetLevel, bool sourceFlagsProved, const NativeLastStandInventoryRecord& source,
        const unsigned sourceByCell[7], const NativeLastStandInventoryRecord& defaults,
        const unsigned defaultByCell[7], NativeLastStandInventoryRecord* out,
        unsigned outOrdinals[7], unsigned* outLockedCells, const char** why);

using NativeLevelGearContextStable = bool (*)(void*);

// Both editors lend their current ownership checks to the same native level change.
bool NormalizeNativeLevelGear(void* context, NativeLevelGearContextStable stable,
                              unsigned hero, unsigned sourceLevel, unsigned targetLevel,
                              const lss::HeroGear& source, lss::HeroGear* out, const char** why,
                              const HostNativeEditorIdentity* hostWitness);

enum NativeLevelTargetImageDifference {
    NATIVE_LEVEL_TARGET_IMAGE_MATCH,
    NATIVE_LEVEL_TARGET_HERO_CHANGED,
    NATIVE_LEVEL_TARGET_RESERVED_CHANGED,
    NATIVE_LEVEL_TARGET_GEAR_CHANGED
};

NativeLevelTargetImageDifference NativeLevelTargetImageDifferenceFor(
        const NativeLastStandInventoryRecord& result, const NativeLastStandInventoryRecord& defaults,
        const NativeLastStandInventoryRecord& expected);

bool ReconcileNativeLevelFallbackDefaults(void* context, NativeLevelGearContextStable stable,
        unsigned hero, unsigned targetLevel, const NativeLastStandInventoryRecord& source,
        const unsigned sourceByCell[7], const NativeLastStandInventoryRecord& result,
        const NativeLastStandInventoryRecord& defaults, const unsigned defaultByCell[7],
        NativeLastStandInventoryRecord* expected, unsigned expectedOrdinals[7]);

} // namespace lss::ui
