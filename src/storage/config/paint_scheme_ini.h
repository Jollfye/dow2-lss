#pragma once

#include "ini_reader.h"
#include "../../core/model/heroes/hero_paint_scheme.h"

namespace lss::ini {

constexpr unsigned kPaintSchemeTextCapacity = sizeof("authored:") + 3 * (sizeof(HeroPaintScheme::key) - 1);

inline bool FormatPaintScheme(const HeroPaintScheme& scheme, char (&value)[kPaintSchemeTextCapacity]) {
    value[0] = '\0';
    if (!ValidHeroPaintScheme(scheme)) return false;
    if (scheme.kind == HeroPaintKind::Legacy) return true;
    if (!ValidUtf8(reinterpret_cast<const unsigned char*>(scheme.key),
                   static_cast<unsigned>(strlen(scheme.key)))) return false;
    const char* prefix = scheme.kind == HeroPaintKind::Stock ? "stock:" : "authored:";
    strcpy(value, prefix);
    char* out = value + strlen(prefix);
    constexpr char hex[] = "0123456789ABCDEF";
    for (const char* p = scheme.key; *p; ++p) {
        const auto ch = static_cast<unsigned char>(*p);
        // Preserve line breaks, literal percent and trailing space through INI value trimming.
        if (ch < 0x20 || ch == '%' || (ch == ' ' && !p[1])) {
            *out++ = '%';
            *out++ = hex[ch >> 4];
            *out++ = hex[ch & 15];
        } else {
            *out++ = *p;
        }
    }
    *out = '\0';
    return true;
}

inline int PaintHexDigit(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    const unsigned char lower = Lower(ch);
    return lower >= 'a' && lower <= 'f' ? lower - 'a' + 10 : -1;
}

inline bool ReadPaintScheme(const unsigned char* data, unsigned size, const char* section,
                            const char* key, HeroPaintScheme* result) {
    *result = {};
    char value[kPaintSchemeTextCapacity];
    const ValueResult lookup = Lookup(data, size, section, key, value, sizeof(value), true);
    if (lookup == VALUE_ABSENT) return true;
    if (lookup != VALUE_UNIQUE) return false;

    HeroPaintScheme scheme = {};
    const char* p = value;
    if (strncmp(p, "stock:", 6) == 0) {
        scheme.kind = HeroPaintKind::Stock;
        p += 6;
    } else if (strncmp(p, "authored:", 9) == 0) {
        scheme.kind = HeroPaintKind::Authored;
        p += 9;
    } else {
        return false;
    }
    unsigned length = 0;
    while (*p) {
        if (length == sizeof(scheme.key) - 1) return false;
        if (*p == '%') {
            if (!p[1] || !p[2]) return false;
            const int high = PaintHexDigit(p[1]), low = PaintHexDigit(p[2]);
            if (high < 0 || low < 0 || (high == 0 && low == 0)) return false;
            scheme.key[length++] = static_cast<char>((high << 4) | low);
            p += 3;
        } else {
            scheme.key[length++] = *p++;
        }
    }
    if (!length || !ValidUtf8(reinterpret_cast<const unsigned char*>(scheme.key), length)) return false;
    *result = scheme;
    return true;
}

} // namespace lss::ini
