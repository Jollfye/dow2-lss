#include "tests/support/allure_test_helpers.h"
#include "../../src/variants/lssfs/match/host/final_stand_native_map_stage.h"

#include <zlib.h>

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

using lss::final_stand::ClearStagedNativeFinalStandMapForGameRoot;
using lss::final_stand::ExtractNativeFinalStandPakToDir;
using lss::final_stand::NativeMapPakIndexFromDropdown;
using lss::final_stand::NativeMapPakIndexFromScenarioKey;
using lss::final_stand::NativeMapStageResult;
using lss::final_stand::NativeMapStageStatus;
using lss::final_stand::ParseFinalStandConfigSourceDir;
using lss::final_stand::ParsePartyAttributesScenarioKey;
using lss::final_stand::RemoveStagedNativeFinalStandDataTree;
using lss::final_stand::ResolveFinalStandPakPath;
using lss::final_stand::ValidateAndNormalizePakEntryPath;
using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckTrue;
using lss::test::JsonEscape;

struct SyntheticZipMember {
    std::string name;
    std::string payload;
    bool deflate = true;
    bool corruptCrc = false;
    bool truncateDeflate = false;
};

void AppendLe16(std::string& out, uint16_t v) {
    out.push_back(static_cast<char>(v & 0xFFu));
    out.push_back(static_cast<char>((v >> 8u) & 0xFFu));
}

void AppendLe32(std::string& out, uint32_t v) {
    out.push_back(static_cast<char>(v & 0xFFu));
    out.push_back(static_cast<char>((v >> 8u) & 0xFFu));
    out.push_back(static_cast<char>((v >> 16u) & 0xFFu));
    out.push_back(static_cast<char>((v >> 24u) & 0xFFu));
}

bool RawDeflate(const std::string& input, std::string* output) {
    if (!output) return false;
    output->clear();
    z_stream zs = {};
    if (deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
        return false;
    }
    zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(input.data()));
    zs.avail_in = static_cast<uInt>(input.size());
    unsigned char chunk[4096];
    int ret = Z_OK;
    while (ret == Z_OK) {
        zs.next_out = chunk;
        zs.avail_out = sizeof(chunk);
        ret = deflate(&zs, Z_FINISH);
        const size_t produced = sizeof(chunk) - zs.avail_out;
        if (produced > 0u) output->append(reinterpret_cast<const char*>(chunk), produced);
    }
    deflateEnd(&zs);
    return ret == Z_STREAM_END;
}

bool WriteSyntheticPakZip(const fs::path& zipPath, const std::vector<SyntheticZipMember>& members) {
    std::string archive;
    std::string centralDir;
    uint16_t count = 0u;

    for (const auto& m : members) {
        const bool isDir = !m.name.empty() && (m.name.back() == '/' || m.name.back() == '\\');
        const uint32_t rawCrc = static_cast<uint32_t>(
            crc32(0L, reinterpret_cast<const Bytef*>(m.payload.data()), static_cast<uInt>(m.payload.size())));
        const uint32_t storedCrc = m.corruptCrc ? (rawCrc ^ 0xA5A5A5A5u) : rawCrc;

        uint16_t method = 0u;
        std::string body = m.payload;
        if (!isDir && m.deflate) {
            method = 8u;
            if (!RawDeflate(m.payload, &body)) return false;
            if (m.truncateDeflate && body.size() > 2u) {
                body.resize(body.size() - 2u);
            }
        }

        const uint32_t localOffset = static_cast<uint32_t>(archive.size());
        // Local file header
        AppendLe32(archive, 0x04034B50u);
        AppendLe16(archive, 20u);
        AppendLe16(archive, 0u);
        AppendLe16(archive, method);
        AppendLe16(archive, 0u);
        AppendLe16(archive, 0u);
        AppendLe32(archive, storedCrc);
        AppendLe32(archive, static_cast<uint32_t>(body.size()));
        AppendLe32(archive, static_cast<uint32_t>(m.payload.size()));
        AppendLe16(archive, static_cast<uint16_t>(m.name.size()));
        AppendLe16(archive, 0u);
        archive.append(m.name);
        archive.append(body);

        // Central directory header
        AppendLe32(centralDir, 0x02014B50u);
        AppendLe16(centralDir, 20u);
        AppendLe16(centralDir, 20u);
        AppendLe16(centralDir, 0u);
        AppendLe16(centralDir, method);
        AppendLe16(centralDir, 0u);
        AppendLe16(centralDir, 0u);
        AppendLe32(centralDir, storedCrc);
        AppendLe32(centralDir, static_cast<uint32_t>(body.size()));
        AppendLe32(centralDir, static_cast<uint32_t>(m.payload.size()));
        AppendLe16(centralDir, static_cast<uint16_t>(m.name.size()));
        AppendLe16(centralDir, 0u);
        AppendLe16(centralDir, 0u);
        AppendLe16(centralDir, 0u);
        AppendLe16(centralDir, 0u);
        AppendLe32(centralDir, 0u);
        AppendLe32(centralDir, localOffset);
        centralDir.append(m.name);
        ++count;
    }

    const uint32_t cdOffset = static_cast<uint32_t>(archive.size());
    archive.append(centralDir);

    // End of central directory record
    AppendLe32(archive, 0x06054B50u);
    AppendLe16(archive, 0u);
    AppendLe16(archive, 0u);
    AppendLe16(archive, count);
    AppendLe16(archive, count);
    AppendLe32(archive, static_cast<uint32_t>(centralDir.size()));
    AppendLe32(archive, cdOffset);
    AppendLe16(archive, 0u);

    std::error_code ec;
    fs::create_directories(zipPath.parent_path(), ec);
    if (ec) return false;
    std::ofstream out(zipPath, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) return false;
    out.write(archive.data(), static_cast<std::streamsize>(archive.size()));
    out.close();
    return out.good();
}

