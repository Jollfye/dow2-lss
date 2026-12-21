#include "tests/support/allure_test_helpers.h"
#include "../../src/core/network/lobby_invite_link.h"
#include "../../src/launcher/install/uri_protocol_registration.h"
#include "../../src/launcher/launch/final_stand_play.h"
#include "../../src/launcher/launch/game_window_placement.h"
#include "../../src/launcher/launch/last_stand_launch.h"
#include "../../src/launcher/launch/lobby_cold_join.h"
#include "../../src/launcher/window/launcher_text.h"
#include "../../src/launcher/window/launcher_window.h"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cwchar>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckNe;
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

bool RegKeyExists(const std::wstring& subkey) {
    HKEY key = nullptr;
    const LONG rc = RegOpenKeyExW(HKEY_CURRENT_USER, subkey.c_str(), 0u, KEY_QUERY_VALUE, &key);
    if (rc != ERROR_SUCCESS) return false;
    RegCloseKey(key);
    return true;
}

bool ReadRegString(const std::wstring& subkey, const wchar_t* value_name, std::wstring* out) {
    if (!out) return false;
    out->clear();
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subkey.c_str(), 0u, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0u;
    DWORD bytes = 0u;
    LONG rc = RegQueryValueExW(key, value_name, nullptr, &type, nullptr, &bytes);
    if (rc != ERROR_SUCCESS || type != REG_SZ) {
        RegCloseKey(key);
        return false;
    }
    std::wstring buf(bytes / sizeof(wchar_t), L'\0');
    if (bytes > 0u) {
        rc = RegQueryValueExW(key, value_name, nullptr, &type,
                              reinterpret_cast<LPBYTE>(&buf[0]), &bytes);
    }
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS) return false;
    while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
    *out = std::move(buf);
    return true;
}

class UriProtocolRegistryFixture : public ::testing::Test {
public:
    void SetUp() override {
        static unsigned counter = 0u;
        ++counter;
        test_subkey_ = L"Software\\LssUriTest_" + std::to_wstring(GetCurrentProcessId()) +
                       L"_" + std::to_wstring(GetTickCount()) + L"_" + std::to_wstring(counter);
    }

    void TearDown() override {
        if (!test_subkey_.empty()) {
            (void)lss_launcher::DeleteUriProtocolTestRoot(test_subkey_);
        }
    }

    std::wstring test_subkey_;
};

TEST_F(UriProtocolRegistryFixture, RegistersSelfHealsAndEnforcesOwnershipOnUnregister) {
    allure::test()
        .name("Per-user HKCU URI registration installs, self-heals moved paths, and enforces ownership on uninstall")
        .description(
            "Installing or running Last Stand Solo registers `dow2lss://` and `dow2lssfs://` under the current user's registry "
            "without administrator elevation so clicking a lobby invite link launches the matching launcher.\n\n"
            "This test verifies that:\n\n"
            "1. `EnsureUriProtocolRegistered` writes the scheme description, empty `URL Protocol`, `DefaultIcon`, and `--join-uri \"%1\"` command for both `LSS` and `LSSFS`;\n"
            "2. calling `EnsureUriProtocolRegistered` with a moved launcher path self-heals the command and icon values without disturbing the sibling variant;\n"
            "3. `UnregisterUriProtocolIfOwned` refuses to remove a registration owned by a different path, and removes only the matching variant when paths match case-insensitively.\n\n"
            "**Technical terms:**\n\n"
            "1. `HKCU\\Software\\LssUriTest_<pid>` — isolated per-test registry subtree that keeps real `Software\\Classes` untouched.\n"
            "2. `EnsureUriProtocolRegistered` — idempotent registration and self-heal entry point for `dow2lss` and `dow2lssfs`.\n"
            "3. `UnregisterUriProtocolIfOwned` — ownership-checked recursive removal used by uninstall and self-removal workers.")
        .epic("Storage, Launcher & Localization")
        .feature("Public Lobby Invite URI Registration & Launcher Join")
        .story("HKCU custom URI protocol lifecycle")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("critical")
        .tag("cpp");

    const std::wstring lss_initial = L"C:\\Games\\DoW2\\LSS\\LssLauncher.exe";
    const std::wstring lss_moved = L"D:\\SteamLibrary\\steamapps\\common\\DoW2\\LSS\\LssLauncher.exe";
    const std::wstring lss_other = L"E:\\OtherInstall\\LSS\\LssLauncher.exe";
    const std::wstring lssfs_path = L"C:\\Games\\DoW2\\LSSFS\\LssFsLauncher.exe";

    const std::wstring lss_root = test_subkey_ + L"\\dow2lss";
    const std::wstring lss_icon = lss_root + L"\\DefaultIcon";
    const std::wstring lss_cmd = lss_root + L"\\shell\\open\\command";
    const std::wstring fs_root = test_subkey_ + L"\\dow2lssfs";
    const std::wstring fs_cmd = fs_root + L"\\shell\\open\\command";

    allure::step("Register both dow2lss and dow2lssfs under isolated HKCU test root", [&]() {
        const bool reg_lss = lss_launcher::EnsureUriProtocolRegistered(
            lss_network::InviteModTarget::kLss, lss_initial, test_subkey_);
        const bool reg_fs = lss_launcher::EnsureUriProtocolRegistered(
            lss_network::InviteModTarget::kLssFs, lssfs_path, test_subkey_);

        std::wstring desc, url_proto, icon, cmd, fs_cmd_val;
        const bool read_desc = ReadRegString(lss_root, nullptr, &desc);
        const bool read_proto = ReadRegString(lss_root, L"URL Protocol", &url_proto);
        const bool read_icon = ReadRegString(lss_icon, nullptr, &icon);
        const bool read_cmd = ReadRegString(lss_cmd, nullptr, &cmd);
        const bool read_fs_cmd = ReadRegString(fs_cmd, nullptr, &fs_cmd_val);

        std::ostringstream oss;
        oss << "{\n"
            << "  \"subkey\": \"" << JsonEscape(WideToUtf8(test_subkey_)) << "\",\n"
            << "  \"lss_desc\": \"" << JsonEscape(WideToUtf8(desc)) << "\",\n"
            << "  \"lss_url_protocol\": \"" << JsonEscape(WideToUtf8(url_proto)) << "\",\n"
            << "  \"lss_icon\": \"" << JsonEscape(WideToUtf8(icon)) << "\",\n"
            << "  \"lss_command\": \"" << JsonEscape(WideToUtf8(cmd)) << "\",\n"
            << "  \"lssfs_command\": \"" << JsonEscape(WideToUtf8(fs_cmd_val)) << "\"\n"
            << "}";
        AttachJson("Initial HKCU URI protocol registration values", oss.str());

        allure::step("Verify all required HKCU registry values exist and match", [&]() {
            CheckTrue("Registering dow2lss succeeds", reg_lss);
            CheckTrue("Registering dow2lssfs succeeds", reg_fs);
            CheckTrue("dow2lss default description readable", read_desc);
            CheckEq("dow2lss description matches expected",
                    WideToUtf8(desc), std::string("URL:Last Stand Solo Lobby Invite"));
            CheckTrue("dow2lss URL Protocol value readable", read_proto);
            CheckEq("dow2lss URL Protocol value is empty string", WideToUtf8(url_proto), std::string(""));
            CheckTrue("dow2lss DefaultIcon readable", read_icon);
            CheckEq("dow2lss DefaultIcon points to initial LssLauncher.exe,0",
                    WideToUtf8(icon), std::string("\"C:\\Games\\DoW2\\LSS\\LssLauncher.exe\",0"));
            CheckTrue("dow2lss shell open command readable", read_cmd);
            CheckEq("dow2lss command includes --join-uri \"%1\"",
                    WideToUtf8(cmd), std::string("\"C:\\Games\\DoW2\\LSS\\LssLauncher.exe\" --join-uri \"%1\""));
            CheckTrue("dow2lssfs shell open command readable", read_fs_cmd);
            CheckEq("dow2lssfs command points to LssFsLauncher.exe",
                    WideToUtf8(fs_cmd_val), std::string("\"C:\\Games\\DoW2\\LSSFS\\LssFsLauncher.exe\" --join-uri \"%1\""));
        });
    });

    allure::step("Self-heal dow2lss after launcher moves to a new library path", [&]() {
        const bool healed = lss_launcher::EnsureUriProtocolRegistered(
            lss_network::InviteModTarget::kLss, lss_moved, test_subkey_);
        const bool idempotent = lss_launcher::EnsureUriProtocolRegistered(
            lss_network::InviteModTarget::kLss, lss_moved, test_subkey_);

        std::wstring icon, cmd, fs_cmd_val;
        (void)ReadRegString(lss_icon, nullptr, &icon);
        (void)ReadRegString(lss_cmd, nullptr, &cmd);
        (void)ReadRegString(fs_cmd, nullptr, &fs_cmd_val);

        std::ostringstream oss;
        oss << "{\n"
            << "  \"healed\": " << (healed ? "true" : "false") << ",\n"
            << "  \"idempotent\": " << (idempotent ? "true" : "false") << ",\n"
            << "  \"new_lss_icon\": \"" << JsonEscape(WideToUtf8(icon)) << "\",\n"
            << "  \"new_lss_command\": \"" << JsonEscape(WideToUtf8(cmd)) << "\",\n"
            << "  \"lssfs_command\": \"" << JsonEscape(WideToUtf8(fs_cmd_val)) << "\"\n"
            << "}";
        AttachJson("Post self-heal HKCU values", oss.str());

        allure::step("Verify moved LSS path updated while LSSFS stayed intact", [&]() {
            CheckTrue("Self-heal update succeeds", healed);
            CheckTrue("Repeated call remains idempotent", idempotent);
            CheckEq("Updated DefaultIcon points to moved launcher",
                    WideToUtf8(icon),
                    std::string("\"D:\\SteamLibrary\\steamapps\\common\\DoW2\\LSS\\LssLauncher.exe\",0"));
            CheckEq("Updated command points to moved launcher",
                    WideToUtf8(cmd),
                    std::string("\"D:\\SteamLibrary\\steamapps\\common\\DoW2\\LSS\\LssLauncher.exe\" --join-uri \"%1\""));
            CheckEq("Sibling dow2lssfs registration remains untouched",
                    WideToUtf8(fs_cmd_val),
                    std::string("\"C:\\Games\\DoW2\\LSSFS\\LssFsLauncher.exe\" --join-uri \"%1\""));
        });
    });

    allure::step("Enforce path ownership during UnregisterUriProtocolIfOwned", [&]() {
        const bool removed_other = lss_launcher::UnregisterUriProtocolIfOwned(
            lss_network::InviteModTarget::kLss, lss_other, test_subkey_);
        const bool still_present_after_other = RegKeyExists(lss_root);

        // Supply equivalent path with different casing and forward slashes to verify normalized comparison.
        const std::wstring moved_alt_case = L"d:/steamlibrary/steamapps/common/dow2/lss/lsslauncher.exe";
        const bool removed_owned = lss_launcher::UnregisterUriProtocolIfOwned(
            lss_network::InviteModTarget::kLss, moved_alt_case, test_subkey_);
        const bool absent_after_owned = !RegKeyExists(lss_root);
        const bool fs_still_present = RegKeyExists(fs_root);
        const bool second_remove = lss_launcher::UnregisterUriProtocolIfOwned(
            lss_network::InviteModTarget::kLss, moved_alt_case, test_subkey_);

        std::ostringstream oss;
        oss << "{\n"
            << "  \"removed_other\": " << (removed_other ? "true" : "false") << ",\n"
            << "  \"still_present_after_other\": " << (still_present_after_other ? "true" : "false") << ",\n"
            << "  \"removed_owned\": " << (removed_owned ? "true" : "false") << ",\n"
            << "  \"absent_after_owned\": " << (absent_after_owned ? "true" : "false") << ",\n"
            << "  \"fs_still_present\": " << (fs_still_present ? "true" : "false") << ",\n"
            << "  \"second_remove\": " << (second_remove ? "true" : "false") << "\n"
            << "}";
        AttachJson("Ownership-guarded unregister results", oss.str());

        allure::step("Verify non-owning path preserves key and matching normalized path removes only LSS", [&]() {
            CheckFalse("Unregister with different path returns false", removed_other);
            CheckTrue("dow2lss key remains present after non-owner unregister", still_present_after_other);
            CheckTrue("Unregister with case/slash-normalized owning path returns true", removed_owned);
            CheckTrue("dow2lss key is deleted after owning unregister", absent_after_owned);
            CheckTrue("Sibling dow2lssfs key remains intact", fs_still_present);
            CheckFalse("Second unregister on absent key returns false", second_remove);
        });
    });
}

