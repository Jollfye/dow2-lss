#include "tests/support/allure_test_helpers.h"
#include "../../src/storage/config/config_service.h"
#include "../../src/storage/config/settings_codec.h"

#include <cstdio>
#include <cstring>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckGe;
using lss::test::CheckTrue;

const unsigned char* Bytes(const char* text) {
    return reinterpret_cast<const unsigned char*>(text);
}

unsigned Length(const char* text) {
    return static_cast<unsigned>(std::strlen(text));
}

lss::SettingsValidation GearOk(void*, unsigned, unsigned, const lss::HeroGear&) {
    return lss::CONFIG_VALID;
}

lss::SettingsValidation GearBad(void*, unsigned, unsigned, const lss::HeroGear&) {
    return lss::CONFIG_REJECTED;
}

lss::SettingsValidation GearRejectLevelTwenty(void*, unsigned, unsigned level, const lss::HeroGear&) {
    return level == 20u ? lss::CONFIG_REJECTED : lss::CONFIG_VALID;
}

lss::SettingsValidation PaintBad(void*, unsigned, const lss::HeroPaint&) {
    return lss::CONFIG_REJECTED;
}

lss::SettingsValidation PaintOk(void*, unsigned, const lss::HeroPaint&) {
    return lss::CONFIG_VALID;
}

struct GearTrace {
    unsigned calls;
    unsigned wrong;
};

lss::SettingsValidation TraceLevelSeven(void* context, unsigned hero, unsigned level, const lss::HeroGear&) {
    GearTrace* trace = static_cast<GearTrace*>(context);
    ++trace->calls;
    if (hero != 0u || level != 7u) {
        ++trace->wrong;
    }
    return lss::CONFIG_VALID;
}

const char* OriginName(lss::SettingsOrigin origin) {
    switch (origin) {
    case lss::CONFIG_ORIGIN_UNAVAILABLE: return "UNAVAILABLE";
    case lss::CONFIG_ORIGIN_ABSENT: return "ABSENT";
    case lss::CONFIG_ORIGIN_VALID: return "VALID";
    case lss::CONFIG_ORIGIN_PENDING: return "PENDING";
    case lss::CONFIG_ORIGIN_INVALID: return "INVALID";
    default: return "UNKNOWN";
    }
}

struct ParamCaseName {
    template <typename T>
    std::string operator()(const ::testing::TestParamInfo<T>& info) const {
        return info.param.caseId;
    }
};

TEST(ConfigContractTest, ProductAndDevelopmentDefaults) {
    allure::test()
        .name("Release defaults disable diagnostics and keep companion slots neutral")
        .description(
            "When a player installs Last Stand for the first time without an existing configuration file, the lobby opens in Vanilla mode with native hero editing enabled and diagnostic tracing off.\n\n"
            "This test verifies that:\n\n"
            "1. release defaults select `LSS_MODE_VANILLA`, enable the native hero editor, and turn off all diagnostic flags;\n"
            "2. development seed defaults turn on logs, tracing, and developer probes;\n"
            "3. default companion slots start as `AI_RANDOM` at level 20 with no invented hero or gear.\n\n"
            "**Technical terms:**\n\n"
            "1. `DefaultLastStandSettings` — factory producing release or development `LastStandSettings` baselines.\n"
            "2. `SETTINGS_RELEASE` / `SETTINGS_DEVELOPMENT` — seed profile enums controlling `DiagnosticsSettings`.\n"
            "3. `LSS_SLOT_AI_RANDOM` — default companion slot kind before player customization.")
        .epic("Storage, Launcher & Localization")
        .feature("Configuration INI Codec & In-Memory Contract")
        .story("Default configuration profiles")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    allure::step("Construct release and development settings defaults", [&]() {
        const lss::LastStandSettings releaseDefaults = lss::DefaultLastStandSettings();
        const lss::LastStandSettings devDefaults =
            lss::DefaultLastStandSettings(lss::SETTINGS_DEVELOPMENT);

        std::ostringstream json;
        json << "{\n"
             << "  \"release_game_mode\": " << static_cast<unsigned>(releaseDefaults.game_mode) << ",\n"
             << "  \"release_native_editor\": "
             << (releaseDefaults.native_hero_editor_enabled ? "true" : "false") << ",\n"
             << "  \"release_diagnostics\": {"
             << "\"logs\": " << (releaseDefaults.diagnostics.logs ? "true" : "false") << ", "
             << "\"tracing\": " << (releaseDefaults.diagnostics.tracing ? "true" : "false") << ", "
             << "\"probes\": " << (releaseDefaults.diagnostics.developer_probes ? "true" : "false") << "},\n"
             << "  \"development_diagnostics\": {"
             << "\"logs\": " << (devDefaults.diagnostics.logs ? "true" : "false") << ", "
             << "\"tracing\": " << (devDefaults.diagnostics.tracing ? "true" : "false") << ", "
             << "\"probes\": " << (devDefaults.diagnostics.developer_probes ? "true" : "false") << "}\n"
             << "}";
        AttachJson("Default release vs development settings", json.str());

        allure::step("Verify release defaults", [&]() {
            CheckEq("Release game_mode is LSS_MODE_VANILLA",
                    static_cast<unsigned>(releaseDefaults.game_mode),
                    static_cast<unsigned>(LSS_MODE_VANILLA));
            CheckTrue("Release native_hero_editor_enabled is true",
                      releaseDefaults.native_hero_editor_enabled);
            CheckFalse("Release diagnostics.logs is off", releaseDefaults.diagnostics.logs);
            CheckFalse("Release diagnostics.tracing is off", releaseDefaults.diagnostics.tracing);
            CheckFalse("Release diagnostics.developer_probes is off",
                       releaseDefaults.diagnostics.developer_probes);
            CheckEq("Companion 1 defaults to LSS_SLOT_AI_RANDOM",
                    static_cast<unsigned>(releaseDefaults.companions[0].kind),
                    static_cast<unsigned>(LSS_SLOT_AI_RANDOM));
            CheckEq("Companion 2 defaults to level 20",
                    releaseDefaults.companions[1].level, 20u);
            CheckFalse("Companion 1 has no invented hero",
                       releaseDefaults.companions[0].has_hero);
            CheckFalse("Companion 2 has no invented selected_gear",
                       releaseDefaults.companions[1].selected_gear.present);
        });

        allure::step("Verify development diagnostics flags", [&]() {
            CheckTrue("Development diagnostics.logs is on", devDefaults.diagnostics.logs);
            CheckTrue("Development diagnostics.tracing is on", devDefaults.diagnostics.tracing);
            CheckTrue("Development diagnostics.developer_probes is on",
                      devDefaults.diagnostics.developer_probes);
        });
    });
}

TEST(ConfigContractTest, CompanionGroupValidationAndNativeRefresh) {
    allure::test()
        .name("Pending companion groups isolate malformed peers and prune only native-rejected fields")
        .description(
            "When loading saved companion loadouts before native wargear data is ready, valid groups wait in a pending state while malformed sibling fields are dropped independently.\n\n"
            "This test verifies that:\n\n"
            "1. valid saved gear and paint groups load as `CONFIG_PENDING` while duplicate cell indices or incomplete paint groups are dropped without erasing the slot's level;\n"
            "2. unchanged pending groups can pass `ValidateUpdate`, whereas modifying a pending group requires native validation (`CONFIG_VALIDATION_REQUIRED`);\n"
            "3. `RefreshPending` removes only the native-rejected paint group while preserving validated gear and sibling slots.\n\n"
            "**Technical terms:**\n\n"
            "1. `ReadV1` — parses INI bytes into `LastStandSettings` without applying native validators when `native == nullptr`.\n"
            "2. `ValidateUpdate` — guards commit eligibility so unvalidated client edits cannot persist.\n"
            "3. `RefreshPending` — runs native `gear` and `paint` callbacks against all pending groups.")
        .epic("Storage, Launcher & Localization")
        .feature("Configuration INI Codec & In-Memory Contract")
        .story("Companion profile validation and native refresh")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    const char* aiIni =
        "[lss]\nversion=1\n[lobby]\nglobal_mode=AI\n[ai]\n"
        "ai1.kind=AI_CUSTOM\nai1.level=7\nai1.hero=0\nai1.custom.hero=farseer\n"
        "ai1.custom.wargear=0,1\nai1.profile.farseer.level=7\n"
        "ai1.profile.farseer.wargear=0,1\nai1.profile.farseer.gear_cells=3,5\n"
        "ai1.profile.farseer.paint_race=4\nai1.profile.farseer.paint_ordinal=1\n"
        "ai1.profile.farseer.paint_def=7\nai2.kind=EMPTY\nai2.level=13\n"
        "ai2.profile.mekboy.level=20\nai2.profile.mekboy.wargear=32,34\n"
        "ai2.profile.mekboy.gear_cells=3,3\nai2.profile.mekboy.paint_race=4\n";

    lss::LastStandSettings settings = {};
    lss::SettingsReport report = {};

    allure::step("Parse companion profiles with duplicate cells and incomplete paint in slot 2", [&]() {
        const lss::SettingsStatus status =
            lss::settings_detail::ReadV1(Bytes(aiIni), Length(aiIni), nullptr, &settings, &report);

        const lss::HeroLoadout& farseer = settings.companions[0].hero_loadouts[0];
        const lss::HeroLoadout& mekboy = settings.companions[1].hero_loadouts[1];

        std::ostringstream json;
        json << "{\n"
             << "  \"read_status\": " << static_cast<unsigned>(status) << ",\n"
             << "  \"ai1_farseer_has_loadout\": " << (farseer.has_loadout ? "true" : "false") << ",\n"
             << "  \"ai1_farseer_gear_validation\": " << static_cast<unsigned>(farseer.gear.validation) << ",\n"
             << "  \"ai1_farseer_paint_validation\": " << static_cast<unsigned>(farseer.paint.validation) << ",\n"
             << "  \"ai2_level\": " << settings.companions[1].level << ",\n"
             << "  \"ai2_mekboy_has_loadout\": " << (mekboy.has_loadout ? "true" : "false") << "\n"
             << "}";
        AttachJson("Parsed pending vs malformed companion groups", json.str());

        allure::step("Verify valid pending groups and independent malformed group isolation", [&]() {
            CheckEq("ReadV1 returns CONFIG_OK",
                    static_cast<unsigned>(status), static_cast<unsigned>(lss::CONFIG_OK));
            CheckTrue("Slot 1 Farseer loadout is present", farseer.has_loadout);
            CheckTrue("Slot 1 Farseer gear preserves explicit cells", farseer.gear.has_cells);
            CheckEq("Slot 1 Farseer gear starts CONFIG_PENDING",
                    static_cast<unsigned>(farseer.gear.validation),
                    static_cast<unsigned>(lss::CONFIG_PENDING));
            CheckTrue("Slot 1 Farseer paint is present", farseer.paint.present);
            CheckEq("Slot 1 Farseer paint starts CONFIG_PENDING",
                    static_cast<unsigned>(farseer.paint.validation),
                    static_cast<unsigned>(lss::CONFIG_PENDING));
            CheckEq("Slot 2 kind remains LSS_SLOT_EMPTY",
                    static_cast<unsigned>(settings.companions[1].kind),
                    static_cast<unsigned>(LSS_SLOT_EMPTY));
            CheckEq("Slot 2 independent level remains 13", settings.companions[1].level, 13u);
            CheckFalse("Slot 2 Mekboy duplicate-cell loadout is dropped", mekboy.has_loadout);
            CheckFalse("Slot 2 Mekboy incomplete paint is dropped", mekboy.paint.present);
        });
    });

    allure::step("Verify update gate rejects mutated pending groups", [&]() {
        lss::LastStandSettings original = settings;
        const lss::SettingsStatus unchangedStatus =
            lss::settings_detail::ValidateUpdate(&settings, &original, nullptr, &report);

        lss::LastStandSettings modified = original;
        modified.companions[0].hero_loadouts[0].gear.ordinal[0] = 6u;
        const lss::SettingsStatus modifiedStatus =
            lss::settings_detail::ValidateUpdate(&modified, &original, nullptr, &report);

        CheckEq("Unchanged pending groups remain commit-eligible (CONFIG_OK)",
                static_cast<unsigned>(unchangedStatus), static_cast<unsigned>(lss::CONFIG_OK));
        CheckEq("Modified pending gear returns CONFIG_VALIDATION_REQUIRED",
                static_cast<unsigned>(modifiedStatus),
                static_cast<unsigned>(lss::CONFIG_VALIDATION_REQUIRED));
    });

    allure::step("Run RefreshPending with GearOk and PaintBad", [&]() {
        const lss::NativeSettingsValidation native = {nullptr, GearOk, PaintBad};
        const bool refreshed = lss::settings_detail::RefreshPending(&settings, &native, &report);

        allure::step("Verify native refusal removes only paint group", [&]() {
            CheckTrue("RefreshPending reports snapshot mutation", refreshed);
            CheckEq("Slot 1 Farseer gear transitions to CONFIG_VALID",
                    static_cast<unsigned>(settings.companions[0].hero_loadouts[0].gear.validation),
                    static_cast<unsigned>(lss::CONFIG_VALID));
            CheckFalse("Slot 1 Farseer rejected paint is removed",
                       settings.companions[0].hero_loadouts[0].paint.present);
            CheckEq("Slot 2 level 13 remains untouched", settings.companions[1].level, 13u);
        });
    });
}

