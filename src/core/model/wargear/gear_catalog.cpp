#include "gear_catalog.h"
#include "../heroes/hero_identity.h"

namespace lss::ui {

// The final three catalogue entries on each hero page are stock prestige rewards.
// Pair values: -1 unknown, 0 not offhand-capable, 1 explicitly offhand-capable.
const NativeGearRule kNativeGearRules[] = {
    {0,0,0,0,-1},
    {1,0,3,0,-1},
    {2,0,3,0,-1},
    {3,0,1,1,-1},
    {4,0,1,1,-1},
    {5,0,4,1,-1},
    {6,0,0,1,-1},
    {7,0,3,1,1},
    {8,0,4,1,-1},
    {9,0,3,1,-1},
    {10,0,0,1,-1},
    {11,0,0,1,-1},
    {12,0,3,1,-1},
    {13,0,1,2,-1},
    {14,0,1,3,-1},
    {15,0,3,4,0},
    {16,0,2,5,-1},
    {17,0,0,6,-1},
    {18,0,1,7,-1},
    {19,0,1,8,-1},
    {20,0,3,9,1},
    {21,0,1,10,-1},
    {22,0,1,11,-1},
    {23,0,1,12,-1},
    {24,0,0,13,-1},
    {25,0,4,14,-1},
    {26,0,2,15,-1},
    {27,0,1,16,-1},
    {28,0,1,17,-1},
    {29,0,0,18,-1},
    {30,0,3,19,0},
    {31,0,2,20,-1},
    {32,1,0,0,-1},
    {33,1,4,0,-1},
    {34,1,3,0,-1},
    {35,1,1,1,-1},
    {36,1,1,1,-1},
    {37,1,3,1,0},
    {38,1,0,1,-1},
    {39,1,3,1,0},
    {40,1,3,1,1},
    {41,1,0,1,-1},
    {42,1,3,1,-1},
    {43,1,1,1,-1},
    {44,1,1,2,-1},
    {45,1,0,3,-1},
    {46,1,1,4,-1},
    {47,1,2,5,-1},
    {48,1,3,6,1},
    {49,1,1,7,-1},
    {50,1,1,8,-1},
    {51,1,0,9,-1},
    {52,1,2,10,-1},
    {53,1,1,11,-1},
    {54,1,3,12,0},
    {55,1,1,13,-1},
    {56,1,0,14,-1},
    {57,1,1,15,-1},
    {58,1,3,16,0},
    {59,1,1,17,-1},
    {60,1,1,18,-1},
    {61,1,0,19,-1},
    {62,1,2,20,-1},
    {63,2,0,0,-1},
    {64,2,3,0,-1},
    {65,2,3,0,-1},
    {66,2,1,1,-1},
    {67,2,1,1,-1},
    {68,2,3,1,1},
    {69,2,4,1,-1},
    {70,2,3,1,0},
    {71,2,0,1,-1},
    {72,2,3,1,-1},
    {73,2,3,1,-1},
    {74,2,3,1,-1},
    {75,2,0,1,-1},
    {76,2,1,2,-1},
    {77,2,4,3,-1},
    {78,2,1,4,-1},
    {79,2,2,5,-1},
    {80,2,1,6,-1},
    {81,2,3,7,1},
    {82,2,1,8,-1},
    {83,2,0,9,-1},
    {84,2,1,10,-1},
    {85,2,3,11,0},
    {86,2,1,12,-1},
    {87,2,0,13,-1},
    {88,2,1,14,-1},
    {89,2,2,15,-1},
    {90,2,3,16,0},
    {91,2,0,17,-1},
    {92,2,1,18,-1},
    {93,2,1,19,-1},
    {94,2,2,20,-1},
    {95,3,0,0,-1},
    {96,3,3,0,-1},
    {97,3,1,1,-1},
    {98,3,3,1,0},
    {99,3,0,1,-1},
    {100,3,0,1,-1},
    {101,3,1,1,-1},
    {102,3,3,1,-1},
    {103,3,3,1,-1},
    {104,3,0,1,-1},
    {105,3,3,1,-1},
    {106,3,1,2,-1},
    {107,3,1,3,-1},
    {108,3,3,4,0},
    {109,3,2,5,-1},
    {110,3,0,6,-1},
    {111,3,1,7,-1},
    {112,3,1,8,-1},
    {113,3,1,9,-1},
    {114,3,3,10,0},
    {115,3,1,11,-1},
    {116,3,1,12,-1},
    {117,3,0,13,-1},
    {118,3,3,14,0},
    {119,3,2,15,-1},
    {120,3,1,16,-1},
    {121,3,0,17,-1},
    {122,3,1,18,-1},
    {123,3,3,19,0},
    {124,3,2,20,-1},
    {125,4,3,0,-1},
    {126,4,0,0,-1},
    {127,4,4,0,-1},
    {128,4,3,1,0},
    {129,4,3,1,1},
    {130,4,0,1,-1},
    {131,4,1,1,-1},
    {132,4,1,1,-1},
    {133,4,3,1,-1},
    {134,4,1,1,-1},
    {135,4,1,1,-1},
    {136,4,3,1,-1},
    {137,4,1,2,-1},
    {138,4,0,3,-1},
    {139,4,1,4,-1},
    {140,4,2,5,-1},
    {141,4,3,6,1},
    {142,4,1,7,-1},
    {143,4,1,8,-1},
    {144,4,0,9,-1},
    {145,4,2,10,-1},
    {146,4,1,11,-1},
    {147,4,3,12,0},
    {148,4,0,13,-1},
    {149,4,1,14,-1},
    {150,4,3,15,0},
    {151,4,1,16,-1},
    {152,4,0,17,-1},
    {153,4,1,18,-1},
    {154,4,1,19,-1},
    {155,4,2,20,-1},
    {156,5,3,0,-1},
    {157,5,0,0,-1},
    {158,5,1,1,-1},
    {159,5,0,1,-1},
    {160,5,3,1,1},
    {161,5,4,1,-1},
    {162,5,4,1,-1},
    {163,5,4,1,-1},
    {164,5,1,1,-1},
    {165,5,0,1,-1},
    {166,5,1,1,-1},
    {167,5,3,1,-1},
    {168,5,1,2,-1},
    {169,5,1,3,-1},
    {170,5,0,4,-1},
    {171,5,2,5,-1},
    {172,5,3,6,1},
    {173,5,1,7,-1},
    {174,5,0,8,-1},
    {175,5,1,9,-1},
    {176,5,2,10,-1},
    {177,5,1,11,-1},
    {178,5,0,12,-1},
    {179,5,4,13,-1},
    {180,5,1,14,-1},
    {181,5,2,15,-1},
    {182,5,0,16,-1},
    {183,5,1,17,-1},
    {184,5,4,18,-1},
    {185,5,1,19,-1},
    {186,5,2,20,-1},
    {187,6,3,0,-1},
    {188,6,0,0,-1},
    {189,6,1,1,-1},
    {190,6,1,1,-1},
    {191,6,0,1,-1},
    {192,6,4,1,-1},
    {193,6,4,1,-1},
    {194,6,0,1,-1},
    {195,6,1,1,-1},
    {196,6,4,1,-1},
    {197,6,3,1,1},
    {198,6,1,2,-1},
    {199,6,4,3,-1},
    {200,6,1,4,-1},
    {201,6,2,5,-1},
    {202,6,1,6,-1},
    {203,6,3,7,1},
    {204,6,1,8,-1},
    {205,6,4,9,-1},
    {206,6,1,10,-1},
    {207,6,3,11,1},
    {208,6,1,12,-1},
    {209,6,0,13,-1},
    {210,6,1,14,-1},
    {211,6,2,15,-1},
    {212,6,4,16,-1},
    {213,6,0,17,-1},
    {214,6,1,18,-1},
    {215,6,1,19,-1},
    {216,6,2,20,-1},
    {217,7,0,0,-1},
    {218,7,3,0,-1},
    {219,7,2,0,-1},
    {220,7,1,1,-1},
    {221,7,4,1,-1},
    {222,7,0,1,-1},
    {223,7,3,1,1},
    {224,7,3,1,-1},
    {225,7,1,1,-1},
    {226,7,1,1,-1},
    {227,7,1,1,-1},
    {228,7,3,1,1},
    {229,7,1,2,-1},
    {230,7,1,3,-1},
    {231,7,0,4,-1},
    {232,7,2,5,-1},
    {233,7,3,6,1},
    {234,7,1,7,-1},
    {235,7,0,8,-1},
    {236,7,0,9,-1},
    {237,7,2,10,-1},
    {238,7,4,11,-1},
    {239,7,0,12,-1},
    {240,7,1,13,-1},
    {241,7,1,14,-1},
    {242,7,4,15,-1},
    {243,7,1,16,-1},
    {244,7,3,17,-1},
    {245,7,1,18,-1},
    {246,7,1,19,-1},
    {247,7,2,20,-1},
    {248,0,2,0,-1},
    {249,0,1,0,-1},
    {250,0,1,0,-1},
    {251,1,2,0,-1},
    {252,1,1,0,-1},
    {253,1,1,0,-1},
    {254,2,2,0,-1},
    {255,2,1,0,-1},
    {256,2,1,0,-1},
    {257,3,2,0,-1},
    {258,3,1,0,-1},
    {259,3,1,0,-1},
    {260,4,2,0,-1},
    {261,4,1,0,-1},
    {262,4,1,0,-1},
    {263,5,2,0,-1},
    {264,5,1,0,-1},
    {265,5,1,0,-1},
    {266,6,2,0,-1},
    {267,6,1,0,-1},
    {268,6,1,0,-1},
    {269,7,2,0,-1},
    {270,7,1,0,-1},
    {271,7,1,0,-1},
};
static_assert(sizeof(kNativeGearRules) / sizeof(kNativeGearRules[0]) == kNativeGearRuleCount, "gear catalogue count changed");
constexpr unsigned kStandaloneGearCellCount = 7u;
const NativeGearRule* NativeGearRuleFor(unsigned ordinal) {
    unsigned lo = 0u, hi = kNativeGearRuleCount;
    while (lo < hi) {
        const unsigned mid = lo + (hi - lo) / 2u;
        if (kNativeGearRules[mid].ordinal == ordinal) return &kNativeGearRules[mid];
        if (kNativeGearRules[mid].ordinal < ordinal) lo = mid + 1u;
        else hi = mid;
    }
    return 0;
}

bool NativeAiGearCellsValid(const unsigned* cells, unsigned count) {
    if (!cells || count > kStandaloneGearCellCount) return false;
    unsigned mask = 0u;
    for (unsigned i = 0u; i < count; ++i) {
        if (cells[i] >= kStandaloneGearCellCount || (mask & (1u << cells[i]))) return false;
        mask |= 1u << cells[i];
    }
    return true;
}

namespace {

bool StandaloneCellAllows(unsigned cell, NativeGearCellClass cellClass) {
    return (cellClass == NATIVE_GEAR_ACCESSORY && cell < 3u) ||
        (cellClass == NATIVE_GEAR_ARMOR && cell == 3u) ||
        (cellClass == NATIVE_GEAR_COMMANDER && cell == 4u) ||
        ((cellClass == NATIVE_GEAR_MAIN || cellClass == NATIVE_GEAR_OFFHAND) &&
         (cell == 5u || cell == 6u));
}

bool ReadStandaloneProfileRule(const void*, unsigned, unsigned ordinal, NativeGearProfileRule* out) {
    const auto* rule = NativeGearRuleFor(ordinal);
    if (!rule) return false;
    *out = {rule->ordinal, rule->hero, rule->minLevel, static_cast<NativeGearCellClass>(rule->cellClass)};
    return true;
}

bool StandaloneProfileCellAllows(const void*, unsigned, unsigned cell, NativeGearCellClass cellClass) {
    return StandaloneCellAllows(cell, cellClass);
}

}  // namespace

bool NativeGearProfileValid(const NativeGearProfileRules& rules, unsigned hero, unsigned level,
                            const unsigned* gear, const unsigned* cells, unsigned count) {
    if (!rules.read || !level || !gear || (cells && !rules.allowsCell)) return false;
    for (unsigned index = 0; index < count; ++index) {
        NativeGearProfileRule rule = {};
        if (!rules.read(rules.context, hero, gear[index], &rule) || rule.ordinal != gear[index] ||
            rule.hero != hero || rule.minLevel > level) return false;
        if (cells && !rules.allowsCell(rules.context, hero, cells[index], rule.cellClass)) return false;
        for (unsigned previous = 0; previous < index; ++previous) {
            if (gear[previous] == gear[index] || (cells && cells[previous] == cells[index])) return false;
        }
    }
    return true;
}

bool StandaloneGearProfileValid(unsigned hero, unsigned level, const unsigned* gear,
                                const unsigned* cells, unsigned count) {
    const NativeGearProfileRules rules = {nullptr, ReadStandaloneProfileRule, StandaloneProfileCellAllows};
    return hero < lss::kHeroCount && count <= kStandaloneGearCellCount &&
        NativeGearProfileValid(rules, hero, level, gear, cells, count);
}

bool NativeAiGearCellsMatchRules(unsigned hero, const unsigned* gear, unsigned count,
                                const unsigned* cells) {
    if (hero >= lss::kHeroCount || !gear || !NativeAiGearCellsValid(cells, count)) return false;
    for (unsigned i = 0u; i < count; ++i) {
        const NativeGearRule* rule = NativeGearRuleFor(gear[i]);
        if (!rule || rule->hero != hero) return false;
        if (!StandaloneCellAllows(cells[i], static_cast<NativeGearCellClass>(rule->cellClass))) return false;
    }
    return true;
}

}  // namespace lss::ui