TEST_F(UriProtocolRegistryFixture, RejectsInvalidPathsAndProtectsRealClassesSubkey) {
    allure::test()
        .name("URI protocol helpers reject malformed paths and protect Software\\Classes from test cleanup")
        .description(
            "Defensive boundary validation ensures registry helpers never write malformed command lines or "
            "delete production registry keys.\n\n"
            "This test verifies that:\n\n"
            "1. relative paths, quotes, directory paths, and unspecified mod targets are rejected;\n"
            "2. `DeleteUriProtocolTestRoot` refuses to delete `Software\\Classes` or empty roots.\n\n"
            "**Technical terms:**\n\n"
            "1. `NormalizeUriRegistrationExePath` — enforces absolute paths without quotes or control characters.\n"
            "2. `DeleteUriProtocolTestRoot` — restricted exclusively to `Software\\LssUriTest_*` prefixes.")
        .epic("Storage, Launcher & Localization")
        .feature("Public Lobby Invite URI Registration & Launcher Join")
        .story("HKCU URI registration defensive boundaries")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("normal")
        .tag("cpp");

    allure::step("Check invalid registration arguments and real-root deletion guard", [&]() {
        const bool rel_ok = lss_launcher::EnsureUriProtocolRegistered(
            lss_network::InviteModTarget::kLss, L"LSS\\LssLauncher.exe", test_subkey_);
        const bool quote_ok = lss_launcher::EnsureUriProtocolRegistered(
            lss_network::InviteModTarget::kLss, L"C:\\Bad\"Path\\LssLauncher.exe", test_subkey_);
        const bool dir_ok = lss_launcher::EnsureUriProtocolRegistered(
            lss_network::InviteModTarget::kLss, L"C:\\Games\\DoW2\\", test_subkey_);
        const bool unspec_ok = lss_launcher::EnsureUriProtocolRegistered(
            lss_network::InviteModTarget::kUnspecified, L"C:\\Games\\DoW2\\LSS\\LssLauncher.exe", test_subkey_);
        const bool bad_subkey_ok = lss_launcher::EnsureUriProtocolRegistered(
            lss_network::InviteModTarget::kLss, L"C:\\Games\\DoW2\\LSS\\LssLauncher.exe", L"\\Software\\Bad");
        const bool del_classes = lss_launcher::DeleteUriProtocolTestRoot(L"Software\\Classes");
        const bool del_empty = lss_launcher::DeleteUriProtocolTestRoot(L"");

        allure::step("Verify all invalid inputs and unsafe deletes return false", [&]() {
            CheckFalse("Relative EXE path rejected", rel_ok);
            CheckFalse("Quoted EXE path rejected", quote_ok);
            CheckFalse("Trailing-backslash directory path rejected", dir_ok);
            CheckFalse("Unspecified mod target rejected", unspec_ok);
            CheckFalse("Leading-backslash subkey rejected", bad_subkey_ok);
            CheckFalse("DeleteUriProtocolTestRoot refuses Software\\Classes", del_classes);
            CheckFalse("DeleteUriProtocolTestRoot refuses empty subkey", del_empty);
        });
    });
}

struct LauncherJoinInputCase {
    const char* paramName;
    const char* displaySummary;
    lss_network::InviteModTarget launcherMod;
    bool strictUriMode;
    const wchar_t* input;
    lss_launcher::LauncherInstallReadiness readiness;
    lss_launcher::LauncherJoinPlanKind expectedPlan;
    uint32_t expectedLobbyId;
    bool expectedRetainPending;
};

inline void PrintTo(const LauncherJoinInputCase& tc, std::ostream* os) {
    *os << tc.paramName;
}

struct LauncherJoinInputParamName {
    std::string operator()(const ::testing::TestParamInfo<LauncherJoinInputCase>& info) const {
        return info.param.paramName;
    }
};

class LauncherJoinInputSuite : public ::testing::TestWithParam<LauncherJoinInputCase> {};

TEST_P(LauncherJoinInputSuite, ValidatesJoinInputsAndCrossModGuards) {
    const LauncherJoinInputCase& tc = GetParam();
    const std::string inputUtf8 = WideToUtf8(tc.input);

    allure::test()
        .name(std::string("Launcher Join validation & plan: ") + tc.displaySummary)
        .description(
            "When a player pastes an invite link/code into the Join lobby box or clicks a registered `dow2lss://` / `dow2lssfs://` link, "
            "the launcher validates syntax, blocks opposite-mod links, and either joins immediately or queues the invite until installation finishes.\n\n"
            "This test verifies that:\n\n"
            "1. valid links and 8-character codes resolve to the expected 32-bit `platformLobbyID`;\n"
            "2. cross-mod URLs are rejected cleanly with `RejectWrongMod` rather than launching the wrong mod;\n"
            "3. malformed, zero, or CLI-injection strings fail closed with `RejectInvalidInput`.\n\n"
            "**Technical terms:**\n\n"
            "1. `ParseLobbyInviteInputW` — permissive UI parser accepting HTTPS links, custom URIs, and bare hex codes.\n"
            "2. `ParseStrictJoinUriW` — strict URI parser used for `--join-uri` and `WM_COPYDATA`.\n"
            "3. `PlanLauncherJoin` — pure state transition deciding immediate join, pending queue, or refusal.")
        .epic("Storage, Launcher & Localization")
        .feature("Public Lobby Invite URI Registration & Launcher Join")
        .story("Launcher Join input validation and cross-mod rejection")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("critical")
        .tag("cpp")
        .parameter("Case", tc.displaySummary)
        .parameter("Input", inputUtf8)
        .parameter("StrictUri", tc.strictUriMode ? "true" : "false")
        .hiddenParameter("value", tc.paramName);

    lss_network::ParsedLobbyInvite parsed{};
    lss_launcher::LauncherJoinPlan plan{};

    allure::step("Parse invite input and compute launcher join plan", [&]() {
        parsed = tc.strictUriMode
            ? lss_network::ParseStrictJoinUriW(tc.input, tc.launcherMod)
            : lss_network::ParseLobbyInviteInputW(tc.input, tc.launcherMod);
        plan = lss_launcher::PlanLauncherJoin(
            parsed.ok(),
            parsed.error == lss_network::InviteParseError::kWrongMod,
            parsed.platform_lobby_id,
            tc.readiness);

        std::ostringstream oss;
        oss << "{\n"
            << "  \"input\": \"" << JsonEscape(inputUtf8) << "\",\n"
            << "  \"parse_ok\": " << (parsed.ok() ? "true" : "false") << ",\n"
            << "  \"parse_error\": " << static_cast<unsigned>(parsed.error) << ",\n"
            << "  \"plan_kind\": " << static_cast<unsigned>(plan.kind) << ",\n"
            << "  \"lobby_id\": " << plan.lobby_id << ",\n"
            << "  \"retain_pending\": " << (plan.retain_pending ? "true" : "false") << "\n"
            << "}";
        AttachJson("Launcher join validation and plan result", oss.str());
    });

    allure::step("Verify expected join plan, lobby ID, and pending retention", [&]() {
        CheckEq("Plan kind matches expected",
                static_cast<unsigned>(plan.kind), static_cast<unsigned>(tc.expectedPlan));
        CheckEq("Resolved lobby ID matches expected", plan.lobby_id, tc.expectedLobbyId);
        CheckEq("retain_pending matches expected", plan.retain_pending, tc.expectedRetainPending);
    });
}