TEST(ConfigContractTest, SlotPairNormalizationAndUnknownTokenFallback) {
    allure::test()
        .name("Duplicate EMPTY pairs normalize on load, refuse on update, and OPEN+OPEN persists")
        .description(
            "In AI lobby mode, at least one companion slot must remain playable unless both seats are Open for human friends, and unrecognized tokens must fall back safely.\n\n"
            "This test verifies that:\n\n"
            "1. loading a saved `EMPTY + EMPTY` pair automatically promotes slot 2 to `AI_RANDOM` while recording a defaulted field;\n"
            "2. loading or updating an `OPEN + OPEN` pair is accepted for 3-player AI lobbies;\n"
            "3. attempting to commit `EMPTY + EMPTY` via `ValidateUpdateWithOrigins` is rejected with `CONFIG_INVALID_UPDATE`;\n"
            "4. unknown lobby section headers and unknown slot-kind tokens are ignored and defaulted cleanly.\n\n"
            "**Technical terms:**\n\n"
            "1. `ReadV1WithOrigins` — parses INI bytes while computing per-group `SettingsOrigin` provenance.\n"
            "2. `ValidateUpdateWithOrigins` — rejects illegal slot-kind pairs before disk publication.\n"
            "3. `CONFIG_INVALID_UPDATE` — status returned when an update violates lobby composition rules.")
        .epic("Storage, Launcher & Localization")
        .feature("Configuration INI Codec & In-Memory Contract")
        .story("Companion slot pair normalization and unknown token recovery")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    allure::step("Normalize duplicate EMPTY pair on read and reject it on update", [&]() {
        const char* dupEmpty = "[lss]\nversion=1\n[ai]\nai1.kind=EMPTY\nai2.kind=EMPTY\n";
        lss::LastStandSettings norm = {};
        lss::LastStandSettingsOrigins normOrigins = {};
        lss::SettingsReport normReport = {};
        const lss::SettingsStatus readStatus = lss::settings_detail::ReadV1WithOrigins(
            Bytes(dupEmpty), Length(dupEmpty), nullptr, &norm, &normOrigins, &normReport);
        const unsigned readDefaultedFields = normReport.defaulted_fields;

        lss::LastStandSettings badEmpty = norm;
        badEmpty.companions[0].kind = LSS_SLOT_EMPTY;
        badEmpty.companions[1].kind = LSS_SLOT_EMPTY;
        lss::LastStandSettingsOrigins badOrigins = {};
        const lss::SettingsStatus updateStatus = lss::settings_detail::ValidateUpdateWithOrigins(
            &badEmpty, &badOrigins, &norm, &normOrigins, nullptr, &normReport);

        CheckEq("ReadV1WithOrigins succeeds on duplicate EMPTY",
                static_cast<unsigned>(readStatus), static_cast<unsigned>(lss::CONFIG_OK));
        CheckEq("Companion 1 retains LSS_SLOT_EMPTY",
                static_cast<unsigned>(norm.companions[0].kind),
                static_cast<unsigned>(LSS_SLOT_EMPTY));
        CheckEq("Companion 2 normalizes to LSS_SLOT_AI_RANDOM",
                static_cast<unsigned>(norm.companions[1].kind),
                static_cast<unsigned>(LSS_SLOT_AI_RANDOM));
        CheckGe("Defaulted field count >= 1", readDefaultedFields, 1u);
        CheckEq("ValidateUpdateWithOrigins rejects duplicate EMPTY with CONFIG_INVALID_UPDATE",
                static_cast<unsigned>(updateStatus),
                static_cast<unsigned>(lss::CONFIG_INVALID_UPDATE));
    });

    allure::step("Retain and validate OPEN + OPEN pair", [&]() {
        const char* dupOpen = "[lss]\nversion=1\n[ai]\nai1.kind=OPEN\nai2.kind=OPEN\n";
        lss::LastStandSettings normOpen = {};
        lss::LastStandSettingsOrigins normOpenOrigins = {};
        lss::SettingsReport normOpenReport = {};
        const lss::SettingsStatus readStatus = lss::settings_detail::ReadV1WithOrigins(
            Bytes(dupOpen), Length(dupOpen), nullptr, &normOpen, &normOpenOrigins, &normOpenReport);

        lss::LastStandSettings dualOpen = normOpen;
        lss::LastStandSettingsOrigins dualOpenOrigins = {};
        const lss::SettingsStatus updateStatus = lss::settings_detail::ValidateUpdateWithOrigins(
            &dualOpen, &dualOpenOrigins, &normOpen, &normOpenOrigins, nullptr, &normOpenReport);

        CheckEq("ReadV1WithOrigins accepts OPEN + OPEN",
                static_cast<unsigned>(readStatus), static_cast<unsigned>(lss::CONFIG_OK));
        CheckEq("Companion 1 is LSS_SLOT_OPEN",
                static_cast<unsigned>(normOpen.companions[0].kind),
                static_cast<unsigned>(LSS_SLOT_OPEN));
        CheckEq("Companion 2 is LSS_SLOT_OPEN",
                static_cast<unsigned>(normOpen.companions[1].kind),
                static_cast<unsigned>(LSS_SLOT_OPEN));
        CheckEq("ValidateUpdateWithOrigins accepts OPEN + OPEN",
                static_cast<unsigned>(updateStatus), static_cast<unsigned>(lss::CONFIG_OK));
    });

    allure::step("Ignore unknown section and default invalid slot token", [&]() {
        const char* unknownTokens =
            "[lss]\nversion=1\n[other_lobby]\nglobal_mode=SOLO\n[ai]\nai1.kind=INVALID_SLOT\n";
        lss::LastStandSettings unknownOut = {};
        lss::SettingsReport unknownRep = {};
        const lss::SettingsStatus status = lss::settings_detail::ReadV1(
            Bytes(unknownTokens), Length(unknownTokens), nullptr, &unknownOut, &unknownRep);

        CheckEq("ReadV1 succeeds with unknown section and slot token",
                static_cast<unsigned>(status), static_cast<unsigned>(lss::CONFIG_OK));
        CheckEq("Unknown section leaves game_mode at LSS_MODE_VANILLA",
                static_cast<unsigned>(unknownOut.game_mode),
                static_cast<unsigned>(LSS_MODE_VANILLA));
        CheckEq("Invalid slot token defaults companion 1 to LSS_SLOT_AI_RANDOM",
                static_cast<unsigned>(unknownOut.companions[0].kind),
                static_cast<unsigned>(LSS_SLOT_AI_RANDOM));
        CheckGe("Defaulted fields count >= 2", unknownRep.defaulted_fields, 2u);
    });
}

