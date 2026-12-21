#include "tests/support/allure_test_helpers.h"
#include "../../src/core/model/wargear/twin_linked_preview.h"

#include <cstring>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

constexpr const char kStockNwi[] =
    "wargear/wargear/core/race_tau/weapon_ranged/survive/networked_weapon_interface";
constexpr const char kFsNwi[] =
    "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/networked_weapon_interface";

std::string SafeStr(const char* value) {
    return value ? std::string(value) : std::string("<null>");
}

std::string FormatCandidateJson(const char* primaryInput,
                                const char* offhandInput,
                                bool matched,
                                const lss::TwinLinkedPreviewCandidate& out) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"input_primary\": \"" << lss::test::JsonEscape(SafeStr(primaryInput)) << "\",\n"
        << "  \"input_offhand\": \"" << lss::test::JsonEscape(SafeStr(offhandInput)) << "\",\n"
        << "  \"matched\": " << (matched ? "true" : "false") << ",\n"
        << "  \"resolved_primary\": \"" << lss::test::JsonEscape(SafeStr(out.primary)) << "\",\n"
        << "  \"resolved_fallback\": \"" << lss::test::JsonEscape(SafeStr(out.fallback)) << "\"\n"
        << "}";
    return oss.str();
}

std::string FormatLoadoutJson(const char* const* items,
                              size_t count,
                              bool matched,
                              const lss::TwinLinkedPreviewCandidate& out) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"count\": " << count << ",\n"
        << "  \"items\": [";
    if (items) {
        for (size_t i = 0u; i < count; ++i) {
            if (i > 0u) oss << ", ";
            oss << "\"" << lss::test::JsonEscape(SafeStr(items[i])) << "\"";
        }
    }
    oss << "],\n"
        << "  \"matched\": " << (matched ? "true" : "false") << ",\n"
        << "  \"resolved_primary\": \"" << lss::test::JsonEscape(SafeStr(out.primary)) << "\",\n"
        << "  \"resolved_fallback\": \"" << lss::test::JsonEscape(SafeStr(out.fallback)) << "\"\n"
        << "}";
    return oss.str();
}

struct PairingCase {
    const char* paramName;
    const char* edition;
    const char* story;
    const char* weaponLabel;
    const char* mainhand;
    const char* offhand;
    const char* expectedPrimary;
    const char* expectedFallback;
};

inline void PrintTo(const PairingCase& tc, std::ostream* os) {
    *os << tc.paramName;
}

struct PairingParamName {
    std::string operator()(const ::testing::TestParamInfo<PairingCase>& info) const {
        return info.param.paramName;
    }
};

class TwinLinkedPairingSuite : public ::testing::TestWithParam<PairingCase> {};