const LauncherJoinInputCase kLauncherJoinInputCases[] = {
    {"Lss_HttpsBounce_Ready", "LSS HTTPS bounce URL when mod ready",
     lss_network::InviteModTarget::kLss, false, L"https://owner.github.io/repo/join/lss#857f0565",
     lss_launcher::LauncherInstallReadiness::ReadyToPlay,
     lss_launcher::LauncherJoinPlanKind::DispatchJoinNow, 0x857f0565u, false},
    {"Lss_BareCode_Trimmed", "LSS bare 8-char hex code with surrounding spaces",
     lss_network::InviteModTarget::kLss, false, L"  #857F0565  ",
     lss_launcher::LauncherInstallReadiness::ReadyToPlay,
     lss_launcher::LauncherJoinPlanKind::DispatchJoinNow, 0x857f0565u, false},
    {"Lss_StrictUri_Valid", "LSS strict --join-uri scheme",
     lss_network::InviteModTarget::kLss, true, L"dow2lss://join/857f0565",
     lss_launcher::LauncherInstallReadiness::ReadyToPlay,
     lss_launcher::LauncherJoinPlanKind::DispatchJoinNow, 0x857f0565u, false},
    {"LssFs_StrictUri_NeedsInstall", "LSSFS strict --join-uri queued while mod not yet installed",
     lss_network::InviteModTarget::kLssFs, true, L"dow2lssfs://join/a1b2c3d4",
     lss_launcher::LauncherInstallReadiness::NeedsInstall,
     lss_launcher::LauncherJoinPlanKind::QueuePendingInstall, 0xa1b2c3d4u, true},
    {"Lss_WrongMod_FromLssFsUri", "LSS launcher rejects dow2lssfs:// URI as wrong mod",
     lss_network::InviteModTarget::kLss, false, L"dow2lssfs://join/857f0565",
     lss_launcher::LauncherInstallReadiness::ReadyToPlay,
     lss_launcher::LauncherJoinPlanKind::RejectWrongMod, 0u, false},
    {"LssFs_WrongMod_FromLssHttps", "LSSFS launcher rejects /join/lss HTTPS URL as wrong mod",
     lss_network::InviteModTarget::kLssFs, false, L"https://owner.github.io/repo/join/lss#857f0565",
     lss_launcher::LauncherInstallReadiness::ReadyToPlay,
     lss_launcher::LauncherJoinPlanKind::RejectWrongMod, 0u, false},
    {"Lss_StrictUri_RejectsBareCode", "Strict --join-uri mode rejects bare hex code",
     lss_network::InviteModTarget::kLss, true, L"857f0565",
     lss_launcher::LauncherInstallReadiness::ReadyToPlay,
     lss_launcher::LauncherJoinPlanKind::RejectInvalidInput, 0u, false},
    {"Lss_RejectsZeroCode", "Zero lobby ID 00000000 rejected",
     lss_network::InviteModTarget::kLss, false, L"00000000",
     lss_launcher::LauncherInstallReadiness::ReadyToPlay,
     lss_launcher::LauncherJoinPlanKind::RejectInvalidInput, 0u, false},
    {"Lss_RejectsCliInjection", "CLI switch injection string -nomovies rejected",
     lss_network::InviteModTarget::kLss, false, L"-nomovies +connect_lobby 1",
     lss_launcher::LauncherInstallReadiness::ReadyToPlay,
     lss_launcher::LauncherJoinPlanKind::RejectInvalidInput, 0u, false},
    {"Lss_QueuesOnUpdateNeeded", "Valid invite queues pending join when mod update is required",
     lss_network::InviteModTarget::kLss, false, L"857f0565",
     lss_launcher::LauncherInstallReadiness::NeedsUpdate,
     lss_launcher::LauncherJoinPlanKind::QueuePendingUpdate, 0x857f0565u, true},
    {"Lss_QueuesOnRepairNeeded", "Valid invite queues pending join when mod repair is required",
     lss_network::InviteModTarget::kLss, false, L"857f0565",
     lss_launcher::LauncherInstallReadiness::NeedsRepair,
     lss_launcher::LauncherJoinPlanKind::QueuePendingRepair, 0x857f0565u, true},
    {"Lss_QueuesOnFolderInvalid", "Valid invite queues pending join when game folder is unset",
     lss_network::InviteModTarget::kLss, false, L"857f0565",
     lss_launcher::LauncherInstallReadiness::FolderInvalid,
     lss_launcher::LauncherJoinPlanKind::QueuePendingFolder, 0x857f0565u, true},
};

INSTANTIATE_TEST_SUITE_P(
    LauncherJoinInputCases,
    LauncherJoinInputSuite,
    ::testing::ValuesIn(kLauncherJoinInputCases),
    LauncherJoinInputParamName{});

TEST(LauncherJoinStateMachineTest, RetainsPendingJoinUntilInstallReachesReadyToPlay) {
    allure::test()
        .name("Pending lobby join survives failed installs and triggers once install completes cleanly")
        .description(
            "When a player clicks an invite link before installing or updating the mod, the launcher keeps their "
            "pending lobby target until installation succeeds, then automatically continues into Play and Join.\n\n"
            "This test verifies that:\n\n"
            "1. a failed install or incomplete post-install state preserves the queued lobby ID;\n"
            "2. a successful install reaching `ReadyToPlay` consumes the queued ID once and clears pending state.\n\n"
            "**Technical terms:**\n\n"
            "1. `PendingJoinState` — stores the queued 32-bit `lobby_id` and formatted hex display code.\n"
            "2. `ConsumePendingJoinAfterInstall` — transitions queued join state after an Install, Update, or Repair action.")
        .epic("Storage, Launcher & Localization")
        .feature("Public Lobby Invite URI Registration & Launcher Join")
        .story("Pending join retention across Install, Update, and Repair")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("critical")
        .tag("cpp");

    lss_launcher::PendingJoinState pending{};
    pending.set(0x857f0565u, L"857f0565");

    allure::step("Verify failed or incomplete installs keep pending join target intact", [&]() {
        uint32_t auto_id_fail = 123u;
        const bool fire_on_fail = lss_launcher::ConsumePendingJoinAfterInstall(
            &pending, false, lss_launcher::LauncherInstallReadiness::ReadyToPlay, &auto_id_fail);

        uint32_t auto_id_repair = 123u;
        const bool fire_on_repair = lss_launcher::ConsumePendingJoinAfterInstall(
            &pending, true, lss_launcher::LauncherInstallReadiness::NeedsRepair, &auto_id_repair);

        std::ostringstream oss;
        oss << "{\n"
            << "  \"fire_on_fail\": " << (fire_on_fail ? "true" : "false") << ",\n"
            << "  \"fire_on_repair\": " << (fire_on_repair ? "true" : "false") << ",\n"
            << "  \"retained_lobby_id\": " << pending.lobby_id << "\n"
            << "}";
        AttachJson("Pending join retention on incomplete install", oss.str());

        allure::step("Verify join does not fire prematurely and remains queued", [&]() {
            CheckFalse("Failed install does not auto-join", fire_on_fail);
            CheckEq("Output auto_id reset to 0 on failure", auto_id_fail, 0u);
            CheckFalse("Post-install NeedsRepair does not auto-join", fire_on_repair);
            CheckEq("Output auto_id reset to 0 on NeedsRepair", auto_id_repair, 0u);
            CheckTrue("Pending join remains active", pending.has_pending());
            CheckEq("Pending lobby ID remains 0x857f0565", pending.lobby_id, 0x857f0565u);
        });
    });

    allure::step("Verify successful install reaching ReadyToPlay consumes pending join exactly once", [&]() {
        uint32_t auto_id = 0u;
        const bool fire_once = lss_launcher::ConsumePendingJoinAfterInstall(
            &pending, true, lss_launcher::LauncherInstallReadiness::ReadyToPlay, &auto_id);

        uint32_t auto_id_second = 0u;
        const bool fire_twice = lss_launcher::ConsumePendingJoinAfterInstall(
            &pending, true, lss_launcher::LauncherInstallReadiness::ReadyToPlay, &auto_id_second);

        std::ostringstream oss;
        oss << "{\n"
            << "  \"fire_once\": " << (fire_once ? "true" : "false") << ",\n"
            << "  \"consumed_lobby_id\": " << auto_id << ",\n"
            << "  \"fire_twice\": " << (fire_twice ? "true" : "false") << ",\n"
            << "  \"has_pending_after\": " << (pending.has_pending() ? "true" : "false") << "\n"
            << "}";
        AttachJson("Pending join consumption on ReadyToPlay", oss.str());

        allure::step("Verify single-shot auto-join trigger and state cleanup", [&]() {
            CheckTrue("ReadyToPlay install triggers pending join", fire_once);
            CheckEq("Consumed lobby ID equals 0x857f0565", auto_id, 0x857f0565u);
            CheckFalse("Pending join cleared after consumption", pending.has_pending());
            CheckFalse("Subsequent call does not fire twice", fire_twice);
            CheckEq("Second auto_id equals 0", auto_id_second, 0u);
        });
    });
}

