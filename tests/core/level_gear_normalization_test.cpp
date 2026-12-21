#include "tests/support/allure_test_helpers.h"
#include "../../src/core/model/heroes/companion_profile.h"
#include "../../src/core/model/wargear/level_gear_normalization.h"

#include <cstring>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct StubContext {
    unsigned maxLevel;
    bool sourceValid;
    bool normalizeOk;
    bool normalizedValid;
    bool normalizedBadCells;
};

bool CheckGear(void* raw, unsigned, unsigned level, const lss::HeroGear& gear, const char** why) {
    const StubContext* ctx = static_cast<const StubContext*>(raw);
    if (!ctx->sourceValid) {
        if (why) *why = "gear_invalid_native";
        return false;
    }
    for (unsigned i = 0u; i < gear.count; ++i) {
        if (gear.ordinal[i] == 99u && level > ctx->maxLevel) {
            if (why) *why = lss::ui::kGearLevelLocked;
            return false;
        }
        if (gear.ordinal[i] == 99u && level <= ctx->maxLevel) continue;
        if (gear.ordinal[i] >= 50u && level < 10u) {
            if (why) *why = lss::ui::kGearLevelLocked;
            return false;
        }
    }
    return true;
}

bool NormalizeGear(void* raw, unsigned, unsigned, unsigned, const lss::HeroGear&,
                   lss::HeroGear* out, const char** why) {
    const StubContext* ctx = static_cast<const StubContext*>(raw);
    if (!ctx->normalizeOk) {
        if (why) *why = "normalize_failed";
        return false;
    }
    *out = {};
    out->present = true;
    out->has_cells = !ctx->normalizedBadCells;
    out->validation = lss::CONFIG_VALID;
    out->count = 2u;
    out->ordinal[0] = ctx->normalizedValid ? 1u : 77u;
    out->ordinal[1] = 2u;
    out->cells[0] = 3u;
    out->cells[1] = 5u;
    return true;
}

lss::HeroGear MakeLoadout(unsigned ord0, unsigned ord1) {
    lss::HeroGear gear = {};
    gear.present = true;
    gear.has_cells = true;
    gear.validation = lss::CONFIG_VALID;
    gear.count = 2u;
    gear.ordinal[0] = ord0;
    gear.ordinal[1] = ord1;
    gear.cells[0] = 3u;
    gear.cells[1] = 5u;
    return gear;
}

std::string WhyText(const char* why) {
    return why ? std::string(why) : std::string("<null>");
}

std::string FormatHeroGearJson(const lss::HeroGear& gear) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"present\": " << (gear.present ? "true" : "false") << ",\n"
        << "  \"has_cells\": " << (gear.has_cells ? "true" : "false") << ",\n"
        << "  \"validation\": " << static_cast<int>(gear.validation) << ",\n"
        << "  \"count\": " << gear.count << ",\n"
        << "  \"items\": [";
    for (unsigned i = 0u; i < gear.count && i < lss::kHeroGearMax; ++i) {
        if (i > 0u) oss << ", ";
        oss << "{\"index\": " << i
            << ", \"ordinal\": " << gear.ordinal[i]
            << ", \"cell\": " << gear.cells[i] << "}";
    }
    oss << "]\n}";
    return oss.str();
}

struct NormalizationRejectCase {
    const char* paramName;
    const char* displayName;
    unsigned sourceLevel;
    unsigned targetLevel;
    bool passCheckCallback;
    bool passNormalizeCallback;
    bool sourceValid;
    bool normalizedValid;
    bool normalizedBadCells;
    const char* expectedWhy;
};

inline void PrintTo(const NormalizationRejectCase& tc, std::ostream* os) {
    *os << tc.paramName;
}

struct NormalizationRejectParamName {
    std::string operator()(const ::testing::TestParamInfo<NormalizationRejectCase>& info) const {
        return info.param.paramName;
    }
};

