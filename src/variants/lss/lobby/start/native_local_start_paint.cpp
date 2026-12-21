#include <windows.h>
#include <stdio.h>
#include <string.h>

#include "native_local_start_paint.h"
#include "../../hero_selection/preview/lss_hero_preview.h"
#include "../../../../core/model/rules/last_stand_settings.h"

namespace lss::ui {

bool BuildNativeStartCustomPaint(const NativeStartPaintSources& sources, const LssSessionStateV1& next,
                                 LssFrozenAiPaintV1* paints, unsigned slot1SettingsSlot) {
    memset(paints, 0, 2u * sizeof(*paints));
    if (next.start_kind != LSS_START_LOCAL || next.global_mode != LSS_MODE_AI) return true;
    for (unsigned c = 0u; c < 2u; ++c) {
        const LssSessionSlotV1& slot = next.slots[c];
        LssFrozenAiPaintV1& paint = paints[c];
        paint.abi_version = LSS_FROZEN_AI_PAINT_ABI_V1;
        paint.struct_size = sizeof(paint);
        paint.generation = next.generation;
        paint.freeze_generation = next.generation;
        paint.world_slot = c + 2u;
        paint.kind = slot.kind;
        memcpy(paint.hero, slot.hero, sizeof(paint.hero));
        if (slot.kind != LSS_SLOT_AI_CUSTOM) continue;
        const int hero = sources.heroIndex(slot.hero);
        const unsigned settingsSlot =
            (c == 1u && next.slots[0].kind == LSS_SLOT_HUMAN && slot1SettingsSlot < 2u)
                ? slot1SettingsSlot
                : c;
        StoredAiHeroProfile profile = {};
        const StoredAiHeroProfileResult result = hero >= 0
            ? sources.readProfile(settingsSlot, (unsigned)hero, &profile) : AI_HERO_PROFILE_INVALID;
        if (slot.gear_count > 7u || result == AI_HERO_PROFILE_INVALID ||
            (result == AI_HERO_PROFILE_VALID &&
             (profile.level != slot.level || profile.gearCount != slot.gear_count ||
              memcmp(profile.gear, slot.gear, slot.gear_count * sizeof(unsigned)) != 0))) {
            if (sources.logsEnabled())
                sources.log("START_PAINT refused=profile_tuple_mismatch world_slot=%u generation=%u", c + 2u, next.generation);
            return false;
        }
        if (result == AI_HERO_PROFILE_ABSENT || !profile.hasPaint) {
            if (sources.logsEnabled())
                sources.log("START_PAINT world_slot=%u generation=%u hero=%s source=native_default has_paint=0",
                    c + 2u, next.generation, slot.hero);
            continue;
        }
        const lss::HeroPaint saved = {true, profile.paintRace, profile.paintOrdinal,
                                      profile.paintDefinition, lss::CONFIG_VALID, profile.paintScheme};
        lss::HeroPaint current = {};
        if (!ResolveLssCompanionStartPaint(static_cast<unsigned>(hero), saved, current,
                                           paint.chapter_key, &paint.palette)) {
            if (sources.logsEnabled())
                sources.log("START_PAINT refused=native_identity_or_key_roundtrip world_slot=%u generation=%u hero=%s",
                    c + 2u, next.generation, slot.hero);
            return false;
        }
        if (!current.present) continue;
        paint.has_paint = 1u;
        paint.race = current.race;
        paint.ordinal = current.ordinal;
        paint.definition = current.definition;
        if (sources.logsEnabled())
            sources.log("START_PAINT world_slot=%u generation=%u hero=%s source=validated_native has_paint=1 "
                "race=%u ordinal=%u definition=%u key_bytes=%u", c + 2u, next.generation, slot.hero,
                paint.race, paint.ordinal, paint.definition, (unsigned)lstrlenA(paint.chapter_key));
    }
    return true;
}

// Resolve every possible RANDOM hero while its engine palette is current.
// Use one roll per slot and bind all the copied candidates to this freeze.
bool BuildNativeStartRandomPaint(const NativeStartPaintSources& sources, const LssSessionStateV1& next,
                                 LssFrozenRandomPaintV1 out[2][LSS_FROZEN_RANDOM_HERO_COUNT]) {
    memset(out, 0, 2u * LSS_FROZEN_RANDOM_HERO_COUNT * sizeof(out[0][0]));
    if (next.start_kind != LSS_START_LOCAL || next.global_mode != LSS_MODE_AI) return true;
    for (unsigned c = 0u; c < 2u; ++c) {
        if (next.slots[c].kind != LSS_SLOT_AI_RANDOM) continue;
        LARGE_INTEGER counter = {};
        (void)QueryPerformanceCounter(&counter);
        unsigned roll = (unsigned)counter.LowPart ^ (unsigned)counter.HighPart ^
                        GetTickCount() ^ next.generation ^ (0x9E3779B9u * (c + 1u));
        roll ^= roll << 13; roll ^= roll >> 17; roll ^= roll << 5;
        for (unsigned hero = 0u; hero < LSS_FROZEN_RANDOM_HERO_COUNT; ++hero) {
            LssFrozenRandomPaintV1& paint = out[c][hero];
            paint.abi_version = LSS_FROZEN_RANDOM_PAINT_ABI_V1;
            paint.struct_size = sizeof(paint);
            paint.generation = next.generation;
            paint.freeze_generation = next.generation;
            paint.world_slot = c + 2u;
            paint.hero_index = hero;
            lss::HeroPaint picked = {};
            if (!ResolveLssCompanionRandomPaint(hero, roll, c * LSS_FROZEN_RANDOM_HERO_COUNT + hero,
                                                 paint.chapter_key, &picked) ||
                !picked.present) {
                if (sources.logsEnabled()) {
                    char engineThreadText[16] = "UNKNOWN";
                    const unsigned long engineThread = sources.engineThread();
                    if (engineThread)
                        _snprintf(engineThreadText, sizeof(engineThreadText), "%lu", engineThread);
                    sources.log("RANDOM_PAINT_FREEZE slot=%u generation=%u hero=%u result=unavailable "
                                "engine_thread=%s current_thread=%lu",
                                c + 2u, next.generation, hero,
                                engineThreadText, (unsigned long)GetCurrentThreadId());
                }
                continue;
            }
            paint.valid = 1u;
            paint.race = picked.race;
            paint.ordinal = picked.ordinal;
            paint.definition = picked.definition;
            if (sources.logsEnabled())
                sources.log("RANDOM_PAINT_FREEZE slot=%u generation=%u hero=%u race=%u ordinal=%u definition=%u result=ready",
                    c + 2u, next.generation, hero, paint.race, paint.ordinal, paint.definition);
        }
    }
    return true;
}

}  // namespace lss::ui
