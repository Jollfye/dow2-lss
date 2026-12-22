#include "tests/support/allure_test_helpers.h"
#include "final_stand_version.generated.h"
#include "../../src/core/version/product_version.h"
#include "../../src/adapters/dow2/runtime/services/background_focus_guard.h"
#include "../../src/launcher/launch/last_stand_launch.h"
#include "../../src/launcher/window/launcher_version.h"
#include "../../src/utils/windows_display.h"

#include <windows.h>

#include <cstring>
#include <filesystem>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckGt;
using lss::test::CheckTrue;
using lss::test::JsonEscape;

std::string WideToUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                        &out[0], needed, nullptr, nullptr);
    return out;
}

bool WriteAsciiFile(const std::wstring& path, const char* bytes) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const DWORD len = static_cast<DWORD>(std::strlen(bytes));
    DWORD written = 0u;
    const BOOL ok = WriteFile(file, bytes, len, &written, nullptr);
    CloseHandle(file);
    return ok && written == len;
}

class LauncherDescriptorFixture : public ::testing::Test {
public:
    void SetUp() override {
        std::error_code ec;
        const std::filesystem::path base = std::filesystem::current_path(ec);
        if (!ec) {
            tempDir_ = (base / (L"lss_ver_test_" + std::to_wstring(GetCurrentProcessId()) +
                                 L"_" + std::to_wstring(GetTickCount64()))).wstring();
            std::filesystem::create_directories(tempDir_, ec);
            if (ec) tempDir_.clear();
        }
    }

    void TearDown() override {
        if (!tempDir_.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(tempDir_, ec);
        }
    }

    std::wstring tempDir_;
};

TEST(LauncherVersionTest, ProductVersionConstantsAndTokens) {
    allure::test()
        .name("Product version constants and name tokens resolve each variant")
        .description(
            "Each launcher and runtime variant reports a distinct product identifier and display token.\n\n"
            "This test verifies that:\n\n"
            "1. product and protocol constants preserve their expected numeric IDs;\n"
            "2. known product IDs map to `LSS` and `LSSFS`, while unknown IDs fall back to `UNKNOWN`.\n\n"
            "**Technical terms:**\n\n"
            "1. `kProductLss` / `kProductLssFs` — compiled numeric identifiers for standalone LSS and Final Stand LSSFS.\n"
            "2. `kProductProtoV2` / `kProductProtoV3` — party synchronization protocol version constants.\n"
            "3. `ProductNameToken` — helper mapping numeric product IDs to human-readable token strings.")
        .epic("Storage, Launcher & Localization")
        .feature("Launcher Version & Media Option Parsing")
        .story("Product version identifiers and display tokens")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("normal")
        .tag("cpp");

    allure::step("Inspect compiled product constants and name tokens", [&]() {
        const char* lssToken = lss::version::ProductNameToken(lss::version::kProductLss);
        const char* fsToken = lss::version::ProductNameToken(lss::version::kProductLssFs);
        const char* unknownToken = lss::version::ProductNameToken(99u);

        std::ostringstream oss;
        oss << "{\n"
            << "  \"kProductLss\": " << lss::version::kProductLss << ",\n"
            << "  \"kProductLssFs\": " << lss::version::kProductLssFs << ",\n"
            << "  \"kProductThirdVariant\": " << lss::version::kProductThirdVariant << ",\n"
            << "  \"kProductProtoV2\": " << lss::version::kProductProtoV2 << ",\n"
            << "  \"kProductProtoV3\": " << lss::version::kProductProtoV3 << ",\n"
            << "  \"token_lss\": \"" << JsonEscape(lssToken) << "\",\n"
            << "  \"token_lssfs\": \"" << JsonEscape(fsToken) << "\",\n"
            << "  \"token_99\": \"" << JsonEscape(unknownToken) << "\"\n"
            << "}";
        AttachJson("Compiled version constants and tokens", oss.str());

        allure::step("Verify product and protocol constants", [&]() {
            CheckEq("kProductLss equals 1", lss::version::kProductLss, 1u);
            CheckEq("kProductLssFs equals 2", lss::version::kProductLssFs, 2u);
            CheckEq("kProductThirdVariant equals 3", lss::version::kProductThirdVariant, 3u);
            CheckEq("kProductProtoV2 equals 2", lss::version::kProductProtoV2, 2u);
            CheckEq("kProductProtoV3 equals 3", lss::version::kProductProtoV3, 3u);
        });

        allure::step("Verify ProductNameToken mappings", [&]() {
            CheckEq("ProductNameToken(kProductLss) equals LSS", std::string(lssToken), std::string("LSS"));
            CheckEq("ProductNameToken(kProductLssFs) equals LSSFS", std::string(fsToken), std::string("LSSFS"));
            CheckEq("ProductNameToken(99) equals UNKNOWN", std::string(unknownToken), std::string("UNKNOWN"));
        });
    });
}