class LevelGearNormalizationRejectSuite : public ::testing::TestWithParam<NormalizationRejectCase> {};

TEST(LevelGearNormalizationSuite, TargetEligibleGearPreservedWithoutNormalization) {
    allure::test()
        .name("Target-eligible gear is preserved without normalization across level changes")
        .description(
            "When a player raises or changes an AI companion's level and every equipped item "
            "remains legal at the target level, the loadout must stay untouched without triggering "
            "fallback replacement.\n\n"
            "**Technical terms:**\n\n"
            "1. `SelectGearForLevelChange` — level-change selector that keeps compatible loadouts verbatim.\n"
            "2. `HeroGear` — compact loadout array storing item ordinals, cell placements, and validation status.\n"
            "3. `ordinal` — numeric item identifier within the hero wargear catalogue.")
        .epic("Hero Editor & Wargear")
        .feature("Level-Gated Gear Normalization")
        .story("Level Change Gear Selection")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    lss::HeroGear source = {};
    lss::HeroGear out = {};
    const char* why = nullptr;
    bool normalizeCalled = false;
    bool ok = false;

    allure::step("Prepare level-10 source loadout [ordinals 1, 60] for upgrade to level 15", [&]() {
        source = MakeLoadout(1u, 60u);
        lss::test::AttachJson("Source loadout before level change", FormatHeroGearJson(source));
    });

    allure::step("Invoke SelectGearForLevelChange when target check accepts source loadout", [&]() {
        ok = lss::ui::SelectGearForLevelChange(
            source, 10u, 15u,
            [](const lss::HeroGear&, const char**) { return true; },
            [&](lss::HeroGear*, const char**) {
                normalizeCalled = true;
                return true;
            },
            &out, &why, "unproved");
        lss::test::AttachJson("Selected output loadout", FormatHeroGearJson(out));
    });

    allure::step("Verify source loadout is preserved verbatim and normalizer is skipped", [&]() {
        lss::test::CheckTrue("SelectGearForLevelChange returns true", ok);
        lss::test::CheckFalse("Normalizer callback is not invoked (normalizeCalled = false)", normalizeCalled);
        lss::test::CheckEq("Output ordinal[0] remains 1", out.ordinal[0], 1u);
        lss::test::CheckEq("Output ordinal[1] remains 60", out.ordinal[1], 60u);
    });
}