TEST(LauncherJoinStateMachineTest, ParsesJoinUriCliAndStripsConnectLobbyForColdJoin) {
    allure::test()
        .name("Launcher CLI parses --join-uri flags and strips +connect_lobby for both LSS and LSSFS cold joins")
        .description(
            "Windows custom URI handlers invoke the launcher with `--join-uri \"%1\"`. Both LSS and LSSFS "
            "cold-start joins deliver the lobby ID strictly over local IPC once online compatibility identity "
            "and Relic Online login are ready, so cold-start Steam commands must omit `+connect_lobby`.\n\n"
            "This test verifies that:\n\n"
            "1. `ParseLaunchMediaOptions` accepts `--join-uri <uri>` and `--join-uri=<uri>` alongside media flags and leaves `connect_lobby_id == 0`;\n"
            "2. missing, empty, or duplicate `--join-uri` arguments are rejected without mutating caller options;\n"
            "3. `PrepareColdJoinLaunchMedia` strips any non-zero `connect_lobby_id` while preserving media/display flags, so both LSS and LSSFS cold-start `SteamGameCommand` calls omit `+connect_lobby`;\n"
            "4. low-level `SteamGameCommand` still formats strict unsigned decimal `+connect_lobby` when `connect_lobby_id` is explicitly non-zero.\n\n"
            "**Technical terms:**\n\n"
            "1. `--join-uri` — explicit CLI flag written into `HKCU\\Software\\Classes\\dow2lss{,fs}\\shell\\open\\command`.\n"
            "2. `PrepareColdJoinLaunchMedia` — forces `connect_lobby_id = 0` so cold joins never skip intro movies or trigger DOW2's startup `+connect_lobby` path.")
        .epic("Storage, Launcher & Localization")
        .feature("Public Lobby Invite URI Registration & Launcher Join")
        .story("Launcher CLI --join-uri parsing and IPC-only cold-join Steam commands")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("critical")
        .tag("cpp");

    allure::step("Parse valid and invalid --join-uri CLI invocations", [&]() {
        lss_launcher::LaunchMediaOptions opt_space{};
        const bool ok_space = lss_launcher::ParseLaunchMediaOptions(
            L"LssLauncher.exe --window --join-uri \"dow2lss://join/857f0565\"", &opt_space);

        lss_launcher::LaunchMediaOptions opt_equals{};
        const bool ok_equals = lss_launcher::ParseLaunchMediaOptions(
            L"LssFsLauncher.exe --join-uri=dow2lssfs://join/a1b2c3d4 --no-movies", &opt_equals);

        lss_launcher::LaunchMediaOptions sentinel{};
        sentinel.windowed = true;
        const bool ok_missing = lss_launcher::ParseLaunchMediaOptions(
            L"LssLauncher.exe --join-uri", &sentinel);
        const bool ok_empty = lss_launcher::ParseLaunchMediaOptions(
            L"LssLauncher.exe --join-uri=", &sentinel);
        const bool ok_dup = lss_launcher::ParseLaunchMediaOptions(
            L"LssLauncher.exe --join-uri dow2lss://join/1 --join-uri dow2lss://join/2", &sentinel);

        std::ostringstream oss;
        oss << "{\n"
            << "  \"space_ok\": " << (ok_space ? "true" : "false") << ",\n"
            << "  \"space_uri\": \"" << JsonEscape(WideToUtf8(opt_space.join_uri)) << "\",\n"
            << "  \"equals_ok\": " << (ok_equals ? "true" : "false") << ",\n"
            << "  \"equals_uri\": \"" << JsonEscape(WideToUtf8(opt_equals.join_uri)) << "\",\n"
            << "  \"missing_ok\": " << (ok_missing ? "true" : "false") << ",\n"
            << "  \"empty_ok\": " << (ok_empty ? "true" : "false") << ",\n"
            << "  \"dup_ok\": " << (ok_dup ? "true" : "false") << "\n"
            << "}";
        AttachJson("Parsed --join-uri CLI options", oss.str());

        allure::step("Verify --join-uri parsing outcomes", [&]() {
            CheckTrue("Space-separated --join-uri parses cleanly", ok_space);
            CheckTrue("Windowed flag preserved alongside --join-uri", opt_space.windowed);
            CheckEq("Parsed LSS options keep connect_lobby_id at 0", opt_space.connect_lobby_id, 0u);
            CheckEq("Extracted space-separated URI matches",
                    WideToUtf8(opt_space.join_uri), std::string("dow2lss://join/857f0565"));
            CheckTrue("Equals-separated --join-uri= parses cleanly", ok_equals);
            CheckTrue("--no-movies preserved alongside --join-uri=", opt_equals.skip_movies);
            CheckEq("Parsed LSSFS options keep connect_lobby_id at 0", opt_equals.connect_lobby_id, 0u);
            CheckEq("Extracted equals-separated URI matches",
                    WideToUtf8(opt_equals.join_uri), std::string("dow2lssfs://join/a1b2c3d4"));
            CheckFalse("Missing --join-uri value rejected", ok_missing);
            CheckFalse("Empty --join-uri= value rejected", ok_empty);
            CheckFalse("Duplicate --join-uri rejected", ok_dup);
            CheckTrue("Sentinel options remain untouched on rejection", sentinel.windowed);
        });
    });

    allure::step("Verify cold-join Steam commands omit +connect_lobby for both LSS and LSSFS", [&]() {
        constexpr lss_launcher::ModLaunchProfile kFsProfile{L"LssFsLauncher.exe", L"LSSFS", true};
        lss_launcher::LaunchMediaOptions raw_media{};
        raw_media.windowed = true;
        raw_media.background = true;
        raw_media.target_display = 2u;
        raw_media.join_uri = L"dow2lssfs://join/857f0565";
        raw_media.connect_lobby_id = 0x857f0565u; // 2239694181

        const lss_launcher::LaunchMediaOptions cold_media =
            lss_launcher::PrepareColdJoinLaunchMedia(raw_media);
        const std::wstring fs_cold_cmd =
            lss_launcher::SteamGameCommand(L"C:\\Steam\\steam.exe", kFsProfile, cold_media);
        const std::wstring lss_cold_cmd =
            lss_launcher::SteamGameCommand(L"C:\\Steam\\steam.exe", lss_launcher::kLssLaunchProfile, cold_media);
        const std::wstring explicit_connect_cmd =
            lss_launcher::SteamGameCommand(L"C:\\Steam\\steam.exe", kFsProfile, raw_media);

        std::ostringstream oss;
        oss << "{\n"
            << "  \"cold_connect_lobby_id\": " << cold_media.connect_lobby_id << ",\n"
            << "  \"fs_cold_cmd\": \"" << JsonEscape(WideToUtf8(fs_cold_cmd)) << "\",\n"
            << "  \"lss_cold_cmd\": \"" << JsonEscape(WideToUtf8(lss_cold_cmd)) << "\",\n"
            << "  \"explicit_connect_cmd\": \"" << JsonEscape(WideToUtf8(explicit_connect_cmd)) << "\"\n"
            << "}";
        AttachJson("Cold-join SteamGameCommand outputs", oss.str());

        allure::step("Verify PrepareColdJoinLaunchMedia and SteamGameCommand outputs", [&]() {
            CheckEq("PrepareColdJoinLaunchMedia forces connect_lobby_id to 0", cold_media.connect_lobby_id, 0u);
            CheckTrue("PrepareColdJoinLaunchMedia preserves windowed flag", cold_media.windowed);
            CheckTrue("PrepareColdJoinLaunchMedia preserves background flag", cold_media.background);
            CheckEq("PrepareColdJoinLaunchMedia preserves target_display", cold_media.target_display, 2u);
            CheckEq("LSSFS cold-join command omits +connect_lobby",
                    WideToUtf8(fs_cold_cmd),
                    std::string("\"C:\\Steam\\steam.exe\" -applaunch 56400 -window -forceactive -lss-background -dev -modname LSSFS"));
            CheckEq("LSS cold-join command omits +connect_lobby",
                    WideToUtf8(lss_cold_cmd),
                    std::string("\"C:\\Steam\\steam.exe\" -applaunch 56400 -window -forceactive -lss-background -modname LSS"));
            CheckEq("Low-level SteamGameCommand still formats unsigned decimal +connect_lobby when explicitly set",
                    WideToUtf8(explicit_connect_cmd),
                    std::string("\"C:\\Steam\\steam.exe\" -applaunch 56400 -window -forceactive -lss-background -dev -modname LSSFS +connect_lobby 2239694181"));
        });
    });
}

