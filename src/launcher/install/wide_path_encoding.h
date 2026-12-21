#ifndef LSS_WIDE_PATH_ENCODING_H
#define LSS_WIDE_PATH_ENCODING_H

#include <windows.h>
#include <limits.h>
#include <string.h>
#include <wchar.h>

// Strict conversion primitives for the transaction boundary. They perform no
// filesystem IO. Every buffer capacity is in elements, including the NUL.
namespace lss_install {

inline bool StrictWideToUtf8(const wchar_t* wide, char* utf8, unsigned capacity) {
    return wide && utf8 && capacity && capacity <= INT_MAX &&
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1, utf8,
                            static_cast<int>(capacity), 0, 0) > 0;
}
inline bool StrictUtf8ToWide(const char* utf8, wchar_t* wide, unsigned capacity) {
    return utf8 && wide && capacity && capacity <= INT_MAX &&
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, wide,
                            static_cast<int>(capacity)) > 0;
}

// Compatibility entry for an existing narrow V1 caller. Reject substitution,
// best-fit mappings and malformed byte sequences instead of changing a path.
inline bool StrictAcpToWide(const char* acp, wchar_t* wide, unsigned capacity) {
    if (!acp || !wide || !capacity || capacity > INT_MAX ||
        !MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, acp, -1, wide, static_cast<int>(capacity))) return false;
    char roundtrip[MAX_PATH * 8];
    BOOL substituted = FALSE;
    const UINT codepage = GetACP();
    const DWORD flags = codepage == CP_UTF8 ? WC_ERR_INVALID_CHARS : WC_NO_BEST_FIT_CHARS;
    const int result = WideCharToMultiByte(codepage, flags, wide, -1, roundtrip,
                                            sizeof(roundtrip), 0,
                                            codepage == CP_UTF8 ? 0 : &substituted);
    return result > 0 && !substituted && !strcmp(acp, roundtrip);
}

inline bool StrictWideToAcp(const wchar_t* wide, char* acp, unsigned capacity) {
    if (!wide || !acp || !capacity || capacity > INT_MAX) return false;
    const UINT codepage = GetACP();
    const DWORD flags = codepage == CP_UTF8 ? WC_ERR_INVALID_CHARS : WC_NO_BEST_FIT_CHARS;
    BOOL substituted = FALSE;
    const int n = WideCharToMultiByte(codepage, flags, wide, -1, acp,
                                      static_cast<int>(capacity), 0,
                                      codepage == CP_UTF8 ? 0 : &substituted);
    wchar_t roundtrip[MAX_PATH * 2];
    if (n <= 0 || substituted ||
        !StrictAcpToWide(acp, roundtrip, sizeof(roundtrip) / sizeof(roundtrip[0]))) return false;
    const size_t length = wcslen(wide);
    return wcslen(roundtrip) == length && !memcmp(wide, roundtrip, length * sizeof(wchar_t));
}

inline bool StrictAcpToUtf8(const char* acp, char* utf8, unsigned capacity) {
    wchar_t wide[MAX_PATH * 2];
    return StrictAcpToWide(acp, wide, sizeof(wide) / sizeof(wide[0])) &&
        StrictWideToUtf8(wide, utf8, capacity);
}

inline bool StrictUtf8ToAcp(const char* utf8, char* acp, unsigned capacity) {
    wchar_t wide[MAX_PATH * 2];
    return StrictUtf8ToWide(utf8, wide, sizeof(wide) / sizeof(wide[0])) &&
        StrictWideToAcp(wide, acp, capacity);
}

// Arithmetic helper only: an ASCII current root does not prove the writer's
// original root spelling or ACP. The W transaction entry refuses all V1
// directory records until independent origin evidence is available.
// `relative` is a validated compiled ASCII path, not journal input.
inline bool V1DirectoryRelativeOffset(const wchar_t* normalized_root, const char* relative,
                                      unsigned absolute_ansi_offset, unsigned* relative_offset) {
    if (!normalized_root || !relative || !relative_offset) return false;
    unsigned root_length = 0;
    while (normalized_root[root_length]) {
        const wchar_t c = normalized_root[root_length];
        if (c < 32 || c > 126 || c == L'/') return false;
        if (++root_length >= MAX_PATH * 2u) return false;
    }
    if (root_length <= 3u || normalized_root[1] != L':' || normalized_root[2] != L'\\' ||
        normalized_root[root_length - 1u] == L'\\') return false;
    unsigned relative_length = 0;
    while (relative[relative_length]) {
        const unsigned char c = static_cast<unsigned char>(relative[relative_length]);
        if (c < 32u || c > 126u || ++relative_length >= MAX_PATH * 2u) return false;
    }
    if (!relative_length || relative[0] == '\\' || relative[0] == '/' ||
        absolute_ansi_offset <= root_length + 1u) return false;
    const unsigned offset = absolute_ansi_offset - root_length - 1u;
    if (offset >= relative_length || (relative[offset] != '\\' && relative[offset] != '/')) return false;
    *relative_offset = offset;
    return true;
}

} // namespace lss_install
#endif