TEST(ConfigContractTest, AbsentActiveLevelInheritsMatchingProfileLevel) {
    allure::test()
        .name("Absent active slot level inherits matching saved profile level without masking conflicts")
        .description(
            "When an INI file omits a companion's active `ai1.level` key while providing a complete hero profile at level 7, native gear validation must evaluate against level 7 rather than defaulting to level 20.\n\n"
            "This test verifies that:\n\n"
            "1. omitting `ai1.level` retains the matching Farseer profile at level 7 and selected empty gear;\n"
            "2. native gear validators for both the profile and selected gear receive effective level 7 before and after `WriteV1`/`ReadV1` round-trip;\n"
            "3. when an explicit conflicting `ai1.level=20` is present alongside a level-7 profile, the explicit active level is preserved and the conflicting selected gear is not silently accepted.\n\n"
            "**Technical terms:**\n\n"
            "1. `ai1.level` — active companion level field whose absence triggers profile-level inheritance.\n"
            "2. `TraceLevelSeven` — test validator callback counting invocations and checking `hero == 0 && level == 7`.\n"
            "3. `WriteV1` — canonical bounded INI serializer.")
        .epic("Storage, Launcher & Localization")
        .feature("Configuration INI Codec & In-Memory Contract")
        .story("Absent active level fallback and serialization")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    const char* saved =
        "[lss]\nversion=1\n[ai]\nai1.kind=AI_CUSTOM\nai1.hero=0\nai1.custom.hero=farseer\n"
        "ai1.custom.wargear=none\nai1.profile.farseer.level=7\n"
        "ai1.profile.farseer.wargear=none\nai2.level=13\n";

    lss::LastStandSettings imported = {};
    lss::SettingsReport report = {};

    allure::step("Read profile with absent active level and validate against native level 7", [&]() {
        const lss::SettingsStatus status =
            lss::settings_detail::ReadV1(Bytes(saved), Length(saved), nullptr, &imported, &report);

        GearTrace trace = {};
        const lss::NativeSettingsValidation native = {&trace, TraceLevelSeven, nullptr};
        lss::LastStandSettings nativeImported = {};
        const lss::SettingsStatus nativeStatus =
            lss::settings_detail::ReadV1(Bytes(saved), Length(saved), &native, &nativeImported, &report);

        CheckEq("Unvalidated ReadV1 succeeds",
                static_cast<unsigned>(status), static_cast<unsigned>(lss::CONFIG_OK));
        CheckEq("Absent active level inherits profile level 7", imported.companions[0].level, 7u);
        CheckTrue("Selected gear is present", imported.companions[0].selected_gear.present);
        CheckEq("Selected gear has 0 items ('none')", imported.companions[0].selected_gear.count, 0u);
        CheckEq("Farseer profile level is 7", imported.companions[0].hero_loadouts[0].level, 7u);
        CheckEq("Companion 2 level remains 13", imported.companions[1].level, 13u);
        CheckEq("Native ReadV1 succeeds",
                static_cast<unsigned>(nativeStatus), static_cast<unsigned>(lss::CONFIG_OK));
        CheckEq("Both profile and selected gear validators invoked (2 calls)", trace.calls, 2u);
        CheckEq("Zero validator calls saw a hero/level mismatch", trace.wrong, 0u);
        CheckEq("Native-imported active level is 7", nativeImported.companions[0].level, 7u);
        CheckEq("Selected gear transitions to CONFIG_VALID",
                static_cast<unsigned>(nativeImported.companions[0].selected_gear.validation),
                static_cast<unsigned>(lss::CONFIG_VALID));
    });

    allure::step("Serialize and reload effective level through WriteV1 and ReadV1", [&]() {
        lss::LastStandSettings accepted = imported;
        const lss::SettingsStatus validateStatus =
            lss::settings_detail::ValidateUpdate(&accepted, &imported, nullptr, &report);

        unsigned char bytes[lss::kSettingsReadMax] = {};
        unsigned size = 0u;
        const bool writeOk = lss::settings_detail::WriteV1(accepted, bytes, sizeof(bytes), &size);

        lss::LastStandSettings reloaded = {};
        const lss::SettingsStatus reloadStatus =
            lss::settings_detail::ReadV1(bytes, size, nullptr, &reloaded, &report);

        GearTrace trace = {};
        const lss::NativeSettingsValidation native = {&trace, TraceLevelSeven, nullptr};
        lss::LastStandSettings nativeReloaded = {};
        const lss::SettingsStatus nativeReloadStatus =
            lss::settings_detail::ReadV1(bytes, size, &native, &nativeReloaded, &report);

        CheckEq("Unchanged pending profile passes ValidateUpdate",
                static_cast<unsigned>(validateStatus), static_cast<unsigned>(lss::CONFIG_OK));
        CheckTrue("WriteV1 succeeds", writeOk);
        CheckEq("Reloaded ReadV1 succeeds",
                static_cast<unsigned>(reloadStatus), static_cast<unsigned>(lss::CONFIG_OK));
        CheckEq("Reloaded active level remains 7", reloaded.companions[0].level, 7u);
        CheckTrue("Reloaded selected gear stays present", reloaded.companions[0].selected_gear.present);
        CheckEq("Reloaded profile level stays 7", reloaded.companions[0].hero_loadouts[0].level, 7u);
        CheckEq("Reloaded companion 2 level stays 13", reloaded.companions[1].level, 13u);
        CheckEq("Native reload succeeds",
                static_cast<unsigned>(nativeReloadStatus), static_cast<unsigned>(lss::CONFIG_OK));
        CheckEq("Native reload calls validator twice at level 7", trace.calls, 2u);
        CheckEq("Native reload sees zero wrong level calls", trace.wrong, 0u);
        CheckEq("Native reloaded level is 7", nativeReloaded.companions[0].level, 7u);
    });

    allure::step("Verify explicit conflicting active level is not silently replaced", [&]() {
        const char* conflict =
            "[lss]\nversion=1\n[ai]\nai1.kind=AI_CUSTOM\nai1.level=20\nai1.hero=0\n"
            "ai1.custom.hero=farseer\nai1.custom.wargear=none\n"
            "ai1.profile.farseer.level=7\nai1.profile.farseer.wargear=none\n";
        lss::LastStandSettings rejected = {};
        const lss::SettingsStatus status =
            lss::settings_detail::ReadV1(Bytes(conflict), Length(conflict), nullptr, &rejected, &report);

        CheckEq("ReadV1 succeeds with conflict isolation",
                static_cast<unsigned>(status), static_cast<unsigned>(lss::CONFIG_OK));
        CheckEq("Explicit active level 20 is retained", rejected.companions[0].level, 20u);
        CheckFalse("Conflicting selected gear is cleared",
                   rejected.companions[0].selected_gear.present);
        CheckEq("Saved Farseer profile level 7 remains intact",
                rejected.companions[0].hero_loadouts[0].level, 7u);
    });
}