TEST(LauncherJoinStateMachineTest, PerVariantWindowClassesAndLocalizedJoinMessagesAreComplete) {
    allure::test()
        .name("Launcher window classes stay separated per variant and all 10 locales cover Join messages")
        .description(
            "Single-instance URI forwarding must route `dow2lss://` strictly to `LssLauncher.exe` and `dow2lssfs://` "
            "strictly to `LssFsLauncher.exe`, while every Join status outcome must have non-empty localized text in all 10 languages.\n\n"
            "This test verifies that:\n\n"
            "1. `LauncherWindowClassName` returns distinct `LastStandLauncherWindow_LSS` and `LastStandLauncherWindow_LSSFS` names;\n"
            "2. every Join status message in `LauncherMessage` is non-empty across all 10 supported languages.\n\n"
            "**Technical terms:**\n\n"
            "1. `LauncherWindowClassName` — per-variant Win32 window class used by `FindWindowW` and `WM_COPYDATA` forwarding.\n"
            "2. `LauncherMessageText` — 10-language lookup table covering all launcher status card messages.")
        .epic("Storage, Launcher & Localization")
        .feature("Public Lobby Invite URI Registration & Launcher Join")
        .story("Variant window class isolation and 10-language Join localization")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("normal")
        .tag("cpp");

    allure::step("Verify distinct per-variant window class names and complete 10-language table", [&]() {
        const std::wstring lss_cls = lss_launcher::LauncherWindowClassName(lss_launcher::LauncherTheme::Retribution);
        const std::wstring fs_cls = lss_launcher::LauncherWindowClassName(lss_launcher::LauncherTheme::FinalStand);

        unsigned checked = 0u;
        unsigned empty_count = 0u;
        for (unsigned lang = 0u; lang < static_cast<unsigned>(lss_launcher::LauncherLanguage::Count); ++lang) {
            const auto language = static_cast<lss_launcher::LauncherLanguage>(lang);
            for (int msg = lss_launcher::JoinInvalidInput; msg < lss_launcher::LauncherMessageCount; ++msg) {
                ++checked;
                const wchar_t* text = lss_launcher::LauncherMessageText(
                    language, static_cast<lss_launcher::LauncherMessage>(msg));
                if (!text || !*text) ++empty_count;
            }
        }

        std::ostringstream oss;
        oss << "{\n"
            << "  \"lss_window_class\": \"" << JsonEscape(WideToUtf8(lss_cls)) << "\",\n"
            << "  \"lssfs_window_class\": \"" << JsonEscape(WideToUtf8(fs_cls)) << "\",\n"
            << "  \"join_messages_checked\": " << checked << ",\n"
            << "  \"empty_messages\": " << empty_count << "\n"
            << "}";
        AttachJson("Window class and 10-language Join catalog coverage", oss.str());

        allure::step("Verify window class names and non-empty localized messages", [&]() {
            CheckEq("LSS window class equals LastStandLauncherWindow_LSS",
                    WideToUtf8(lss_cls), std::string("LastStandLauncherWindow_LSS"));
            CheckEq("LSSFS window class equals LastStandLauncherWindow_LSSFS",
                    WideToUtf8(fs_cls), std::string("LastStandLauncherWindow_LSSFS"));
            CheckNe("LSS and LSSFS window classes are distinct", lss_cls, fs_cls);
            CheckEq("All 140 localized Join messages checked (10 languages x 14 messages)", checked, 140u);
            CheckEq("Zero empty localized Join messages", empty_count, 0u);
        });
    });
}

TEST(LauncherTextTest, RemoveConfirmationTextCoversAllLanguagesAndSettingsModes) {
    allure::test()
        .name("Launcher Remove confirmation text distinguishes keep-INI and delete-INI across all 10 locales")
        .description(
            "Clicking Remove in the launcher opens a confirmation prompt tailored to whether user settings (`INI`) will be kept or permanently deleted.\n\n"
            "This test verifies that:\n\n"
            "1. every supported language (`English` through `Hungarian`) returns non-null, non-empty prompts for both keep-settings and delete-settings modes;\n"
            "2. for every language, the keep-settings prompt differs from the delete-settings prompt and both explicitly mention `INI`;\n"
            "3. out-of-range `LauncherLanguage` enum values fall back safely to English rather than reading past the table.\n\n"
            "**Technical terms:**\n\n"
            "1. `LauncherRemoveConfirmText` — 10-language lookup returning the confirmation message for `kRemove`.\n"
            "2. `LauncherLanguage` — 10-entry enum (`English` through `Hungarian`, bounded by `Count`).\n"
            "3. `delete_settings` — checkbox state controlling whether the mod's `.ini` settings file is preserved (`false`) or deleted (`true`).")
        .epic("Storage, Launcher & Localization")
        .feature("Launcher Uninstall Confirmation & Localization")
        .story("10-language Remove confirmation prompts and invalid-enum fallback")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("normal")
        .tag("cpp");

    const wchar_t* const expected_en_keep =
        lss_launcher::LauncherRemoveConfirmText(lss_launcher::LauncherLanguage::English, false);
    const wchar_t* const expected_en_delete =
        lss_launcher::LauncherRemoveConfirmText(lss_launcher::LauncherLanguage::English, true);

    allure::step("Inspect keep-settings and delete-settings confirmation prompts across all 10 languages", [&]() {
        unsigned checked_languages = 0u;
        unsigned non_empty_count = 0u;
        unsigned distinct_pair_count = 0u;
        unsigned mentions_ini_count = 0u;
        std::ostringstream catalog_json;
        catalog_json << "{\n  \"languages\": [\n";

        for (unsigned lang = 0u; lang < static_cast<unsigned>(lss_launcher::LauncherLanguage::Count); ++lang) {
            const auto language = static_cast<lss_launcher::LauncherLanguage>(lang);
            const wchar_t* keep = lss_launcher::LauncherRemoveConfirmText(language, false);
            const wchar_t* del = lss_launcher::LauncherRemoveConfirmText(language, true);
            ++checked_languages;

            const bool keep_non_empty = keep && *keep;
            const bool del_non_empty = del && *del;
            if (keep_non_empty) ++non_empty_count;
            if (del_non_empty) ++non_empty_count;

            const bool distinct = keep_non_empty && del_non_empty && std::wcscmp(keep, del) != 0;
            if (distinct) ++distinct_pair_count;

            const bool keep_ini = keep_non_empty && std::wcsstr(keep, L"INI") != nullptr;
            const bool del_ini = del_non_empty && std::wcsstr(del, L"INI") != nullptr;
            if (keep_ini) ++mentions_ini_count;
            if (del_ini) ++mentions_ini_count;

            if (lang > 0u) catalog_json << ",\n";
            catalog_json << "    {\"index\": " << lang
                         << ", \"keep\": \"" << (keep ? JsonEscape(WideToUtf8(keep)) : "") << "\""
                         << ", \"delete\": \"" << (del ? JsonEscape(WideToUtf8(del)) : "") << "\""
                         << ", \"distinct\": " << (distinct ? "true" : "false")
                         << ", \"mentions_ini\": " << ((keep_ini && del_ini) ? "true" : "false")
                         << "}";
        }
        catalog_json << "\n  ]\n}";
        AttachJson("10-language Remove confirmation catalog", catalog_json.str());

        allure::step("Verify all 10 languages have non-empty, distinct, INI-aware prompts", [&]() {
            CheckEq("All 10 LauncherLanguage entries checked", checked_languages, 10u);
            CheckEq("All 20 prompts (10 languages x 2 modes) are non-null and non-empty", non_empty_count, 20u);
            CheckEq("All 10 languages distinguish keep-settings from delete-settings", distinct_pair_count, 10u);
            CheckEq("All 20 prompts mention INI", mentions_ini_count, 20u);
            CheckEq("English keep-settings prompt matches expected copy",
                    expected_en_keep ? WideToUtf8(expected_en_keep) : std::string(),
                    std::string("Remove this mod from the game folder?\n\nYour settings (INI) will be kept."));
            CheckEq("English delete-settings prompt matches expected copy",
                    expected_en_delete ? WideToUtf8(expected_en_delete) : std::string(),
                    std::string("Remove this mod and permanently delete your settings (INI) from the game folder?"));
        });
    });

    allure::step("Verify out-of-range LauncherLanguage values fall back safely to English", [&]() {
        const auto invalid_count = lss_launcher::LauncherLanguage::Count;
        const auto invalid_high = static_cast<lss_launcher::LauncherLanguage>(999u);
        const auto invalid_negative = static_cast<lss_launcher::LauncherLanguage>(-1);

        const wchar_t* const count_keep = lss_launcher::LauncherRemoveConfirmText(invalid_count, false);
        const wchar_t* const count_del = lss_launcher::LauncherRemoveConfirmText(invalid_count, true);
        const wchar_t* const high_keep = lss_launcher::LauncherRemoveConfirmText(invalid_high, false);
        const wchar_t* const high_del = lss_launcher::LauncherRemoveConfirmText(invalid_high, true);
        const wchar_t* const neg_keep = lss_launcher::LauncherRemoveConfirmText(invalid_negative, false);
        const wchar_t* const neg_del = lss_launcher::LauncherRemoveConfirmText(invalid_negative, true);

        std::ostringstream fallback_json;
        fallback_json << "{\n"
                      << "  \"count_keep\": \"" << (count_keep ? JsonEscape(WideToUtf8(count_keep)) : "") << "\",\n"
                      << "  \"count_delete\": \"" << (count_del ? JsonEscape(WideToUtf8(count_del)) : "") << "\",\n"
                      << "  \"high_keep\": \"" << (high_keep ? JsonEscape(WideToUtf8(high_keep)) : "") << "\",\n"
                      << "  \"high_delete\": \"" << (high_del ? JsonEscape(WideToUtf8(high_del)) : "") << "\",\n"
                      << "  \"negative_keep\": \"" << (neg_keep ? JsonEscape(WideToUtf8(neg_keep)) : "") << "\",\n"
                      << "  \"negative_delete\": \"" << (neg_del ? JsonEscape(WideToUtf8(neg_del)) : "") << "\"\n"
                      << "}";
        AttachJson("Invalid LauncherLanguage fallback outputs", fallback_json.str());

        allure::step("Verify all invalid enum values return English prompts", [&]() {
            CheckTrue("LauncherLanguage::Count keep-INI matches English pointer", count_keep == expected_en_keep);
            CheckTrue("LauncherLanguage::Count delete-INI matches English pointer", count_del == expected_en_delete);
            CheckTrue("Out-of-range positive enum keep-INI matches English pointer", high_keep == expected_en_keep);
            CheckTrue("Out-of-range positive enum delete-INI matches English pointer", high_del == expected_en_delete);
            CheckTrue("Negative enum cast keep-INI matches English pointer", neg_keep == expected_en_keep);
            CheckTrue("Negative enum cast delete-INI matches English pointer", neg_del == expected_en_delete);
        });
    });
}