TEST_P(TwinLinkedPairingSuite, ResolvesExpectedSecondaryPreviewBlueprint) {
    const PairingCase& tc = GetParam();
    allure::test()
        .name(std::string(tc.edition) + " NWI pairs " + tc.weaponLabel + " with secondary preview")
        .description(
            "When the Tau Commander equips a Networked Weapon Interface (NWI) in the offhand slot, "
            "the hero preview must mount the matching twin-linked secondary weapon model alongside "
            "the chosen mainhand weapon. In Final Stand, both the new offhand path and the stock "
            "secondary fallback path are returned.\n\n"
            "**Technical terms:**\n\n"
            "1. `IsTwinLinkedOffhandBlueprint` — detects Retribution and Final Stand NWI offhand blueprint paths.\n"
            "2. `ResolveTwinLinkedPreviewSecondary` — maps `(mainhand, NWI offhand)` to primary and fallback secondary blueprints.\n"
            "3. `TwinLinkedPreviewCandidate` — struct holding `primary` and optional `fallback` secondary blueprint pointers.")
        .epic("Hero Editor & Wargear")
        .feature("Tau Twin-Linked Preview Pairings")
        .story(tc.story)
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp")
        .parameter("Edition", tc.edition)
        .parameter("Weapon", tc.weaponLabel)
        .parameter("Mainhand", tc.mainhand)
        .hiddenParameter("value", tc.paramName);

    allure::step("Verify offhand blueprint is classified as NWI", [&]() {
        lss::test::CheckTrue("IsTwinLinkedOffhandBlueprint returns true",
                             lss::IsTwinLinkedOffhandBlueprint(tc.offhand));
    });

    lss::TwinLinkedPreviewCandidate resolved = {};
    bool matched = false;

    allure::step("Resolve twin-linked secondary blueprint for equipped weapon pair", [&]() {
        matched = lss::ResolveTwinLinkedPreviewSecondary(tc.mainhand, tc.offhand, &resolved);
        lss::test::AttachJson("Twin-linked pairing resolution",
                              FormatCandidateJson(tc.mainhand, tc.offhand, matched, resolved));
    });

    allure::step("Verify primary and fallback secondary preview blueprints", [&]() {
        lss::test::CheckTrue("Resolution succeeds (result = true)", matched);
        lss::test::CheckEq("Resolved primary secondary matches expected blueprint",
                           SafeStr(resolved.primary), SafeStr(tc.expectedPrimary));
        if (tc.expectedFallback == nullptr) {
            lss::test::CheckTrue("Resolved fallback secondary is null for stock Retribution NWI",
                                 resolved.fallback == nullptr);
        } else {
            lss::test::CheckEq("Resolved fallback secondary matches stock blueprint",
                               SafeStr(resolved.fallback), SafeStr(tc.expectedFallback));
        }
    });
}

const std::vector<PairingCase>& RetributionPairingCases() {
    static const std::vector<PairingCase> kCases = {
        {"StockFlamer", "Retribution", "Retribution Stock NWI Pairings", "Flamer",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/flamer",
         kStockNwi,
         "wargear/wargear/core/race_tau/weapon_ranged/survive/flamer_secondary",
         nullptr},
        {"StockAirburstingFrag", "Retribution", "Retribution Stock NWI Pairings", "Airbursting Frag Projector",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/airbursting_frag",
         kStockNwi,
         "wargear/wargear/core/race_tau/weapon_ranged/survive/airbursting_frag_secondary",
         nullptr},
        {"StockBurstCannon", "Retribution", "Retribution Stock NWI Pairings", "Burst Cannon",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/burst_cannon",
         kStockNwi,
         "wargear/wargear/core/race_tau/weapon_ranged/survive/burst_cannon_secondary",
         nullptr},
        {"StockFusionBlaster", "Retribution", "Retribution Stock NWI Pairings", "Fusion Blaster",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/fusion_blaster",
         kStockNwi,
         "wargear/wargear/core/race_tau/weapon_ranged/survive/fusion_blaster_secondary",
         nullptr},
        {"StockPlasmaRifleX02", "Retribution", "Retribution Stock NWI Pairings", "Plasma Rifle x02",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/plasma_rifle_x02",
         kStockNwi,
         "wargear/wargear/core/race_tau/weapon_ranged/survive/plasma_rifle_x02_secondary",
         nullptr},
        {"StockPlasmaRifleDefault", "Retribution", "Retribution Stock NWI Pairings", "Plasma Rifle (default)",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/plasma_rifle_default",
         kStockNwi,
         "wargear/wargear/core/race_tau/weapon_ranged/survive/plasma_rifle_default_secondary",
         nullptr},
    };
    return kCases;
}

