#ifndef LSS_GEAR_CATALOG_H
#define LSS_GEAR_CATALOG_H

namespace lss::ui {

enum NativeGearCellClass {
    NATIVE_GEAR_ARMOR = 0,
    NATIVE_GEAR_ACCESSORY = 1,
    NATIVE_GEAR_COMMANDER = 2,
    NATIVE_GEAR_MAIN = 3,
    NATIVE_GEAR_OFFHAND = 4
};

struct NativeGearRule {
    unsigned short ordinal;
    unsigned char hero;
    unsigned char cellClass;
    unsigned char minLevel;
    signed char pair;
};

struct NativeGearProfileRule {
    unsigned ordinal;
    unsigned hero;
    unsigned minLevel;
    NativeGearCellClass cellClass;
};

// Borrowed for one validation. The source supplies the current hero catalogue
// and cell layout after joining them to the native editor owner.
struct NativeGearProfileRules {
    const void* context;
    bool (*read)(const void*, unsigned hero, unsigned ordinal, NativeGearProfileRule*);
    bool (*allowsCell)(const void*, unsigned hero, unsigned cell, NativeGearCellClass);
};

bool NativeGearProfileValid(const NativeGearProfileRules& rules, unsigned hero, unsigned level,
                            const unsigned* gear, const unsigned* cells, unsigned count);
bool StandaloneGearProfileValid(unsigned hero, unsigned level, const unsigned* gear,
                                const unsigned* cells, unsigned count);

// The catalogue is immutable; unknown ordinals remain unproved and return null.
enum : unsigned { kStandaloneOrdinaryGearCount = 248u, kNativeGearRuleCount = 272u };

// List 1 follows all eight ordinary hero pages in the stock ordinal catalogue.
inline unsigned StandalonePrestigeWargearRank(unsigned ordinal) {
    return ordinal >= kStandaloneOrdinaryGearCount && ordinal < kNativeGearRuleCount
        ? 1u + (ordinal - kStandaloneOrdinaryGearCount) % 3u : 0u;
}
inline unsigned RequiredStandalonePrestige(const unsigned* gear, unsigned count) {
    unsigned required = 0u;
    for (unsigned i = 0u; i < count; ++i) {
        const unsigned rank = StandalonePrestigeWargearRank(gear[i]);
        if (rank > required) required = rank;
    }
    return required;
}
const NativeGearRule* NativeGearRuleFor(unsigned ordinal);
bool NativeAiGearCellsValid(const unsigned* cells, unsigned count);
bool NativeAiGearCellsMatchRules(unsigned hero, const unsigned* gear, unsigned count,
                                const unsigned* cells);

}  // namespace lss::ui

#endif
