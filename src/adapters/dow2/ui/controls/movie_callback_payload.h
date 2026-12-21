#ifndef LSS_MOVIE_CALLBACK_PAYLOAD_H
#define LSS_MOVIE_CALLBACK_PAYLOAD_H

#include <limits.h>

namespace lss::ui {

// The caller supplies a bounded, NUL-terminated movie callback payload.
inline bool ReadMovieCallbackUnsigned(const char*& cursor, unsigned* result, bool moreFields) {
    if (!cursor || !result || *cursor < '0' || *cursor > '9') return false;

    unsigned value = 0u;
    do {
        const unsigned digit = static_cast<unsigned>(*cursor - '0');
        if (value > (UINT_MAX - digit) / 10u) return false;
        value = value * 10u + digit;
        ++cursor;
    } while (*cursor >= '0' && *cursor <= '9');

    if (moreFields) {
        if (*cursor != ';') return false;
        ++cursor;
    } else if (*cursor != '\0') {
        return false;
    }

    *result = value;
    return true;
}

} // namespace lss::ui

#endif
