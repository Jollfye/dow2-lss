#ifndef LSS_ARMY_PAINTER_PALETTE_H
#define LSS_ARMY_PAINTER_PALETTE_H

#include "../session_state.h"
#include <cstddef>
#include <cstring>

// Names are the game's material identifiers, independent of a player's chapter list.
struct LssArmyPainterPalette {
    LssU32 present;
    LssU32 pattern;
    char primary[64];
    char secondary[64];
    char tint[64];
    char extra[64];
    char badge[256];
};

template <std::size_t N>
inline bool LssArmyPainterTextValid(const char (&text)[N]) {
    for (std::size_t i = 0; i < N; ++i) {
        const unsigned char value = static_cast<unsigned char>(text[i]);
        if (!value) return i > 0;
        if (value < 32u || value == 127u) return false;
    }
    return false;
}

inline bool LssArmyPainterPaletteValid(const LssArmyPainterPalette& p) {
    if (!p.present) {
        const LssArmyPainterPalette empty = {};
        return std::memcmp(&p, &empty, sizeof(p)) == 0;
    }
    if (p.present != 1u || p.pattern > 255u || !LssArmyPainterTextValid(p.primary) ||
        !LssArmyPainterTextValid(p.secondary) || !LssArmyPainterTextValid(p.tint) ||
        !LssArmyPainterTextValid(p.extra) || !LssArmyPainterTextValid(p.badge))
        return false;
    // SCAR accepts a badge identifier or a game-relative badge texture. Keep
    // absolute paths and parent segments out of network-supplied appearance data.
    const char* badge = p.badge;
    if (std::strncmp(badge, "data:art\\badges\\", 16) == 0 ||
        std::strncmp(badge, "data:art/badges/", 16) == 0) badge += 16;
    else if (std::strpbrk(badge, "/\\") != nullptr) return false;
    return badge[0] != '\0' && !std::strchr(badge, ':') && !std::strstr(badge, "..") &&
        badge[0] != '/' && badge[0] != '\\';
}

#endif