bool WriteTextFile(const fs::path& path, const std::string& content) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec) return false;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) return false;
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.close();
    return out.good();
}

bool ReadFileBytes(const fs::path& path, std::string* out) {
    if (!out) return false;
    std::ifstream in(path, std::ios::binary);
    if (!in.good()) return false;
    *out = std::string(std::istreambuf_iterator<char>(in), {});
    return true;
}

struct ScopedTempDir {
    fs::path root;
    ScopedTempDir() {
        static unsigned counter = 0u;
        ++counter;
        std::error_code ec;
        const fs::path base = fs::current_path(ec);
        if (ec) return;
        const std::wstring dirName = L"lssfs_map_stage_test_" + std::to_wstring(GetCurrentProcessId()) +
                                     L"_" + std::to_wstring(GetTickCount64()) +
                                     L"_" + std::to_wstring(counter);
        fs::path candidate = (base / dirName).lexically_normal();
        candidate.make_preferred();
        if (fs::create_directory(candidate, ec) && !ec) {
            root = candidate;
        }
    }
    ~ScopedTempDir() {
        if (!root.empty()) {
            std::error_code ec;
            fs::remove_all(root, ec);
        }
    }
};

class FinalStandNativeMapStageFixture : public ::testing::Test {
protected:
    void SetUp() override {
        temp_ = std::make_unique<ScopedTempDir>();
        root_ = temp_->root;
    }

    void TearDown() override {
        root_.clear();
        temp_.reset();
    }

    std::unique_ptr<ScopedTempDir> temp_;
    fs::path root_;
};