TEST(LauncherJoinStateMachineTest, AutoJoinTriggerSurvivesStartupActivateAndRefreshSetState) {
    allure::test()
        .name("Cold-start launcher auto-join flag survives synchronous ShowWindow WM_ACTIVATE refresh")
        .description(
            "When launching cold with `--join-uri`, Windows sends a synchronous `WM_ACTIVATE` inside `ShowWindow`, "
            "triggering a `Refresh` whose new `LauncherViewState` has `auto_trigger_join=false` before the posted "
            "`kAutoJoinTrigger` runs.\n\n"
            "This test verifies that:\n\n"
            "1. `AutoJoinTriggerState::Arm(true)` keeps `pending=true` across subsequent `Arm(false)` refresh updates and suppresses `ShouldRefreshOnActivate(false)`;\n"
            "2. `Consume()` fires once and clears `pending`, `Cancel()` clears it on manual actions, and post-install `Arm(true)` rearms cleanly.\n\n"
            "**Technical terms:**\n\n"
            "1. `AutoJoinTriggerState` — header-level auto-join state machine owned by `LauncherWindow::Impl`.\n"
            "2. `kAutoJoinTrigger` — posted Win32 message that starts the pending join once the window is ready.")
        .epic("Lobby Invite Links")
        .feature("Launcher URI Handling & IPC Join")
        .story("Cold-start auto-join resilience")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("critical")
        .tag("cpp")
        .tag("launcher")
        .tag("invite-links");

    lss_launcher::AutoJoinTriggerState trigger{};

    allure::step("Verify cold-start arming survives Refresh SetState and consumes once", [&]() {
        trigger.Arm(true);
        CheckTrue("Pending after initial Arm(true)", trigger.IsPending());
        CheckFalse("WM_ACTIVATE suppresses Refresh while auto-join is pending",
                   trigger.ShouldRefreshOnActivate(false));

        trigger.Arm(false);
        CheckTrue("Pending preserved across SetState with auto_trigger_join=false", trigger.IsPending());
        CheckTrue("First Consume() triggers join", trigger.Consume());
        CheckFalse("Pending cleared after Consume()", trigger.IsPending());
        CheckFalse("Second Consume() does not re-trigger", trigger.Consume());
        CheckTrue("WM_ACTIVATE resumes Refresh after Consume()", trigger.ShouldRefreshOnActivate(false));
    });

    allure::step("Verify Cancel() clears pending and post-install Arm(true) rearms", [&]() {
        trigger.Arm(true);
        CheckTrue("Re-armed pending", trigger.IsPending());
        trigger.Cancel();
        CheckFalse("Cancel() clears pending", trigger.IsPending());
        CheckFalse("Consume() returns false after Cancel()", trigger.Consume());

        trigger.Arm(true);
        CheckTrue("Post-install Arm(true) sets pending", trigger.IsPending());
        CheckFalse("Queued COPYDATA also suppresses WM_ACTIVATE Refresh when idle",
                   trigger.ShouldRefreshOnActivate(true));
        trigger.Cancel();
        CheckFalse("Queued COPYDATA alone still suppresses WM_ACTIVATE Refresh",
                   trigger.ShouldRefreshOnActivate(true));
    });
}

struct ColdJoinMockState {
    uint64_t now_ms = 1000u;
    bool alive = true;
    bool cancelled = false;
    int alive_until_probe = -1;
    int cancel_after_probe = -1;
    std::vector<lss_network::LobbyJoinIpcStatus> responses;
    std::vector<uint32_t> probe_cost_ms;
    std::vector<uint32_t> recorded_timeouts;
    std::vector<uint32_t> recorded_sleeps;
    std::vector<lss_network::InviteModTarget> recorded_mods;
    std::vector<DWORD> recorded_pids;
    std::vector<uint32_t> recorded_lobbies;
    unsigned foreground_calls = 0u;
    DWORD last_foreground_pid = 0u;

    static uint64_t NowMs(void* raw) {
        return static_cast<ColdJoinMockState*>(raw)->now_ms;
    }

    static void SleepMs(void* raw, uint32_t duration_ms) {
        auto* self = static_cast<ColdJoinMockState*>(raw);
        self->recorded_sleeps.push_back(duration_ms);
        self->now_ms += duration_ms;
    }

    static bool IsCancelled(void* raw) {
        return static_cast<ColdJoinMockState*>(raw)->cancelled;
    }

    static bool IsProcessAlive(void* raw, DWORD) {
        return static_cast<ColdJoinMockState*>(raw)->alive;
    }

    static lss_network::LobbyJoinIpcStatus SendRequest(void* raw,
                                                       lss_network::InviteModTarget mod_target,
                                                       DWORD pid,
                                                       uint32_t lobby_id,
                                                       uint32_t timeout_ms) {
        auto* self = static_cast<ColdJoinMockState*>(raw);
        const size_t idx = self->recorded_timeouts.size();
        self->recorded_timeouts.push_back(timeout_ms);
        self->recorded_mods.push_back(mod_target);
        self->recorded_pids.push_back(pid);
        self->recorded_lobbies.push_back(lobby_id);
        if (idx < self->probe_cost_ms.size()) {
            self->now_ms += self->probe_cost_ms[idx];
        }
        const int probe_num = static_cast<int>(idx) + 1;
        if (self->alive_until_probe > 0 && probe_num >= self->alive_until_probe) {
            self->alive = false;
        }
        if (self->cancel_after_probe > 0 && probe_num >= self->cancel_after_probe) {
            self->cancelled = true;
        }
        if (idx < self->responses.size()) {
            return self->responses[idx];
        }
        return lss_network::LobbyJoinIpcStatus::kNotReady;
    }

    static void BringForeground(void* raw, DWORD pid) {
        auto* self = static_cast<ColdJoinMockState*>(raw);
        ++self->foreground_calls;
        self->last_foreground_pid = pid;
    }

    lss_launcher::ColdJoinIpcPollPorts Ports() {
        return {
            this,
            &ColdJoinMockState::NowMs,
            &ColdJoinMockState::SleepMs,
            &ColdJoinMockState::IsCancelled,
            &ColdJoinMockState::IsProcessAlive,
            &ColdJoinMockState::SendRequest,
            &ColdJoinMockState::BringForeground
        };
    }
};

TEST(LauncherJoinStateMachineTest, ColdJoinLaunchMappingAndFinalStandPlayContract) {
    allure::test()
        .name("FinalStandPlayResult contract and cold-join launch failure mapping align LSSFS with LSS")
        .description(
            "Both LSS and LSSFS cold-start joins wait for the verified `DOW2.exe` PID and return structured "
            "`GameLaunchState` values before entering the shared IPC polling loop.\n\n"
            "This test verifies that:\n\n"
            "1. `FinalStandPlayResult::ready()` requires `GameLaunchState::Ready`, null `error`, and non-zero `game_pid`, and `kFinalStandGameWaitSeconds` / `kColdJoinIpcBudgetMs` cover cold Steam startup plus intro movies and Relic login;\n"
            "2. `MapColdJoinLaunchFailure` maps `SteamAppBusy`, `GameAlreadyRunning`, launch failures, and missing PID to the expected localized launcher status.\n\n"
            "**Technical terms:**\n\n"
            "1. `FinalStandPlayResult` — structured launch result carrying `GameLaunchState`, `game_pid`, `steam_command_started`, and diagnostic error.\n"
            "2. `MapColdJoinLaunchFailure` — shared outcome mapper translating launch state into `LauncherMessage` + `LauncherStatus`.")
        .epic("Lobby Invite Links")
        .feature("Launcher URI Handling & IPC Join")
        .story("Unified LSS/LSSFS cold-start launch result contract")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("critical")
        .tag("cpp")
        .tag("launcher")
        .tag("invite-links");

    allure::step("Verify FinalStandPlayResult::ready() invariants and cold-start budgets", [&]() {
        const lss_launcher::FinalStandPlayResult default_res{};
        const lss_launcher::FinalStandPlayResult ready_no_pid{
            lss_launcher::GameLaunchState::Ready, nullptr, ERROR_SUCCESS, true, 0u};
        const lss_launcher::FinalStandPlayResult ready_with_error{
            lss_launcher::GameLaunchState::Ready, L"error", ERROR_SUCCESS, true, 4242u};
        const lss_launcher::FinalStandPlayResult ready_ok{
            lss_launcher::GameLaunchState::Ready, nullptr, ERROR_SUCCESS, true, 4242u};
        const lss_launcher::FinalStandPlayResult steam_busy{
            lss_launcher::GameLaunchState::SteamAppBusy, L"busy", ERROR_SUCCESS, false, 0u};

        CheckFalse("Default FinalStandPlayResult is not ready", default_res.ready());
        CheckEq("Default FinalStandPlayResult state is InvalidRequest",
                static_cast<unsigned>(default_res.state),
                static_cast<unsigned>(lss_launcher::GameLaunchState::InvalidRequest));
        CheckFalse("Ready state without game_pid is not ready", ready_no_pid.ready());
        CheckFalse("Ready state with non-null error is not ready", ready_with_error.ready());
        CheckTrue("Ready state with null error and valid game_pid is ready", ready_ok.ready());
        CheckFalse("SteamAppBusy is not ready", steam_busy.ready());
        CheckEq("Final Stand game-process wait matches LSS cold Steam budget (180s)",
                lss_launcher::kFinalStandGameWaitSeconds, 180u);
        CheckTrue("Cold-join IPC budget is at least 180s for intro movies + Relic login",
                  lss_launcher::kColdJoinIpcBudgetMs >= 180000u);
    });

    allure::step("Verify MapColdJoinLaunchFailure decision table", [&]() {
        const auto busy = lss_launcher::MapColdJoinLaunchFailure(
            false, lss_launcher::GameLaunchState::SteamAppBusy, 0u);
        const auto running = lss_launcher::MapColdJoinLaunchFailure(
            false, lss_launcher::GameLaunchState::GameAlreadyRunning, 0u);
        const auto unconfirmed = lss_launcher::MapColdJoinLaunchFailure(
            false, lss_launcher::GameLaunchState::BootstrapUnconfirmed, 0u);
        const auto steam_fail = lss_launcher::MapColdJoinLaunchFailure(
            false, lss_launcher::GameLaunchState::SteamStartFailed, 0u);
        const auto zero_pid = lss_launcher::MapColdJoinLaunchFailure(
            true, lss_launcher::GameLaunchState::Ready, 0u);
        const auto ok = lss_launcher::MapColdJoinLaunchFailure(
            true, lss_launcher::GameLaunchState::Ready, 7777u);

        CheckEq("SteamAppBusy maps to GameSessionActive", busy.message, lss_launcher::GameSessionActive);
        CheckEq("SteamAppBusy status is Normal",
                static_cast<unsigned>(busy.kind), static_cast<unsigned>(lss_launcher::LauncherStatus::Normal));
        CheckEq("GameAlreadyRunning maps to JoinCloseOtherGameFirst",
                running.message, lss_launcher::JoinCloseOtherGameFirst);
        CheckEq("GameAlreadyRunning status is Error",
                static_cast<unsigned>(running.kind), static_cast<unsigned>(lss_launcher::LauncherStatus::Error));
        CheckEq("BootstrapUnconfirmed maps to Failed", unconfirmed.message, lss_launcher::Failed);
        CheckEq("SteamStartFailed maps to Failed", steam_fail.message, lss_launcher::Failed);
        CheckEq("Ready with zero PID maps to JoinIpcFailed", zero_pid.message, lss_launcher::JoinIpcFailed);
        CheckEq("Ready with zero PID status is Warning",
                static_cast<unsigned>(zero_pid.kind), static_cast<unsigned>(lss_launcher::LauncherStatus::Warning));
        CheckEq("Ready with valid PID maps to JoinRunningGame", ok.message, lss_launcher::JoinRunningGame);
    });
}