TEST_F(LauncherDescriptorFixture, ReadsModuleDescriptorsAndFormatsVersionBanner) {
    allure::test()
        .name("Launcher reads module descriptors and formats LSS and LSSFS version banners")
        .description(
            "The launcher displays the installed Dawn of War II and Final Stand versions beneath the window title.\n\n"
            "This test verifies that:\n\n"
            "1. `ModVersion` is read only from `[global]`, ignoring earlier sections, UTF-8 BOMs, quotes, and inline comments;\n"
            "2. missing descriptors fall back cleanly to pinned default version numbers;\n"
            "3. formatted launcher banners include Final Stand's version only for LSSFS and update dynamically when the descriptor changes.\n\n"
            "**Technical terms:**\n\n"
            "1. `ReadDescriptorModVersion` — parses `[global] ModVersion` from a `.module` file.\n"
            "2. `FormatLauncherVersionLine` — builds the Unicode bullet-delimited version summary shown in the launcher header.\n"
            "3. `UTF-8 BOM` — byte order mark `0xEF 0xBB 0xBF` stripped before INI section scanning.")
        .epic("Storage, Launcher & Localization")
        .feature("Launcher Version & Media Option Parsing")
        .story("Module descriptor parsing and launcher banner formatting")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("normal")
        .tag("cpp");

    CheckFalse("Temporary fixture directory created", tempDir_.empty());
    ASSERT_FALSE(tempDir_.empty());

    const std::wstring dow2Mod = tempDir_ + L"\\DOW2.module";
    const std::wstring fsMod = tempDir_ + L"\\finalstand.module";

    allure::step("Write synthetic DOW2.module and finalstand.module descriptors", [&]() {
        const bool wroteDow2 = WriteAsciiFile(
            dow2Mod,
            "\xEF\xBB\xBF[other]\r\nModVersion = 9.99\r\n"
            "[global]\r\nName = DOW2\r\nModVersion = 3.19 ; stock\r\n");
        const bool wroteFs = WriteAsciiFile(
            fsMod,
            "[global]\nName = finalstand\nmodversion = \"" LSS_PINNED_FINAL_STAND_VERSION "\"\n");

        CheckTrue("Write synthetic DOW2.module succeeds", wroteDow2);
        CheckTrue("Write synthetic finalstand.module succeeds", wroteFs);
    });

    allure::step("Parse descriptor versions and format initial banners", [&]() {
        const std::wstring dow2Ver = lss_launcher::ReadDescriptorModVersion(dow2Mod);
        const std::wstring fsVer = lss_launcher::ReadDescriptorModVersion(fsMod);
        const std::wstring missingVer = lss_launcher::ReadDescriptorModVersion(tempDir_ + L"\\missing.module");
        const std::wstring lssLine = lss_launcher::FormatLauncherVersionLine(tempDir_, false, L"LSS", lss::version::kSemVer);
        const std::wstring fsLine = lss_launcher::FormatLauncherVersionLine(tempDir_, true, L"LSSFS", lss::version::kSemVer);

        std::ostringstream oss;
        oss << "{\n"
            << "  \"dow2_version\": \"" << JsonEscape(WideToUtf8(dow2Ver)) << "\",\n"
            << "  \"finalstand_version\": \"" << JsonEscape(WideToUtf8(fsVer)) << "\",\n"
            << "  \"missing_version\": \"" << JsonEscape(WideToUtf8(missingVer)) << "\",\n"
            << "  \"lss_banner\": \"" << JsonEscape(WideToUtf8(lssLine)) << "\",\n"
            << "  \"lssfs_banner\": \"" << JsonEscape(WideToUtf8(fsLine)) << "\"\n"
            << "}";
        AttachJson("Parsed descriptor versions and banners", oss.str());

        allure::step("Verify parsed descriptor values and formatted banners", [&]() {
            CheckEq("DOW2.module resolves [global] ModVersion = 3.19",
                    WideToUtf8(dow2Ver), std::string("3.19"));
            CheckEq("finalstand.module resolves unquoted modversion matching pinned FS version",
                    WideToUtf8(fsVer), std::string(LSS_PINNED_FINAL_STAND_VERSION));
            CheckTrue("Missing descriptor returns empty string", missingVer.empty());
            CheckTrue("LSS banner matches expected format",
                      lssLine == L"DoW II 3.19  \u2022  LSS 1.0.1");
            CheckTrue("LSSFS banner includes Final Stand version",
                      fsLine == L"DoW II 3.19  \u2022  Final Stand " LSS_PINNED_FINAL_STAND_VERSION_W L"  \u2022  LSSFS 1.0.1");
        });
    });

    allure::step("Verify empty-root fallback and dynamic Final Stand descriptor update", [&]() {
        const std::wstring fallbackLss = lss_launcher::FormatLauncherVersionLine(L"", false, L"LSS", "1.0.0");
        const std::wstring fallbackFs = lss_launcher::FormatLauncherVersionLine(L"", true, L"LSSFS", "1.0.0");
        const bool wroteAltFs = WriteAsciiFile(fsMod, "[global]\r\nModVersion = 0.684\r\n");
        const std::wstring altFsLine = lss_launcher::FormatLauncherVersionLine(tempDir_, true, L"LSSFS", "1.0.0");

        std::ostringstream oss;
        oss << "{\n"
            << "  \"fallback_lss\": \"" << JsonEscape(WideToUtf8(fallbackLss)) << "\",\n"
            << "  \"fallback_lssfs\": \"" << JsonEscape(WideToUtf8(fallbackFs)) << "\",\n"
            << "  \"updated_lssfs\": \"" << JsonEscape(WideToUtf8(altFsLine)) << "\"\n"
            << "}";
        AttachJson("Fallback and dynamic update banners", oss.str());

        allure::step("Verify fallback and updated banners", [&]() {
            CheckTrue("Empty root LSS falls back to 3.19",
                      fallbackLss == L"DoW II 3.19  \u2022  LSS 1.0.0");
            CheckTrue("Empty root LSSFS falls back to 3.19 and pinned Final Stand version",
                      fallbackFs == L"DoW II 3.19  \u2022  Final Stand " LSS_PINNED_FINAL_STAND_VERSION_W L"  \u2022  LSSFS 1.0.0");
            CheckTrue("Write 0.684 finalstand.module succeeds", wroteAltFs);
            CheckTrue("LSSFS banner reflects updated 0.684 descriptor version",
                      altFsLine == L"DoW II 3.19  \u2022  Final Stand 0.684  \u2022  LSSFS 1.0.0");
        });
    });
}