TEST_F(FinalStandNativeMapStageFixture, MapsAllSixteenFinalStandDropdownAndScenarioIndicesAccurately) {
    allure::test()
        .name("Native Final Stand map index mapper covers all 16 paks (01..16) and rejects sentinel indices")
        .description(
            "Final Stand 0.81 maps dropdown items 2..17 (survive03..survive18) onto 01.pak..16.pak while "
            "treating index 0 (survive01 select placeholder), index 1 (survive02 launch target), and 18+ as non-pak items.\n\n"
            "This test verifies exact bijective mapping across all 16 maps (including the 4 unlockable maps 06..09 and 7 Quickplay maps 10..16).")
        .epic("Final Stand Compatibility")
        .feature("Native Final Stand Map Staging")
        .story("Map index and party-attribute decoding")
        .label("layer", "unit")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("blocker")
        .tag("cpp");

    allure::step("Verify dropdown index 2..17 maps to pak 1..16 and 0, 1, 18..20 return false", [&]() {
        unsigned pak = 99u;
        CheckFalse("Dropdown 0 (select) has no pak", NativeMapPakIndexFromDropdown(0u, &pak));
        CheckFalse("Dropdown 1 (survive02 launch target) has no pak", NativeMapPakIndexFromDropdown(1u, &pak));
        for (unsigned dropdown = 2u; dropdown <= 17u; ++dropdown) {
            CheckTrue("Dropdown maps to pak", NativeMapPakIndexFromDropdown(dropdown, &pak));
            CheckEq("Pak index equals dropdown - 1", pak, dropdown - 1u);
        }
        CheckFalse("Dropdown 18 (survive19) has no pak", NativeMapPakIndexFromDropdown(18u, &pak));
        CheckFalse("Dropdown 19 (survive20 locked) has no pak", NativeMapPakIndexFromDropdown(19u, &pak));
    });

    allure::step("Verify scenario key survive03..survive18 maps to pak 1..16 across path formats", [&]() {
        unsigned pak = 99u;
        CheckFalse("survive01 has no pak", NativeMapPakIndexFromScenarioKey("survive01", &pak));
        CheckFalse("survive02 has no pak", NativeMapPakIndexFromScenarioKey("maps\\laststand\\survive02", &pak));
        for (unsigned s = 3u; s <= 18u; ++s) {
            char keyBuf[64];
            snprintf(keyBuf, sizeof(keyBuf), "maps\\laststand\\survive%02u", s);
            CheckTrue("Full backslash path maps", NativeMapPakIndexFromScenarioKey(keyBuf, &pak));
            CheckEq("Full path pak index equals surviveN - 2", pak, s - 2u);

            snprintf(keyBuf, sizeof(keyBuf), "MAPS/LASTSTAND/SURVIVE%02u", s);
            CheckTrue("Uppercase forward-slash path maps", NativeMapPakIndexFromScenarioKey(keyBuf, &pak));
            CheckEq("Uppercase path pak index equals surviveN - 2", pak, s - 2u);

            snprintf(keyBuf, sizeof(keyBuf), "survive%02u", s);
            CheckTrue("Bare scenario key maps", NativeMapPakIndexFromScenarioKey(keyBuf, &pak));
            CheckEq("Bare key pak index equals surviveN - 2", pak, s - 2u);
        }
        CheckFalse("survive19 has no pak", NativeMapPakIndexFromScenarioKey("survive19", &pak));
        CheckFalse("survive20 has no pak", NativeMapPakIndexFromScenarioKey("survive20", &pak));
        CheckFalse("survive_lssfs_anvil rejected", NativeMapPakIndexFromScenarioKey("survive_lssfs_anvil", &pak));
    });

    allure::step("Verify Relic PartyRecord+0x1c4 match-attributes parser decodes decimal SCNA (1396919873)", [&]() {
        char key[128] = {};
        CheckTrue("Parses DOW2.exe 0x4479bc decimal SCNA format",
                  ParsePartyAttributesScenarioKey(
                      "0 -1 2 1296127065 2 1396919873 maps\\laststand\\survive04 0 ", key, sizeof(key)));
        CheckEq("Decoded scenario key matches survive04 path",
                std::string(key), std::string("maps\\laststand\\survive04"));

        unsigned pak = 0u;
        CheckTrue("Decoded party key maps to Anvil (02.pak)", NativeMapPakIndexFromScenarioKey(key, &pak));
        CheckEq("Anvil pak index is 2", pak, 2u);

        CheckTrue("Parses bare Quickplay key after decimal SCNA",
                  ParsePartyAttributesScenarioKey(
                      "0 -1 2 1296127065 2 1396919873 survive12 0", key, sizeof(key)));
        CheckEq("Decoded Quickplay key matches survive12", std::string(key), std::string("survive12"));

        CheckFalse("Rejects attributes without SCNA tag",
                   ParsePartyAttributesScenarioKey("0 -1 2 1296127065 2 0", key, sizeof(key)));
        CheckFalse("Rejects empty attributes",
                   ParsePartyAttributesScenarioKey("", key, sizeof(key)));
    });
}

