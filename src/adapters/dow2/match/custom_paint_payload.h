#pragma once

#include "../../../core/session/profiles/frozen_paint.h"
#include <cstdio>
#include <cstring>

namespace lss::dow2 {

// SCAR reads ASCII globals. Hex preserves UTF-8 names and field boundaries.
inline bool AppendPaintAppearance(char* out, unsigned capacity, unsigned used,
                                  const char* chapter, const LssArmyPainterPalette& p) {
    const char* fields[] = {chapter, p.primary, p.secondary, p.tint, p.extra, p.badge};
    unsigned first = 0u;
    unsigned end = 1u;
    if (p.present) {
        const int count = std::snprintf(out + used, capacity - used, "|%u", p.pattern);
        if (count < 0 || static_cast<unsigned>(count) >= capacity - used) { out[0] = '\0'; return false; }
        used += static_cast<unsigned>(count);
        first = 1u;
        end = 6u;
    }
    static const char digits[] = "0123456789abcdef";
    for (unsigned i = first; i < end; ++i) {
        const unsigned length = static_cast<unsigned>(std::strlen(fields[i]));
        if (2u * length + 2u > capacity - used) { out[0] = '\0'; return false; }
        out[used++] = '|';
        for (unsigned j = 0; j < length; ++j) {
            const auto byte = static_cast<unsigned char>(fields[i][j]);
            out[used++] = digits[byte >> 4];
            out[used++] = digits[byte & 15u];
        }
    }
    out[used] = '\0';
    return true;
}

inline bool EncodeCustomPaint(const LssFrozenAiPaintV1& paint, char* out, unsigned capacity) {
    if (!out || !capacity) return false;
    out[0] = '\0';
    if (!LssArmyPainterPaletteValid(paint.palette) || !LssFrozenAiPaintKeySafeV1(paint.chapter_key))
        return false;
    const int n = std::snprintf(out, capacity, "%s|%u|%u|%u|%s|%u|%u|%u",
        paint.palette.present ? "p2" : "p1", paint.generation, paint.freeze_generation, paint.world_slot,
        paint.hero, paint.race, paint.ordinal, paint.definition);
    if (n < 0 || static_cast<unsigned>(n) >= capacity) { out[0] = '\0'; return false; }
    return AppendPaintAppearance(out, capacity, static_cast<unsigned>(n), paint.chapter_key, paint.palette);
}

inline bool EncodeHumanPaint(const lss::LocalHostPaint& paint, char* out, unsigned capacity) {
    if (!out || !capacity) return false;
    out[0] = '\0';
    if (!LssArmyPainterPaletteValid(paint.palette)) return false;
    if (paint.palette.present) {
        if (capacity < 4u) return false;
        std::memcpy(out, "hp1", 4u);
        return AppendPaintAppearance(out, capacity, 3u, paint.chapter_key, paint.palette);
    }
    if (!LssFrozenAiPaintKeySafeV1(paint.chapter_key)) return false;
    const auto bytes = std::strlen(paint.chapter_key) + 1u;
    if (bytes > capacity) return false;
    std::memcpy(out, paint.chapter_key, bytes);
    return true;
}

} // namespace lss::dow2