struct LaunchMediaOptionCase {
    const char* paramName;
    const char* displaySummary;
    const wchar_t* commandLine;
    bool expectedValid;
    bool expectedSkipMovies;
    bool expectedDisableSound;
    bool expectedWindowed;
    bool expectedBackground;
    unsigned expectedTargetDisplay;
};

inline void PrintTo(const LaunchMediaOptionCase& tc, std::ostream* os) {
    *os << tc.paramName;
}

struct LaunchMediaParamName {
    std::string operator()(const ::testing::TestParamInfo<LaunchMediaOptionCase>& info) const {
        return info.param.paramName;
    }
};

class LaunchMediaOptionsSuite : public ::testing::TestWithParam<LaunchMediaOptionCase> {};

TEST_P(LaunchMediaOptionsSuite, ParsesValidAndRejectsInvalidLaunchFlags) {
    const LaunchMediaOptionCase& tc = GetParam();
    const std::string cmdUtf8 = WideToUtf8(tc.commandLine);

    allure::test()
        .name(std::string("Launcher CLI media parser: ") + tc.displaySummary)
        .description(
            "Command-line switches passed to the launcher control intro movies, sound, windowed mode, "
            "background QA focus keeping, and target display selection. Unrecognized or malformed switches "
            "must be rejected without altering existing options.\n\n"
            "This test verifies that:\n\n"
            "1. valid media and display flags populate `LaunchMediaOptions` accurately;\n"
            "2. retired, single-dash, unknown, or out-of-range `--display` / `--background` tokens return `false` and leave prior options untouched.\n\n"
            "**Technical terms:**\n\n"
            "1. `ParseLaunchMediaOptions` — tokenizes a launcher command line with `CommandLineToArgvW` and validates supported switches.\n"
            "2. `LaunchMediaOptions` — struct holding `skip_movies`, `disable_sound`, `windowed`, `background`, and `target_display`.\n"
            "3. `target_display` — 1-based Windows display index (`1..16`), or `0` when unspecified.")
        .epic("Storage, Launcher & Localization")
        .feature("Launcher Version & Media Option Parsing")
        .story("Launcher CLI media and display option parsing")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("normal")
        .tag("cpp")
        .parameter("Case", tc.displaySummary)
        .parameter("CommandLine", cmdUtf8)
        .parameter("ExpectedValid", tc.expectedValid ? "true" : "false")
        .hiddenParameter("value", tc.paramName);

    lss_launcher::LaunchMediaOptions media{};
    media.skip_movies = true;
    media.disable_sound = true;
    media.windowed = true;
    media.background = true;
    media.target_display = 9u;
    const lss_launcher::LaunchMediaOptions sentinel = media;

    bool parsed = false;
    allure::step("Parse launcher command line", [&]() {
        parsed = lss_launcher::ParseLaunchMediaOptions(tc.commandLine, &media);

        std::ostringstream oss;
        oss << "{\n"
            << "  \"command_line\": \"" << JsonEscape(cmdUtf8) << "\",\n"
            << "  \"parsed\": " << (parsed ? "true" : "false") << ",\n"
            << "  \"skip_movies\": " << (media.skip_movies ? "true" : "false") << ",\n"
            << "  \"disable_sound\": " << (media.disable_sound ? "true" : "false") << ",\n"
            << "  \"windowed\": " << (media.windowed ? "true" : "false") << ",\n"
            << "  \"background\": " << (media.background ? "true" : "false") << ",\n"
            << "  \"target_display\": " << media.target_display << "\n"
            << "}";
        AttachJson("Parsed LaunchMediaOptions output", oss.str());
    });

    allure::step("Verify parser return status and resulting option fields", [&]() {
        CheckEq(std::string("ParseLaunchMediaOptions returns ") + (tc.expectedValid ? "true" : "false"),
                parsed, tc.expectedValid);
        if (tc.expectedValid) {
            CheckEq("skip_movies matches expected", media.skip_movies, tc.expectedSkipMovies);
            CheckEq("disable_sound matches expected", media.disable_sound, tc.expectedDisableSound);
            CheckEq("windowed matches expected", media.windowed, tc.expectedWindowed);
            CheckEq("background matches expected", media.background, tc.expectedBackground);
            CheckEq("target_display matches expected", media.target_display, tc.expectedTargetDisplay);
        } else {
            CheckEq("skip_movies remains untouched on failure", media.skip_movies, sentinel.skip_movies);
            CheckEq("disable_sound remains untouched on failure", media.disable_sound, sentinel.disable_sound);
            CheckEq("windowed remains untouched on failure", media.windowed, sentinel.windowed);
            CheckEq("background remains untouched on failure", media.background, sentinel.background);
            CheckEq("target_display remains untouched on failure", media.target_display, sentinel.target_display);
        }
    });
}