TEST_F(FinalStandNativeMapStageFixture, ResolvesPakPathFromConfigSourceDirAndFallbacks) {
    allure::test()
        .name("Final Stand pak resolver honors SOURCE_DIR in config.txt and falls back cleanly")
        .description(
            "Verifies ParseFinalStandConfigSourceDir (including UTF-8 BOM, quotes, and forward slashes) and "
            "ResolveFinalStandPakPath search priority: SOURCE_DIR -> default paks dir -> <gameRoot>\\finalstand\\paks.")
        .epic("Final Stand Compatibility")
        .feature("Native Final Stand Map Staging")
        .story("Pak cache discovery")
        .label("layer", "unit")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("critical")
        .tag("cpp");

    ASSERT_FALSE(root_.empty());

    const fs::path configDir = root_ / L"cfg";
    const fs::path sourceDir = root_ / L"custom_source";
    const fs::path defaultDir = root_ / L"default_paks";
    const fs::path gameRoot = root_ / L"game";
    const fs::path gamePaksDir = gameRoot / L"finalstand" / L"paks";
    const fs::path configPath = configDir / L"config.txt";

    ASSERT_TRUE(WriteTextFile(sourceDir / L"02.pak", "source-anvil"));
    ASSERT_TRUE(WriteTextFile(defaultDir / L"03.pak", "default-calderis"));
    ASSERT_TRUE(WriteTextFile(gamePaksDir / L"04.pak", "game-guard"));

    // Write UTF-8 BOM + quoted SOURCE_DIR with forward slashes.
    std::string sourceDirUtf8 = sourceDir.u8string();
    for (char& ch : sourceDirUtf8) {
        if (ch == '\\') ch = '/';
    }
    const std::string cfgText = std::string("\xEF\xBB\xBF# Final Stand config\r\nGAME_DIR=C:/Games\r\nSOURCE_DIR=\"") +
                                sourceDirUtf8 + "\"\r\n";
    ASSERT_TRUE(WriteTextFile(configPath, cfgText));

    wchar_t parsed[MAX_PATH * 2u] = {};
    CheckTrue("Parses SOURCE_DIR with UTF-8 BOM and quotes",
              ParseFinalStandConfigSourceDir(cfgText.c_str(), parsed, static_cast<unsigned>(ARRAYSIZE(parsed))));
    CheckEq("Normalized SOURCE_DIR uses backslashes", std::wstring(parsed), sourceDir.wstring());

    wchar_t resolved[MAX_PATH * 2u] = {};
    CheckTrue("Resolves 02.pak from SOURCE_DIR first",
              ResolveFinalStandPakPath(2u, gameRoot.c_str(), resolved, static_cast<unsigned>(ARRAYSIZE(resolved)),
                                       configPath.c_str(), defaultDir.c_str()));
    CheckEq("02.pak resolved to SOURCE_DIR", std::wstring(resolved), (sourceDir / L"02.pak").wstring());

    CheckTrue("Falls back to default paks dir for 03.pak",
              ResolveFinalStandPakPath(3u, gameRoot.c_str(), resolved, static_cast<unsigned>(ARRAYSIZE(resolved)),
                                       configPath.c_str(), defaultDir.c_str()));
    CheckEq("03.pak resolved to default dir", std::wstring(resolved), (defaultDir / L"03.pak").wstring());

    CheckTrue("Falls back to <gameRoot>\\finalstand\\paks for 04.pak",
              ResolveFinalStandPakPath(4u, gameRoot.c_str(), resolved, static_cast<unsigned>(ARRAYSIZE(resolved)),
                                       configPath.c_str(), defaultDir.c_str()));
    CheckEq("04.pak resolved to game finalstand\\paks", std::wstring(resolved), (gamePaksDir / L"04.pak").wstring());

    CheckFalse("Returns false when pak is absent everywhere",
               ResolveFinalStandPakPath(9u, gameRoot.c_str(), resolved, static_cast<unsigned>(ARRAYSIZE(resolved)),
                                        configPath.c_str(), defaultDir.c_str()));
}