struct ColdJoinTerminalCase {
    const char* paramName;
    const char* summary;
    lss_network::InviteModTarget modTarget;
    lss_network::LobbyJoinIpcStatus ipcStatus;
    lss_launcher::LauncherMessage expectedMessage;
    lss_launcher::LauncherStatus expectedKind;
};

inline void PrintTo(const ColdJoinTerminalCase& tc, std::ostream* os) {
    *os << tc.paramName;
}

struct ColdJoinTerminalParamName {
    std::string operator()(const ::testing::TestParamInfo<ColdJoinTerminalCase>& info) const {
        return info.param.paramName;
    }
};

class ColdJoinTerminalStatusSuite : public ::testing::TestWithParam<ColdJoinTerminalCase> {};

TEST_P(ColdJoinTerminalStatusSuite, StopsImmediatelyOnTerminalIpcStatuses) {
    const ColdJoinTerminalCase& tc = GetParam();

    allure::test()
        .name(std::string("Cold-join IPC terminal status: ") + tc.summary)
        .description(
            "When the running mod reports a terminal IPC status (`kInMatch`, `kEditorActive`, `kWrongMod`, "
            "`kInternalError`, `kInvalidArgs`), cold-join polling must stop immediately without retrying or stealing focus.\n\n"
            "**Technical terms:**\n\n"
            "1. `PollColdJoinIpcUntilReady` — shared LSS/LSSFS post-launch IPC polling driver.")
        .epic("Lobby Invite Links")
        .feature("Launcher URI Handling & IPC Join")
        .story("Cold-join IPC polling terminal responses")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("critical")
        .tag("cpp")
        .parameter("Case", tc.summary)
        .hiddenParameter("value", tc.paramName);

    ColdJoinMockState mock{};
    mock.responses = {tc.ipcStatus};
    const auto outcome = lss_launcher::PollColdJoinIpcUntilReady(
        mock.Ports(), tc.modTarget, 5555u, 0x857f0565u, false, 10000u, 500u, 4000u);

    CheckEq("Outcome message matches expected", outcome.message, tc.expectedMessage);
    CheckEq("Outcome status kind matches expected",
            static_cast<unsigned>(outcome.kind), static_cast<unsigned>(tc.expectedKind));
    CheckEq("Exactly 1 IPC probe issued before stopping", mock.recorded_timeouts.size(), size_t{1u});
    CheckEq("Zero retry sleeps after terminal response", mock.recorded_sleeps.size(), size_t{0u});
    CheckEq("Foreground activation skipped on refusal", mock.foreground_calls, 0u);
}

const ColdJoinTerminalCase kColdJoinTerminalCases[] = {
    {"LssFs_InMatch", "LSSFS kInMatch stops immediately",
     lss_network::InviteModTarget::kLssFs, lss_network::LobbyJoinIpcStatus::kInMatch,
     lss_launcher::JoinGameInMatch, lss_launcher::LauncherStatus::Warning},
    {"LssFs_EditorActive", "LSSFS kEditorActive stops immediately",
     lss_network::InviteModTarget::kLssFs, lss_network::LobbyJoinIpcStatus::kEditorActive,
     lss_launcher::JoinEditorActive, lss_launcher::LauncherStatus::Warning},
    {"LssFs_WrongMod", "LSSFS kWrongMod stops immediately with Error",
     lss_network::InviteModTarget::kLssFs, lss_network::LobbyJoinIpcStatus::kWrongMod,
     lss_launcher::JoinCloseOtherGameFirst, lss_launcher::LauncherStatus::Error},
    {"Lss_InternalError", "LSS kInternalError stops immediately with Warning",
     lss_network::InviteModTarget::kLss, lss_network::LobbyJoinIpcStatus::kInternalError,
     lss_launcher::JoinIpcFailed, lss_launcher::LauncherStatus::Warning},
    {"LssFs_InvalidArgs", "LSSFS kInvalidArgs stops immediately with Warning",
     lss_network::InviteModTarget::kLssFs, lss_network::LobbyJoinIpcStatus::kInvalidArgs,
     lss_launcher::JoinIpcFailed, lss_launcher::LauncherStatus::Warning},
};

INSTANTIATE_TEST_SUITE_P(
    ColdJoinTerminalCases,
    ColdJoinTerminalStatusSuite,
    ::testing::ValuesIn(kColdJoinTerminalCases),
    ColdJoinTerminalParamName{});

TEST(LauncherJoinStateMachineTest, ColdJoinIpcPollingRetriesThroughStartupAndHandlesExitCancelAndBudget) {
    allure::test()
        .name("Cold-join IPC polling retries across startup readiness and halts cleanly on exit, cancel, or budget expiry")
        .description(
            "During cold startup, `DOW2.exe` first loads `LSSFS.dll` / `LSS.dll` (`kPipeUnavailable`), plays intro movies "
            "and logs into Relic Online (`kNotReady` / `kTimeout`), and then joins on the first ready tick (`kOkJoining`).\n\n"
            "This test verifies that:\n\n"
            "1. `kPipeUnavailable -> kNotReady -> kTimeout -> kOkJoining` succeeds for LSSFS and activates the game window only when `background == false`;\n"
            "2. game process exit or launcher window cancellation halts polling immediately without waiting for budget expiry;\n"
            "3. budget expiry clamps per-call IPC timeout to remaining budget and returns `JoinIpcFailed` cleanly.\n\n"
            "**Technical terms:**\n\n"
            "1. `PollColdJoinIpcUntilReady` — deterministic IPC cold-join loop shared by `LssLauncher.exe` and `LssFsLauncher.exe`.\n"
            "2. `kNotReady` — transient response returned until both `IsOnlineCompatibilityIdentityActive()` and `IsRelicOnlineAccountReady()` pass.")
        .epic("Lobby Invite Links")
        .feature("Launcher URI Handling & IPC Join")
        .story("Cold-join IPC polling startup retries and safety bounds")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("critical")
        .tag("cpp")
        .tag("launcher")
        .tag("invite-links");

    allure::step("Verify LSSFS foreground startup retry sequence brings game window to foreground on kOkJoining", [&]() {
        ColdJoinMockState mock{};
        mock.responses = {
            lss_network::LobbyJoinIpcStatus::kPipeUnavailable,
            lss_network::LobbyJoinIpcStatus::kNotReady,
            lss_network::LobbyJoinIpcStatus::kTimeout,
            lss_network::LobbyJoinIpcStatus::kOkJoining
        };
        mock.probe_cost_ms = {10u, 20u, 2000u, 15u};

        const auto outcome = lss_launcher::PollColdJoinIpcUntilReady(
            mock.Ports(), lss_network::InviteModTarget::kLssFs, 9001u, 0x857f0565u, false,
            180000u, 500u, 4000u);

        CheckEq("Foreground LSSFS cold join returns JoinRunningGame",
                outcome.message, lss_launcher::JoinRunningGame);
        CheckEq("Foreground LSSFS cold join status is Ready",
                static_cast<unsigned>(outcome.kind), static_cast<unsigned>(lss_launcher::LauncherStatus::Ready));
        CheckEq("Issued 4 IPC probes before kOkJoining", mock.recorded_timeouts.size(), size_t{4u});
        CheckEq("Slept 3 times between transient startup states", mock.recorded_sleeps.size(), size_t{3u});
        CheckEq("All probes targeted InviteModTarget::kLssFs",
                static_cast<unsigned>(mock.recorded_mods.back()),
                static_cast<unsigned>(lss_network::InviteModTarget::kLssFs));
        CheckEq("Foreground activation called once on foreground join", mock.foreground_calls, 1u);
        CheckEq("Foreground activation targeted launched PID 9001", mock.last_foreground_pid, DWORD{9001u});
    });

    allure::step("Verify background cold join suppresses foreground focus steal on kOkJoining", [&]() {
        ColdJoinMockState mock{};
        mock.responses = {
            lss_network::LobbyJoinIpcStatus::kNotReady,
            lss_network::LobbyJoinIpcStatus::kOkJoining
        };

        const auto outcome = lss_launcher::PollColdJoinIpcUntilReady(
            mock.Ports(), lss_network::InviteModTarget::kLssFs, 9002u, 0x12345678u, true,
            180000u, 500u, 4000u);

        CheckEq("Background cold join returns JoinRunningGame", outcome.message, lss_launcher::JoinRunningGame);
        CheckEq("Background cold join never steals foreground focus", mock.foreground_calls, 0u);
    });

    allure::step("Verify process exit and launcher cancellation halt polling immediately", [&]() {
        ColdJoinMockState exited{};
        exited.responses = {lss_network::LobbyJoinIpcStatus::kNotReady, lss_network::LobbyJoinIpcStatus::kOkJoining};
        exited.alive_until_probe = 1;
        const auto exit_outcome = lss_launcher::PollColdJoinIpcUntilReady(
            exited.Ports(), lss_network::InviteModTarget::kLssFs, 9003u, 0x857f0565u, false,
            180000u, 500u, 4000u);

        ColdJoinMockState cancelled{};
        cancelled.responses = {lss_network::LobbyJoinIpcStatus::kNotReady, lss_network::LobbyJoinIpcStatus::kOkJoining};
        cancelled.cancel_after_probe = 1;
        const auto cancel_outcome = lss_launcher::PollColdJoinIpcUntilReady(
            cancelled.Ports(), lss_network::InviteModTarget::kLss, 9004u, 0x857f0565u, false,
            180000u, 500u, 4000u);

        CheckEq("Exited process stops with JoinIpcFailed", exit_outcome.message, lss_launcher::JoinIpcFailed);
        CheckEq("Exited process issues only 1 probe and 0 post-exit sleeps",
                exited.recorded_sleeps.size(), size_t{0u});
        CheckEq("Cancelled launcher stops with JoinIpcFailed", cancel_outcome.message, lss_launcher::JoinIpcFailed);
        CheckEq("Cancelled launcher issues 0 post-cancel sleeps",
                cancelled.recorded_sleeps.size(), size_t{0u});
    });

    allure::step("Verify budget expiry clamps per-call IPC timeout and guards invalid arguments", [&]() {
        ColdJoinMockState budget{};
        budget.responses = {
            lss_network::LobbyJoinIpcStatus::kNotReady,
            lss_network::LobbyJoinIpcStatus::kNotReady
        };
        budget.probe_cost_ms = {3000u, 1500u};

        const auto expired = lss_launcher::PollColdJoinIpcUntilReady(
            budget.Ports(), lss_network::InviteModTarget::kLssFs, 9005u, 0x857f0565u, false,
            4500u, 500u, 4000u);
        const auto zero_pid = lss_launcher::PollColdJoinIpcUntilReady(
            budget.Ports(), lss_network::InviteModTarget::kLssFs, 0u, 0x857f0565u, false);
        const auto zero_lobby = lss_launcher::PollColdJoinIpcUntilReady(
            budget.Ports(), lss_network::InviteModTarget::kLssFs, 9005u, 0u, false);

        CheckEq("Budget expiry returns JoinIpcFailed", expired.message, lss_launcher::JoinIpcFailed);
        CheckEq("Budget expiry status is Warning",
                static_cast<unsigned>(expired.kind), static_cast<unsigned>(lss_launcher::LauncherStatus::Warning));
        CheckEq("Issued exactly 2 probes within 4500ms budget", budget.recorded_timeouts.size(), size_t{2u});
        CheckEq("First probe received full 4000ms timeout", budget.recorded_timeouts[0], 4000u);
        CheckEq("Second probe clamped timeout to remaining 1000ms", budget.recorded_timeouts[1], 1000u);
        CheckEq("No trailing sleep after budget exhausted", budget.recorded_sleeps.size(), size_t{1u});
        CheckEq("Zero PID fails closed with JoinIpcFailed", zero_pid.message, lss_launcher::JoinIpcFailed);
        CheckEq("Zero lobby ID fails closed with JoinIpcFailed", zero_lobby.message, lss_launcher::JoinIpcFailed);
    });
}