const LaunchMediaOptionCase kLaunchMediaOptionCases[] = {
    // 7 valid cases
    {"Valid_BareExeDefaults", "bare executable keeps standard defaults",
     L"\"C:\\Mod\\LssLauncher.exe\"", true, false, false, false, false, 0u},
    {"Valid_NoMoviesNoSound", "--no-movies and --no-sound",
     L"LssLauncher.exe --no-movies --no-sound", true, true, true, false, false, 0u},
    {"Valid_SilentQaWindowBackground", "--silent-qa, --window, and --background",
     L"LssFsLauncher.exe --silent-qa --window --background", true, true, false, true, true, 0u},
    {"Valid_DisplaySpace2", "--display 2 space-separated",
     L"LssLauncher.exe --display 2", true, false, false, false, false, 2u},
    {"Valid_DisplayEquals2", "--display=2 equals-separated",
     L"LssLauncher.exe --display=2", true, false, false, false, false, 2u},
    {"Valid_BackgroundThenDisplay3", "--background followed by --display 3",
     L"LssFsLauncher.exe --background --display 3", true, false, false, false, true, 3u},
    {"Valid_Display1WindowBackground", "--display 1 with --window and --background",
     L"LssFsLauncher.exe --display 1 --window --background", true, false, false, true, true, 1u},
    // 15 invalid cases
    {"Invalid_UnknownShortFlag", "unknown short flag -bad",
     L"LssLauncher.exe --window -bad", false, false, false, false, false, 0u},
    {"Invalid_SingleDashWindow", "single-dash -window",
     L"LssLauncher.exe -window", false, false, false, false, false, 0u},
    {"Invalid_RetiredKeepActive", "retired --keep-active flag",
     L"LssLauncher.exe --keep-active", false, false, false, false, false, 0u},
    {"Invalid_BackgroundEquals1", "malformed --background=1",
     L"LssLauncher.exe --background=1", false, false, false, false, false, 0u},
    {"Invalid_BackgroundEquals2", "malformed --background=2",
     L"LssLauncher.exe --background=2", false, false, false, false, false, 0u},
    {"Invalid_BareDisplay", "bare --display without value",
     L"LssLauncher.exe --display", false, false, false, false, false, 0u},
    {"Invalid_DisplayZero", "--display 0 below range",
     L"LssLauncher.exe --display 0", false, false, false, false, false, 0u},
    {"Invalid_DisplayLeadingZero", "leading-zero --display 02",
     L"LssLauncher.exe --display 02", false, false, false, false, false, 0u},
    {"Invalid_DisplayNegative", "negative --display -1",
     L"LssLauncher.exe --display -1", false, false, false, false, false, 0u},
    {"Invalid_DisplaySeventeen", "out-of-range --display 17",
     L"LssLauncher.exe --display 17", false, false, false, false, false, 0u},
    {"Invalid_DisplayNonNumeric", "non-numeric --display abc",
     L"LssLauncher.exe --display abc", false, false, false, false, false, 0u},
    {"Invalid_DisplayEqualsEmpty", "empty --display=",
     L"LssLauncher.exe --display=", false, false, false, false, false, 0u},
    {"Invalid_DisplayEqualsZero", "--display=0 below range",
     L"LssLauncher.exe --display=0", false, false, false, false, false, 0u},
    {"Invalid_DisplayEqualsTrailingJunk", "trailing junk --display=2x",
     L"LssLauncher.exe --display=2x", false, false, false, false, false, 0u},
    {"Invalid_SingleDashDisplay", "single-dash -display 2",
     L"LssLauncher.exe -display 2", false, false, false, false, false, 0u},
};