TEST_F(FinalStandNativeMapStageFixture, EnforcesStrictPakEntryPathAllowlistAndBlocksDataCrcPaths) {
    allure::test()
        .name("Pak entry path allowlist permits only map/atmosphere/loading paths and blocks dataCRC/traversal paths")
        .description(
            "Verifies ValidateAndNormalizePakEntryPath allows only Data/maps/laststand/*, Data/maps/atmospheres/*, "
            "and Data/ui/textures/generic/fe/loading/*, while rejecting traversal, absolute paths, and Data/simulation/scar/survive/*.")
        .epic("Final Stand Compatibility")
        .feature("Native Final Stand Map Staging")
        .story("Strict extraction path safety")
        .label("layer", "unit")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("blocker")
        .tag("cpp");

    wchar_t rel[256] = {};
    CheckTrue("Allows survive02.scenario",
              ValidateAndNormalizePakEntryPath("Data/maps/laststand/survive02.scenario", rel, 256u));
    CheckEq("Normalized survive02.scenario", std::wstring(rel), std::wstring(L"maps\\laststand\\survive02.scenario"));

    CheckTrue("Allows NIS under maps/laststand/nis/",
              ValidateAndNormalizePakEntryPath("Data/maps/laststand/nis/final_wave_intro.nis", rel, 256u));
    CheckEq("Normalized NIS path", std::wstring(rel), std::wstring(L"maps\\laststand\\nis\\final_wave_intro.nis"));

    CheckTrue("Allows blood_rain atmosphere preset",
              ValidateAndNormalizePakEntryPath("Data/maps/atmospheres/survive_01b_blood_rain.atmospherepreset", rel, 256u));
    CheckTrue("Allows loading survive02.dds",
              ValidateAndNormalizePakEntryPath("Data/ui/textures/generic/fe/loading/survive02.dds", rel, 256u));

    static const char* const kRejected[] = {
        "Data/simulation/scar/survive/survive.scar",
        "Data/attrib/sbps/necron.rbf",
        "Data/ui/movies/last_stand_matchmaking.gfx",
        "Data/maps/laststand/../../evil.dll",
        "../maps/laststand/survive02.scar",
        "/Data/maps/laststand/survive02.scar",
        "C:\\Data\\maps\\laststand\\survive02.scar",
        "maps/laststand/survive02.scar",
        "Data/maps/laststand/survive02.scar ",
        "Data/maps/laststand/bad*name.scar",
        "Data/maps/laststand/CON.scar",
        "Data/maps/laststand/nul",
        "Data/maps/laststand/COM1.scenario",
        "Data/maps/laststand/lpt9.dds",
        "Data/maps/laststand/aux/survive02.scar",
    };
    for (const char* bad : kRejected) {
        CheckFalse(std::string("Rejects unsafe/disallowed entry: ") + bad,
                   ValidateAndNormalizePakEntryPath(bad, rel, 256u));
    }
}