TEST(LevelGearNormalizationSuite, NonLockAndNullFailureSkipNormalization) {
    allure::test()
        .name("Non-lock, uplevel-lock, and null-reason failures skip normalization")
        .description(
            "If changing a hero's level fails validation for a non-level reason (such as a slot "
            "conflict), fails while raising the level, or provides no explicit failure code, the "
            "editor must refuse the change without invoking downlevel item replacement.\n\n"
            "**Technical terms:**\n\n"
            "1. `kGearLevelLocked` — sentinel reason string (`gear_level_locked`) required before trying downlevel normalization.\n"
            "2. `unproved` — caller-supplied fallback failure code used when the target check leaves `why` null.")
        .epic("Hero Editor & Wargear")
        .feature("Level-Gated Gear Normalization")
        .story("Level Change Gear Selection")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("normal")
        .tag("cpp");

    const lss::HeroGear source = MakeLoadout(1u, 60u);

    allure::step("Reject non-lock target failure (slot_mismatch) on uplevel without normalizing", [&]() {
        lss::HeroGear out = {};
        const char* why = nullptr;
        bool normalizeCalled = false;
        const bool ok = lss::ui::SelectGearForLevelChange(
            source, 10u, 15u,
            [](const lss::HeroGear&, const char** reason) {
                *reason = "slot_mismatch";
                return false;
            },
            [&](lss::HeroGear*, const char**) {
                normalizeCalled = true;
                return true;
            },
            &out, &why, "unproved");

        lss::test::AttachJson("Non-lock refusal outcome",
                              "{\"transition\": \"10 -> 15\", \"reason\": \"" +
                                  lss::test::JsonEscape(WhyText(why)) + "\"}");
        allure::step("Verify non-lock refusal outcome", [&]() {
            lss::test::CheckFalse("Selection fails (result = false)", ok);
            lss::test::CheckFalse("Normalizer is skipped (normalizeCalled = false)", normalizeCalled);
            lss::test::CheckEq("Failure reason propagates slot_mismatch",
                               WhyText(why), std::string("slot_mismatch"));
        });
    });

    allure::step("Reject null target failure on downlevel and propagate fallback_reason", [&]() {
        lss::HeroGear out = {};
        const char* why = nullptr;
        bool normalizeCalled = false;
        const bool ok = lss::ui::SelectGearForLevelChange(
            source, 15u, 5u,
            [](const lss::HeroGear&, const char**) { return false; },
            [&](lss::HeroGear*, const char**) {
                normalizeCalled = true;
                return true;
            },
            &out, &why, "fallback_reason");

        lss::test::AttachJson("Null-reason fallback outcome",
                              "{\"transition\": \"15 -> 5\", \"reason\": \"" +
                                  lss::test::JsonEscape(WhyText(why)) + "\"}");
        allure::step("Verify fallback reason outcome", [&]() {
            lss::test::CheckFalse("Selection fails (result = false)", ok);
            lss::test::CheckFalse("Normalizer is skipped (normalizeCalled = false)", normalizeCalled);
            lss::test::CheckEq("Null target reason falls back to fallback_reason",
                               WhyText(why), std::string("fallback_reason"));
        });
    });

    allure::step("Reject uplevel even when target check reports gear_level_locked", [&]() {
        lss::HeroGear out = {};
        const char* why = nullptr;
        bool normalizeCalled = false;
        const bool ok = lss::ui::SelectGearForLevelChange(
            source, 5u, 15u,
            [](const lss::HeroGear&, const char** reason) {
                *reason = lss::ui::kGearLevelLocked;
                return false;
            },
            [&](lss::HeroGear*, const char**) {
                normalizeCalled = true;
                return true;
            },
            &out, &why, "unproved");

        lss::test::AttachJson("Uplevel lock refusal outcome",
                              "{\"transition\": \"5 -> 15\", \"reason\": \"" +
                                  lss::test::JsonEscape(WhyText(why)) + "\"}");
        allure::step("Verify uplevel refuses downlevel normalization", [&]() {
            lss::test::CheckFalse("Selection fails on uplevel (result = false)", ok);
            lss::test::CheckFalse("Normalizer is skipped on uplevel (normalizeCalled = false)", normalizeCalled);
            lss::test::CheckEq("Failure reason stays gear_level_locked",
                               WhyText(why), std::string(lss::ui::kGearLevelLocked));
        });
    });
}

