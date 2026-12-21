#ifndef LSS_HOST_LOBBY_PROFILE_PRESENTATION_H
#define LSS_HOST_LOBBY_PROFILE_PRESENTATION_H

#include "../../../../../core/session/session_state.h"
#include "../../../../../core/model/heroes/hero_identity.h"
#include <string.h>

namespace lss { namespace lobby {

enum { kHostLobbyNoHero = 0xFFFFFFFFu, kHostLobbyCells = 7u,
       kHostLobbyLevelCap = 256u, kHostLobbyArtCap = 199u,
       kHostLobbyPortraitCap = 129u, kHostLobbyRankCap = 128u };

// This is a display snapshot, not a player, PBG, Start or match identity.
// A zero profile_valid means leave all native level and gear presentation alone.
struct HostLobbyContext {
    unsigned mode, generation, open_serial, revision;
    unsigned hero, profile_valid, level, count;
    unsigned ordinals[kHostLobbyCells], cells[kHostLobbyCells];
};

struct HostLobbyPortrait { unsigned hero; const char* path; };
inline bool BoundedHostLobbyText(const char* s, unsigned cap) {
    if (!s || !s[0]) return false;
    for (unsigned i = 0u; i < cap; ++i) if (!s[i]) return true;
    return false;
}
inline char HostLobbyFold(char c) { return c >= 'A' && c <= 'Z' ? char(c + ('a' - 'A')) : c; }
inline bool SameHostLobbyArt(const char* a, const char* b) {
    if (!BoundedHostLobbyText(a, kHostLobbyPortraitCap) ||
        !BoundedHostLobbyText(b, kHostLobbyPortraitCap)) return false;
    for (unsigned i = 0u; i < kHostLobbyPortraitCap; ++i) {
        if (HostLobbyFold(a[i]) != HostLobbyFold(b[i])) return false;
        if (!a[i]) return true;
    }
    return false;
}
// Require the entire canonical art roster to be well formed and unique, then
// accept exactly one native DATA-row portrait match. Unknown art is not a hero.
inline unsigned HostLobbyHeroFromPortrait(const char* native,
                                          const HostLobbyPortrait* table, unsigned count) {
    if (!BoundedHostLobbyText(native, kHostLobbyPortraitCap) || !table || count != kHeroCount)
        return kHostLobbyNoHero;
    unsigned match = kHostLobbyNoHero, seen = 0u;
    for (unsigned i = 0u; i < count; ++i) {
        if (table[i].hero >= kHeroCount || (seen & (1u << table[i].hero)) ||
            !BoundedHostLobbyText(table[i].path, kHostLobbyPortraitCap)) return kHostLobbyNoHero;
        seen |= 1u << table[i].hero;
        for (unsigned j = 0u; j < i; ++j)
            if (SameHostLobbyArt(table[i].path, table[j].path)) return kHostLobbyNoHero;
        if (SameHostLobbyArt(native, table[i].path)) {
            if (match != kHostLobbyNoHero) return kHostLobbyNoHero;
            match = table[i].hero;
        }
    }
    return match;
}

inline bool HostLobbySameEpoch(const HostLobbyContext& a, const HostLobbyContext& b) {
    return a.mode == b.mode && a.generation == b.generation &&
        a.open_serial == b.open_serial && a.revision == b.revision;
}
inline bool HostLobbySameSelectionEpoch(const HostLobbyContext& a, const HostLobbyContext& b) {
    return a.mode == b.mode && a.generation == b.generation && a.open_serial == b.open_serial;
}
inline bool HostLobbyProfileApplies(const HostLobbyContext& current,
                                    const HostLobbyContext& captured, unsigned hero) {
    return (current.mode == LSS_MODE_SOLO || current.mode == LSS_MODE_AI) &&
        current.generation && HostLobbySameSelectionEpoch(current, captured) &&
        hero < kHeroCount && current.hero == hero && current.profile_valid == 1u &&
        current.level >= 1u && current.level <= 20u && current.count <= kHostLobbyCells;
}

struct HostLobbyDraw {
    wchar_t level[kHostLobbyLevelCap];
    char gear[kHostLobbyCells][kHostLobbyArtCap];
    char rankGem[kHostLobbyRankCap];
    char rankBadge[kHostLobbyRankCap];
};
struct HostLobbyWriters {
    void* context;
    void (*level)(void*, const wchar_t*);
    void (*gear)(void*, unsigned, const char*);
    void (*write_rank)(void*, const char*, const char*) = nullptr;
};
// Validate all sources before any writer runs. These presentation fields and
// optional rank gem/badge fields are addressed; no pip, portrait, name, row kind or scalar is.
inline bool PublishHostLobbyDraw(const HostLobbyDraw& draw, const HostLobbyWriters& writers) {
    if (!writers.level || !writers.gear || !draw.level[0]) return false;
    bool terminated = false;
    for (unsigned i = 0u; i < kHostLobbyLevelCap; ++i)
        if (!draw.level[i]) { terminated = true; break; }
    if (!terminated) return false;
    for (unsigned cell = 0u; cell < kHostLobbyCells; ++cell) {
        terminated = false;
        for (unsigned i = 0u; i < kHostLobbyArtCap; ++i)
            if (!draw.gear[cell][i]) { terminated = true; break; }
        if (!terminated) return false;
    }
    if (writers.write_rank && draw.rankGem[0] && draw.rankBadge[0]) {
        bool gemOk = false, badgeOk = false;
        for (unsigned i = 0u; i < kHostLobbyRankCap; ++i)
            if (!draw.rankGem[i]) { gemOk = true; break; }
        for (unsigned i = 0u; i < kHostLobbyRankCap; ++i)
            if (!draw.rankBadge[i]) { badgeOk = true; break; }
        if (!gemOk || !badgeOk) return false;
    }
    writers.level(writers.context, draw.level);
    for (unsigned cell = 0u; cell < kHostLobbyCells; ++cell)
        writers.gear(writers.context, cell, draw.gear[cell]);
    if (writers.write_rank && draw.rankGem[0] && draw.rankBadge[0])
        writers.write_rank(writers.context, draw.rankGem, draw.rankBadge);
    return true;
}

} } // namespace lss::lobby

// Both functions use the runtime's already pinned, immutable gear-art and
// cell tables; they do not query game objects or read an additional file.
namespace lss { namespace runtime {
bool BuildHostLobbyGearImages(unsigned hero, const unsigned* ordinals,
                              unsigned count, const unsigned* cells,
                              lobby::HostLobbyDraw* out);
} }

extern "C" int __cdecl LssReadHostLobbyContext(unsigned hero, lss::lobby::HostLobbyContext* out);
extern "C" int __cdecl LssReadGuestLobbyContext(unsigned hero, lss::lobby::HostLobbyContext* out);
extern "C" int __cdecl LssReadGuestLobbyContextAt(unsigned guestIndex, unsigned hero, lss::lobby::HostLobbyContext* out);
#endif