TEST_F(FinalStandNativeMapStageFixture, ExtractsRawBytesAndClearsStaleFilesOnMapSwitchAndCleanup) {
    allure::test()
        .name("Staging extracts verbatim raw .pak bytes, wipes prior map leftovers on switch, and cleans up safely")
        .description(
            "Verifies that:\n"
            "1. Deflate and Store entries extract byte-for-byte with CRC32 validation;\n"
            "2. switching from Map A (with blood_rain, final_wave_intro.nis, survive02_mm.dds) to Map B "
            "(with only intro_wave_ice.nis) deletes all Map A leftovers before writing Map B;\n"
            "3. ClearStagedNativeFinalStandMapForGameRoot empties LSSFS\\Data without touching finalstand\\Data or LSSFS.ini;\n"
            "4. RemoveStagedNativeFinalStandDataTree deletes the entire LSSFS\\Data tree for uninstall.")
        .epic("Final Stand Compatibility")
        .feature("Native Final Stand Map Staging")
        .story("Atomic staging, map switching, and cleanup lifecycle")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("blocker")
        .tag("cpp");

    ASSERT_FALSE(root_.empty());
    const fs::path gameRoot = root_ / L"game";
    const fs::path dataDir = gameRoot / L"LSSFS/Data";
    const fs::path stockFsArt = gameRoot / L"finalstand/Data/art/race_necron/troops/necron_overlord/model.rgm";
    const fs::path userIni = gameRoot / L"LSSFS/LSSFS.ini";
    ASSERT_TRUE(WriteTextFile(stockFsArt, "permanent-fs-art"));
    ASSERT_TRUE(WriteTextFile(userIni, "[lssfs]\r\nversion=5\r\n"));

    const std::string scenarioA(180000u, 'A');
    const std::string scarA = "function OnInit() -- Map A raw scar\r\nend\r\n";
    const std::string bloodRainA = "blood-rain-atmosphere-bytes";
    const std::string nisA = "final-wave-intro-calderis";
    const std::string mmA = "minimap-10pak-only";
    const std::string loadingA = "DDS loading map A";

    const fs::path pakA = root_ / L"paks/03.pak";
    ASSERT_TRUE(WriteSyntheticPakZip(pakA, {
        {"Data/", "", false},
        {"Data/maps/laststand/", "", false},
        {"Data/maps/laststand/survive02.scenario", scenarioA, true},
        {"Data/maps/laststand/survive02.scar", scarA, false},
        {"Data/maps/laststand/survive02_mm.dds", mmA, true},
        {"Data/maps/laststand/nis/final_wave_intro.nis", nisA, true},
        {"Data/maps/atmospheres/survive_01b_blood_rain.atmospherepreset", bloodRainA, true},
        {"Data/ui/textures/generic/fe/loading/survive02.dds", loadingA, true},
    }));

    const std::string scenarioB(70000u, 'B');
    const std::string scarB = "function OnInit() -- Map B raw scar\r\nend\r\n";
    const std::string nisB = "intro-wave-ice-bytes";
    const std::string loadingB = "DDS loading map B";

    const fs::path pakB = root_ / L"paks/06.pak";
    ASSERT_TRUE(WriteSyntheticPakZip(pakB, {
        {"Data/maps/laststand/survive02.scenario", scenarioB, true},
        {"Data/maps/laststand/survive02.scar", scarB, true},
        {"Data/maps/laststand/nis/intro_wave_ice.nis", nisB, true},
        {"Data/ui/textures/generic/fe/loading/survive02.dds", loadingB, false},
    }));

    allure::step("Stage Map A and verify verbatim byte-for-byte extraction", [&]() {
        const NativeMapStageResult res = ExtractNativeFinalStandPakToDir(pakA.c_str(), 3u, dataDir.c_str());
        CheckEq("Map A status is kStaged", static_cast<unsigned>(res.status),
                static_cast<unsigned>(NativeMapStageStatus::kStaged));
        CheckEq("Map A extracted 6 files", res.filesExtracted, 6u);

        std::string actualScenario, actualScar, actualRain;
        ASSERT_TRUE(ReadFileBytes(dataDir / L"maps/laststand/survive02.scenario", &actualScenario));
        ASSERT_TRUE(ReadFileBytes(dataDir / L"maps/laststand/survive02.scar", &actualScar));
        ASSERT_TRUE(ReadFileBytes(dataDir / L"maps/atmospheres/survive_01b_blood_rain.atmospherepreset", &actualRain));
        CheckEq("Map A survive02.scenario matches verbatim", actualScenario, scenarioA);
        CheckEq("Map A survive02.scar matches verbatim", actualScar, scarA);
        CheckEq("Map A blood_rain matches verbatim", actualRain, bloodRainA);
    });

    allure::step("Switch to Map B and verify all stale Map A files were purged before extraction", [&]() {
        const NativeMapStageResult res = ExtractNativeFinalStandPakToDir(pakB.c_str(), 6u, dataDir.c_str());
        CheckEq("Map B status is kStaged", static_cast<unsigned>(res.status),
                static_cast<unsigned>(NativeMapStageStatus::kStaged));
        CheckEq("Map B extracted 4 files", res.filesExtracted, 4u);

        CheckFalse("Stale blood_rain from Map A was removed",
                   fs::exists(dataDir / L"maps/atmospheres/survive_01b_blood_rain.atmospherepreset"));
        CheckFalse("Stale final_wave_intro.nis from Map A was removed",
                   fs::exists(dataDir / L"maps/laststand/nis/final_wave_intro.nis"));
        CheckFalse("Stale survive02_mm.dds from Map A was removed",
                   fs::exists(dataDir / L"maps/laststand/survive02_mm.dds"));

        std::string actualScenarioB, actualScarB, actualNisB;
        ASSERT_TRUE(ReadFileBytes(dataDir / L"maps/laststand/survive02.scenario", &actualScenarioB));
        ASSERT_TRUE(ReadFileBytes(dataDir / L"maps/laststand/survive02.scar", &actualScarB));
        ASSERT_TRUE(ReadFileBytes(dataDir / L"maps/laststand/nis/intro_wave_ice.nis", &actualNisB));
        CheckEq("Map B survive02.scenario matches verbatim", actualScenarioB, scenarioB);
        CheckEq("Map B survive02.scar matches verbatim", actualScarB, scarB);
        CheckEq("Map B intro_wave_ice.nis matches verbatim", actualNisB, nisB);
    });

    allure::step("Verify pre-launch/mode clear and uninstall tree removal preserve finalstand\\Data and LSSFS.ini", [&]() {
        CheckTrue("ClearStagedNativeFinalStandMapForGameRoot succeeds",
                  ClearStagedNativeFinalStandMapForGameRoot(gameRoot.c_str()));
        CheckTrue("LSSFS\\Data directory remains present (empty) after content clear", fs::exists(dataDir));
        CheckFalse("survive02.scenario cleared", fs::exists(dataDir / L"maps/laststand/survive02.scenario"));

        // Re-populate and verify uninstall tree removal deletes LSSFS\Data itself.
        ASSERT_TRUE(WriteTextFile(dataDir / L"maps/laststand/survive02.scenario", "temp"));
        CheckTrue("RemoveStagedNativeFinalStandDataTree succeeds",
                  RemoveStagedNativeFinalStandDataTree(gameRoot.c_str()));
        CheckFalse("LSSFS\\Data directory completely removed for uninstall", fs::exists(dataDir));

        std::string artBytes, iniBytes;
        ASSERT_TRUE(ReadFileBytes(stockFsArt, &artBytes));
        ASSERT_TRUE(ReadFileBytes(userIni, &iniBytes));
        CheckEq("finalstand\\Data permanent art untouched", artBytes, std::string("permanent-fs-art"));
        CheckEq("LSSFS.ini untouched", iniBytes, std::string("[lssfs]\r\nversion=5\r\n"));
    });
}