INSTANTIATE_TEST_SUITE_P(
    LauncherMediaOptionCases,
    LaunchMediaOptionsSuite,
    ::testing::ValuesIn(kLaunchMediaOptionCases),
    LaunchMediaParamName{});

TEST(LauncherVersionTest, ParseLaunchMediaOptionsRejectsNullPointers) {
    allure::test()
        .name("Launcher CLI media parser rejects null command-line or output pointers")
        .description(
            "Defensive boundary check ensuring the CLI parser refuses null inputs cleanly without dereferencing invalid pointers.\n\n"
            "**Technical terms:**\n\n"
            "1. `ParseLaunchMediaOptions` — returns `false` when `command_line` or `options` is `nullptr`.")
        .epic("Storage, Launcher & Localization")
        .feature("Launcher Version & Media Option Parsing")
        .story("Launcher CLI media and display option parsing")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("normal")
        .tag("cpp");

    lss_launcher::LaunchMediaOptions media{};
    allure::step("Verify null command-line and null options pointers are refused", [&]() {
        CheckFalse("Null command_line returns false",
                   lss_launcher::ParseLaunchMediaOptions(nullptr, &media));
        CheckFalse("Null options output returns false",
                   lss_launcher::ParseLaunchMediaOptions(L"LssLauncher.exe", nullptr));
    });
}

