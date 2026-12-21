#ifndef LSS_BLUEPRINT_IDENTITY_H
#define LSS_BLUEPRINT_IDENTITY_H

#include <string_view>

namespace lss {

constexpr unsigned kBlueprintPathCapacity = 192u;

inline char NormalizeBlueprintCharacter(char value) {
    if (value == '\\') return '/';
    if (value >= 'A' && value <= 'Z') return static_cast<char>(value + ('a' - 'A'));
    return value;
}

inline bool SameBlueprint(std::string_view first, std::string_view second) {
    if (first.size() != second.size()) return false;
    for (std::size_t i = 0; i < first.size(); ++i)
        if (NormalizeBlueprintCharacter(first[i]) != NormalizeBlueprintCharacter(second[i])) return false;
    return true;
}

inline bool SameBlueprint(const char* first, const char* second) {
    if (!first || !second) return false;
    while (*first && *second && NormalizeBlueprintCharacter(*first) == NormalizeBlueprintCharacter(*second)) {
        ++first;
        ++second;
    }
    return *first == '\0' && *second == '\0';
}

inline const char* BlueprintBasename(const char* path) {
    if (!path) return "";
    const char* last = path;
    for (const char* p = path; *p; ++p) {
        if (*p == '/' || *p == '\\') last = p + 1;
    }
    return last;
}

} // namespace lss

#endif