enum class PakFaultKind {
    kCrcMismatch,
    kUnsafeDataCrcEntry,
    kPathTraversal,
    kMissingMandatoryScar,
    kTruncatedDeflateStream,
    kZeroBytePak,
    kMissingPakFile,
    kDuplicateZipEntry,
};

struct PakFaultCase {
    const char* name;
    PakFaultKind kind;
    NativeMapStageStatus expected;
};

struct PakFaultParamName {
    std::string operator()(const ::testing::TestParamInfo<PakFaultCase>& info) const {
        return info.param.name;
    }
};

class FinalStandNativeMapStageFaultSuite : public ::testing::TestWithParam<PakFaultCase> {};

TEST_P(FinalStandNativeMapStageFaultSuite, FailsClosedAndLeavesZeroPartialOrStaleFiles) {
    const PakFaultCase tc = GetParam();
    allure::test()
        .name(std::string("Fail-closed extraction guard refuses ") + tc.name + " with zero partial state")
        .description(
            "When a .pak fails CRC32 verification, contains a disallowed/traversal path, omits mandatory scenario/scar "
            "files, or has a corrupt deflate stream, extraction must fail closed and leave LSSFS\\Data completely empty.")
        .epic("Final Stand Compatibility")
        .feature("Native Final Stand Map Staging")
        .story("Fail-closed archive validation")
        .label("layer", "unit")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("critical")
        .tag("cpp");

    ScopedTempDir temp;
    ASSERT_FALSE(temp.root.empty());
    const fs::path dataDir = temp.root / L"LSSFS/Data";
    ASSERT_TRUE(WriteTextFile(dataDir / L"maps/laststand/survive02.scenario", "stale-previous-map"));

    const fs::path badPak = temp.root / L"bad.pak";
    if (tc.kind == PakFaultKind::kZeroBytePak) {
        ASSERT_TRUE(WriteTextFile(badPak, ""));
    } else if (tc.kind != PakFaultKind::kMissingPakFile) {
        std::vector<SyntheticZipMember> members;
        switch (tc.kind) {
        case PakFaultKind::kCrcMismatch:
            members = {
                {"Data/maps/laststand/survive02.scenario", "valid-scenario", true, false, false},
                {"Data/maps/laststand/survive02.scar", "corrupt-crc-scar", true, true, false},
            };
            break;
        case PakFaultKind::kUnsafeDataCrcEntry:
            members = {
                {"Data/maps/laststand/survive02.scenario", "valid-scenario", true, false, false},
                {"Data/maps/laststand/survive02.scar", "valid-scar", true, false, false},
                {"Data/simulation/scar/survive/injected.scar", "would-break-datacrc", true, false, false},
            };
            break;
        case PakFaultKind::kPathTraversal:
            members = {
                {"Data/maps/laststand/survive02.scenario", "valid-scenario", true, false, false},
                {"Data/maps/laststand/survive02.scar", "valid-scar", true, false, false},
                {"Data/maps/laststand/../../../escape.dll", "evil", true, false, false},
            };
            break;
        case PakFaultKind::kMissingMandatoryScar:
            members = {
                {"Data/maps/laststand/survive02.scenario", "scenario-without-scar", true, false, false},
            };
            break;
        case PakFaultKind::kTruncatedDeflateStream:
            members = {
                {"Data/maps/laststand/survive02.scenario", std::string(4096u, 'Z'), true, false, true},
                {"Data/maps/laststand/survive02.scar", "valid-scar", true, false, false},
            };
            break;
        case PakFaultKind::kDuplicateZipEntry:
            members = {
                {"Data/maps/laststand/survive02.scenario", "valid-scenario", true, false, false},
                {"Data/maps/laststand/survive02.scar", "first-scar", true, false, false},
                {"Data/maps/laststand/SURVIVE02.SCAR", "duplicate-overwrite-scar", true, false, false},
            };
            break;
        case PakFaultKind::kZeroBytePak:
        case PakFaultKind::kMissingPakFile:
            break;
        }
        ASSERT_TRUE(WriteSyntheticPakZip(badPak, members));
    }

    const NativeMapStageResult res = ExtractNativeFinalStandPakToDir(badPak.c_str(), 5u, dataDir.c_str());

    std::ostringstream json;
    json << "{\"case\":\"" << JsonEscape(tc.name)
         << "\",\"status\":" << static_cast<unsigned>(res.status)
         << ",\"expected\":" << static_cast<unsigned>(tc.expected)
         << ",\"extracted\":" << res.filesExtracted << "}";
    AttachJson("Fail-closed extraction result", json.str());

    CheckEq("Returned expected fail-closed status",
            static_cast<unsigned>(res.status), static_cast<unsigned>(tc.expected));
    CheckEq("Zero files reported extracted", res.filesExtracted, 0u);
    CheckFalse("Stale survive02.scenario was purged on failure",
               fs::exists(dataDir / L"maps/laststand/survive02.scenario"));
    CheckFalse("No partial survive02.scar left on disk",
               fs::exists(dataDir / L"maps/laststand/survive02.scar"));
}