TEST(ConfigContractTest, OriginTrackingAndQuarantineLifecycle) {
    allure::test()
        .name("Origin tracking distinguishes absent, pending, and invalid groups and quarantines rejections")
        .description(
            "To prevent corrupted or native-rejected INI values from silently resetting to defaults on unrelated edits, the codec tracks each group's provenance (`absent`, `valid`, `pending`, `invalid`) and writes invalid markers to `[lss-invalid-v1]`.\n\n"
            "This test verifies that:\n\n"
            "1. wholly omitted profiles report `CONFIG_ORIGIN_ABSENT`, while explicit `wargear=none` reports `CONFIG_ORIGIN_PENDING`;\n"
            "2. unrelated updates preserve quarantined invalid groups across canonical `WriteV1WithOrigins`/`ReadV1WithOrigins`, while normalizing scalar active levels;\n"
            "3. native validation refreshes valid pending siblings without clearing quarantined groups, and full native-validated replacement clears only the replaced invalid groups;\n"
            "4. native gear rejection transitions pending groups to `CONFIG_ORIGIN_INVALID` (never `ABSENT`) and survives reload.\n\n"
            "**Technical terms:**\n\n"
            "1. `CONFIG_ORIGIN_ABSENT` / `CONFIG_ORIGIN_PENDING` / `CONFIG_ORIGIN_INVALID` — per-group provenance enums in `LastStandSettingsOrigins`.\n"
            "2. `[lss-invalid-v1]` — INI quarantine section persisting invalid group markers across unrelated saves.\n"
            "3. `RefreshPendingWithOrigins` — native revalidation updating both snapshot state and origin enums.")
        .epic("Storage, Launcher & Localization")
        .feature("Configuration INI Codec & In-Memory Contract")
        .story("Origin provenance tracking and quarantine lifecycle")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    allure::step("Distinguish absent custom groups from explicit wargear=none", [&]() {
        const char* empty = "[lss]\nversion=1\n[ai]\nai1.kind=AI_CUSTOM\n";
        lss::LastStandSettings emptyVal = {};
        lss::LastStandSettingsOrigins emptyOrig = {};
        lss::SettingsReport report = {};
        ASSERT_EQ(lss::settings_detail::ReadV1WithOrigins(
                      Bytes(empty), Length(empty), nullptr, &emptyVal, &emptyOrig, &report),
                  lss::CONFIG_OK);

        bool allAbsent =
            emptyOrig.companions[0].active_level == lss::CONFIG_ORIGIN_ABSENT &&
            emptyOrig.companions[0].hero_identity == lss::CONFIG_ORIGIN_ABSENT &&
            emptyOrig.companions[0].selected_gear == lss::CONFIG_ORIGIN_ABSENT;
        for (unsigned h = 0u; h < lss::kHeroCount; ++h) {
            allAbsent = allAbsent &&
                        emptyOrig.companions[0].hero_profiles[h].loadout == lss::CONFIG_ORIGIN_ABSENT &&
                        emptyOrig.companions[0].hero_profiles[h].paint == lss::CONFIG_ORIGIN_ABSENT;
        }
        CheckTrue("All 8 wholly omitted hero profiles report CONFIG_ORIGIN_ABSENT", allAbsent);

        const char* explicitNone =
            "[lss]\nversion=1\n[ai]\nai1.hero=0\nai1.custom.hero=farseer\nai1.custom.wargear=none\n";
        lss::LastStandSettings noneVal = {};
        lss::LastStandSettingsOrigins noneOrig = {};
        const lss::SettingsStatus noneStatus = lss::settings_detail::ReadV1WithOrigins(
            Bytes(explicitNone), Length(explicitNone), nullptr, &noneVal, &noneOrig, &report);

        CheckEq("Explicit none settings load with CONFIG_OK",
                static_cast<unsigned>(noneStatus), static_cast<unsigned>(lss::CONFIG_OK));
        CheckEq("Hero identity origin is CONFIG_ORIGIN_VALID",
                static_cast<unsigned>(noneOrig.companions[0].hero_identity),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_VALID));
        CheckEq("Explicit wargear=none origin is CONFIG_ORIGIN_PENDING",
                static_cast<unsigned>(noneOrig.companions[0].selected_gear),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_PENDING));
    });

    const char* bad =
        "[lss]\nversion=1\n[ai]\nai1.kind=AI_CUSTOM\nai1.level=bad\n"
        "ai1.hero=bad\nai1.custom.hero=farseer\nai1.custom.wargear=bad\n"
        "ai1.profile.farseer.level=7\nai1.profile.farseer.wargear=bad\n"
        "ai1.profile.farseer.paint_race=4\nai2.kind=OPEN\nai2.level=13\n"
        "ai2.profile.mekboy.level=12\nai2.profile.mekboy.wargear=none\n"
        "ai2.profile.tau_commander.paint_race=3\n";

    lss::LastStandSettings baseline = {};
    lss::LastStandSettingsOrigins origins = {};
    lss::SettingsReport report = {};
    ASSERT_EQ(lss::settings_detail::ReadV1WithOrigins(
                  Bytes(bad), Length(bad), nullptr, &baseline, &origins, &report),
              lss::CONFIG_OK);

    allure::step("Verify initial invalid, pending, and sibling origins", [&]() {
        const lss::CompanionSettingsOrigins& first = origins.companions[0];
        CheckEq("Slot 1 active_level is CONFIG_ORIGIN_INVALID",
                static_cast<unsigned>(first.active_level),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckEq("Slot 1 hero_identity is CONFIG_ORIGIN_INVALID",
                static_cast<unsigned>(first.hero_identity),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckEq("Slot 1 selected_gear is CONFIG_ORIGIN_INVALID",
                static_cast<unsigned>(first.selected_gear),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckEq("Slot 1 Farseer loadout is CONFIG_ORIGIN_INVALID",
                static_cast<unsigned>(first.hero_profiles[0].loadout),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckEq("Slot 1 Farseer paint is CONFIG_ORIGIN_INVALID",
                static_cast<unsigned>(first.hero_profiles[0].paint),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckEq("Slot 2 Mekboy loadout is CONFIG_ORIGIN_PENDING",
                static_cast<unsigned>(origins.companions[1].hero_profiles[1].loadout),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_PENDING));
        CheckEq("Slot 2 Tau Commander paint is CONFIG_ORIGIN_INVALID",
                static_cast<unsigned>(origins.companions[1].hero_profiles[6].paint),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckEq("Slot 2 independent level is 13", baseline.companions[1].level, 13u);
    });

    lss::LastStandSettings reloaded = {};
    lss::LastStandSettingsOrigins restored = {};
    unsigned char bytes[lss::kSettingsReadMax] = {};
    unsigned size = 0u;

    allure::step("Perform unrelated mode update and reload canonical quarantined INI", [&]() {
        lss::LastStandSettings unrelated = baseline;
        unrelated.game_mode = LSS_MODE_SOLO;
        lss::LastStandSettingsOrigins next = {};
        ASSERT_EQ(lss::settings_detail::ValidateUpdateWithOrigins(
                      &unrelated, &next, &baseline, &origins, nullptr, &report),
                  lss::CONFIG_OK);
        ASSERT_TRUE(lss::settings_detail::WriteV1WithOrigins(
            unrelated, &next, bytes, sizeof(bytes), &size));
        ASSERT_EQ(lss::settings_detail::ReadV1WithOrigins(
                      bytes, size, nullptr, &reloaded, &restored, &report),
                  lss::CONFIG_OK);

        CheckEq("Scalar active_level normalizes to CONFIG_ORIGIN_VALID on canonical reload",
                static_cast<unsigned>(restored.companions[0].active_level),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_VALID));
        CheckEq("Normalized slot 1 level equals default 20", reloaded.companions[0].level, 20u);
        CheckEq("Slot 1 hero_identity remains quarantined as INVALID",
                static_cast<unsigned>(restored.companions[0].hero_identity),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckEq("Slot 1 selected_gear remains quarantined as INVALID",
                static_cast<unsigned>(restored.companions[0].selected_gear),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckEq("Slot 1 Farseer loadout remains quarantined as INVALID",
                static_cast<unsigned>(restored.companions[0].hero_profiles[0].loadout),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckEq("Slot 1 Farseer paint remains quarantined as INVALID",
                static_cast<unsigned>(restored.companions[0].hero_profiles[0].paint),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckEq("Slot 2 Mekboy loadout stays CONFIG_ORIGIN_PENDING",
                static_cast<unsigned>(restored.companions[1].hero_profiles[1].loadout),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_PENDING));
        CheckEq("Slot 2 Tau Commander paint stays CONFIG_ORIGIN_INVALID",
                static_cast<unsigned>(restored.companions[1].hero_profiles[6].paint),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckEq("Slot 2 level remains 13", reloaded.companions[1].level, 13u);
    });

    const lss::NativeSettingsValidation nativeOk = {nullptr, GearOk, PaintOk};

    allure::step("Refresh pending groups and replace only slot 1 invalid groups", [&]() {
        const bool refreshed =
            lss::settings_detail::RefreshPendingWithOrigins(&reloaded, &restored, &nativeOk, &report);
        CheckTrue("RefreshPendingWithOrigins validates pending sibling", refreshed);
        CheckEq("Slot 2 Mekboy loadout becomes CONFIG_ORIGIN_VALID",
                static_cast<unsigned>(restored.companions[1].hero_profiles[1].loadout),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_VALID));
        CheckEq("Slot 1 selected_gear remains quarantined",
                static_cast<unsigned>(restored.companions[0].selected_gear),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));

        lss::LastStandSettings replacement = reloaded;
        lss::CompanionSettings& slot = replacement.companions[0];
        slot.has_hero = true;
        slot.hero = 0u;
        slot.selected_gear.present = true;
        slot.selected_gear.count = 0u;
        lss::HeroLoadout& profile = slot.hero_loadouts[0];
        profile.has_loadout = true;
        profile.level = 20u;
        profile.gear.present = true;
        profile.gear.count = 0u;
        profile.paint.present = true;
        profile.paint.race = 4u;
        profile.paint.ordinal = 1u;
        profile.paint.definition = 7u;

        lss::LastStandSettingsOrigins replaced = {};
        ASSERT_EQ(lss::settings_detail::ValidateUpdateWithOrigins(
                      &replacement, &replaced, &reloaded, &restored, &nativeOk, &report),
                  lss::CONFIG_OK);

        size = 0u;
        lss::LastStandSettings finalValue = {};
        lss::LastStandSettingsOrigins finalOrigins = {};
        ASSERT_TRUE(lss::settings_detail::WriteV1WithOrigins(
            replacement, &replaced, bytes, sizeof(bytes), &size));
        ASSERT_EQ(lss::settings_detail::ReadV1WithOrigins(
                      bytes, size, &nativeOk, &finalValue, &finalOrigins, &report),
                  lss::CONFIG_OK);

        CheckEq("Replaced slot 1 hero_identity becomes VALID",
                static_cast<unsigned>(finalOrigins.companions[0].hero_identity),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_VALID));
        CheckEq("Replaced slot 1 selected_gear becomes VALID",
                static_cast<unsigned>(finalOrigins.companions[0].selected_gear),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_VALID));
        CheckEq("Replaced slot 1 Farseer loadout becomes VALID",
                static_cast<unsigned>(finalOrigins.companions[0].hero_profiles[0].loadout),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_VALID));
        CheckEq("Replaced slot 1 Farseer paint becomes VALID",
                static_cast<unsigned>(finalOrigins.companions[0].hero_profiles[0].paint),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_VALID));
        CheckEq("Untouched slot 2 Tau Commander paint remains quarantined",
                static_cast<unsigned>(finalOrigins.companions[1].hero_profiles[6].paint),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckEq("Slot 2 level remains 13", finalValue.companions[1].level, 13u);
    });

    allure::step("Verify native gear rejection transitions pending to invalid and persists", [&]() {
        const char* pendingIni =
            "[lss]\nversion=1\n[ai]\nai1.level=7\nai1.hero=0\n"
            "ai1.custom.hero=farseer\nai1.custom.wargear=none\n"
            "ai1.profile.farseer.level=7\nai1.profile.farseer.wargear=none\n";
        lss::LastStandSettings rejected = {};
        lss::LastStandSettingsOrigins rejectedOrigins = {};
        ASSERT_EQ(lss::settings_detail::ReadV1WithOrigins(
                      Bytes(pendingIni), Length(pendingIni), nullptr, &rejected, &rejectedOrigins, &report),
                  lss::CONFIG_OK);
        CheckEq("Pending selected_gear starts CONFIG_ORIGIN_PENDING",
                static_cast<unsigned>(rejectedOrigins.companions[0].selected_gear),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_PENDING));
        CheckEq("Pending Farseer loadout starts CONFIG_ORIGIN_PENDING",
                static_cast<unsigned>(rejectedOrigins.companions[0].hero_profiles[0].loadout),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_PENDING));

        const lss::NativeSettingsValidation reject = {nullptr, GearBad, nullptr};
        const bool rejectedChanged =
            lss::settings_detail::RefreshPendingWithOrigins(&rejected, &rejectedOrigins, &reject, &report);

        size = 0u;
        lss::LastStandSettings rejectReloaded = {};
        lss::LastStandSettingsOrigins rejectReloadedOrigins = {};
        ASSERT_TRUE(lss::settings_detail::WriteV1WithOrigins(
            rejected, &rejectedOrigins, bytes, sizeof(bytes), &size));
        ASSERT_EQ(lss::settings_detail::ReadV1WithOrigins(
                      bytes, size, nullptr, &rejectReloaded, &rejectReloadedOrigins, &report),
                  lss::CONFIG_OK);

        CheckTrue("Native rejection updates snapshot", rejectedChanged);
        CheckEq("Rejected selected_gear becomes CONFIG_ORIGIN_INVALID",
                static_cast<unsigned>(rejectedOrigins.companions[0].selected_gear),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckEq("Rejected Farseer loadout becomes CONFIG_ORIGIN_INVALID",
                static_cast<unsigned>(rejectedOrigins.companions[0].hero_profiles[0].loadout),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckFalse("Rejected selected_gear is cleared",
                   rejected.companions[0].selected_gear.present);
        CheckFalse("Rejected Farseer loadout is cleared",
                   rejected.companions[0].hero_loadouts[0].has_loadout);
        CheckEq("Quarantined selected_gear survives reload as INVALID",
                static_cast<unsigned>(rejectReloadedOrigins.companions[0].selected_gear),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckEq("Quarantined Farseer loadout survives reload as INVALID",
                static_cast<unsigned>(rejectReloadedOrigins.companions[0].hero_profiles[0].loadout),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
    });
}

struct QuarantineMarkerCase {
    const char* caseId;
    const char* title;
    const char* iniText;
    lss::SettingsOrigin expectedSlot0Hero;
    bool expectedSlot0HasHero;
    lss::SettingsOrigin expectedSlot0Gear;
    lss::SettingsOrigin expectedSlot0FarseerLoadout;
    lss::SettingsOrigin expectedSlot1Hero;
    bool expectedSlot1HasHero;
    lss::SettingsOrigin expectedSlot1MekboyLoadout;
};

inline void PrintTo(const QuarantineMarkerCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

std::vector<QuarantineMarkerCase> BuildQuarantineMarkerCases() {
    using O = lss::SettingsOrigin;
    return {
        {
            "MaskedAndDuplicateMarkers",
            "Quarantine markers mask contradictory fields and duplicate markers stay invalid",
            "[lss]\nversion=1\n[ai]\nai1.hero=0\nai1.custom.hero=farseer\n"
            "ai1.custom.wargear=none\nai1.profile.farseer.level=7\nai1.profile.farseer.wargear=none\n"
            "[lss-invalid-v1]\nai1.hero_identity=invalid\nai1.selected_gear=invalid\n"
            "ai1.profile.farseer.loadout=invalid\nai1.profile.farseer.loadout=bad\n",
            O::CONFIG_ORIGIN_INVALID, false, O::CONFIG_ORIGIN_INVALID,
            O::CONFIG_ORIGIN_INVALID, O::CONFIG_ORIGIN_ABSENT, false, O::CONFIG_ORIGIN_ABSENT
        },
        {
            "BareMarkerMasksSiblingSafe",
            "Bare known marker quarantines target identity without affecting sibling slot",
            "[lss]\nversion=1\n[ai]\nai1.hero=0\nai1.custom.hero=farseer\n"
            "ai2.hero=1\nai2.custom.hero=mekboy\n[lss-invalid-v1]\nai1.hero_identity\n",
            O::CONFIG_ORIGIN_INVALID, false, O::CONFIG_ORIGIN_ABSENT,
            O::CONFIG_ORIGIN_ABSENT, O::CONFIG_ORIGIN_VALID, true, O::CONFIG_ORIGIN_ABSENT
        },
        {
            "BadMarkerValue",
            "Non-standard marker value (=bad) still quarantines target identity",
            "[lss]\nversion=1\n[ai]\nai1.hero=0\nai1.custom.hero=farseer\n"
            "[lss-invalid-v1]\nai1.hero_identity=bad\n",
            O::CONFIG_ORIGIN_INVALID, false, O::CONFIG_ORIGIN_ABSENT,
            O::CONFIG_ORIGIN_ABSENT, O::CONFIG_ORIGIN_ABSENT, false, O::CONFIG_ORIGIN_ABSENT
        },
        {
            "CommentsAndUnknownMarkers",
            "Commented or unknown bare markers do not quarantine valid hero identity",
            "[lss]\nversion=1\n[ai]\nai1.hero=0\nai1.custom.hero=farseer\n"
            "[lss-invalid-v1]\n# ai1.hero_identity\nai1.hero_identity_extra\n",
            O::CONFIG_ORIGIN_VALID, true, O::CONFIG_ORIGIN_ABSENT,
            O::CONFIG_ORIGIN_ABSENT, O::CONFIG_ORIGIN_ABSENT, false, O::CONFIG_ORIGIN_ABSENT
        },
        {
            "RepeatedMarkerSections",
            "Repeated [lss-invalid-v1] sections quarantine only keys actually present",
            "[lss]\nversion=1\n[lss-invalid-v1]\nai1.hero_identity=invalid\n"
            "[lss-invalid-v1]\n# another section, no other markers\n",
            O::CONFIG_ORIGIN_INVALID, false, O::CONFIG_ORIGIN_ABSENT,
            O::CONFIG_ORIGIN_ABSENT, O::CONFIG_ORIGIN_ABSENT, false, O::CONFIG_ORIGIN_ABSENT
        }
    };
}

class QuarantineMarkerSuite : public ::testing::TestWithParam<QuarantineMarkerCase> {};

TEST_P(QuarantineMarkerSuite, ParsesInvalidMarkerSectionVariants) {
    const QuarantineMarkerCase& tc = GetParam();
    allure::test()
        .name(tc.title)
        .description(
            "When an INI file contains `[lss-invalid-v1]` quarantine markers alongside valid or commented entries, the parser must enforce quarantine only on exact matching group keys.\n\n"
            "This test verifies that:\n\n"
            "1. `=invalid`, `=bad`, duplicate keys, and bare known markers mask the targeted field;\n"
            "2. comments, unknown marker suffixes, and empty repeated `[lss-invalid-v1]` sections do not falsely quarantine valid groups or siblings.\n\n"
            "**Technical terms:**\n\n"
            "1. `[lss-invalid-v1]` — INI section recording quarantined group keys.\n"
            "2. `ReadV1WithOrigins` — parser that resolves marker masking alongside normal `[ai]` fields.")
        .epic("Storage, Launcher & Localization")
        .feature("Configuration INI Codec & In-Memory Contract")
        .story("Quarantine marker section parsing")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("normal")
        .tag("cpp")
        .parameter("marker_variant", tc.caseId)
        .hiddenParameter("value", tc.caseId);

    allure::step("Parse INI with [lss-invalid-v1] marker variant", [&]() {
        const lss::NativeSettingsValidation native = {nullptr, GearOk, PaintOk};
        lss::LastStandSettings settings = {};
        lss::LastStandSettingsOrigins origins = {};
        lss::SettingsReport report = {};
        const lss::SettingsStatus status = lss::settings_detail::ReadV1WithOrigins(
            Bytes(tc.iniText), Length(tc.iniText), &native, &settings, &origins, &report);

        std::ostringstream json;
        json << "{\n"
             << "  \"case\": \"" << tc.caseId << "\",\n"
             << "  \"status\": " << static_cast<unsigned>(status) << ",\n"
             << "  \"ai1_hero_origin\": \"" << OriginName(origins.companions[0].hero_identity) << "\",\n"
             << "  \"ai1_gear_origin\": \"" << OriginName(origins.companions[0].selected_gear) << "\",\n"
             << "  \"ai1_farseer_loadout_origin\": \""
             << OriginName(origins.companions[0].hero_profiles[0].loadout) << "\",\n"
             << "  \"ai2_hero_origin\": \"" << OriginName(origins.companions[1].hero_identity) << "\"\n"
             << "}";
        AttachJson("Quarantine marker parse result", json.str());

        allure::step("Verify expected origins and masked fields", [&]() {
            CheckEq("ReadV1WithOrigins returns CONFIG_OK",
                    static_cast<unsigned>(status), static_cast<unsigned>(lss::CONFIG_OK));
            CheckEq("Slot 1 hero_identity origin matches expectation",
                    static_cast<unsigned>(origins.companions[0].hero_identity),
                    static_cast<unsigned>(tc.expectedSlot0Hero));
            CheckEq("Slot 1 has_hero matches expectation",
                    settings.companions[0].has_hero, tc.expectedSlot0HasHero);
            CheckEq("Slot 1 selected_gear origin matches expectation",
                    static_cast<unsigned>(origins.companions[0].selected_gear),
                    static_cast<unsigned>(tc.expectedSlot0Gear));
            CheckEq("Slot 1 Farseer loadout origin matches expectation",
                    static_cast<unsigned>(origins.companions[0].hero_profiles[0].loadout),
                    static_cast<unsigned>(tc.expectedSlot0FarseerLoadout));
            CheckEq("Slot 2 hero_identity origin matches expectation",
                    static_cast<unsigned>(origins.companions[1].hero_identity),
                    static_cast<unsigned>(tc.expectedSlot1Hero));
            CheckEq("Slot 2 has_hero matches expectation",
                    settings.companions[1].has_hero, tc.expectedSlot1HasHero);
            CheckEq("Slot 2 Mekboy loadout origin matches expectation",
                    static_cast<unsigned>(origins.companions[1].hero_profiles[1].loadout),
                    static_cast<unsigned>(tc.expectedSlot1MekboyLoadout));
        });
    });
}

INSTANTIATE_TEST_SUITE_P(
    QuarantineMarkers,
    QuarantineMarkerSuite,
    ::testing::ValuesIn(BuildQuarantineMarkerCases()),
    ParamCaseName{});

TEST(ConfigContractTest, VersionGuardsMalformedUtf8AndRoundTrip) {
    allure::test()
        .name("Future versions, duplicate headers, and invalid UTF-8 fail closed while valid V1 round-trips")
        .description(
            "An INI file from a newer version or corrupted with invalid UTF-8 bytes must never be silently overwritten or misparsed.\n\n"
            "This test verifies that:\n\n"
            "1. `version=2` returns `CONFIG_FUTURE_VERSION` and duplicate `version=1` headers return `CONFIG_MALFORMED`;\n"
            "2. overlong UTF-8 sequences (`0xC0 0x80`) return `CONFIG_MALFORMED`;\n"
            "3. CRLF V1 settings with one invalid boolean (`tracing=bad`) preserve all independent valid fields across `WriteV1`/`ReadV1` round-trip.\n\n"
            "**Technical terms:**\n\n"
            "1. `CONFIG_FUTURE_VERSION` — refusal status protecting newer schema files from downgrade.\n"
            "2. `CONFIG_MALFORMED` — refusal status for structural or UTF-8 encoding errors.\n"
            "3. `WriteV1` — bounded canonical serializer using `kSettingsReadMax`.")
        .epic("Storage, Launcher & Localization")
        .feature("Configuration INI Codec & In-Memory Contract")
        .story("INI version guards, UTF-8 validation, and round-trip")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    allure::step("Verify future version, duplicate version, and invalid UTF-8 refusals", [&]() {
        const char* future = "[lss]\nversion=2\n[lobby]\nglobal_mode=AI\n";
        const char* duplicate = "[lss]\nversion=1\nversion=1\n";
        const unsigned char badUtf8[] = {'[', 'l', 's', 's', ']', '\n', 0xC0u, 0x80u};
        lss::LastStandSettings settings = {};
        lss::SettingsReport report = {};

        CheckEq("version=2 returns CONFIG_FUTURE_VERSION",
                static_cast<unsigned>(lss::settings_detail::ReadV1(
                    Bytes(future), Length(future), nullptr, &settings, &report)),
                static_cast<unsigned>(lss::CONFIG_FUTURE_VERSION));
        CheckEq("Duplicate version=1 returns CONFIG_MALFORMED",
                static_cast<unsigned>(lss::settings_detail::ReadV1(
                    Bytes(duplicate), Length(duplicate), nullptr, &settings, &report)),
                static_cast<unsigned>(lss::CONFIG_MALFORMED));
        CheckEq("Overlong UTF-8 returns CONFIG_MALFORMED",
                static_cast<unsigned>(lss::settings_detail::ReadV1(
                    badUtf8, sizeof(badUtf8), nullptr, &settings, &report)),
                static_cast<unsigned>(lss::CONFIG_MALFORMED));
    });

    allure::step("Parse CRLF V1 with partial invalid field and round-trip through WriteV1", [&]() {
        const char* v1 =
            "[lss]\r\nversion=1\r\n[lobby]\r\nglobal_mode=SOLO\r\n"
            "native_ai_hero_stage=1\r\n[diagnostics]\r\nlogs=1\r\ntracing=bad\r\n"
            "developer_probes=0\r\n[ai]\r\nai1.kind=EMPTY\r\nai1.level=9\r\nai2.kind=AI_RANDOM\r\nai2.level=11\r\n";
        lss::LastStandSettings settings = {};
        lss::SettingsReport report = {};
        const lss::SettingsStatus readStatus =
            lss::settings_detail::ReadV1(Bytes(v1), Length(v1), nullptr, &settings, &report);

        unsigned char bytes[lss::kSettingsReadMax] = {};
        unsigned size = 0u;
        const bool writeOk = lss::settings_detail::WriteV1(settings, bytes, sizeof(bytes), &size);

        lss::LastStandSettings reloaded = {};
        const lss::SettingsStatus reloadStatus =
            lss::settings_detail::ReadV1(bytes, size, nullptr, &reloaded, &report);

        CheckEq("Partial invalid V1 returns CONFIG_OK",
                static_cast<unsigned>(readStatus), static_cast<unsigned>(lss::CONFIG_OK));
        CheckEq("Initial game_mode is LSS_MODE_SOLO",
                static_cast<unsigned>(settings.game_mode),
                static_cast<unsigned>(LSS_MODE_SOLO));
        CheckTrue("Initial diagnostics.logs is true", settings.diagnostics.logs);
        CheckFalse("Invalid diagnostics.tracing defaults to false", settings.diagnostics.tracing);
        CheckEq("Initial companion 2 level is 11", settings.companions[1].level, 11u);
        CheckTrue("Bounded WriteV1 succeeds", writeOk);
        CheckEq("Reloaded ReadV1 returns CONFIG_OK",
                static_cast<unsigned>(reloadStatus), static_cast<unsigned>(lss::CONFIG_OK));
        CheckEq("Round-trip preserves LSS_MODE_SOLO",
                static_cast<unsigned>(reloaded.game_mode),
                static_cast<unsigned>(LSS_MODE_SOLO));
        CheckTrue("Round-trip preserves diagnostics.logs", reloaded.diagnostics.logs);
        CheckFalse("Round-trip keeps defaulted diagnostics.tracing false", reloaded.diagnostics.tracing);
        CheckEq("Round-trip preserves companion 2 level 11", reloaded.companions[1].level, 11u);
    });
}

TEST(ConfigContractTest, AllCompanionHeroProfilesSurviveRoundTrip) {
    allure::test()
        .name("All 16 companion hero profiles (2 slots x 8 heroes) preserve level, gear, and paint")
        .description(
            "Each companion slot can store independent level, wargear, and paint customization for all 8 Last Stand heroes.\n\n"
            "This test verifies that:\n\n"
            "1. an INI containing all 16 `(slot, hero)` profiles parses cleanly into `LastStandSettings`;\n"
            "2. canonical `WriteV1` serialization and `ReadV1` reload preserve every hero's exact level, pending gear state, and paint race/definition.\n\n"
            "**Technical terms:**\n\n"
            "1. `kCompanionCount` — number of companion seats (`2`).\n"
            "2. `kHeroCount` — number of Retribution Last Stand heroes (`8`).\n"
            "3. `HeroToken` — canonical INI hero slug lookup helper.")
        .epic("Storage, Launcher & Localization")
        .feature("Configuration INI Codec & In-Memory Contract")
        .story("Full 2x8 companion hero profile round-trip")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("normal")
        .tag("cpp");

    std::string iniText = "[lss]\nversion=1\n[lobby]\nglobal_mode=AI\n[ai]\n";
    for (unsigned slot = 0u; slot < lss::kCompanionCount; ++slot) {
        for (unsigned hero = 0u; hero < lss::kHeroCount; ++hero) {
            char block[512] = {};
            const int count = std::snprintf(
                block, sizeof(block),
                "ai%u.profile.%s.level=%u\nai%u.profile.%s.wargear=none\n"
                "ai%u.profile.%s.paint_race=%u\nai%u.profile.%s.paint_ordinal=%u\n"
                "ai%u.profile.%s.paint_def=%u\n",
                slot + 1u, lss::HeroToken(hero), hero + 1u,
                slot + 1u, lss::HeroToken(hero),
                slot + 1u, lss::HeroToken(hero), hero,
                slot + 1u, lss::HeroToken(hero), hero + 1u,
                slot + 1u, lss::HeroToken(hero), hero + 2u);
            ASSERT_GT(count, 0);
            ASSERT_LT(static_cast<unsigned>(count), sizeof(block));
            iniText.append(block, static_cast<unsigned>(count));
        }
    }

    lss::LastStandSettings readback = {};
    unsigned serializedBytes = 0u;

    allure::step("Parse, serialize, and reload all 16 companion hero profiles", [&]() {
        lss::LastStandSettings settings = {};
        lss::SettingsReport report = {};
        const lss::SettingsStatus readStatus = lss::settings_detail::ReadV1(
            Bytes(iniText.c_str()), static_cast<unsigned>(iniText.size()), nullptr, &settings, &report);

        unsigned char output[lss::kSettingsReadMax] = {};
        const bool writeOk =
            lss::settings_detail::WriteV1(settings, output, sizeof(output), &serializedBytes);
        const lss::SettingsStatus reloadStatus =
            lss::settings_detail::ReadV1(output, serializedBytes, nullptr, &readback, &report);

        std::ostringstream json;
        json << "{\n"
             << "  \"input_bytes\": " << iniText.size() << ",\n"
             << "  \"serialized_bytes\": " << serializedBytes << ",\n"
             << "  \"profiles_expected\": " << (lss::kCompanionCount * lss::kHeroCount) << "\n"
             << "}";
        AttachJson("2x8 companion profile serialization summary", json.str());

        CheckEq("Initial ReadV1 succeeds",
                static_cast<unsigned>(readStatus), static_cast<unsigned>(lss::CONFIG_OK));
        CheckTrue("WriteV1 succeeds for all 16 profiles", writeOk);
        CheckEq("Reload ReadV1 succeeds",
                static_cast<unsigned>(reloadStatus), static_cast<unsigned>(lss::CONFIG_OK));
    });

    allure::step("Verify every (slot, hero) profile after reload", [&]() {
        for (unsigned slot = 0u; slot < lss::kCompanionCount; ++slot) {
            for (unsigned hero = 0u; hero < lss::kHeroCount; ++hero) {
                const lss::HeroLoadout& loadout = readback.companions[slot].hero_loadouts[hero];
                const std::string prefix =
                    std::string("Slot ") + std::to_string(slot + 1u) + " " + lss::HeroToken(hero);
                CheckTrue(prefix + " has_loadout is true", loadout.has_loadout);
                CheckEq(prefix + " level preserved", loadout.level, hero + 1u);
                CheckTrue(prefix + " gear is present", loadout.gear.present);
                CheckEq(prefix + " gear validation stays CONFIG_PENDING",
                        static_cast<unsigned>(loadout.gear.validation),
                        static_cast<unsigned>(lss::CONFIG_PENDING));
                CheckTrue(prefix + " paint is present", loadout.paint.present);
                CheckEq(prefix + " paint race preserved", loadout.paint.race, hero);
                CheckEq(prefix + " paint definition preserved", loadout.paint.definition, hero + 2u);
            }
        }
    });
}

TEST(ConfigContractTest, HostProfilesIsolationValidationAndQuarantine) {
    allure::test()
        .name("Host profiles isolate SOLO and AI modes, protect default bytes, and quarantine native rejections")
        .description(
            "In SOLO and AI modes, the host player's own hero level and wargear are stored separately per mode and isolated from AI companion profiles.\n\n"
            "This test verifies that:\n\n"
            "1. host profiles start absent for `SOLO`/`AI`, return `nullptr` for `VANILLA` or out-of-range heroes, and omit `[host]` bytes when untouched;\n"
            "2. earned wargear saved in a level-1 host profile cannot be imported into a level-20 custom companion slot;\n"
            "3. `SOLO` and `AI` host profiles parse, validate, serialize, and quarantine independently of each other and of companion profiles.\n\n"
            "**Technical terms:**\n\n"
            "1. `HostProfileForMode` / `HostProfileOriginForMode` — mode-scoped accessors returning `nullptr` for `LSS_MODE_VANILLA`.\n"
            "2. `[host]` — INI section storing `solo.profile.<hero>.*` and `ai.profile.<hero>.*` keys.\n"
            "3. `GearRejectLevelTwenty` — selective test validator rejecting level-20 loadouts only.")
        .epic("Storage, Launcher & Localization")
        .feature("Configuration INI Codec & In-Memory Contract")
        .story("Host hero profile isolation and quarantine")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("critical")
        .tag("cpp");

    allure::step("Verify absent host defaults and canonical v2 byte compatibility", [&]() {
        const lss::LastStandSettings defaults = lss::DefaultLastStandSettings();
        bool absent = true;
        for (unsigned h = 0u; h < lss::kHeroCount; ++h) {
            absent = absent &&
                     !lss::HostProfileForMode(defaults, LSS_MODE_SOLO, h)->has_loadout &&
                     !lss::HostProfileForMode(defaults, LSS_MODE_AI, h)->has_loadout;
        }
        CheckTrue("All SOLO and AI host profiles start absent", absent);
        CheckTrue("HostProfileForMode returns nullptr for LSS_MODE_VANILLA",
                  lss::HostProfileForMode(defaults, LSS_MODE_VANILLA, lss::HERO_FARSEER) == nullptr);
        CheckTrue("HostProfileForMode returns nullptr for out-of-range hero",
                  lss::HostProfileForMode(defaults, LSS_MODE_SOLO, lss::kHeroCount) == nullptr);
        CheckTrue("HostProfileForMode returns nullptr for invalid mode",
                  lss::HostProfileForMode(
                      defaults, static_cast<LssGlobalModeV1>(99), lss::HERO_FARSEER) == nullptr);

        const char* oldCanonical =
            "[lss]\nversion=1\n\n[lobby]\nglobal_mode=VANILLA\n"
            "native_ai_hero_stage=1\n\n[diagnostics]\nlogs=0\ntracing=0\ndeveloper_probes=0\n\n"
            "[ai]\nai1.kind=AI_RANDOM\nai1.level=20\nai2.kind=AI_RANDOM\nai2.level=20\n";
        unsigned char bytes[lss::kSettingsReadMax] = {};
        unsigned size = 0u;
        CheckTrue("WriteV1 succeeds on defaults",
                  lss::settings_detail::WriteV1(defaults, bytes, sizeof(bytes), &size));
        CheckEq("Serialized default length matches canonical v2 bytes", size, Length(oldCanonical));
        CheckEq("Serialized default bytes omit empty [host] section",
                std::memcmp(bytes, oldCanonical, size), 0);

        const char* oldInput = "[lss]\nversion=1\n[ai]\nai1.level=9\n";
        lss::LastStandSettings oldVal = {};
        lss::LastStandSettingsOrigins oldOrig = {};
        lss::SettingsReport report = {};
        ASSERT_EQ(lss::settings_detail::ReadV1WithOrigins(
                      Bytes(oldInput), Length(oldInput), nullptr, &oldVal, &oldOrig, &report),
                  lss::CONFIG_OK);
        CheckEq("Default v2 input gives SOLO host profile CONFIG_ORIGIN_ABSENT",
                static_cast<unsigned>(*lss::HostProfileOriginForMode(
                    oldOrig, LSS_MODE_SOLO, lss::HERO_FARSEER)),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_ABSENT));
        CheckTrue("HostProfileOriginForMode returns nullptr for VANILLA",
                  lss::HostProfileOriginForMode(oldOrig, LSS_MODE_VANILLA, lss::HERO_FARSEER) == nullptr);
    });

    allure::step("Verify earned host gear cannot be imported by CUSTOM companion at level 20", [&]() {
        const char* saved =
            "[lss]\nversion=1\n[ai]\nai1.profile.farseer.level=20\n"
            "ai1.profile.farseer.wargear=0,1,248\nai1.profile.farseer.gear_cells=3,5,4\n"
            "[host]\nsolo.profile.farseer.level=1\nsolo.profile.farseer.wargear=0,1,248\n"
            "solo.profile.farseer.gear_cells=3,5,4\n";
        const lss::NativeSettingsValidation native = {nullptr, GearOk, PaintOk};
        lss::LastStandSettings parsed = {};
        lss::LastStandSettingsOrigins parsedOrigins = {};
        lss::SettingsReport report = {};

        const lss::SettingsStatus status = lss::settings_detail::ReadV1WithOrigins(
            Bytes(saved), Length(saved), &native, &parsed, &parsedOrigins, &report);

        CheckEq("ReadV1WithOrigins succeeds",
                static_cast<unsigned>(status), static_cast<unsigned>(lss::CONFIG_OK));
        CheckTrue("Host SOLO Farseer keeps its earned loadout",
                  parsed.host_profiles.solo[lss::HERO_FARSEER].has_loadout);
        CheckFalse("Companion Farseer loadout with earned host gear at level 20 is rejected",
                   parsed.companions[0].hero_loadouts[lss::HERO_FARSEER].has_loadout);
        CheckEq("Companion Farseer loadout origin is quarantined as INVALID",
                static_cast<unsigned>(parsedOrigins.companions[0].hero_profiles[lss::HERO_FARSEER].loadout),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
    });

    allure::step("Verify host mode separation, update gating, and selective quarantine", [&]() {
        const char* input =
            "[lss]\nversion=1\n[ai]\n"
            "ai1.profile.farseer.level=8\nai1.profile.farseer.wargear=none\n"
            "[host]\nsolo.profile.farseer.level=7\nsolo.profile.farseer.wargear=0,1\n"
            "solo.profile.farseer.gear_cells=3,5\nsolo.profile.tacmarine.level=1\n"
            "solo.profile.tacmarine.wargear=none\nai.profile.farseer.level=20\n"
            "ai.profile.farseer.wargear=none\nai.profile.tacmarine.level=bad\n"
            "ai.profile.tacmarine.wargear=none\n";
        lss::LastStandSettings value = {};
        lss::LastStandSettingsOrigins origins = {};
        lss::SettingsReport report = {};
        ASSERT_EQ(lss::settings_detail::ReadV1WithOrigins(
                      Bytes(input), Length(input), nullptr, &value, &origins, &report),
                  lss::CONFIG_OK);

        CheckEq("SOLO Farseer host level is 7",
                lss::HostProfileForMode(value, LSS_MODE_SOLO, lss::HERO_FARSEER)->level, 7u);
        CheckTrue("SOLO Farseer host gear retains explicit cells",
                  lss::HostProfileForMode(value, LSS_MODE_SOLO, lss::HERO_FARSEER)->gear.has_cells);
        CheckEq("SOLO Captain host level is 1",
                lss::HostProfileForMode(value, LSS_MODE_SOLO, lss::HERO_CAPTAIN)->level, 1u);
        CheckEq("AI Farseer host level is 20",
                lss::HostProfileForMode(value, LSS_MODE_AI, lss::HERO_FARSEER)->level, 20u);
        CheckFalse("Malformed AI Captain host loadout is cleared",
                   lss::HostProfileForMode(value, LSS_MODE_AI, lss::HERO_CAPTAIN)->has_loadout);
        CheckEq("Malformed AI Captain origin is CONFIG_ORIGIN_INVALID",
                static_cast<unsigned>(*lss::HostProfileOriginForMode(
                    origins, LSS_MODE_AI, lss::HERO_CAPTAIN)),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckEq("Valid AI Farseer origin starts CONFIG_ORIGIN_PENDING",
                static_cast<unsigned>(*lss::HostProfileOriginForMode(
                    origins, LSS_MODE_AI, lss::HERO_FARSEER)),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_PENDING));
        CheckEq("Companion Farseer level 8 remains independent",
                value.companions[0].hero_loadouts[lss::HERO_FARSEER].level, 8u);

        lss::LastStandSettings added = value;
        lss::LastStandSettingsOrigins addedOrigins = {};
        lss::HostHeroProfile* addedProfile =
            lss::HostProfileForMode(added, LSS_MODE_SOLO, lss::HERO_MEKBOY);
        addedProfile->has_loadout = true;
        addedProfile->level = 3u;
        addedProfile->gear.present = true;
        CheckEq("New host profile requires native validation",
                static_cast<unsigned>(lss::settings_detail::ValidateUpdateWithOrigins(
                    &added, &addedOrigins, &value, &origins, nullptr, &report)),
                static_cast<unsigned>(lss::CONFIG_VALIDATION_REQUIRED));

        lss::LastStandSettings unrelated = value;
        unrelated.game_mode = LSS_MODE_SOLO;
        lss::LastStandSettingsOrigins next = {};
        unsigned char bytes[lss::kSettingsReadMax] = {};
        unsigned size = 0u;
        ASSERT_EQ(lss::settings_detail::ValidateUpdateWithOrigins(
                      &unrelated, &next, &value, &origins, nullptr, &report),
                  lss::CONFIG_OK);
        ASSERT_TRUE(lss::settings_detail::WriteV1WithOrigins(
            unrelated, &next, bytes, sizeof(bytes), &size));

        const char* serialized = reinterpret_cast<const char*>(bytes);
        CheckTrue("Serialized INI includes [host] solo.profile.farseer.level=7",
                  std::strstr(serialized, "[host]\nsolo.profile.farseer.level=7\n") != nullptr);
        CheckTrue("Serialized INI includes solo.profile.farseer.gear_cells=3,5",
                  std::strstr(serialized, "solo.profile.farseer.gear_cells=3,5\n") != nullptr);
        CheckTrue("Serialized INI quarantines ai.profile.tacmarine.loadout=invalid",
                  std::strstr(serialized, "ai.profile.tacmarine.loadout=invalid\n") != nullptr);

        lss::LastStandSettings reloaded = {};
        lss::LastStandSettingsOrigins restored = {};
        ASSERT_EQ(lss::settings_detail::ReadV1WithOrigins(
                      bytes, size, nullptr, &reloaded, &restored, &report),
                  lss::CONFIG_OK);

        const lss::NativeSettingsValidation selective = {nullptr, GearRejectLevelTwenty, nullptr};
        CheckTrue("RefreshPendingWithOrigins applies selective level-20 rejection",
                  lss::settings_detail::RefreshPendingWithOrigins(&reloaded, &restored, &selective, &report));
        CheckEq("SOLO Farseer (level 7) becomes CONFIG_ORIGIN_VALID",
                static_cast<unsigned>(*lss::HostProfileOriginForMode(
                    restored, LSS_MODE_SOLO, lss::HERO_FARSEER)),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_VALID));
        CheckEq("AI Farseer (level 20) transitions to CONFIG_ORIGIN_INVALID",
                static_cast<unsigned>(*lss::HostProfileOriginForMode(
                    restored, LSS_MODE_AI, lss::HERO_FARSEER)),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckFalse("Rejected AI Farseer loadout is cleared",
                   lss::HostProfileForMode(reloaded, LSS_MODE_AI, lss::HERO_FARSEER)->has_loadout);
        CheckTrue("Unaffected SOLO Captain loadout remains intact",
                  lss::HostProfileForMode(reloaded, LSS_MODE_SOLO, lss::HERO_CAPTAIN)->has_loadout);

        size = 0u;
        lss::LastStandSettings finalValue = {};
        lss::LastStandSettingsOrigins finalOrigins = {};
        ASSERT_TRUE(lss::settings_detail::WriteV1WithOrigins(
            reloaded, &restored, bytes, sizeof(bytes), &size));
        ASSERT_EQ(lss::settings_detail::ReadV1WithOrigins(
                      bytes, size, &selective, &finalValue, &finalOrigins, &report),
                  lss::CONFIG_OK);
        CheckEq("Rejected AI Farseer remains quarantined after reload",
                static_cast<unsigned>(*lss::HostProfileOriginForMode(
                    finalOrigins, LSS_MODE_AI, lss::HERO_FARSEER)),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_INVALID));
        CheckEq("Validated SOLO Farseer remains valid after reload",
                static_cast<unsigned>(*lss::HostProfileOriginForMode(
                    finalOrigins, LSS_MODE_SOLO, lss::HERO_FARSEER)),
                static_cast<unsigned>(lss::CONFIG_ORIGIN_VALID));
    });
}

TEST(ConfigContractTest, RandomLevelPreferenceIsolation) {
    allure::test()
        .name("AI_RANDOM level preference stays isolated from CUSTOM loadout levels and falls back on invalid values")
        .description(
            "A companion slot remembers a separate level preference for `AI_RANDOM` versus `AI_CUSTOM` so switching modes does not overwrite custom wargear unlocks.\n\n"
            "This test verifies that:\n\n"
            "1. legacy INIs without `random.level` fall back to `ai1.level`;\n"
            "2. setting `ai1.random.level=6` reports level 6 for `AI_RANDOM` while leaving `AI_CUSTOM` level 14 and its 2 equipped items intact;\n"
            "3. an out-of-range `ai2.random.level=21` is ignored and falls back to `ai2.level=8`.\n\n"
            "**Technical terms:**\n\n"
            "1. `CompanionLobbyLevel` — helper resolving effective lobby level for `AI_RANDOM` vs `AI_CUSTOM`.\n"
            "2. `ai1.random.level` — per-slot RANDOM-only level key introduced without breaking legacy `ai1.level`.")
        .epic("Storage, Launcher & Localization")
        .feature("Configuration INI Codec & In-Memory Contract")
        .story("AI_RANDOM level preference isolation")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("normal")
        .tag("cpp");

    allure::step("Verify legacy fallback and independent RANDOM vs CUSTOM levels", [&]() {
        constexpr char oldSettings[] = "[lss]\nversion=1\n[ai]\nai1.kind=AI_RANDOM\nai1.level=11\n";
        constexpr char profiles[] =
            "[lss]\nversion=1\n[ai]\nai1.kind=AI_RANDOM\nai1.level=14\n"
            "ai1.random.level=6\nai1.hero=0\nai1.custom.hero=farseer\nai1.custom.wargear=0,1\n"
            "ai1.profile.farseer.level=14\nai1.profile.farseer.wargear=0,1\n"
            "ai2.kind=AI_RANDOM\nai2.level=8\nai2.random.level=21\n";

        lss::LastStandSettings value = {};
        lss::SettingsReport report = {};
        CheckEq("Legacy settings load with CONFIG_OK",
                static_cast<unsigned>(lss::settings_detail::ReadV1(
                    Bytes(oldSettings), Length(oldSettings), nullptr, &value, &report)),
                static_cast<unsigned>(lss::CONFIG_OK));
        CheckEq("Legacy AI_RANDOM inherits ai1.level=11",
                lss::CompanionLobbyLevel(value.companions[0], LSS_SLOT_AI_RANDOM), 11u);

        CheckEq("Independent RANDOM and CUSTOM profile settings load with CONFIG_OK",
                static_cast<unsigned>(lss::settings_detail::ReadV1(
                    Bytes(profiles), Length(profiles), nullptr, &value, &report)),
                static_cast<unsigned>(lss::CONFIG_OK));
        const auto& farseer = value.companions[0];
        CheckEq("AI_RANDOM resolves to ai1.random.level=6",
                lss::CompanionLobbyLevel(farseer, LSS_SLOT_AI_RANDOM), 6u);
        CheckEq("AI_CUSTOM retains ai1.level=14",
                lss::CompanionLobbyLevel(farseer, LSS_SLOT_AI_CUSTOM), 14u);
        CheckEq("Farseer profile level remains 14", farseer.hero_loadouts[0].level, 14u);
        CheckEq("Selected custom wargear retains 2 items", farseer.selected_gear.count, 2u);
        CheckEq("Invalid ai2.random.level=21 falls back to ai2.level=8",
                lss::CompanionLobbyLevel(value.companions[1], LSS_SLOT_AI_RANDOM), 8u);
    });
}

TEST(ConfigContractTest, NamedAuthoredPaintSchemeRoundTrip) {
    allure::test()
        .name("Authored paint scheme preserves UTF-8 name, literal percent, and trailing space across INI")
        .description(
            "Players can assign either legacy numeric army painter indices or named authored paint schemes containing non-ASCII UTF-8 characters, `%` symbols, and trailing spaces.\n\n"
            "This test verifies that:\n\n"
            "1. legacy numeric paint triples load as `HeroPaintKind::Legacy`;\n"
            "2. switching to an authored scheme with multi-byte UTF-8 characters, `100%`, and a trailing space survives `WriteV1` and `ReadV1` losslessly.\n\n"
            "**Technical terms:**\n\n"
            "1. `HeroPaintKind::Legacy` — numeric `(race, ordinal, def)` army painter reference.\n"
            "2. `HeroPaintKind::Authored` — named paint scheme persisted as a UTF-8 INI string.\n"
            "3. `SameHeroPaintScheme` — equality helper comparing paint kind and exact string bytes.")
        .epic("Storage, Launcher & Localization")
        .feature("Configuration INI Codec & In-Memory Contract")
        .story("Authored paint scheme UTF-8 round-trip")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-storage")
        .severity("normal")
        .tag("cpp");

    allure::step("Load legacy numeric paint and round-trip authored UTF-8 scheme", [&]() {
        const char oldIni[] =
            "[lss]\nversion=1\n[ai]\nai1.profile.farseer.paint_race=4\n"
            "ai1.profile.farseer.paint_ordinal=0\nai1.profile.farseer.paint_def=0\n";
        lss::LastStandSettings settings = {};
        lss::SettingsReport report = {};
        const lss::NativeSettingsValidation validation = {nullptr, GearOk, PaintOk};
        ASSERT_EQ(lss::settings_detail::ReadV1(
                      Bytes(oldIni), Length(oldIni), &validation, &settings, &report),
                  lss::CONFIG_OK);

        auto& paint = settings.companions[0].hero_loadouts[lss::HERO_FARSEER].paint;
        CheckTrue("Legacy paint is present", paint.present);
        CheckEq("Legacy paint has HeroPaintKind::Legacy",
                static_cast<unsigned>(paint.scheme.kind),
                static_cast<unsigned>(lss::HeroPaintKind::Legacy));

        paint.scheme = {lss::HeroPaintKind::Authored, u8"Crimson Guard \u00C9lite \u65E5 100% "};
        unsigned char bytes[8192] = {};
        unsigned size = 0u;
        lss::LastStandSettings reloaded = {};
        const bool writeOk = lss::settings_detail::WriteV1(settings, bytes, sizeof(bytes), &size);
        const lss::SettingsStatus reloadStatus =
            lss::settings_detail::ReadV1(bytes, size, &validation, &reloaded, &report);
        const bool schemeMatch = lss::SameHeroPaintScheme(
            paint.scheme, reloaded.companions[0].hero_loadouts[lss::HERO_FARSEER].paint.scheme);

        std::ostringstream json;
        json << "{\n"
             << "  \"serialized_bytes\": " << size << ",\n"
             << "  \"authored_key_bytes\": " << std::strlen(paint.scheme.key) << ",\n"
             << "  \"scheme_exact_match\": " << (schemeMatch ? "true" : "false") << "\n"
             << "}";
        AttachJson("Authored paint scheme round-trip", json.str());

        CheckTrue("WriteV1 succeeds for authored paint scheme", writeOk);
        CheckEq("ReadV1 reloads authored paint scheme with CONFIG_OK",
                static_cast<unsigned>(reloadStatus), static_cast<unsigned>(lss::CONFIG_OK));
        CheckTrue("Authored paint keeps UTF-8 characters, literal percent, and trailing space",
                  schemeMatch);
    });
}

} // namespace
