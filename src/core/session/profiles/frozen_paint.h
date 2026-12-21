#ifndef LSS_FROZEN_AI_PAINT_H
#define LSS_FROZEN_AI_PAINT_H

#include "../session_state.h"
#include "army_painter_palette.h"

// Additive POD query. No engine pointer or owning LocString crosses this ABI.
#define LSS_FROZEN_AI_PAINT_ABI_V1 1u
#define LSS_FROZEN_AI_PAINT_KEY_CAP 256u
typedef struct LssFrozenAiPaintV1 {
    LssU32 abi_version;
    LssU32 struct_size;
    LssU32 generation;
    LssU32 freeze_generation;
    LssU32 world_slot;
    LssU32 kind;
    LssU32 has_paint;
    LssU32 race;
    LssU32 ordinal;
    LssU32 definition;
    char hero[32];
    char chapter_key[LSS_FROZEN_AI_PAINT_KEY_CAP];
    LssArmyPainterPalette palette;
} LssFrozenAiPaintV1;

static_assert(offsetof(LssFrozenAiPaintV1, palette) == 328u, "legacy frozen paint prefix");
static_assert(sizeof(LssFrozenAiPaintV1) == 848u, "frozen paint with authored appearance");

typedef int (__cdecl *LssQueryFrozenAiPaintV1Fn)(LssU32 world_slot,
    LssFrozenAiPaintV1* out, LssU32 out_size);

static __inline int LssFrozenAiPaintKeySafeV1(const char* key) {
    if (!key || !key[0]) return 0;
    for (LssU32 i = 0u; i < LSS_FROZEN_AI_PAINT_KEY_CAP; ++i) {
        // Provider owns UTF8 after the native name roundtrip; transport hex-encodes it.
        if (!key[i]) return 1;
    }
    return 0;
}

namespace lss {

// Optional native chapter for the selected local host. The session publisher
// owns this alongside the frozen session and copies it only for that session.
struct LocalHostPaint {
    unsigned hero_id;
    char chapter_key[LSS_FROZEN_AI_PAINT_KEY_CAP];
    LssArmyPainterPalette palette;
};

using ReadFrozenHostPaintFn = bool (*)(const LssSessionStateV1&, LocalHostPaint*);

} // namespace lss

#endif