TEST(LauncherVersionTest, SteamGameCommandFormatsPlayerAndQaLaunchFlags) {
    allure::test()
        .name("Steam launch command builder formats player defaults and QA media flags")
        .description(
            "When launching Dawn of War II through Steam, standard player launches emit only the mod switch, "
            "while QA launches append movie, sound, window, background-focus, and developer flags without forwarding `--display`.\n\n"
            "This test verifies that:\n\n"
            "1. the default LSS launch command omits extra QA switches;\n"
            "2. the LSSFS QA launch command emits `-nomovies -nosound -window -forceactive -lss-background -dev -modname LSSFS` and never leaks `--display`.\n\n"
            "**Technical terms:**\n\n"
            "1. `SteamGameCommand` — formats the `steam.exe -applaunch 56400 ...` command line.\n"
            "2. `ModLaunchProfile` — defines executable name, `-modname`, and `developer_mode` (`-dev`) flag.\n"
            "3. `kLssLaunchProfile` — standard standalone LSS profile with `developer_mode = false`.")
        .epic("Storage, Launcher & Localization")
        .feature("Launcher Version & Media Option Parsing")
        .story("Steam launch command generation")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("critical")
        .tag("cpp");

    constexpr lss_launcher::ModLaunchProfile kFsProfile{L"LssFsLauncher.exe", L"LSSFS", true};
    const std::wstring steam = L"C:\\Steam\\steam.exe";

    allure::step("Build default LSS and full-QA LSSFS Steam commands", [&]() {
        const std::wstring lssDefault =
            lss_launcher::SteamGameCommand(steam, lss_launcher::kLssLaunchProfile, lss_launcher::LaunchMediaOptions{});

        lss_launcher::LaunchMediaOptions qaMedia{};
        qaMedia.skip_movies = true;
        qaMedia.disable_sound = true;
        qaMedia.windowed = true;
        qaMedia.background = true;
        qaMedia.target_display = 2u;
        const std::wstring fsQa = lss_launcher::SteamGameCommand(steam, kFsProfile, qaMedia);

        std::ostringstream oss;
        oss << "{\n"
            << "  \"lss_default\": \"" << JsonEscape(WideToUtf8(lssDefault)) << "\",\n"
            << "  \"lssfs_qa\": \"" << JsonEscape(WideToUtf8(fsQa)) << "\"\n"
            << "}";
        AttachJson("Generated Steam launch commands", oss.str());

        allure::step("Verify generated Steam command lines", [&]() {
            CheckEq("LSS default command omits player-override flags",
                    WideToUtf8(lssDefault),
                    std::string("\"C:\\Steam\\steam.exe\" -applaunch 56400 -modname LSS"));
            CheckEq("LSSFS QA command emits media/focus/dev flags without --display",
                    WideToUtf8(fsQa),
                    std::string("\"C:\\Steam\\steam.exe\" -applaunch 56400 -nomovies -nosound -window "
                                "-forceactive -lss-background -dev -modname LSSFS"));
        });
    });
}