INSTANTIATE_TEST_SUITE_P(
    FaultMatrix,
    FinalStandNativeMapStageFaultSuite,
    ::testing::Values(
        PakFaultCase{"CrcMismatch", PakFaultKind::kCrcMismatch, NativeMapStageStatus::kCrcMismatch},
        PakFaultCase{"UnsafeDataCrcEntry", PakFaultKind::kUnsafeDataCrcEntry, NativeMapStageStatus::kUnsafePakEntry},
        PakFaultCase{"PathTraversal", PakFaultKind::kPathTraversal, NativeMapStageStatus::kUnsafePakEntry},
        PakFaultCase{"MissingMandatoryScar", PakFaultKind::kMissingMandatoryScar, NativeMapStageStatus::kInvalidPakArchive},
        PakFaultCase{"TruncatedDeflateStream", PakFaultKind::kTruncatedDeflateStream, NativeMapStageStatus::kInvalidPakArchive},
        PakFaultCase{"ZeroBytePak", PakFaultKind::kZeroBytePak, NativeMapStageStatus::kInvalidPakArchive},
        PakFaultCase{"MissingPakFile", PakFaultKind::kMissingPakFile, NativeMapStageStatus::kPakNotFound},
        PakFaultCase{"DuplicateZipEntry", PakFaultKind::kDuplicateZipEntry, NativeMapStageStatus::kUnsafePakEntry}),
    PakFaultParamName{});

} // namespace