TEST(LevelGearNormalizationSuite, DownlevelLockInvokesNormalizerAndWritesResult) {
    allure::test()
        .name("Downlevel gear lock invokes normalizer and publishes replacement loadout")
        .description(
            "When lowering an AI companion's level locks an equipped high-level item, the selector "
            "must invoke the downlevel normalizer and output the valid replacement gear.\n\n"
            "**Technical terms:**\n\n"
            "1. `SelectGearForLevelChange` — dispatches to `normalize` only when `targetLevel < sourceLevel` and `why == kGearLevelLocked`.\n"
            "2. `kGearLevelLocked` — `gear_level_locked` failure code emitted by native gear validation.")
        .epic("Hero Editor & Wargear")
        .feature("Level-Gated Gear Normalization")
        .story("Level Change Gear Selection")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    const lss::HeroGear source = MakeLoadout(1u, 60u);
    lss::HeroGear out = {};
    const char* why = nullptr;
    bool normalizeCalled = false;
    bool ok = false;

    allure::step("Prepare high-level source loadout [ordinals 1, 60] for downlevel 15 -> 5", [&]() {
        lss::test::AttachJson("High-level source loadout", FormatHeroGearJson(source));
    });

    allure::step("Run SelectGearForLevelChange when target check reports gear_level_locked", [&]() {
        ok = lss::ui::SelectGearForLevelChange(
            source, 15u, 5u,
            [](const lss::HeroGear&, const char** reason) {
                *reason = lss::ui::kGearLevelLocked;
                return false;
            },
            [&](lss::HeroGear* dst, const char**) {
                normalizeCalled = true;
                *dst = MakeLoadout(1u, 2u);
                return true;
            },
            &out, &why, "unproved");
        lss::test::AttachJson("Normalized replacement loadout", FormatHeroGearJson(out));
    });

    allure::step("Verify normalizer ran and wrote replacement ordinals [1, 2]", [&]() {
        lss::test::CheckTrue("Selection succeeds (result = true)", ok);
        lss::test::CheckTrue("Normalizer callback was invoked (normalizeCalled = true)", normalizeCalled);
        lss::test::CheckEq("Output ordinal[0] is 1", out.ordinal[0], 1u);
        lss::test::CheckEq("Output ordinal[1] is replaced with 2", out.ordinal[1], 2u);
    });
}

TEST_P(LevelGearNormalizationRejectSuite, RejectsInvalidContextAndMalformedNormalization) {
    const NormalizationRejectCase& tc = GetParam();
    allure::test()
        .name(std::string("Downlevel normalization refuses: ") + tc.displayName)
        .description(
            "Before accepting downlevel gear replacement, the normalizer guard verifies that the "
            "level bounds are a valid downlevel (1..20), the source loadout is valid, both "
            "validation and normalization ports are wired, the normalized cells exist, and the "
            "replacement passes independent target-level validation.\n\n"
            "**Technical terms:**\n\n"
            "1. `NormalizeLevelLockedGear` — validates downlevel bounds, proves source gear, calls native normalizer, and re-validates output.\n"
            "2. `has_cells` — flag confirming the normalized loadout carries explicit 0..6 slot cell placements.\n"
            "3. `configuration_downlevel_context_invalid` — reason returned for missing callbacks or invalid level bounds.")
        .epic("Hero Editor & Wargear")
        .feature("Level-Gated Gear Normalization")
        .story("Downlevel Locked Gear Normalization")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp")
        .parameter("Scenario", tc.displayName)
        .parameter("Source level", std::to_string(tc.sourceLevel))
        .parameter("Target level", std::to_string(tc.targetLevel))
        .parameter("Expected reason", tc.expectedWhy)
        .hiddenParameter("value", tc.paramName);

    const lss::HeroGear source = MakeLoadout(1u, 60u);
    lss::HeroGear out = {};
    const char* why = nullptr;
    StubContext ctx = {20u, tc.sourceValid, true, tc.normalizedValid, tc.normalizedBadCells};
    bool ok = false;

    allure::step("Prepare downlevel normalization request and stub context", [&]() {
        std::ostringstream oss;
        oss << "{\n"
            << "  \"scenario\": \"" << lss::test::JsonEscape(tc.displayName) << "\",\n"
            << "  \"source_level\": " << tc.sourceLevel << ",\n"
            << "  \"target_level\": " << tc.targetLevel << ",\n"
            << "  \"pass_check_cb\": " << (tc.passCheckCallback ? "true" : "false") << ",\n"
            << "  \"pass_normalize_cb\": " << (tc.passNormalizeCallback ? "true" : "false") << ",\n"
            << "  \"source_valid\": " << (tc.sourceValid ? "true" : "false") << ",\n"
            << "  \"normalized_valid\": " << (tc.normalizedValid ? "true" : "false") << ",\n"
            << "  \"normalized_bad_cells\": " << (tc.normalizedBadCells ? "true" : "false") << "\n"
            << "}";
        lss::test::AttachJson("Normalization request context", oss.str());
    });

    allure::step("Call NormalizeLevelLockedGear", [&]() {
        ok = lss::ui::NormalizeLevelLockedGear(
            &ctx,
            tc.passCheckCallback ? &CheckGear : nullptr,
            tc.passNormalizeCallback ? &NormalizeGear : nullptr,
            0u, tc.sourceLevel, tc.targetLevel, source, &out, &why);
        lss::test::AttachJson("Normalization refusal result",
                              "{\"accepted\": " + std::string(ok ? "true" : "false") +
                                  ", \"why\": \"" + lss::test::JsonEscape(WhyText(why)) + "\"}");
    });

    allure::step("Verify normalization is refused with expected reason", [&]() {
        lss::test::CheckFalse("NormalizeLevelLockedGear returns false", ok);
        lss::test::CheckEq("Failure reason matches expected error token",
                           WhyText(why), std::string(tc.expectedWhy));
    });
}

