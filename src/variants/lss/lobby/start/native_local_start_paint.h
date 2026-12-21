#pragma once

#include "../../../../core/model/heroes/companion_profile.h"
#include "../../../../core/session/profiles/frozen_random_paint.h"

namespace lss::ui {

// The lobby borrows its current settings and engine palette for one Start.
struct NativeStartPaintSources {
    int (*heroIndex)(const char* token);
    StoredAiHeroProfileResult (*readProfile)(unsigned slot, unsigned hero, StoredAiHeroProfile*);
    void (*log)(const char* format, ...);
    bool (*logsEnabled)();
    unsigned long (*engineThread)();
};

bool BuildNativeStartCustomPaint(const NativeStartPaintSources& sources, const LssSessionStateV1& next,
                                 LssFrozenAiPaintV1* paints, unsigned slot1SettingsSlot = 1u);
bool BuildNativeStartRandomPaint(const NativeStartPaintSources& sources, const LssSessionStateV1& next,
                                 LssFrozenRandomPaintV1 out[2][LSS_FROZEN_RANDOM_HERO_COUNT]);

}  // namespace lss::ui