const std::vector<PairingCase>& FinalStandPairingCases() {
    static const std::vector<PairingCase> kCases = {
        {"FsFlamer", "Final Stand", "Final Stand NWI Pairings", "FS Flamer",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/flamer",
         kFsNwi,
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/flamer_secondary",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/flamer_secondary"},
        {"FsFlamerHeavy", "Final Stand", "Final Stand NWI Pairings", "FS Heavy Flamer",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/flamer_heavy",
         kFsNwi,
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/flamer_secondary",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/flamer_secondary"},
        {"FsTargetingFlamer", "Final Stand", "Final Stand NWI Pairings", "FS Targeting Cluster Flamer",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/targeting_cluster/flamer",
         kFsNwi,
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/flamer_secondary",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/flamer_secondary"},
        {"FsAirburstingFrag", "Final Stand", "Final Stand NWI Pairings", "FS Airbursting Frag",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/airbursting_frag",
         kFsNwi,
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/airbursting_frag_secondary",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/airbursting_frag_secondary"},
        {"FsTargetingAirburstingFrag", "Final Stand", "Final Stand NWI Pairings", "FS Targeting Cluster Airbursting Frag",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/targeting_cluster/airbursting_frag",
         kFsNwi,
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/airbursting_frag_secondary",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/airbursting_frag_secondary"},
        {"FsBurstCannon", "Final Stand", "Final Stand NWI Pairings", "FS Burst Cannon",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/burst_cannon",
         kFsNwi,
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/burst_cannon_secondary",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/burst_cannon_secondary"},
        {"FsTargetingBurstCannon", "Final Stand", "Final Stand NWI Pairings", "FS Targeting Cluster Burst Cannon",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/targeting_cluster/burst_cannon",
         kFsNwi,
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/burst_cannon_secondary",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/burst_cannon_secondary"},
        {"FsFusionBlaster", "Final Stand", "Final Stand NWI Pairings", "FS Fusion Blaster",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/fusion_blaster",
         kFsNwi,
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/fusion_blaster_secondary",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/fusion_blaster_secondary"},
        {"FsFusionBlasterCannon", "Final Stand", "Final Stand NWI Pairings", "FS Fusion Blaster Cannon",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/fusion_blaster_cannon",
         kFsNwi,
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/fusion_blaster_secondary",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/fusion_blaster_secondary"},
        {"FsTargetingFusionBlaster", "Final Stand", "Final Stand NWI Pairings", "FS Targeting Cluster Fusion Blaster",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/targeting_cluster/fusion_blaster",
         kFsNwi,
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/fusion_blaster_secondary",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/fusion_blaster_secondary"},
        {"FsPlasmaRifleX02", "Final Stand", "Final Stand NWI Pairings", "FS Plasma Rifle x02",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/plasma_rifle_x02",
         kFsNwi,
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/plasma_rifle_x02_secondary",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/plasma_rifle_x02_secondary"},
        {"FsPlasmaRifleX03", "Final Stand", "Final Stand NWI Pairings", "FS Plasma Rifle x03",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/plasma_rifle_x03",
         kFsNwi,
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/plasma_rifle_x02_secondary",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/plasma_rifle_x02_secondary"},
        {"FsTargetingPlasmaRifleX02", "Final Stand", "Final Stand NWI Pairings", "FS Targeting Cluster Plasma Rifle x02",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/targeting_cluster/plasma_rifle_x02",
         kFsNwi,
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/plasma_rifle_x02_secondary",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/plasma_rifle_x02_secondary"},
        {"FsTargetingPlasmaRifleX03", "Final Stand", "Final Stand NWI Pairings", "FS Targeting Cluster Plasma Rifle x03",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/targeting_cluster/plasma_rifle_x03",
         kFsNwi,
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/plasma_rifle_x02_secondary",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/plasma_rifle_x02_secondary"},
        {"FsPlasmaRifleDefault", "Final Stand", "Final Stand NWI Pairings", "FS Plasma Rifle (default)",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/plasma_rifle_default",
         kFsNwi,
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/plasma_rifle_default_secondary",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/plasma_rifle_default_secondary"},
        {"FsTargetingPlasmaRifleDefault", "Final Stand", "Final Stand NWI Pairings", "FS Targeting Cluster Plasma Rifle (default)",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/targeting_cluster/plasma_rifle_default",
         kFsNwi,
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/plasma_rifle_default_secondary",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/plasma_rifle_default_secondary"},
        {"StockPlasmaRifleDefaultWithFsNwi", "Final Stand", "Final Stand NWI Pairings", "Stock Plasma Rifle (default) + FS NWI",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/plasma_rifle_default",
         kFsNwi,
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/plasma_rifle_default_secondary",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/plasma_rifle_default_secondary"},
    };
    return kCases;
}