const std::vector<NormalizationRejectCase>& NormalizationRejectCases() {
    static const std::vector<NormalizationRejectCase> kCases = {
        {"NullCheckCallback", "null check callback", 15u, 5u, false, true, true, true, false,
         "configuration_downlevel_context_invalid"},
        {"NonDownlevelBounds", "non-downlevel bounds (5 -> 10)", 5u, 10u, true, true, true, true, false,
         "configuration_downlevel_context_invalid"},
        {"SourceLevelAboveMax", "source level above 20 (21 -> 5)", 21u, 5u, true, true, true, true, false,
         "configuration_downlevel_context_invalid"},
        {"TargetLevelZero", "target level zero (15 -> 0)", 15u, 0u, true, true, true, true, false,
         "configuration_downlevel_context_invalid"},
        {"NullNormalizeCallback", "null normalize callback after proving source", 15u, 5u, true, false, true, true, false,
         "configuration_downlevel_normalization_unavailable"},
        {"InvalidSourceLoadout", "invalid source loadout", 15u, 5u, true, true, false, true, false,
         "gear_invalid_native"},
        {"MalformedNormalizedCells", "malformed normalized output without cells", 15u, 5u, true, true, true, true, true,
         "configuration_normalized_gear_unavailable"},
        {"FailedTargetRecheck", "post-normalization target recheck fails", 15u, 5u, true, true, true, false, false,
         lss::ui::kGearLevelLocked},
    };
    return kCases;
}

INSTANTIATE_TEST_SUITE_P(
    Rejections,
    LevelGearNormalizationRejectSuite,
    ::testing::ValuesIn(NormalizationRejectCases()),
    NormalizationRejectParamName{});

TEST(LevelGearNormalizationSuite, ValidDownlevelNormalizationPublishesTargetLoadout) {
    allure::test()
        .name("Valid downlevel normalization passes target recheck and publishes loadout")
        .description(
            "When lowering an AI companion from level 15 to level 5 with a valid source loadout "
            "and a valid replacement produced by the native normalizer, the replacement loadout "
            "passes independent target-level validation and is published with slot cells intact.\n\n"
            "**Technical terms:**\n\n"
            "1. `NormalizeLevelLockedGear` — orchestrates source proof, native normalization, structural checks, and target re-validation.\n"
            "2. `CONFIG_VALID` — validation enum indicating the normalized `HeroGear` record is well-formed.")
        .epic("Hero Editor & Wargear")
        .feature("Level-Gated Gear Normalization")
        .story("Downlevel Locked Gear Normalization")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp");

    const lss::HeroGear source = MakeLoadout(1u, 60u);
    lss::HeroGear out = {};
    const char* why = nullptr;
    StubContext ctx = {20u, true, true, true, false};
    bool ok = false;

    allure::step("Prepare valid level-15 source loadout [ordinals 1, 60]", [&]() {
        lss::test::AttachJson("Source loadout before downlevel", FormatHeroGearJson(source));
    });

    allure::step("Normalize loadout from level 15 down to level 5", [&]() {
        ok = lss::ui::NormalizeLevelLockedGear(
            &ctx, &CheckGear, &NormalizeGear, 0u, 15u, 5u, source, &out, &why);
        lss::test::AttachJson("Published normalized loadout", FormatHeroGearJson(out));
    });

    allure::step("Verify published loadout fields and target-eligible ordinals", [&]() {
        lss::test::CheckTrue("NormalizeLevelLockedGear succeeds (result = true)", ok);
        lss::test::CheckTrue("Output loadout is marked present", out.present);
        lss::test::CheckTrue("Output loadout carries explicit slot cells", out.has_cells);
        lss::test::CheckEq("Output validation status is CONFIG_VALID",
                           static_cast<int>(out.validation), static_cast<int>(lss::CONFIG_VALID));
        lss::test::CheckEq("Output item count is 2", out.count, 2u);
        lss::test::CheckEq("Output ordinal[0] is 1", out.ordinal[0], 1u);
        lss::test::CheckEq("Output ordinal[1] is 2", out.ordinal[1], 2u);
    });
}

