#ifndef LSS_FROZEN_RANDOM_PAINT_H
#define LSS_FROZEN_RANDOM_PAINT_H
#include "frozen_paint.h"

// Copy-only ABI: indexed by the existing canonical eight-hero SBP roster.
#define LSS_FROZEN_RANDOM_PAINT_ABI_V1 1u
#define LSS_FROZEN_RANDOM_HERO_COUNT 8u
typedef struct LssFrozenRandomPaintV1 {
    LssU32 abi_version, struct_size, generation, freeze_generation;
    LssU32 world_slot, hero_index, valid, race, ordinal, definition;
    char chapter_key[LSS_FROZEN_AI_PAINT_KEY_CAP];
} LssFrozenRandomPaintV1;
typedef int (__cdecl *LssQueryFrozenRandomPaintV1Fn)(LssU32 world_slot, LssU32 hero_index,
    LssFrozenRandomPaintV1* out, LssU32 out_size);
#endif
