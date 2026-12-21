#pragma once

#include <string.h>

namespace lss {

enum class HeroPaintKind { Legacy, Stock, Authored };

// Stock schemes use the chapter identifier. Army Painter schemes use their UTF-8 name.
struct HeroPaintScheme {
    HeroPaintKind kind;
    char key[256];
};

inline bool ValidHeroPaintScheme(const HeroPaintScheme& scheme) {
    if (scheme.kind == HeroPaintKind::Legacy) return scheme.key[0] == '\0';
    return (scheme.kind == HeroPaintKind::Stock || scheme.kind == HeroPaintKind::Authored) &&
        scheme.key[0] && memchr(scheme.key, '\0', sizeof(scheme.key));
}

inline bool SameHeroPaintScheme(const HeroPaintScheme& a, const HeroPaintScheme& b) {
    return a.kind == b.kind && strncmp(a.key, b.key, sizeof(a.key)) == 0;
}

} // namespace lss