TEST(LevelGearNormalizationSuite, CustomHeroTokenValidation) {
    allure::test()
        .name("Custom hero token validation accepts known heroes case-insensitively and rejects invalid tokens")
        .description(
            "Saved AI companion configurations identify the chosen hero by a canonical string token. "
            "Valid Last Stand hero tokens must be accepted regardless of letter casing, while empty, "
            "null, or unrecognized hero names are rejected.\n\n"
            "**Technical terms:**\n\n"
            "1. `SessionCustomHeroTokenValid` — case-insensitive predicate validating hero tokens against the 8-hero roster.\n"
            "2. `necron_overlord` — final playable hero token in the standard Last Stand roster table.")
        .epic("Hero Editor & Wargear")
        .feature("Level-Gated Gear Normalization")
        .story("Hero Token Validation")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("normal")
        .tag("cpp");

    allure::step("Verify valid hero tokens are accepted regardless of casing", [&]() {
        const bool lowerValid = lss::ui::SessionCustomHeroTokenValid("farseer");
        const bool upperValid = lss::ui::SessionCustomHeroTokenValid("FARSEER");
        const bool lastValid = lss::ui::SessionCustomHeroTokenValid("necron_overlord");

        lss::test::AttachJson(
            "Valid hero token checks",
            "{\"farseer\": " + std::string(lowerValid ? "true" : "false") +
                ", \"FARSEER\": " + std::string(upperValid ? "true" : "false") +
                ", \"necron_overlord\": " + std::string(lastValid ? "true" : "false") + "}");

        lss::test::CheckTrue("Lowercase 'farseer' token is valid", lowerValid);
        lss::test::CheckTrue("Uppercase 'FARSEER' token is valid", upperValid);
        lss::test::CheckTrue("Final roster token 'necron_overlord' is valid", lastValid);
    });

    allure::step("Verify null, empty, and unknown hero tokens are rejected", [&]() {
        const bool nullValid = lss::ui::SessionCustomHeroTokenValid(nullptr);
        const bool emptyValid = lss::ui::SessionCustomHeroTokenValid("");
        const bool unknownValid = lss::ui::SessionCustomHeroTokenValid("inquisitor");

        lss::test::AttachJson(
            "Invalid hero token checks",
            "{\"null\": " + std::string(nullValid ? "true" : "false") +
                ", \"empty\": " + std::string(emptyValid ? "true" : "false") +
                ", \"inquisitor\": " + std::string(unknownValid ? "true" : "false") + "}");

        lss::test::CheckFalse("Null hero token is rejected", nullValid);
        lss::test::CheckFalse("Empty hero token is rejected", emptyValid);
        lss::test::CheckFalse("Unknown hero token 'inquisitor' is rejected", unknownValid);
    });
}

} // namespace