INSTANTIATE_TEST_SUITE_P(
    RetributionPairings,
    TwinLinkedPairingSuite,
    ::testing::ValuesIn(RetributionPairingCases()),
    PairingParamName{});

INSTANTIATE_TEST_SUITE_P(
    FinalStandPairings,
    TwinLinkedPairingSuite,
    ::testing::ValuesIn(FinalStandPairingCases()),
    PairingParamName{});

struct NonNwiOffhandCase {
    const char* paramName;
    const char* displayName;
    const char* offhandBlueprint;
};

inline void PrintTo(const NonNwiOffhandCase& tc, std::ostream* os) {
    *os << tc.paramName;
}

struct NonNwiOffhandParamName {
    std::string operator()(const ::testing::TestParamInfo<NonNwiOffhandCase>& info) const {
        return info.param.paramName;
    }
};

class TwinLinkedNonNwiOffhandSuite : public ::testing::TestWithParam<NonNwiOffhandCase> {};

TEST_P(TwinLinkedNonNwiOffhandSuite, RejectsNonNwiOffhandAndClearsCandidate) {
    const NonNwiOffhandCase& tc = GetParam();
    allure::test()
        .name(std::string("Non-NWI offhand rejected: ") + tc.displayName)
        .description(
            "Shields, targeting clusters, empty paths, and null offhands do not grant twin-linked "
            "secondary weapons. Pairing any mainhand weapon with a non-NWI offhand must fail cleanly "
            "and clear any prior secondary candidate pointers.\n\n"
            "**Technical terms:**\n\n"
            "1. `IsTwinLinkedOffhandBlueprint` — returns `false` for non-NWI shields, clusters, empty, and null inputs.\n"
            "2. `ResolveTwinLinkedPreviewSecondary` — zeros both `primary` and `fallback` before returning `false`.")
        .epic("Hero Editor & Wargear")
        .feature("Tau Twin-Linked Preview Pairings")
        .story("Non-NWI Offhand Negative Controls")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("normal")
        .tag("cpp")
        .parameter("Offhand", tc.displayName)
        .hiddenParameter("value", tc.paramName);

    constexpr const char* kBurstCannon =
        "wargear/wargear/core/race_tau/weapon_ranged/survive/burst_cannon";

    allure::step("Verify IsTwinLinkedOffhandBlueprint rejects non-NWI offhand", [&]() {
        lss::test::CheckFalse("Offhand is not classified as NWI",
                              lss::IsTwinLinkedOffhandBlueprint(tc.offhandBlueprint));
    });

    lss::TwinLinkedPreviewCandidate resolved = {"sentinel", "sentinel"};
    bool matched = true;

    allure::step("Attempt secondary resolution against Burst Cannon mainhand", [&]() {
        matched = lss::ResolveTwinLinkedPreviewSecondary(kBurstCannon, tc.offhandBlueprint, &resolved);
        lss::test::AttachJson("Non-NWI rejection result",
                              FormatCandidateJson(kBurstCannon, tc.offhandBlueprint, matched, resolved));
    });

    allure::step("Verify pairing fails and output pointers are cleared to null", [&]() {
        lss::test::CheckFalse("Resolution returns false", matched);
        lss::test::CheckTrue("Resolved primary pointer is cleared to null", resolved.primary == nullptr);
        lss::test::CheckTrue("Resolved fallback pointer is cleared to null", resolved.fallback == nullptr);
    });
}

