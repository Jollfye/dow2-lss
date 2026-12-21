#ifndef LSS_STORAGE_INI_READER_H
#define LSS_STORAGE_INI_READER_H

// Bounded INI lookups over caller-owned text.
namespace lss { namespace ini {

inline bool ValidUtf8(const unsigned char* p, unsigned n) {
    if (!p) return n == 0u;
    for (unsigned i = 0u; i < n;) {
        unsigned c = p[i++], need = 0u, value = 0u, minimum = 0u;
        if (!c) return false;
        if (c < 0x80u) continue;
        if (c >= 0xC2u && c <= 0xDFu) { need=1u; value=c & 31u; minimum=0x80u; }
        else if (c >= 0xE0u && c <= 0xEFu) { need=2u; value=c & 15u; minimum=0x800u; }
        else if (c >= 0xF0u && c <= 0xF4u) { need=3u; value=c & 7u; minimum=0x10000u; }
        else return false;
        if (need > n - i) return false;
        for (unsigned j=0u; j<need; ++j) {
            c=p[i++]; if ((c & 0xC0u) != 0x80u) return false;
            value=(value << 6u) | (c & 63u);
        }
        if (value < minimum || value > 0x10FFFFu || (value >= 0xD800u && value <= 0xDFFFu))
            return false;
    }
    return true;
}

enum ValueResult { VALUE_ABSENT, VALUE_UNIQUE, VALUE_INVALID };
inline bool Space(unsigned char c) { return c == ' ' || c == '\t' || c == '\r'; }
inline unsigned char Lower(unsigned char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<unsigned char>(c - 'A' + 'a') : c;
}
inline bool Equal(const char* a, unsigned n, const char* b) {
    if (!a || !b) return false;
    unsigned i = 0;
    while (i < n && b[i] && Lower(static_cast<unsigned char>(a[i])) ==
           Lower(static_cast<unsigned char>(b[i]))) ++i;
    return i == n && !b[i];
}
inline bool TokenEqual(const char* a, const char* b) {
    if (!a || !b) return false;
    unsigned i = 0;
    while (a[i] && b[i] && Lower(static_cast<unsigned char>(a[i])) ==
           Lower(static_cast<unsigned char>(b[i]))) ++i;
    return !a[i] && !b[i];
}

// Strict section lookup rejects repeated section headers. Callers can require
// malformed bare keys to invalidate a reserved section.
inline ValueResult Lookup(const unsigned char* text, unsigned size, const char* section,
                          const char* key, char* value, unsigned capacity,
                          bool strict_sections, bool bare_key_is_invalid = false) {
    if (!text || !section || !key || !value || capacity < 2u) return VALUE_INVALID;
    value[0] = 0;
    bool in_section = false;
    unsigned sections = 0u, found = 0u;
    for (unsigned i = 0u; i < size;) {
        unsigned end = i;
        while (end < size && text[end] != '\n') ++end;
        unsigned a = i, b = end;
        while (a < b && Space(text[a])) ++a;
        while (b > a && Space(text[b - 1u])) --b;
        if (a < b && text[a] == '[') {
            unsigned close = a + 1u;
            while (close < b && text[close] != ']') ++close;
            in_section = close < b && Equal(reinterpret_cast<const char*>(text + a + 1u),
                                             close - a - 1u, section);
            if (in_section && strict_sections && close + 1u != b) in_section = false;
            if (in_section) ++sections;
        } else if (in_section && a < b && text[a] != ';' && text[a] != '#') {
            unsigned eq = a;
            while (eq < b && text[eq] != '=') ++eq;
            unsigned ke = eq;
            while (ke > a && Space(text[ke - 1u])) --ke;
            if (eq == b && bare_key_is_invalid &&
                Equal(reinterpret_cast<const char*>(text + a), ke - a, key)) return VALUE_INVALID;
            if (eq < b && Equal(reinterpret_cast<const char*>(text + a), ke - a, key)) {
                unsigned va = eq + 1u, vb = b;
                while (va < vb && Space(text[va])) ++va;
                while (vb > va && Space(text[vb - 1u])) --vb;
                if (++found != 1u || vb - va >= capacity) return VALUE_INVALID;
                for (unsigned j = 0u; j < vb - va; ++j) value[j] = static_cast<char>(text[va+j]);
                value[vb - va] = 0;
            }
        }
        i = end < size ? end + 1u : end;
    }
    if (strict_sections && sections > 1u) return VALUE_INVALID;
    return found ? VALUE_UNIQUE : VALUE_ABSENT;
}
inline bool Unsigned(const char* value, unsigned min, unsigned max, unsigned* out) {
    if (!value || !*value || !out) return false;
    unsigned n = 0u;
    for (const char* p = value; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
        const unsigned d = static_cast<unsigned>(*p - '0');
        if (n > (0xFFFFFFFFu - d) / 10u) return false;
        n = n * 10u + d;
    }
    if (n < min || n > max) return false;
    *out = n;
    return true;
}
inline bool Gear(const char* value, unsigned* gear, unsigned* count) {
    if (!value || !gear || !count) return false;
    if (TokenEqual(value, "none")) { *count = 0u; return true; }
    unsigned used = 0u, start = 0u, i = 0u;
    for (;;) {
        if (value[i] && value[i] != ',') { ++i; continue; }
        const unsigned n = i - start;
        if (!n || n >= 32u || used >= 7u) return false;
        char item[32];
        for (unsigned j = 0u; j < n; ++j) item[j] = value[start+j];
        item[n] = 0;
        if ((n > 1u && item[0] == '0') || !Unsigned(item, 0u, 271u, &gear[used])) return false;
        ++used;
        if (!value[i]) break;
        start = ++i;
    }
    *count = used;
    return true;
}

}} // namespace lss::ini
#endif