struct DelayedCancelArg {
    std::atomic<bool>* flag;
    DWORD delay_ms;
};

DWORD WINAPI DelayedCancelThreadProc(LPVOID raw) {
    const auto* arg = static_cast<const DelayedCancelArg*>(raw);
    Sleep(arg->delay_ms);
    arg->flag->store(true, std::memory_order_release);
    return 0u;
}

TEST(LauncherJoinStateMachineTest, LaunchWaitHelpersAbortPromptlyOnShutdownCancel) {
    allure::test()
        .name("Launcher game-process and window-placement wait helpers abort promptly on shutdown cancellation")
        .description(
            "When the user closes the launcher during a stalled 180-second Steam launch or 30-second window "
            "placement wait, `WindowClosing` sets `shutdown_requested` and joins the worker thread. Both "
            "`PollLaunchWaitUntil` (used by `FindVerifiedGameProcess` / `MoveGameWindowToDisplay`) and "
            "`SleepLaunchWaitCancellable` must exit promptly rather than blocking until budget expiry.\n\n"
            "This test verifies that:\n\n"
            "1. a pre-cancelled flag aborts `PollLaunchWaitUntil` with zero polls and `SleepLaunchWaitCancellable` immediately;\n"
            "2. setting `cancel = true` from another thread aborts a 180s poll wait and a 30s sleep in well under 1 second;\n"
            "3. normal completion and short timeout paths still return `Completed` and `TimedOut` cleanly.\n\n"
            "**Technical terms:**\n\n"
            "1. `PollLaunchWaitUntil` — shared cancel-aware wait loop driving `FindVerifiedGameProcess` and `MoveGameWindowToDisplay`.\n"
            "2. `SleepLaunchWaitCancellable` — bounded-slice sleep primitive used for post-move window confirmation delays.")
        .epic("Lobby Invite Links")
        .feature("Launcher URI Handling & IPC Join")
        .story("Prompt launcher shutdown cancellation during Steam launch wait")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-launcher")
        .severity("critical")
        .tag("cpp")
        .tag("launcher")
        .tag("invite-links");

    allure::step("Verify pre-cancelled wait exits immediately with zero poll calls", [&]() {
        std::atomic<bool> cancel{true};
        unsigned polls = 0u;
        const auto outcome = lss_launcher::PollLaunchWaitUntil(
            lss_launcher::kFinalStandGameWaitSeconds * 1000u, 5u, &cancel, [&]() {
                ++polls;
                return false;
            });
        const bool slept = lss_launcher::SleepLaunchWaitCancellable(30000u, &cancel);

        CheckEq("Pre-cancelled PollLaunchWaitUntil returns Cancelled",
                static_cast<unsigned>(outcome),
                static_cast<unsigned>(lss_launcher::CancellableWaitOutcome::Cancelled));
        CheckEq("Pre-cancelled PollLaunchWaitUntil performs 0 polls", polls, 0u);
        CheckFalse("Pre-cancelled SleepLaunchWaitCancellable returns false", slept);
    });

    allure::step("Verify concurrent shutdown cancel aborts a 180s wait and 30s sleep promptly", [&]() {
        std::atomic<bool> poll_cancel{false};
        DelayedCancelArg poll_arg{&poll_cancel, 40u};
        HANDLE poll_thread = CreateThread(nullptr, 0u, &DelayedCancelThreadProc, &poll_arg, 0u, nullptr);
        ASSERT_NE(poll_thread, nullptr);
        const ULONGLONG poll_start = GetTickCount64();
        const auto poll_outcome = lss_launcher::PollLaunchWaitUntil(
            lss_launcher::kFinalStandGameWaitSeconds * 1000u, 5u, &poll_cancel, []() {
                return false;
            });
        const ULONGLONG poll_elapsed = GetTickCount64() - poll_start;
        WaitForSingleObject(poll_thread, 5000u);
        CloseHandle(poll_thread);

        std::atomic<bool> sleep_cancel{false};
        DelayedCancelArg sleep_arg{&sleep_cancel, 40u};
        HANDLE sleep_thread = CreateThread(nullptr, 0u, &DelayedCancelThreadProc, &sleep_arg, 0u, nullptr);
        ASSERT_NE(sleep_thread, nullptr);
        const ULONGLONG sleep_start = GetTickCount64();
        const bool sleep_completed = lss_launcher::SleepLaunchWaitCancellable(30000u, &sleep_cancel);
        const ULONGLONG sleep_elapsed = GetTickCount64() - sleep_start;
        WaitForSingleObject(sleep_thread, 5000u);
        CloseHandle(sleep_thread);

        std::ostringstream oss;
        oss << "{\n"
            << "  \"poll_elapsed_ms\": " << poll_elapsed << ",\n"
            << "  \"sleep_elapsed_ms\": " << sleep_elapsed << "\n"
            << "}";
        AttachJson("Concurrent launch-wait cancellation latencies", oss.str());

        CheckEq("Concurrent cancel returns Cancelled from 180s poll loop",
                static_cast<unsigned>(poll_outcome),
                static_cast<unsigned>(lss_launcher::CancellableWaitOutcome::Cancelled));
        CheckTrue("180s poll loop aborted in under 1000ms", poll_elapsed < 1000u);
        CheckFalse("Concurrent cancel returns false from 30s sleep", sleep_completed);
        CheckTrue("30s sleep aborted in under 1000ms", sleep_elapsed < 1000u);
    });

    allure::step("Verify non-cancelled Completed and TimedOut outcomes remain intact", [&]() {
        std::atomic<bool> cancel{false};
        unsigned polls = 0u;
        const auto completed = lss_launcher::PollLaunchWaitUntil(1000u, 5u, &cancel, [&]() {
            return ++polls >= 2u;
        });
        const auto timed_out = lss_launcher::PollLaunchWaitUntil(25u, 5u, &cancel, []() {
            return false;
        });

        CheckEq("Satisfied predicate returns Completed",
                static_cast<unsigned>(completed),
                static_cast<unsigned>(lss_launcher::CancellableWaitOutcome::Completed));
        CheckEq("Predicate ran twice before completing", polls, 2u);
        CheckEq("Expired wait returns TimedOut",
                static_cast<unsigned>(timed_out),
                static_cast<unsigned>(lss_launcher::CancellableWaitOutcome::TimedOut));
    });
}

} // namespace