TEST(LauncherVersionTest, DisplayWorkAreaAndFocusGuardBoundaryGuards) {
    allure::test()
        .name("Display work-area lookup and background focus guard reject invalid arguments")
        .description(
            "Monitor work-area lookups and the background focus guard patcher must validate output pointers, "
            "display indices, and DLL paths before touching Win32 or game memory.\n\n"
            "This test verifies that:\n\n"
            "1. display 1 returns a non-empty work area while out-of-range display 16 fails cleanly when fewer than 16 displays exist;\n"
            "2. null `RECT*` output pointers are rejected by both display lookup helpers;\n"
            "3. `ApplyBackgroundFocusGuardWithOps` rejects null DLL paths and zero module bases.\n\n"
            "**Technical terms:**\n\n"
            "1. `FindDisplayWorkArea` — resolves the Windows `rcWork` bounds for a 1-based display number.\n"
            "2. `FindSecondaryMonitorWorkArea` — resolves the work area of the first non-primary monitor.\n"
            "3. `ApplyBackgroundFocusGuardWithOps` — validates and patches `Platform.dll` / `Spooge.dll` via caller callbacks.")
        .epic("Storage, Launcher & Localization")
        .feature("Launcher Version & Media Option Parsing")
        .story("Display enumeration and focus guard boundary checks")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("normal")
        .tag("cpp");

    RECT r1{};
    RECT r16{};
    allure::step("Query primary display and invalid display boundaries", [&]() {
        const bool ok1 = lss::win32::FindDisplayWorkArea(1u, &r1);
        const bool ok16 = lss::win32::FindDisplayWorkArea(16u, &r16);
        const bool okNullPrimary = lss::win32::FindDisplayWorkArea(1u, nullptr);
        const bool okNullSecondary = lss::win32::FindSecondaryMonitorWorkArea(nullptr);
        const bool okNullFocus = lss::dow2::ApplyBackgroundFocusGuardWithOps(
            nullptr, 0u, nullptr, 0u, lss::dow2::BackgroundFocusGuardPatchOps{});

        std::ostringstream oss;
        oss << "{\n"
            << "  \"display_1_ok\": " << (ok1 ? "true" : "false") << ",\n"
            << "  \"display_1_rect\": [" << r1.left << ", " << r1.top << ", " << r1.right << ", " << r1.bottom << "],\n"
            << "  \"display_16_ok\": " << (ok16 ? "true" : "false") << ",\n"
            << "  \"null_primary_ok\": " << (okNullPrimary ? "true" : "false") << ",\n"
            << "  \"null_secondary_ok\": " << (okNullSecondary ? "true" : "false") << ",\n"
            << "  \"null_focus_guard_ok\": " << (okNullFocus ? "true" : "false") << "\n"
            << "}";
        AttachJson("Display and focus guard boundary results", oss.str());

        allure::step("Verify expected display work-area and null-guard results", [&]() {
            CheckTrue("FindDisplayWorkArea(1) succeeds", ok1);
            CheckGt("Display 1 work area width > 0", r1.right, r1.left);
            CheckGt("Display 1 work area height > 0", r1.bottom, r1.top);
            CheckFalse("FindDisplayWorkArea(16) returns false", ok16);
            CheckFalse("FindDisplayWorkArea(1, nullptr) returns false", okNullPrimary);
            CheckFalse("FindSecondaryMonitorWorkArea(nullptr) returns false", okNullSecondary);
            CheckFalse("ApplyBackgroundFocusGuardWithOps rejects null paths and zero bases", okNullFocus);
        });
    });
}

struct BackgroundFlagCase {
    const char* paramName;
    const char* displaySummary;
    const wchar_t* commandLine;
    bool expectedDetected;
};