const std::vector<NonNwiOffhandCase>& NonNwiOffhandCases() {
    static const std::vector<NonNwiOffhandCase> kCases = {
        {"StockShieldDefault", "Stock shield_default",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/shield_default"},
        {"StockShieldGenerator", "Stock shield_generator",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/shield_generator"},
        {"StockShieldIridiumPlated", "Stock shield_iridium_plated",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/shield_iridium_plated"},
        {"StockShieldRepulser", "Stock shield_repulser",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/shield_repulser"},
        {"FsShieldDefault", "Final Stand shield_default",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/shield_default"},
        {"FsShieldGenerator", "Final Stand shield_generator",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/shield_generator"},
        {"FsShieldIridiumPlated", "Final Stand shield_iridium_plated",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/shield_iridium_plated"},
        {"FsShieldRepulser", "Final Stand shield_repulser",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/shield_repulser"},
        {"FsTargetingCluster", "Final Stand targeting_cluster",
         "wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/targeting_cluster"},
        {"NullOffhand", "Null offhand pointer", nullptr},
        {"EmptyOffhand", "Empty offhand string", ""},
    };
    return kCases;
}

INSTANTIATE_TEST_SUITE_P(
    NonNwiOffhands,
    TwinLinkedNonNwiOffhandSuite,
    ::testing::ValuesIn(NonNwiOffhandCases()),
    NonNwiOffhandParamName{});

TEST(TwinLinkedPreviewSuite, CaseInsensitiveAndBackslashPathNormalization) {
    allure::test()
        .name("Twin-linked resolver normalizes mixed letter casing and Windows backslashes")
        .description(
            "Blueprint paths read from different engine tables may mix uppercase characters and "
            "backslashes instead of lowercase forward slashes. Twin-linked pairing must still "
            "recognize both weapons and return canonical forward-slash secondary paths.\n\n"
            "**Technical terms:**\n\n"
            "1. `ResolveTwinLinkedPreviewSecondary` — compares blueprints using case-insensitive slash normalization.")
        .epic("Hero Editor & Wargear")
        .feature("Tau Twin-Linked Preview Pairings")
        .story("Blueprint Path Normalization")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("normal")
        .tag("cpp");

    const char* primary = "WARGEAR\\wargear\\core\\race_tau\\weapon_ranged\\survive\\Burst_Cannon";
    const char* offhand = "wargear\\wargear\\core\\race_tau\\weapon_ranged\\survive\\NETWORKED_WEAPON_INTERFACE";
    lss::TwinLinkedPreviewCandidate resolved = {};
    bool matched = false;

    allure::step("Resolve mixed-case backslash mainhand and offhand paths", [&]() {
        matched = lss::ResolveTwinLinkedPreviewSecondary(primary, offhand, &resolved);
        lss::test::AttachJson("Normalized pairing resolution",
                              FormatCandidateJson(primary, offhand, matched, resolved));
    });

    allure::step("Verify canonical secondary blueprint is returned", [&]() {
        lss::test::CheckTrue("Resolution succeeds (result = true)", matched);
        lss::test::CheckEq(
            "Primary secondary matches canonical burst_cannon_secondary",
            SafeStr(resolved.primary),
            std::string("wargear/wargear/core/race_tau/weapon_ranged/survive/burst_cannon_secondary"));
        lss::test::CheckTrue("Fallback secondary is null for stock NWI", resolved.fallback == nullptr);
    });
}

TEST(TwinLinkedPreviewSuite, CellOrderIndependentLoadoutScan) {
    allure::test()
        .name("Loadout scan detects NWI pairings regardless of equipment cell order")
        .description(
            "In a 7-slot hero loadout, mainhand and offhand items can appear in any array position "
            "alongside armor and accessories or sparse empty slots. The loadout scanner must find "
            "both pieces regardless of slot order and resolve the matching secondary weapon.\n\n"
            "**Technical terms:**\n\n"
            "1. `ResolveTwinLinkedPreviewSecondaryFromLoadout` — scans a `count`-element blueprint array for NWI + mainhand.\n"
            "2. `sevenItemsSwapped` — 7-item Final Stand loadout with NWI at index 0 and Fusion Blaster Cannon at index 5.")
        .epic("Hero Editor & Wargear")
        .feature("Tau Twin-Linked Preview Pairings")
        .story("Cell-Order Independent Loadout Scan")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    allure::step("Scan 2-item sparse stock loadout (mainhand at slot 1, NWI at slot 6)", [&]() {
        const char* twoItems[7] = {
            nullptr,
            "wargear/wargear/core/race_tau/weapon_ranged/survive/flamer",
            nullptr,
            nullptr,
            nullptr,
            nullptr,
            kStockNwi,
        };
        lss::TwinLinkedPreviewCandidate resolved = {};
        const bool matched = lss::ResolveTwinLinkedPreviewSecondaryFromLoadout(twoItems, 7u, &resolved);
        lss::test::AttachJson("2-item sparse loadout scan", FormatLoadoutJson(twoItems, 7u, matched, resolved));

        allure::step("Verify stock flamer secondary is resolved", [&]() {
            lss::test::CheckTrue("Loadout scan succeeds (result = true)", matched);
            lss::test::CheckEq(
                "Primary secondary matches stock flamer_secondary",
                SafeStr(resolved.primary),
                std::string("wargear/wargear/core/race_tau/weapon_ranged/survive/flamer_secondary"));
            lss::test::CheckTrue("Fallback secondary is null", resolved.fallback == nullptr);
        });
    });

    allure::step("Scan 7-item swapped-order Final Stand loadout (NWI at slot 0, mainhand at slot 5)", [&]() {
        const char* sevenItemsSwapped[7] = {
            kFsNwi,
            "wargear/wargear/core/race_tau/armor/survive/new/crisis_xv89_armored",
            "wargear/wargear/core/race_tau/accessories/survive/cmd_drone_gun",
            "wargear/wargear/core/race_tau/accessories/survive/energy_battery",
            "wargear/wargear/core/race_tau/accessories/survive/snare_mines",
            "wargear/wargear/core/race_tau/weapon_ranged/survive/new/mainhand/fusion_blaster_cannon",
            "wargear/wargear/core/race_tau/accessories/survive/new/photon_caster",
        };
        lss::TwinLinkedPreviewCandidate resolved = {};
        const bool matched = lss::ResolveTwinLinkedPreviewSecondaryFromLoadout(sevenItemsSwapped, 7u, &resolved);
        lss::test::AttachJson("7-item swapped Final Stand loadout scan",
                              FormatLoadoutJson(sevenItemsSwapped, 7u, matched, resolved));

        allure::step("Verify Final Stand fusion blaster secondary and stock fallback", [&]() {
            lss::test::CheckTrue("Swapped loadout scan succeeds (result = true)", matched);
            lss::test::CheckEq(
                "Primary secondary matches FS fusion_blaster_secondary",
                SafeStr(resolved.primary),
                std::string("wargear/wargear/core/race_tau/weapon_ranged/survive/new/offhand/fusion_blaster_secondary"));
            lss::test::CheckEq(
                "Fallback secondary matches stock fusion_blaster_secondary",
                SafeStr(resolved.fallback),
                std::string("wargear/wargear/core/race_tau/weapon_ranged/survive/fusion_blaster_secondary"));
        });
    });
}

TEST(TwinLinkedPreviewSuite, RejectsInvalidInputsAndNonTauPrimary) {
    allure::test()
        .name("Resolver rejects null outputs, invalid primary weapons, and loadouts without NWI")
        .description(
            "When output pointers are null, when the mainhand weapon is empty, null, or belongs to "
            "another race (such as Space Marine bolters), or when a loadout has no NWI or zero slots, "
            "the resolver must return false without producing a bogus secondary weapon.\n\n"
            "**Technical terms:**\n\n"
            "1. `ResolveTwinLinkedPreviewSecondary` — validates `out != nullptr` and Tau mainhand mapping.\n"
            "2. `ResolveTwinLinkedPreviewSecondaryFromLoadout` — rejects null arrays, `count == 0`, and NWI-less loadouts.")
        .epic("Hero Editor & Wargear")
        .feature("Tau Twin-Linked Preview Pairings")
        .story("Negative Input & Loadout Guards")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("normal")
        .tag("cpp");

    allure::step("Reject null output candidate pointer", [&]() {
        const bool ok = lss::ResolveTwinLinkedPreviewSecondary(
            "wargear/wargear/core/race_tau/weapon_ranged/survive/flamer",
            kStockNwi,
            nullptr);
        lss::test::CheckFalse("Null out pointer returns false", ok);
    });

    allure::step("Reject null, empty, and non-Tau Space Marine primary weapons", [&]() {
        lss::TwinLinkedPreviewCandidate resolved = {"sentinel", "sentinel"};
        const bool nullPrimary = lss::ResolveTwinLinkedPreviewSecondary(nullptr, kStockNwi, &resolved);
        lss::test::CheckFalse("Null primary blueprint is rejected", nullPrimary);
        lss::test::CheckTrue("Primary output cleared on null primary", resolved.primary == nullptr);

        resolved = {"sentinel", "sentinel"};
        const bool emptyPrimary = lss::ResolveTwinLinkedPreviewSecondary("", kStockNwi, &resolved);
        lss::test::CheckFalse("Empty primary blueprint is rejected", emptyPrimary);
        lss::test::CheckTrue("Primary output cleared on empty primary", resolved.primary == nullptr);

        resolved = {"sentinel", "sentinel"};
        const char* marineBolter = "wargear/wargear/core/race_marine/weapon_ranged/survive/bolter";
        const bool nonTauPrimary = lss::ResolveTwinLinkedPreviewSecondary(marineBolter, kStockNwi, &resolved);
        lss::test::AttachJson("Non-Tau primary rejection",
                              FormatCandidateJson(marineBolter, kStockNwi, nonTauPrimary, resolved));
        lss::test::CheckFalse("Non-Tau Space Marine bolter is rejected", nonTauPrimary);
        lss::test::CheckTrue("Primary output cleared on non-Tau primary", resolved.primary == nullptr);
        lss::test::CheckTrue("Fallback output cleared on non-Tau primary", resolved.fallback == nullptr);
    });

    allure::step("Reject NWI-less, null, and zero-count loadouts", [&]() {
        const char* noOffhandLoadout[7] = {
            "wargear/wargear/core/race_tau/weapon_ranged/survive/plasma_rifle_x02",
            "wargear/wargear/core/race_tau/weapon_ranged/survive/shield_generator",
            nullptr,
            nullptr,
            nullptr,
            nullptr,
            nullptr,
        };
        lss::TwinLinkedPreviewCandidate resolved = {"sentinel", "sentinel"};
        const bool noNwi = lss::ResolveTwinLinkedPreviewSecondaryFromLoadout(noOffhandLoadout, 7u, &resolved);
        lss::test::AttachJson("NWI-less loadout scan", FormatLoadoutJson(noOffhandLoadout, 7u, noNwi, resolved));
        lss::test::CheckFalse("Loadout without NWI is rejected", noNwi);
        lss::test::CheckTrue("Primary output cleared for NWI-less loadout", resolved.primary == nullptr);
        lss::test::CheckTrue("Fallback output cleared for NWI-less loadout", resolved.fallback == nullptr);

        resolved = {"sentinel", "sentinel"};
        lss::test::CheckFalse("Null loadout pointer is rejected",
                              lss::ResolveTwinLinkedPreviewSecondaryFromLoadout(nullptr, 7u, &resolved));
        lss::test::CheckTrue("Primary output cleared on null loadout", resolved.primary == nullptr);

        resolved = {"sentinel", "sentinel"};
        lss::test::CheckFalse("Zero-count loadout is rejected",
                              lss::ResolveTwinLinkedPreviewSecondaryFromLoadout(noOffhandLoadout, 0u, &resolved));
        lss::test::CheckTrue("Primary output cleared on zero-count loadout", resolved.primary == nullptr);
    });
}

TEST(TwinLinkedPreviewSuite, SingleItemNwiLoadoutWithoutPrimaryReturnsNoSecondary) {
    allure::test()
        .name("Single-item NWI loadout (count = 1) without primary weapon returns no secondary safely")
        .description(
            "If a 1-element loadout contains only a Networked Weapon Interface offhand and no mainhand "
            "weapon is equipped, scanning with count = 1 must return false and clear output pointers "
            "without reading past the 1-element array boundary.\n\n"
            "**Technical terms:**\n\n"
            "1. `ResolveTwinLinkedPreviewSecondaryFromLoadout` — must stop at `count == 1` and require both `offhand` and `primary`.\n"
            "2. `count = 1` — tight 1-element buffer boundary exercising NWI-only loadout handling.")
        .epic("Hero Editor & Wargear")
        .feature("Tau Twin-Linked Preview Pairings")
        .story("Negative Input & Loadout Guards")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    allure::step("Scan 1-element stock NWI buffer (count = 1) with no primary weapon", [&]() {
        const char* singleStockNwi[1] = {kStockNwi};
        lss::TwinLinkedPreviewCandidate resolved = {"sentinel", "sentinel"};
        const bool matched = lss::ResolveTwinLinkedPreviewSecondaryFromLoadout(singleStockNwi, 1u, &resolved);
        lss::test::AttachJson("Single-item stock NWI scan (count = 1)",
                              FormatLoadoutJson(singleStockNwi, 1u, matched, resolved));

        lss::test::CheckFalse("Single stock NWI without primary returns false", matched);
        lss::test::CheckTrue("Primary output cleared to null", resolved.primary == nullptr);
        lss::test::CheckTrue("Fallback output cleared to null", resolved.fallback == nullptr);
    });

    allure::step("Scan 1-element Final Stand NWI buffer (count = 1) with no primary weapon", [&]() {
        const char* singleFsNwi[1] = {kFsNwi};
        lss::TwinLinkedPreviewCandidate resolved = {"sentinel", "sentinel"};
        const bool matched = lss::ResolveTwinLinkedPreviewSecondaryFromLoadout(singleFsNwi, 1u, &resolved);
        lss::test::AttachJson("Single-item FS NWI scan (count = 1)",
                              FormatLoadoutJson(singleFsNwi, 1u, matched, resolved));

        lss::test::CheckFalse("Single FS NWI without primary returns false", matched);
        lss::test::CheckTrue("Primary output cleared to null", resolved.primary == nullptr);
        lss::test::CheckTrue("Fallback output cleared to null", resolved.fallback == nullptr);
    });

    allure::step("Scan multi-slot loadout containing NWI and accessories without a primary weapon", [&]() {
        const char* nwiWithoutMainhand[4] = {
            kFsNwi,
            "wargear/wargear/core/race_tau/armor/survive/new/crisis_xv89_armored",
            "wargear/wargear/core/race_tau/accessories/survive/cmd_drone_gun",
            nullptr,
        };
        lss::TwinLinkedPreviewCandidate resolved = {"sentinel", "sentinel"};
        const bool matched = lss::ResolveTwinLinkedPreviewSecondaryFromLoadout(nwiWithoutMainhand, 4u, &resolved);
        lss::test::AttachJson("Multi-slot NWI without mainhand scan",
                              FormatLoadoutJson(nwiWithoutMainhand, 4u, matched, resolved));

        lss::test::CheckFalse("NWI + accessories without mainhand returns false", matched);
        lss::test::CheckTrue("Primary output cleared to null", resolved.primary == nullptr);
        lss::test::CheckTrue("Fallback output cleared to null", resolved.fallback == nullptr);
    });
}

} // namespace