inline void PrintTo(const BackgroundFlagCase& tc, std::ostream* os) {
    *os << tc.paramName;
}

struct BackgroundFlagParamName {
    std::string operator()(const ::testing::TestParamInfo<BackgroundFlagCase>& info) const {
        return info.param.paramName;
    }
};

class BackgroundFlagSuite : public ::testing::TestWithParam<BackgroundFlagCase> {};

TEST_P(BackgroundFlagSuite, DetectsStandaloneBackgroundFlagInGameCommandLine) {
    const BackgroundFlagCase& tc = GetParam();
    const std::string cmdUtf8 = WideToUtf8(tc.commandLine);

    allure::test()
        .name(std::string("Background focus flag detection: ") + tc.displaySummary)
        .description(
            "Inside the game process, the background focus guard activates only when `-lss-background` "
            "appears as an explicit standalone argument after the executable path.\n\n"
            "This test verifies that:\n\n"
            "1. `-lss-background` is matched case-insensitively as a standalone token;\n"
            "2. retired flags, substring matches, and `-lss-background` appearing inside the executable path (token 0) are ignored.\n\n"
            "**Technical terms:**\n\n"
            "1. `CommandLineHasBackgroundFlag` — inspects `CommandLineToArgvW` arguments starting at index 1.\n"
            "2. `-lss-background` — opt-in engine launch switch enabling focus/cursor suppression for background QA.")
        .epic("Storage, Launcher & Localization")
        .feature("Launcher Version & Media Option Parsing")
        .story("Game command-line background focus flag detection")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("normal")
        .tag("cpp")
        .parameter("Case", tc.displaySummary)
        .parameter("CommandLine", cmdUtf8)
        .parameter("ExpectedDetected", tc.expectedDetected ? "true" : "false")
        .hiddenParameter("value", tc.paramName);

    bool detected = false;
    allure::step("Evaluate game command line for -lss-background", [&]() {
        detected = lss::dow2::CommandLineHasBackgroundFlag(tc.commandLine);

        std::ostringstream oss;
        oss << "{\n"
            << "  \"command_line\": \"" << JsonEscape(cmdUtf8) << "\",\n"
            << "  \"detected\": " << (detected ? "true" : "false") << ",\n"
            << "  \"expected\": " << (tc.expectedDetected ? "true" : "false") << "\n"
            << "}";
        AttachJson("Background flag evaluation", oss.str());
    });

    allure::step("Verify background flag detection outcome", [&]() {
        CheckEq(std::string("CommandLineHasBackgroundFlag returns ") + (tc.expectedDetected ? "true" : "false"),
                detected, tc.expectedDetected);
    });
}

const BackgroundFlagCase kBackgroundFlagCases[] = {
    {"Detect_StandaloneLowercase", "standalone -lss-background argument",
     L"\"C:\\Program Files (x86)\\DoW2\\DOW2.exe\" -window -lss-background -modname LSSFS", true},
    {"Detect_CaseInsensitiveUppercase", "case-insensitive -LSS-BACKGROUND argument",
     L"DOW2.exe -LSS-BACKGROUND", true},
    {"Ignore_FlagAbsent", "flag absent from command line",
     L"DOW2.exe -window -forceactive -modname LSS", false},
    {"Ignore_RetiredKeepActive", "retired -lss-keep-active argument",
     L"DOW2.exe -lss-keep-active", false},
    {"Ignore_SubstringMatches", "substring tokens -lss-background2 and foo-lss-background",
     L"DOW2.exe -lss-background2 foo-lss-background", false},
    {"Ignore_ExecutableTokenZero", "-lss-background inside executable path token 0",
     L"\"C:\\-lss-background\\DOW2.exe\"", false},
};

INSTANTIATE_TEST_SUITE_P(
    BackgroundFlagCases,
    BackgroundFlagSuite,
    ::testing::ValuesIn(kBackgroundFlagCases),
    BackgroundFlagParamName{});

} // namespace
