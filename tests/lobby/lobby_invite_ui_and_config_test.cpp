#include "tests/support/allure_test_helpers.h"
#include "../../src/adapters/dow2/ui/controls/native_message_box.h"
#include "../../src/core/model/rules/last_stand_settings.h"
#include "../../src/core/network/lobby_invite_link.h"
#include "../../src/storage/config/lobby_invite_base_url.h"
#include "../../src/storage/config/settings_codec.h"
#include "../../src/ui/lobby/lobby_invite_ui_state.h"
#include "../../src/variants/lssfs/runtime/final_stand_settings.h"

#include <windows.h>

#include <cstdint>
#include <cstring>
#include <ostream>
#include <sstream>
#include <string>

namespace {

using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckTrue;
using lss::test::JsonEscape;
using lss::ui::ComputeLobbyCopyLinkVisibility;
using lss::ui::ComputePromotedAiSlotsOnGuestArrival;
using lss::ui::EffectiveHostPauseState;
using lss::ui::LobbyCopyLinkCopiedTracker;
using lss::ui::LobbyCopyLinkVisibility;
using lss::ui::PromotedAiSlots;
using lss::ui::ResolveEffectivePauseStateOnGuestArrival;
using lss::ui::ResolveHostModeOnGuestArrival;
using lss_network::DefaultLobbyInviteBaseUrl;
using lss_network::FormatShareableLobbyInviteW;
using lss_network::InviteModTarget;
using lss_network::LobbyInvitePauseInput;
using lss_network::ShouldPauseLobbyInviteId;

struct VisibilityCase {
    const char* label;
    bool is_host;
    bool readiness_ok;
    bool modal_editor_active;
    bool busy_or_searching;
    bool is_ai_mode;
    bool is_solo_mode;
    bool is_vanilla_or_fs_mode;
    int member_count;
    bool slot0_open;
    bool slot1_open;
    bool want_show1;
    bool want_show2;
};

void PrintTo(const VisibilityCase& c, std::ostream* os) {
    *os << c.label;
}

class CopyLinkVisibilityParamTest : public ::testing::TestWithParam<VisibilityCase> {};

TEST_P(CopyLinkVisibilityParamTest, ComputesExpectedRowVisibility) {
    const VisibilityCase& tc = GetParam();
    allure::test()
        .name(std::string("Copy Lobby Link row visibility: ") + tc.label)
        .description(
            "In the Last Stand and Final Stand lobbies, the small Copy Lobby Link button must "
            "appear only on rows that can actually accept a joining friend right now, and must "
            "disappear for guests, SOLO mode, full parties, modal editors, or busy states.\n\n"
            "This test verifies that:\n\n"
            "1. `ComputeLobbyCopyLinkVisibility` returns the exact expected visibility pair "
            "(`show1`, `show2`) for this lobby state.\n\n"
            "**Technical terms:**\n\n"
            "1. `show1` / `show2` — boolean visibility flags passed to `Receive_SetLssCopyLinkState` "
            "for Row 2 (`ai1copylink_btn`) and Row 3 (`ai2copylink_btn`).\n"
            "2. `readiness_ok` — host Steam lobby and compatibility-identity readiness gate.")
        .epic("Lobby Invite Links")
        .feature("In-Game Share Button State")
        .story("Row Visibility Rules Across AI, Vanilla/Final Stand, and SOLO Modes")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp")
        .tag("lobby")
        .tag("invite-links")
        .parameter("scenario", tc.label)
        .parameter("member_count", std::to_string(tc.member_count))
        .parameter("expected_show1", tc.want_show1 ? "true" : "false")
        .parameter("expected_show2", tc.want_show2 ? "true" : "false")
        .hiddenParameter("value", ::testing::PrintToString(tc));

    LobbyCopyLinkVisibility actual{};
    allure::step("Evaluate ComputeLobbyCopyLinkVisibility for scenario", [&] {
        actual = ComputeLobbyCopyLinkVisibility(
            tc.is_host,
            tc.readiness_ok,
            tc.modal_editor_active,
            tc.busy_or_searching,
            tc.is_ai_mode,
            tc.is_solo_mode,
            tc.is_vanilla_or_fs_mode,
            tc.member_count,
            tc.slot0_open,
            tc.slot1_open);
        std::ostringstream json;
        json << "{\"scenario\":\"" << JsonEscape(tc.label)
             << "\",\"is_host\":" << (tc.is_host ? "true" : "false")
             << ",\"readiness_ok\":" << (tc.readiness_ok ? "true" : "false")
             << ",\"modal_editor_active\":" << (tc.modal_editor_active ? "true" : "false")
             << ",\"busy_or_searching\":" << (tc.busy_or_searching ? "true" : "false")
             << ",\"is_ai_mode\":" << (tc.is_ai_mode ? "true" : "false")
             << ",\"is_solo_mode\":" << (tc.is_solo_mode ? "true" : "false")
             << ",\"is_vanilla_or_fs_mode\":" << (tc.is_vanilla_or_fs_mode ? "true" : "false")
             << ",\"member_count\":" << tc.member_count
             << ",\"slot0_open\":" << (tc.slot0_open ? "true" : "false")
             << ",\"slot1_open\":" << (tc.slot1_open ? "true" : "false")
             << ",\"actual_show1\":" << (actual.show1 ? "true" : "false")
             << ",\"actual_show2\":" << (actual.show2 ? "true" : "false")
             << "}";
        AttachJson("Copy-link visibility evaluation", json.str());
    });

    allure::step("Verify Row 2 and Row 3 button visibility", [&] {
        CheckEq("Row 2 show1 matches expected", actual.show1, tc.want_show1);
        CheckEq("Row 3 show2 matches expected", actual.show2, tc.want_show2);
    });
}

INSTANTIATE_TEST_SUITE_P(
    LobbyShareVisibilityMatrix,
    CopyLinkVisibilityParamTest,
    ::testing::Values(
        VisibilityCase{"AI 1-human OPEN+RANDOM shows Row 2 only", true, true, false, false, true, false, false, 1, true, false, true, false},
        VisibilityCase{"AI 1-human RANDOM+OPEN shows Row 3 only", true, true, false, false, true, false, false, 1, false, true, false, true},
        VisibilityCase{"AI 1-human OPEN+OPEN shows both rows", true, true, false, false, true, false, false, 1, true, true, true, true},
        VisibilityCase{"AI 1-human RANDOM+CUSTOM hides both rows", true, true, false, false, true, false, false, 1, false, false, false, false},
        VisibilityCase{"AI 2-human OPEN+OPEN shows Row 3 only", true, true, false, false, true, false, false, 2, true, true, false, true},
        VisibilityCase{"AI 2-human OPEN+RANDOM hides both rows", true, true, false, false, true, false, false, 2, true, false, false, false},
        VisibilityCase{"AI 2-human CUSTOM+OPEN hides both rows", true, true, false, false, true, false, false, 2, false, true, false, false},
        VisibilityCase{"AI 3-human party hides both rows", true, true, false, false, true, false, false, 3, true, true, false, false},
        VisibilityCase{"VANILLA/FS 1-human shows both Invite Friend rows", true, true, false, false, false, false, true, 1, false, false, true, true},
        VisibilityCase{"VANILLA/FS 2-human shows Row 3 Invite Friend only", true, true, false, false, false, false, true, 2, false, false, false, true},
        VisibilityCase{"VANILLA/FS 3-human full party hides both rows", true, true, false, false, false, false, true, 3, false, false, false, false},
        VisibilityCase{"SOLO mode hides both rows", true, true, false, false, false, true, false, 1, true, true, false, false},
        VisibilityCase{"Guest VANILLA/FS 2-human ready shows Row 3 Share button", false, true, false, false, false, false, true, 2, true, true, false, true},
        VisibilityCase{"Guest AI 2-human OPEN+OPEN shows Row 3 Share button", false, true, false, false, true, false, false, 2, true, true, false, true},
        VisibilityCase{"Guest AI 2-human OPEN+CUSTOM hides Share buttons", false, true, false, false, true, false, false, 2, true, false, false, false},
        VisibilityCase{"Guest AI 3-human OPEN+OPEN hides Share buttons", false, true, false, false, true, false, false, 3, true, true, false, false},
        VisibilityCase{"Guest unready hides Share buttons", false, false, false, false, false, false, true, 2, true, true, false, false},
        VisibilityCase{"Guest modal editor active hides Share buttons", false, true, true, false, false, false, true, 2, true, true, false, false},
        VisibilityCase{"Guest busy or starting hides Share buttons", false, true, false, true, false, false, true, 2, true, true, false, false},
        VisibilityCase{"Unready Steam lobby hides share buttons", true, false, false, false, false, false, true, 1, true, true, false, false},
        VisibilityCase{"Active modal hero or wargear editor hides share buttons", true, true, true, false, true, false, false, 1, true, true, false, false},
        VisibilityCase{"Busy or matchmaking search hides share buttons", true, true, false, true, false, false, true, 1, true, true, false, false},
        VisibilityCase{"Zero member count hides share buttons", true, true, false, false, false, false, true, 0, true, true, false, false},
        VisibilityCase{"Contradictory AI and VANILLA flags fail closed", true, true, false, false, true, false, true, 1, true, true, false, false}));

TEST(LobbyInviteUiStateTest, CopiedFeedbackTrackerHandlesDurationWraparoundAndReset) {
    allure::test()
        .name("Copied feedback tracker holds 1800 ms feedback cleanly across tick wraparound and reset")
        .description(
            "After a host clicks Copy Lobby Link, the button swaps to a temporary green checkmark "
            "tooltip for 1800 ms without leaking stale state across lobby hides or party changes.\n\n"
            "This test verifies that:\n\n"
            "1. arming Row 2 keeps `IsCopied(0)` true through `now + 1799` and expires at `now + 1800`;\n"
            "2. Row 2 and Row 3 timers remain independent;\n"
            "3. 32-bit `GetTickCount()` wraparound across `0xFFFFFFFF` preserves exact duration;\n"
            "4. `Reset()` immediately clears both rows.\n\n"
            "**Technical terms:**\n\n"
            "1. `LobbyCopyLinkCopiedTracker` — wrap-safe 1800 ms copied-feedback state tracker.\n"
            "2. `kCopiedDurationMs` — default transient copied-feedback duration (`1800` ms).")
        .epic("Lobby Invite Links")
        .feature("In-Game Share Button State")
        .story("Transient Copied Feedback Timer")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("normal")
        .tag("cpp")
        .tag("lobby");

    LobbyCopyLinkCopiedTracker tracker{};
    allure::step("Verify initial state and 1800 ms lifetime on Row 2", [&] {
        CheckFalse("Row 2 initially not copied", tracker.IsCopied(0u, 1000u));
        CheckFalse("Row 3 initially not copied", tracker.IsCopied(1u, 1000u));
        tracker.Arm(0u, 1000u);
        CheckTrue("Row 2 copied immediately after arm", tracker.IsCopied(0u, 1000u));
        CheckTrue("Row 2 still copied at +1799 ms", tracker.IsCopied(0u, 2799u));
        CheckFalse("Row 3 stays unaffected", tracker.IsCopied(1u, 2799u));
        CheckFalse("Row 2 expires at +1800 ms", tracker.IsCopied(0u, 2800u));
    });

    allure::step("Verify 32-bit tick wraparound and explicit Reset", [&] {
        const uint32_t near_wrap = 0xFFFFFC00u;
        tracker.Arm(1u, near_wrap);
        const uint32_t after_wrap = near_wrap + 1500u;
        const uint32_t expired_after_wrap = near_wrap + LobbyCopyLinkCopiedTracker::kCopiedDurationMs;
        CheckTrue("Row 3 remains active across 32-bit wrap", tracker.IsCopied(1u, after_wrap));
        CheckTrue("AnyActive reports true before expiry", tracker.AnyActive(after_wrap));
        CheckFalse("Row 3 expires after wrap", tracker.IsCopied(1u, expired_after_wrap));

        tracker.Arm(0u, 5000u);
        tracker.Arm(1u, 5000u);
        tracker.Reset();
        CheckFalse("Reset clears Row 2", tracker.IsCopied(0u, 5000u));
        CheckFalse("Reset clears Row 3", tracker.IsCopied(1u, 5000u));
    });
}

TEST(LobbyInviteConfigTest, DevBaseUrlOverrideNormalizesAndIsGatedOffInReleaseProfile) {
    allure::test()
        .name("Dev-only LobbyInviteBaseUrl normalizes HTTP(S) URLs and is strictly gated off in release profile")
        .description(
            "Developers testing bounce pages on localhost or staging need an opt-in base URL override, "
            "while shipped release builds must ignore any custom override and stay pinned to defaults.\n\n"
            "This test verifies that:\n\n"
            "1. release builds (`development_profile_enabled = false`) ignore valid overrides and return `DefaultLobbyInviteBaseUrl`;\n"
            "2. development builds strip trailing slashes and append `/join/lss` or `/join/lssfs` unless `/join/` is already present;\n"
            "3. unsafe schemes, fragments, queries, spaces, and oversized URLs are rejected;\n"
            "4. `FormatShareableLobbyInviteW` pairs the resolved base URL with `#<8hex>`.\n\n"
            "**Technical terms:**\n\n"
            "1. `ResolveLobbyInviteBaseUrl` — config resolver gating `LobbyInviteBaseUrl` behind `LSS_ENABLE_DEVELOPMENT_PROFILE`.\n"
            "2. `IsValidLobbyInviteBaseUrlOverride` — strict ASCII `http://` / `https://` validator.")
        .epic("Lobby Invite Links")
        .feature("Storage & Development Override Gating")
        .story("Release-Safe Base URL Resolution")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp")
        .tag("storage")
        .tag("security");

    allure::step("Verify release profile ignores dev overrides", [&] {
        const std::string expected_lss(DefaultLobbyInviteBaseUrl(InviteModTarget::kLss));
        const std::string expected_fs(DefaultLobbyInviteBaseUrl(InviteModTarget::kLssFs));
        CheckEq("Release LSS ignores localhost override",
                lss::ResolveLobbyInviteBaseUrl(InviteModTarget::kLss, "http://127.0.0.1:8080", false),
                expected_lss);
        CheckEq("Release LSSFS ignores staging override",
                lss::ResolveLobbyInviteBaseUrl(InviteModTarget::kLssFs, "https://staging.example.com/join/lssfs", false),
                expected_fs);
    });

    allure::step("Verify development profile normalization for LSS and LSSFS", [&] {
        const std::string lss_root = lss::ResolveLobbyInviteBaseUrl(
            InviteModTarget::kLss, "http://127.0.0.1:8080", true);
        const std::string fs_slash = lss::ResolveLobbyInviteBaseUrl(
            InviteModTarget::kLssFs, "https://staging.example.com///", true);
        const std::string lss_join_only = lss::ResolveLobbyInviteBaseUrl(
            InviteModTarget::kLss, "https://staging.example.com/join/", true);
        const std::string fs_existing = lss::ResolveLobbyInviteBaseUrl(
            InviteModTarget::kLssFs, "https://staging.example.com/join/lssfs/", true);
        const std::string custom_subpath = lss::ResolveLobbyInviteBaseUrl(
            InviteModTarget::kLss, "https://staging.example.com/dow2/join/custom/", true);

        AttachJson(
            "Normalized development invite base URLs",
            std::string("{\"lss_root\":\"") + JsonEscape(lss_root) +
                "\",\"fs_slash\":\"" + JsonEscape(fs_slash) +
                "\",\"lss_join_only\":\"" + JsonEscape(lss_join_only) +
                "\",\"fs_existing\":\"" + JsonEscape(fs_existing) +
                "\",\"custom_subpath\":\"" + JsonEscape(custom_subpath) + "\"}");

        CheckEq("Bare host appends /join/lss", lss_root, "http://127.0.0.1:8080/join/lss");
        CheckEq("Trailing slashes stripped before /join/lssfs", fs_slash, "https://staging.example.com/join/lssfs");
        CheckEq("Trailing /join/ appends mod slug without duplicating /join/", lss_join_only, "https://staging.example.com/join/lss");
        CheckEq("Existing /join/lssfs/ preserved without trailing slash", fs_existing, "https://staging.example.com/join/lssfs");
        CheckEq("Existing /join/ subpath preserved", custom_subpath, "https://staging.example.com/dow2/join/custom");

        const std::wstring base_w = lss::ResolveLobbyInviteBaseUrlW(
            InviteModTarget::kLss, "https://staging.example.com", true);
        CheckEq("Formatted shareable invite joins base URL and #8hex",
                FormatShareableLobbyInviteW(InviteModTarget::kLss, 0x00ABCDEFu, base_w),
                std::wstring(L"https://staging.example.com/join/lss#00abcdef"));
    });

    allure::step("Verify malformed or dangerous overrides are rejected", [&] {
        const char* invalid_inputs[] = {
            "",
            "javascript:alert(1)",
            "dow2lss://join/12345678",
            "ftp://example.com",
            "http://",
            "https:///join/lss",
            "http://bad host/join/lss",
            "https://example.com/join/lss#12345678",
            "https://example.com/join/lss?x=1",
            "https://example.com/join\"bad",
        };
        const std::string fallback_lss(DefaultLobbyInviteBaseUrl(InviteModTarget::kLss));
        for (const char* bad : invalid_inputs) {
            CheckFalse(std::string("Reject invalid override: ") + bad,
                       lss::IsValidLobbyInviteBaseUrlOverride(bad));
            CheckEq(std::string("Fallback to default for invalid override: ") + bad,
                    lss::ResolveLobbyInviteBaseUrl(InviteModTarget::kLss, bad, true),
                    fallback_lss);
        }
        const std::string too_long = std::string("https://example.com/") + std::string(120u, 'a');
        CheckFalse("Reject override exceeding 127-byte storage buffer",
                   lss::IsValidLobbyInviteBaseUrlOverride(too_long));
    });
}

TEST(LobbyInviteConfigTest, LssAndLssFsSettingsPreserveDevBaseUrlWithoutAlteringReleaseOutput) {
    allure::test()
        .name("LSS.ini and LSSFS.ini preserve LobbyInviteBaseUrl across saves while omitting it in release defaults")
        .description(
            "Saving lobby changes must preserve a developer's optional `LobbyInviteBaseUrl` setting "
            "without adding extra keys or altering byte layout for normal release players.\n\n"
            "This test verifies that:\n\n"
            "1. `LSS` `WriteV1` omits `LobbyInviteBaseUrl` when empty and `ReadV1` reports zero defaulted fields;\n"
            "2. `LSS` `ReadV1` / `ValidateUpdate` / `WriteV1` preserve a valid `LobbyInviteBaseUrl` and reject invalid values;\n"
            "3. `LSSFS` `SaveFinalStandSettings` / `LoadFinalStandSettings` omit `[diagnostics]` when empty and preserve `LobbyInviteBaseUrl` across mode edits.\n\n"
            "**Technical terms:**\n\n"
            "1. `ReadV1` / `WriteV1` — canonical `LSS.ini` serializer and parser in `settings_codec.cpp`.\n"
            "2. `LoadFinalStandSettings` / `SaveFinalStandSettings` — atomic `LSSFS.ini` storage helpers.")
        .epic("Lobby Invite Links")
        .feature("Storage & Development Override Gating")
        .story("INI Round-Trip Preservation for LSS and LSSFS")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp")
        .tag("storage");

    allure::step("Verify LSS.ini release output omits LobbyInviteBaseUrl and preserves valid dev overrides", [&] {
        const lss::LastStandSettings defaults = lss::DefaultLastStandSettings(lss::SETTINGS_RELEASE);
        unsigned char buf[4096] = {};
        unsigned written = 0u;
        CheckTrue("WriteV1 succeeds for release defaults",
                  lss::settings_detail::WriteV1(defaults, buf, sizeof(buf), &written));
        const std::string release_ini(reinterpret_cast<const char*>(buf), written);
        CheckTrue("Release LSS.ini omits LobbyInviteBaseUrl key",
                  release_ini.find("LobbyInviteBaseUrl") == std::string::npos);

        lss::LastStandSettings parsed{};
        lss::SettingsReport report{};
        CheckEq("ReadV1 succeeds on release LSS.ini",
                lss::settings_detail::ReadV1(buf, written, nullptr, &parsed, &report),
                lss::CONFIG_OK);
        CheckEq("Release LSS.ini has zero defaulted fields", report.defaulted_fields, 0u);
        CheckEq("Parsed lobby_invite_base_url is empty",
                std::string(parsed.diagnostics.lobby_invite_base_url), std::string(""));

        lss::LastStandSettings dev = defaults;
        dev.game_mode = LSS_MODE_AI;
        std::strcpy(dev.diagnostics.lobby_invite_base_url, "http://127.0.0.1:8080");
        CheckEq("ValidateUpdate accepts valid LobbyInviteBaseUrl",
                lss::settings_detail::ValidateUpdate(&dev, &defaults, nullptr, &report),
                lss::CONFIG_OK);
        written = 0u;
        CheckTrue("WriteV1 succeeds with LobbyInviteBaseUrl",
                  lss::settings_detail::WriteV1(dev, buf, sizeof(buf), &written));
        const std::string dev_ini(reinterpret_cast<const char*>(buf), written);
        CheckTrue("Dev LSS.ini emits LobbyInviteBaseUrl line",
                  dev_ini.find("LobbyInviteBaseUrl=http://127.0.0.1:8080\n") != std::string::npos);

        lss::LastStandSettings roundtrip{};
        CheckEq("ReadV1 reloads dev LSS.ini cleanly",
                lss::settings_detail::ReadV1(buf, written, nullptr, &roundtrip, &report),
                lss::CONFIG_OK);
        CheckEq("Reloaded dev LSS.ini has zero defaulted fields", report.defaulted_fields, 0u);
        CheckEq("Reloaded LSS.ini preserves LobbyInviteBaseUrl",
                std::string(roundtrip.diagnostics.lobby_invite_base_url),
                std::string("http://127.0.0.1:8080"));
        CheckEq("Reloaded LSS.ini preserves game_mode", roundtrip.game_mode, LSS_MODE_AI);

        lss::LastStandSettings invalid_update = defaults;
        std::strcpy(invalid_update.diagnostics.lobby_invite_base_url, "ftp://not-http");
        CheckEq("ValidateUpdate rejects non-HTTP(S) LobbyInviteBaseUrl",
                lss::settings_detail::ValidateUpdate(&invalid_update, &defaults, nullptr, &report),
                lss::CONFIG_INVALID_UPDATE);
    });

    allure::step("Verify LSSFS.ini omits [diagnostics] by default and preserves valid dev overrides", [&] {
        wchar_t cwd[MAX_PATH] = {};
        const DWORD cwd_len = GetCurrentDirectoryW(ARRAYSIZE(cwd), cwd);
        CheckTrue("Current test working directory resolved", cwd_len > 0u && cwd_len < ARRAYSIZE(cwd));
        const std::wstring ini_path = std::wstring(cwd) + L"\\lssfs_invite_url_test_" +
                                      std::to_wstring(GetCurrentProcessId()) + L"_" +
                                      std::to_wstring(GetTickCount()) + L".ini";
        DeleteFileW(ini_path.c_str());

        lss::final_stand::FinalStandSettings rel = lss::final_stand::DefaultFinalStandSettings();
        rel.loadStatus = lss::final_stand::FinalStandSettingsStatus::Missing;
        CheckEq("SaveFinalStandSettings succeeds for release defaults",
                lss::final_stand::SaveFinalStandSettings(ini_path.c_str(), rel),
                lss::final_stand::FinalStandSettingsStatus::Ok);

        HANDLE f = CreateFileW(ini_path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        CheckTrue("Saved LSSFS.ini readable", f != INVALID_HANDLE_VALUE);
        char raw[2048] = {};
        DWORD got = 0u;
        if (f != INVALID_HANDLE_VALUE) {
            (void)ReadFile(f, raw, sizeof(raw) - 1u, &got, nullptr);
            CloseHandle(f);
        }
        const std::string release_fs_ini(raw, got);
        CheckTrue("Release LSSFS.ini omits [diagnostics] section",
                  release_fs_ini.find("[diagnostics]") == std::string::npos);

        lss::final_stand::FinalStandSettings dev = rel;
        dev.loadStatus = lss::final_stand::FinalStandSettingsStatus::Ok;
        dev.mode = LSS_MODE_AI;
        std::strcpy(dev.lobbyInviteBaseUrl, "https://staging.example.com");
        CheckEq("SaveFinalStandSettings succeeds with valid LobbyInviteBaseUrl",
                lss::final_stand::SaveFinalStandSettings(ini_path.c_str(), dev),
                lss::final_stand::FinalStandSettingsStatus::Ok);

        lss::final_stand::FinalStandSettings loaded{};
        CheckEq("LoadFinalStandSettings reloads LSSFS.ini cleanly",
                lss::final_stand::LoadFinalStandSettings(ini_path.c_str(), &loaded),
                lss::final_stand::FinalStandSettingsStatus::Ok);
        CheckEq("Reloaded LSSFS.ini preserves mode", loaded.mode, LSS_MODE_AI);
        CheckEq("Reloaded LSSFS.ini preserves LobbyInviteBaseUrl",
                std::string(loaded.lobbyInviteBaseUrl),
                std::string("https://staging.example.com"));

        lss::final_stand::FinalStandSettings bad = loaded;
        std::strcpy(bad.lobbyInviteBaseUrl, "javascript:alert(1)");
        CheckEq("SaveFinalStandSettings rejects invalid LobbyInviteBaseUrl",
                lss::final_stand::SaveFinalStandSettings(ini_path.c_str(), bad),
                lss::final_stand::FinalStandSettingsStatus::InvalidArgument);

        DeleteFileW(ini_path.c_str());
    });
}

TEST(NativeMessageBoxTest, StaleInvitePopupControllerDefersInEditorDiscardsInMatchAndFailsClosed) {
    allure::test()
        .name("Stale-link popup dispatcher defers during editors, discards in-match, fires once when idle, and pins fail closed")
        .description(
            "When a player clicks an expired or full lobby invite link, the game should display a "
            "native non-blocking Scaleform OK dialog on the UI thread without interrupting an active "
            "match or hero/wargear editing session.\n\n"
            "This test verifies that:\n\n"
            "1. no pending stale error produces `kNone` without invoking the popup callback;\n"
            "2. an active modal editor defers the popup without losing the pending error, then displays it once closed;\n"
            "3. an active match discards a late stale-invite error rather than popping up mid-game;\n"
            "4. `NativeOkMessageBoxPinsOk(0)` and `ShowNativeOkMessageBox(0, ...)` fail closed outside `DOW2.exe`.\n\n"
            "**Technical terms:**\n\n"
            "1. `PollStaleInvitePopup` — UI-thread coordinator connecting `ConsumePendingStaleInviteError` to `ShowNativeOkMessageBox`.\n"
            "2. `ShowNativeOkMessageBox` — pinned `DOW2.exe` Scaleform `message_box` OK dialog adapter.")
        .epic("Lobby Invite Links")
        .feature("Stale-Link Feedback Popup")
        .story("UI-Thread Popup Trigger & Guard Policies")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp")
        .tag("ui");

    struct FakePopupEnv {
        int pending_error = 0;
        bool in_match = false;
        bool editor_active = false;
        bool popup_ok = true;
        int show_calls = 0;
        int last_shown_error = 0;
    };

    auto make_ports = [](FakePopupEnv& env) {
        lss::dow2::StaleInvitePopupPorts p{};
        p.context = &env;
        p.consume_error = [](void* ctx, int* out) -> bool {
            auto* e = static_cast<FakePopupEnv*>(ctx);
            if (e->pending_error == 0) return false;
            if (out) *out = e->pending_error;
            e->pending_error = 0;
            return true;
        };
        p.is_in_match = [](void* ctx) -> bool {
            return static_cast<FakePopupEnv*>(ctx)->in_match;
        };
        p.is_modal_editor_active = [](void* ctx) -> bool {
            return static_cast<FakePopupEnv*>(ctx)->editor_active;
        };
        p.show_popup = [](void* ctx, int err) -> bool {
            auto* e = static_cast<FakePopupEnv*>(ctx);
            ++e->show_calls;
            e->last_shown_error = err;
            return e->popup_ok;
        };
        return p;
    };

    allure::step("Verify idle no-error poll returns kNone", [&] {
        FakePopupEnv env{};
        int err = -1;
        CheckEq("Idle poll with no error returns kNone",
                lss::dow2::PollStaleInvitePopup(make_ports(env), &err),
                lss::dow2::StaleInvitePopupOutcome::kNone);
        CheckEq("Error code output stays 0", err, 0);
        CheckEq("Popup callback not invoked", env.show_calls, 0);
    });

    allure::step("Verify modal editor defers error without dropping it, then shows once", [&] {
        FakePopupEnv env{};
        env.pending_error = 2;
        env.editor_active = true;
        int err = 0;
        CheckEq("Editor active defers popup",
                lss::dow2::PollStaleInvitePopup(make_ports(env), &err),
                lss::dow2::StaleInvitePopupOutcome::kDeferredEditorActive);
        CheckEq("Pending error retained while deferred", env.pending_error, 2);
        CheckEq("Popup not shown while editor active", env.show_calls, 0);

        env.editor_active = false;
        CheckEq("Closing editor shows popup immediately",
                lss::dow2::PollStaleInvitePopup(make_ports(env), &err),
                lss::dow2::StaleInvitePopupOutcome::kShown);
        CheckEq("Reported error code matches 2", err, 2);
        CheckEq("Popup shown exactly once", env.show_calls, 1);
        CheckEq("Popup received error code 2", env.last_shown_error, 2);
        CheckEq("Second poll returns kNone (one-shot)",
                lss::dow2::PollStaleInvitePopup(make_ports(env), &err),
                lss::dow2::StaleInvitePopupOutcome::kNone);
    });

    allure::step("Verify in-match discards stale error and unavailable popup reports status", [&] {
        FakePopupEnv env{};
        env.pending_error = 5;
        env.in_match = true;
        CheckEq("In-match discards stale invite error",
                lss::dow2::PollStaleInvitePopup(make_ports(env)),
                lss::dow2::StaleInvitePopupOutcome::kDiscardedInMatch);
        CheckEq("Pending error consumed when discarded in-match", env.pending_error, 0);
        CheckEq("Popup not shown during match", env.show_calls, 0);

        env.in_match = false;
        env.pending_error = 2;
        env.popup_ok = false;
        CheckEq("Failed native message box reports kPopupUnavailable",
                lss::dow2::PollStaleInvitePopup(make_ports(env)),
                lss::dow2::StaleInvitePopupOutcome::kPopupUnavailable);
    });

    allure::step("Verify FEMessageBoxManager vtable validation accepts FrontEnd and rejects in-game manager", [&] {
        constexpr unsigned kImageBase = 0x00400000u;
        constexpr unsigned kFePrimary = 0x01090B80u;
        constexpr unsigned kFeSubobject = 0x01090B94u;
        constexpr unsigned kInGamePrimary = 0x0111A014u;
        constexpr unsigned kInGameSubobject = 0x0111A02Cu;
        CheckTrue("Accepts FEMessageBoxManager vtables with non-null sentinel",
                  lss::dow2::IsValidFrontEndMessageBoxManagerVtables(
                      kImageBase, kFePrimary, kFeSubobject, 0x12345678u));
        CheckFalse("Rejects BindingInGameMessageBoxManager vtables in FrontEnd",
                   lss::dow2::IsValidFrontEndMessageBoxManagerVtables(
                       kImageBase, kInGamePrimary, kInGameSubobject, 0x12345678u));
        CheckFalse("Rejects swapped FEMessageBoxManager vtables",
                   lss::dow2::IsValidFrontEndMessageBoxManagerVtables(
                       kImageBase, kFeSubobject, kFePrimary, 0x12345678u));
        CheckFalse("Rejects null queue sentinel",
                   lss::dow2::IsValidFrontEndMessageBoxManagerVtables(
                       kImageBase, kFePrimary, kFeSubobject, 0u));
        CheckFalse("Rejects null image base",
                   lss::dow2::IsValidFrontEndMessageBoxManagerVtables(
                       0u, kFePrimary, kFeSubobject, 0x12345678u));
    });

    allure::step("Verify native DOW2 Scaleform message box adapter fails closed outside game image", [&] {
        CheckFalse("Null image base fails pin check", lss::dow2::NativeOkMessageBoxPinsOk(0u));
        CheckFalse("Null image base fails ShowNativeOkMessageBox",
                   lss::dow2::ShowNativeOkMessageBox(0u, L"Lobby Unavailable", L"Expired link."));
        CheckFalse("Empty title fails ShowNativeOkMessageBox",
                   lss::dow2::ShowNativeOkMessageBox(0x00400000u, L"", L"Expired link."));
        CheckFalse("Null body fails ShowNativeOkMessageBox",
                   lss::dow2::ShowNativeOkMessageBox(0x00400000u, L"Lobby Unavailable", nullptr));
    });
}

const char* GlobalModeLabel(LssGlobalModeV1 mode) {
    switch (mode) {
    case LSS_MODE_VANILLA: return "VANILLA";
    case LSS_MODE_SOLO: return "SOLO";
    case LSS_MODE_AI: return "AI";
    default: return "UNKNOWN";
    }
}

const char* SlotKindLabel(LssSlotKindV1 kind) {
    switch (kind) {
    case LSS_SLOT_EMPTY: return "EMPTY";
    case LSS_SLOT_HUMAN: return "HUMAN";
    case LSS_SLOT_AI_RANDOM: return "RANDOM";
    case LSS_SLOT_AI_CUSTOM: return "CUSTOM";
    case LSS_SLOT_OPEN: return "OPEN";
    default: return "UNKNOWN";
    }
}

struct HostModeArrivalCase {
    const char* label;
    LssGlobalModeV1 current_mode;
    unsigned member_count;
    bool ai_ready;
    LssGlobalModeV1 expected_mode;
};

void PrintTo(const HostModeArrivalCase& c, std::ostream* os) {
    *os << c.label;
}

class HostModeGuestArrivalParamTest : public ::testing::TestWithParam<HostModeArrivalCase> {};

TEST_P(HostModeGuestArrivalParamTest, ResolvesExpectedHostModeOnGuestArrival) {
    const HostModeArrivalCase& tc = GetParam();
    allure::test()
        .name(std::string("Host guest-arrival mode resolution: ") + tc.label)
        .description(
            "When a second or third human joins a host's Last Stand or Final Stand lobby, a host "
            "currently in SOLO mode must step up to AI mode (Variant A) instead of jumping to "
            "VANILLA/FINAL STAND, falling back to VANILLA only if AI open admission is not ready.\n\n"
            "This test verifies that:\n\n"
            "1. `ResolveHostModeOnGuestArrival` transitions `SOLO` to `AI` at 2 or 3 humans when "
            "`ai_ready` is true and falls back to `VANILLA` only when `ai_ready` is false;\n"
            "2. `SOLO` stays `SOLO` when the host is alone (`member_count == 1`), `AI` stays `AI` "
            "for 1..3 humans when ready, and `VANILLA`/`FINAL STAND` never changes.\n\n"
            "**Technical terms:**\n\n"
            "1. `ResolveHostModeOnGuestArrival` — shared pure mode transition rule used by both `LSS` and `LSSFS`.\n"
            "2. `ai_ready` — boolean indicating whether AI multi-human admission is available (`member_count <= 3` in `LSS`, `FinalStandOpenAdmissionReady()` in `LSSFS`).")
        .epic("Lobby Invite Links")
        .feature("Host Guest-Arrival Transitions")
        .story("Variant A SOLO-to-AI Mode Ladder Across LSS and LSSFS")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp")
        .tag("lobby")
        .tag("invite-links")
        .parameter("scenario", tc.label)
        .parameter("current_mode", GlobalModeLabel(tc.current_mode))
        .parameter("member_count", std::to_string(tc.member_count))
        .parameter("ai_ready", tc.ai_ready ? "true" : "false")
        .parameter("expected_mode", GlobalModeLabel(tc.expected_mode))
        .hiddenParameter("value", ::testing::PrintToString(tc));

    LssGlobalModeV1 actual = LSS_MODE_VANILLA;
    allure::step("Resolve host global mode for party occupancy", [&] {
        actual = ResolveHostModeOnGuestArrival(tc.current_mode, tc.member_count, tc.ai_ready);
        std::ostringstream json;
        json << "{\"scenario\":\"" << JsonEscape(tc.label)
             << "\",\"current_mode\":\"" << GlobalModeLabel(tc.current_mode)
             << "\",\"member_count\":" << tc.member_count
             << ",\"ai_ready\":" << (tc.ai_ready ? "true" : "false")
             << ",\"actual_mode\":\"" << GlobalModeLabel(actual)
             << "\",\"expected_mode\":\"" << GlobalModeLabel(tc.expected_mode)
             << "\"}";
        AttachJson("Host mode resolution evaluation", json.str());
    });

    allure::step("Verify resolved global mode matches Variant A contract", [&] {
        CheckEq("Resolved mode matches expected",
                static_cast<unsigned>(actual),
                static_cast<unsigned>(tc.expected_mode));
    });
}

INSTANTIATE_TEST_SUITE_P(
    HostModeGuestArrivalMatrix,
    HostModeGuestArrivalParamTest,
    ::testing::Values(
        HostModeArrivalCase{"SOLO with 2nd human and ai_ready transitions to AI", LSS_MODE_SOLO, 2u, true, LSS_MODE_AI},
        HostModeArrivalCase{"SOLO with 3rd human and ai_ready transitions to AI", LSS_MODE_SOLO, 3u, true, LSS_MODE_AI},
        HostModeArrivalCase{"SOLO with 2nd human falls back to VANILLA only when ai_ready is false", LSS_MODE_SOLO, 2u, false, LSS_MODE_VANILLA},
        HostModeArrivalCase{"SOLO with 3rd human falls back to VANILLA only when ai_ready is false", LSS_MODE_SOLO, 3u, false, LSS_MODE_VANILLA},
        HostModeArrivalCase{"SOLO with host alone stays SOLO when ai_ready is true", LSS_MODE_SOLO, 1u, true, LSS_MODE_SOLO},
        HostModeArrivalCase{"SOLO with host alone stays SOLO even when ai_ready is false", LSS_MODE_SOLO, 1u, false, LSS_MODE_SOLO},
        HostModeArrivalCase{"AI with host alone stays AI when ai_ready is true", LSS_MODE_AI, 1u, true, LSS_MODE_AI},
        HostModeArrivalCase{"AI with 2 humans stays AI when ai_ready is true", LSS_MODE_AI, 2u, true, LSS_MODE_AI},
        HostModeArrivalCase{"AI with 3 humans stays AI when ai_ready is true", LSS_MODE_AI, 3u, true, LSS_MODE_AI},
        HostModeArrivalCase{"AI with 2 humans falls back to VANILLA when ai_ready is false", LSS_MODE_AI, 2u, false, LSS_MODE_VANILLA},
        HostModeArrivalCase{"VANILLA with 1 human stays VANILLA", LSS_MODE_VANILLA, 1u, true, LSS_MODE_VANILLA},
        HostModeArrivalCase{"VANILLA with 2 humans stays VANILLA", LSS_MODE_VANILLA, 2u, true, LSS_MODE_VANILLA},
        HostModeArrivalCase{"VANILLA with 3 humans stays VANILLA", LSS_MODE_VANILLA, 3u, false, LSS_MODE_VANILLA}));

struct PromotedSlotsCase {
    const char* label;
    unsigned member_count;
    LssSlotKindV1 in_slot0;
    LssSlotKindV1 in_slot1;
    LssSlotKindV1 want_slot0;
    LssSlotKindV1 want_slot1;
    bool want_promoted0;
    bool want_promoted1;
};

void PrintTo(const PromotedSlotsCase& c, std::ostream* os) {
    *os << c.label;
}

class PromotedAiSlotsParamTest : public ::testing::TestWithParam<PromotedSlotsCase> {};

TEST_P(PromotedAiSlotsParamTest, PromotesOccupiedAiSlotsWhilePreservingRemainingCompanion) {
    const PromotedSlotsCase& tc = GetParam();
    allure::test()
        .name(std::string("AI slot auto-promotion on guest arrival: ") + tc.label)
        .description(
            "When a second human joins a host whose AI mode has zero OPEN companion slots, Slot 1 "
            "(logical Slot 0) must automatically become OPEN while Slot 2 (logical Slot 1) keeps "
            "its configured companion kind. If Slot 2 is already OPEN, Slot 1 stays preserved, and "
            "three humans promote both companion slots to OPEN.\n\n"
            "This test verifies that:\n\n"
            "1. `ComputePromotedAiSlotsOnGuestArrival` returns the exact post-arrival slot kinds "
            "(`slot0`, `slot1`) and per-slot promotion flags;\n"
            "2. untouched companion slots are never overwritten.\n\n"
            "**Technical terms:**\n\n"
            "1. `ComputePromotedAiSlotsOnGuestArrival` — shared pure AI companion promotion rule.\n"
            "2. `slot0` / `slot1` — logical companion seats (`AI Companion 1` / `AI Companion 2`).")
        .epic("Lobby Invite Links")
        .feature("Host Guest-Arrival Transitions")
        .story("AI Slot Auto-Promotion for 0-OPEN, 1-OPEN, and 3-Human Parties")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp")
        .tag("lobby")
        .tag("invite-links")
        .parameter("scenario", tc.label)
        .parameter("member_count", std::to_string(tc.member_count))
        .parameter("initial_slots", std::string(SlotKindLabel(tc.in_slot0)) + "+" + SlotKindLabel(tc.in_slot1))
        .parameter("expected_slots", std::string(SlotKindLabel(tc.want_slot0)) + "+" + SlotKindLabel(tc.want_slot1))
        .hiddenParameter("value", ::testing::PrintToString(tc));

    PromotedAiSlots actual{};
    allure::step("Compute promoted AI companion slots for party occupancy", [&] {
        actual = ComputePromotedAiSlotsOnGuestArrival(tc.member_count, tc.in_slot0, tc.in_slot1);
        std::ostringstream json;
        json << "{\"scenario\":\"" << JsonEscape(tc.label)
             << "\",\"member_count\":" << tc.member_count
             << ",\"in_slot0\":\"" << SlotKindLabel(tc.in_slot0)
             << "\",\"in_slot1\":\"" << SlotKindLabel(tc.in_slot1)
             << "\",\"out_slot0\":\"" << SlotKindLabel(actual.slot0)
             << "\",\"out_slot1\":\"" << SlotKindLabel(actual.slot1)
             << "\",\"slot0_promoted\":" << (actual.slot0_promoted ? "true" : "false")
             << ",\"slot1_promoted\":" << (actual.slot1_promoted ? "true" : "false")
             << "}";
        AttachJson("Promoted AI slot evaluation", json.str());
    });

    allure::step("Verify resulting slot kinds and promotion flags", [&] {
        CheckEq("Slot 0 kind matches expected",
                static_cast<unsigned>(actual.slot0),
                static_cast<unsigned>(tc.want_slot0));
        CheckEq("Slot 1 kind matches expected",
                static_cast<unsigned>(actual.slot1),
                static_cast<unsigned>(tc.want_slot1));
        CheckEq("Slot 0 promoted flag matches expected", actual.slot0_promoted, tc.want_promoted0);
        CheckEq("Slot 1 promoted flag matches expected", actual.slot1_promoted, tc.want_promoted1);
        CheckEq("Changed helper matches combined promotion flags",
                actual.Changed(), tc.want_promoted0 || tc.want_promoted1);
    });
}

INSTANTIATE_TEST_SUITE_P(
    PromotedAiSlotsMatrix,
    PromotedAiSlotsParamTest,
    ::testing::Values(
        PromotedSlotsCase{"1 human leaves CUSTOM+EMPTY unchanged", 1u, LSS_SLOT_AI_CUSTOM, LSS_SLOT_EMPTY, LSS_SLOT_AI_CUSTOM, LSS_SLOT_EMPTY, false, false},
        PromotedSlotsCase{"1 human leaves CUSTOM+CUSTOM unchanged", 1u, LSS_SLOT_AI_CUSTOM, LSS_SLOT_AI_CUSTOM, LSS_SLOT_AI_CUSTOM, LSS_SLOT_AI_CUSTOM, false, false},
        PromotedSlotsCase{"2 humans with CUSTOM+EMPTY promotes Slot 0 and preserves EMPTY", 2u, LSS_SLOT_AI_CUSTOM, LSS_SLOT_EMPTY, LSS_SLOT_OPEN, LSS_SLOT_EMPTY, true, false},
        PromotedSlotsCase{"2 humans with CUSTOM+RANDOM promotes Slot 0 and preserves RANDOM", 2u, LSS_SLOT_AI_CUSTOM, LSS_SLOT_AI_RANDOM, LSS_SLOT_OPEN, LSS_SLOT_AI_RANDOM, true, false},
        PromotedSlotsCase{"2 humans with CUSTOM+CUSTOM promotes Slot 0 and preserves CUSTOM", 2u, LSS_SLOT_AI_CUSTOM, LSS_SLOT_AI_CUSTOM, LSS_SLOT_OPEN, LSS_SLOT_AI_CUSTOM, true, false},
        PromotedSlotsCase{"2 humans with RANDOM+RANDOM promotes Slot 0 and preserves RANDOM", 2u, LSS_SLOT_AI_RANDOM, LSS_SLOT_AI_RANDOM, LSS_SLOT_OPEN, LSS_SLOT_AI_RANDOM, true, false},
        PromotedSlotsCase{"2 humans with EMPTY+CUSTOM promotes Slot 0 and preserves CUSTOM", 2u, LSS_SLOT_EMPTY, LSS_SLOT_AI_CUSTOM, LSS_SLOT_OPEN, LSS_SLOT_AI_CUSTOM, true, false},
        PromotedSlotsCase{"2 humans with CUSTOM+OPEN preserves CUSTOM and keeps Slot 1 OPEN", 2u, LSS_SLOT_AI_CUSTOM, LSS_SLOT_OPEN, LSS_SLOT_AI_CUSTOM, LSS_SLOT_OPEN, false, false},
        PromotedSlotsCase{"2 humans with OPEN+RANDOM keeps Slot 0 OPEN and preserves RANDOM", 2u, LSS_SLOT_OPEN, LSS_SLOT_AI_RANDOM, LSS_SLOT_OPEN, LSS_SLOT_AI_RANDOM, false, false},
        PromotedSlotsCase{"2 humans with OPEN+OPEN keeps both OPEN unchanged", 2u, LSS_SLOT_OPEN, LSS_SLOT_OPEN, LSS_SLOT_OPEN, LSS_SLOT_OPEN, false, false},
        PromotedSlotsCase{"3 humans with CUSTOM+RANDOM promotes both to OPEN", 3u, LSS_SLOT_AI_CUSTOM, LSS_SLOT_AI_RANDOM, LSS_SLOT_OPEN, LSS_SLOT_OPEN, true, true},
        PromotedSlotsCase{"3 humans with OPEN+CUSTOM promotes only Slot 1 to OPEN", 3u, LSS_SLOT_OPEN, LSS_SLOT_AI_CUSTOM, LSS_SLOT_OPEN, LSS_SLOT_OPEN, false, true},
        PromotedSlotsCase{"3 humans with CUSTOM+OPEN promotes only Slot 0 to OPEN", 3u, LSS_SLOT_AI_CUSTOM, LSS_SLOT_OPEN, LSS_SLOT_OPEN, LSS_SLOT_OPEN, true, false},
        PromotedSlotsCase{"3 humans with OPEN+OPEN keeps both OPEN unchanged", 3u, LSS_SLOT_OPEN, LSS_SLOT_OPEN, LSS_SLOT_OPEN, LSS_SLOT_OPEN, false, false}));

TEST(HostGuestArrivalEditorSafetyTest, ModalEditorReturnAppliesSoloToAiAndSlotPromotionWithoutLosingBuilds) {
    allure::test()
        .name("Returning from host or companion modal editor cleanly applies SOLO-to-AI, slot promotion, and Share visibility")
        .description(
            "If a second human joins while the host is inside the host hero/wargear editor or a "
            "companion hero/wargear editor, Share buttons must remain hidden while the editor is "
            "open, saved hero and companion loadouts must stay intact, and exiting the editor must "
            "immediately apply the SOLO-to-AI transition, Slot 0 OPEN promotion, and updated Share "
            "visibility.\n\n"
            "This test verifies that:\n\n"
            "1. while `modal_editor_active` is true in `SOLO` mode, Share buttons stay hidden and "
            "saved `LSS` and `LSSFS` SOLO/companion builds remain untouched;\n"
            "2. when `modal_editor_active` flips false at 2 humans, `SOLO` resolves to `AI`, "
            "`CUSTOM+RANDOM` promotes to `OPEN+RANDOM`, and Share stays hidden because the single "
            "OPEN seat is occupied;\n"
            "3. if the guest then leaves (`2 -> 1`), the adopted `AI` mode persists (never snapping "
            "back to `SOLO`), Slot 0 remains `OPEN`, and Row 2 Share reappears;\n"
            "4. returning from a companion editor in `AI` with `CUSTOM+CUSTOM` promotes Slot 0 to "
            "`OPEN`, preserves Slot 1 `CUSTOM` and both saved loadouts, shows Row 3 Share if Slot 1 "
            "is later set to `OPEN`, and hides both Share buttons at 3 humans.\n\n"
            "**Technical terms:**\n\n"
            "1. `modal_editor_active` — boolean flag true while any host or companion hero/wargear editor is open.\n"
            "2. `ResolveHostModeOnGuestArrival` — Variant A host mode transition helper.\n"
            "3. `ComputePromotedAiSlotsOnGuestArrival` — AI companion OPEN promotion helper.\n"
            "4. `ComputeLobbyCopyLinkVisibility` — Share button row visibility calculator.")
        .epic("Lobby Invite Links")
        .feature("Host Guest-Arrival Transitions")
        .story("Host and Companion Modal Editor Return Safety")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp")
        .tag("lobby")
        .tag("invite-links");

    allure::step("Simulate 2nd human joining while host is editing a SOLO hero, then closing editor and guest leaving", [&] {
        lss::LastStandSettings lssSettings = lss::DefaultLastStandSettings(lss::SETTINGS_RELEASE);
        lssSettings.game_mode = LSS_MODE_SOLO;
        lssSettings.companions[0].kind = LSS_SLOT_AI_CUSTOM;
        lssSettings.companions[0].level = 14u;
        lssSettings.companions[0].hero_loadouts[lss::HERO_FARSEER].has_loadout = true;
        lssSettings.companions[0].hero_loadouts[lss::HERO_FARSEER].level = 14u;
        lssSettings.companions[1].kind = LSS_SLOT_AI_RANDOM;
        lssSettings.companions[1].random_level = 12u;
        lssSettings.host_profiles.solo[lss::HERO_CAPTAIN].has_loadout = true;
        lssSettings.host_profiles.solo[lss::HERO_CAPTAIN].level = 18u;

        lss::final_stand::FinalStandSettings fsSettings = lss::final_stand::DefaultFinalStandSettings();
        fsSettings.mode = LSS_MODE_SOLO;
        fsSettings.companions[0].kind = LSS_SLOT_AI_CUSTOM;
        fsSettings.companions[1].kind = LSS_SLOT_AI_RANDOM;
        fsSettings.companions[1].level = 12u;
        lss::final_stand::FinalStandHostProfile fsSoloHero = {};
        fsSoloHero.mode = LSS_MODE_SOLO;
        std::strcpy(fsSoloHero.hero, "sbps/captain");
        fsSoloHero.level = 18u;
        CheckTrue("Store LSSFS SOLO host profile before guest arrival",
                  lss::final_stand::StoreFinalStandHostProfile(fsSettings, fsSoloHero));

        const LobbyCopyLinkVisibility visWhileEditing = ComputeLobbyCopyLinkVisibility(
            true, true, true, false, false, true, false, 2, false, false);
        CheckFalse("Row 2 Share hidden while host editor active", visWhileEditing.show1);
        CheckFalse("Row 3 Share hidden while host editor active", visWhileEditing.show2);

        // Editor closes (modal_editor_active: true -> false) with 2 humans in party.
        const LssGlobalModeV1 nextLssMode = ResolveHostModeOnGuestArrival(lssSettings.game_mode, 2u, true);
        const LssGlobalModeV1 nextFsMode = ResolveHostModeOnGuestArrival(fsSettings.mode, 2u, true);
        CheckEq("LSS transitions SOLO to AI on editor return",
                static_cast<unsigned>(nextLssMode), static_cast<unsigned>(LSS_MODE_AI));
        CheckEq("LSSFS transitions SOLO to AI on editor return",
                static_cast<unsigned>(nextFsMode), static_cast<unsigned>(LSS_MODE_AI));
        lssSettings.game_mode = nextLssMode;
        fsSettings.mode = nextFsMode;

        const PromotedAiSlots lssPromoted = ComputePromotedAiSlotsOnGuestArrival(
            2u, lssSettings.companions[0].kind, lssSettings.companions[1].kind);
        const PromotedAiSlots fsPromoted = ComputePromotedAiSlotsOnGuestArrival(
            2u, fsSettings.companions[0].kind, fsSettings.companions[1].kind);
        lssSettings.companions[0].kind = lssPromoted.slot0;
        lssSettings.companions[1].kind = lssPromoted.slot1;
        fsSettings.companions[0].kind = fsPromoted.slot0;
        fsSettings.companions[1].kind = fsPromoted.slot1;

        AttachJson(
            "Post-editor SOLO-to-AI state",
            std::string("{\"lss_mode\":\"") + GlobalModeLabel(lssSettings.game_mode) +
                "\",\"fs_mode\":\"" + GlobalModeLabel(fsSettings.mode) +
                "\",\"slot0\":\"" + SlotKindLabel(lssSettings.companions[0].kind) +
                "\",\"slot1\":\"" + SlotKindLabel(lssSettings.companions[1].kind) +
                "\",\"solo_captain_level\":" + std::to_string(lssSettings.host_profiles.solo[lss::HERO_CAPTAIN].level) +
                ",\"slot0_saved_custom_level\":" + std::to_string(lssSettings.companions[0].level) +
                ",\"slot1_saved_random_level\":" + std::to_string(lssSettings.companions[1].random_level) +
                "}");

        CheckEq("LSS Slot 0 promoted to OPEN",
                static_cast<unsigned>(lssSettings.companions[0].kind), static_cast<unsigned>(LSS_SLOT_OPEN));
        CheckEq("LSS Slot 1 preserved as RANDOM",
                static_cast<unsigned>(lssSettings.companions[1].kind), static_cast<unsigned>(LSS_SLOT_AI_RANDOM));
        CheckEq("LSSFS Slot 0 promoted to OPEN",
                static_cast<unsigned>(fsSettings.companions[0].kind), static_cast<unsigned>(LSS_SLOT_OPEN));
        CheckEq("LSSFS Slot 1 preserved as RANDOM",
                static_cast<unsigned>(fsSettings.companions[1].kind), static_cast<unsigned>(LSS_SLOT_AI_RANDOM));
        CheckEq("Saved LSS SOLO Captain level preserved",
                lssSettings.host_profiles.solo[lss::HERO_CAPTAIN].level, 18u);
        CheckEq("Saved LSS Slot 0 custom level preserved",
                lssSettings.companions[0].level, 14u);
        CheckTrue("Saved LSS Slot 0 Farseer custom loadout preserved",
                  lssSettings.companions[0].hero_loadouts[lss::HERO_FARSEER].has_loadout &&
                      lssSettings.companions[0].hero_loadouts[lss::HERO_FARSEER].level == 14u);
        CheckEq("Saved LSS Slot 1 random level preserved",
                lssSettings.companions[1].random_level, 12u);
        const auto* savedFsSolo = lss::final_stand::FindFinalStandHostProfile(fsSettings, LSS_MODE_SOLO, "sbps/captain");
        CheckTrue("Saved LSSFS SOLO host profile preserved", savedFsSolo != nullptr && savedFsSolo->level == 18u);

        const LobbyCopyLinkVisibility visAtTwoOccupied = ComputeLobbyCopyLinkVisibility(
            true, true, false, false, true, false, false, 2,
            lssSettings.companions[0].kind == LSS_SLOT_OPEN,
            lssSettings.companions[1].kind == LSS_SLOT_OPEN);
        CheckFalse("Row 2 Share hidden while 2nd human fills sole OPEN seat", visAtTwoOccupied.show1);
        CheckFalse("Row 3 Share hidden while Slot 1 is RANDOM", visAtTwoOccupied.show2);

        // Guest leaves (member_count: 2 -> 1): adopted AI mode remains active and Row 2 Share returns.
        CheckEq("Adopted AI mode persists when guest leaves",
                static_cast<unsigned>(ResolveHostModeOnGuestArrival(fsSettings.mode, 1u, true)),
                static_cast<unsigned>(LSS_MODE_AI));
        const LobbyCopyLinkVisibility visAfterGuestLeaves = ComputeLobbyCopyLinkVisibility(
            true, true, false, false, true, false, false, 1,
            fsSettings.companions[0].kind == LSS_SLOT_OPEN,
            fsSettings.companions[1].kind == LSS_SLOT_OPEN);
        CheckTrue("Row 2 Share reappears after guest leaves adopted AI lobby", visAfterGuestLeaves.show1);
        CheckFalse("Row 3 Share stays hidden while Slot 1 is RANDOM", visAfterGuestLeaves.show2);
    });

    allure::step("Simulate 2nd human joining during companion editor in AI 0-OPEN, then opening Slot 1 and 3rd human arrival", [&] {
        lss::LastStandSettings settings = lss::DefaultLastStandSettings(lss::SETTINGS_RELEASE);
        settings.game_mode = LSS_MODE_AI;
        settings.companions[0].kind = LSS_SLOT_AI_CUSTOM;
        settings.companions[0].level = 15u;
        settings.companions[1].kind = LSS_SLOT_AI_CUSTOM;
        settings.companions[1].level = 19u;

        const LobbyCopyLinkVisibility visDuringCompEditor = ComputeLobbyCopyLinkVisibility(
            true, true, true, false, true, false, false, 2, true, true);
        CheckFalse("Row 2 Share hidden during companion editor", visDuringCompEditor.show1);
        CheckFalse("Row 3 Share hidden during companion editor", visDuringCompEditor.show2);

        // Companion editor closes with 2 humans in party.
        const PromotedAiSlots afterTwo = ComputePromotedAiSlotsOnGuestArrival(
            2u, settings.companions[0].kind, settings.companions[1].kind);
        settings.companions[0].kind = afterTwo.slot0;
        settings.companions[1].kind = afterTwo.slot1;
        CheckEq("Slot 0 promoted to OPEN on companion editor return",
                static_cast<unsigned>(settings.companions[0].kind), static_cast<unsigned>(LSS_SLOT_OPEN));
        CheckEq("Slot 1 stays CUSTOM on companion editor return",
                static_cast<unsigned>(settings.companions[1].kind), static_cast<unsigned>(LSS_SLOT_AI_CUSTOM));
        CheckEq("Slot 0 saved custom level preserved", settings.companions[0].level, 15u);
        CheckEq("Slot 1 saved custom level preserved", settings.companions[1].level, 19u);

        // Host opens Slot 1 to OPEN while 2 humans are seated -> Row 3 Share becomes visible.
        settings.companions[1].kind = LSS_SLOT_OPEN;
        const LobbyCopyLinkVisibility visTwoHumansTwoOpen = ComputeLobbyCopyLinkVisibility(
            true, true, false, false, true, false, false, 2, true, true);
        CheckFalse("Row 2 Share stays hidden for occupied seat", visTwoHumansTwoOpen.show1);
        CheckTrue("Row 3 Share becomes visible for second OPEN seat", visTwoHumansTwoOpen.show2);

        // 3rd human arrives -> mode stays AI, both slots stay OPEN, both Share buttons hide.
        const LssGlobalModeV1 modeAtThree = ResolveHostModeOnGuestArrival(settings.game_mode, 3u, true);
        const PromotedAiSlots afterThree = ComputePromotedAiSlotsOnGuestArrival(
            3u, settings.companions[0].kind, settings.companions[1].kind);
        const LobbyCopyLinkVisibility visAtThree = ComputeLobbyCopyLinkVisibility(
            true, true, false, false, true, false, false, 3,
            afterThree.slot0 == LSS_SLOT_OPEN, afterThree.slot1 == LSS_SLOT_OPEN);

        AttachJson(
            "Companion editor return and 3-human progression",
            std::string("{\"mode_at_three\":\"") + GlobalModeLabel(modeAtThree) +
                "\",\"slot0_at_three\":\"" + SlotKindLabel(afterThree.slot0) +
                "\",\"slot1_at_three\":\"" + SlotKindLabel(afterThree.slot1) +
                "\",\"show1_at_three\":" + (visAtThree.show1 ? "true" : "false") +
                ",\"show2_at_three\":" + (visAtThree.show2 ? "true" : "false") +
                "}");

        CheckEq("Mode remains AI with 3 humans",
                static_cast<unsigned>(modeAtThree), static_cast<unsigned>(LSS_MODE_AI));
        CheckEq("Slot 0 remains OPEN with 3 humans",
                static_cast<unsigned>(afterThree.slot0), static_cast<unsigned>(LSS_SLOT_OPEN));
        CheckEq("Slot 1 remains OPEN with 3 humans",
                static_cast<unsigned>(afterThree.slot1), static_cast<unsigned>(LSS_SLOT_OPEN));
        CheckFalse("Row 2 Share hidden at 3 humans", visAtThree.show1);
        CheckFalse("Row 3 Share hidden at 3 humans", visAtThree.show2);
    });
}

struct DeferredPauseCase {
    const char* label;
    LssGlobalModeV1 current_mode;
    unsigned member_count;
    bool ai_ready;
    LssSlotKindV1 slot0;
    LssSlotKindV1 slot1;
    LssGlobalModeV1 want_mode;
    int want_open_slots;
    bool want_pause;
};

void PrintTo(const DeferredPauseCase& c, std::ostream* os) {
    *os << c.label;
}

class DeferredEditorPauseStateParamTest : public ::testing::TestWithParam<DeferredPauseCase> {};

TEST_P(DeferredEditorPauseStateParamTest, ComputesPostArrivalPauseInputsWhileModalEditorsDeferUi) {
    const DeferredPauseCase& tc = GetParam();
    allure::test()
        .name(std::string("Deferred modal-editor invite pause state: ") + tc.label)
        .description(
            "When a second or third human joins while the host is inside a Hero or Wargear editor, "
            "the visible mode and companion slot switch is deferred so unsaved editor changes are "
            "not lost, yet RelicLink invite pause/unpause must still react immediately using the "
            "post-arrival mode and promoted OPEN slot count.\n\n"
            "This test verifies that:\n\n"
            "1. `ResolveEffectivePauseStateOnGuestArrival` resolves the post-arrival mode and "
            "promoted `OPEN` slot count from current or saved slots;\n"
            "2. passing that state into `ShouldPauseLobbyInviteId` pauses immediately when no free "
            "`OPEN` seat remains and leaves the link live when host is alone or a second `OPEN` "
            "seat stays free.\n\n"
            "**Technical terms:**\n\n"
            "1. `ResolveEffectivePauseStateOnGuestArrival` — shared pure pause-input resolver used by both `LSS` and `LSSFS` during visible and hidden/editor ticks.\n"
            "2. `ShouldPauseLobbyInviteId` — RelicLink `platformLobbyID` pause decision predicate.")
        .epic("Lobby Invite Links")
        .feature("Host Guest-Arrival Transitions")
        .story("Immediate Pause and Unpause While Modal Editors Defer UI Switching")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp")
        .tag("lobby")
        .tag("invite-links")
        .parameter("scenario", tc.label)
        .parameter("current_mode", GlobalModeLabel(tc.current_mode))
        .parameter("member_count", std::to_string(tc.member_count))
        .parameter("saved_slots", std::string(SlotKindLabel(tc.slot0)) + "+" + SlotKindLabel(tc.slot1))
        .parameter("expected_pause", tc.want_pause ? "true" : "false")
        .hiddenParameter("value", ::testing::PrintToString(tc));

    EffectiveHostPauseState pauseState{};
    bool actualPause = false;
    allure::step("Resolve post-arrival pause state and evaluate ShouldPauseLobbyInviteId", [&] {
        pauseState = ResolveEffectivePauseStateOnGuestArrival(
            tc.current_mode, tc.member_count, tc.ai_ready, tc.slot0, tc.slot1);
        LobbyInvitePauseInput pauseInput{};
        pauseInput.local_is_host = true;
        pauseInput.is_ai_mode = pauseState.is_ai_mode;
        pauseInput.is_vanilla_or_fs_mode = pauseState.is_vanilla_or_fs_mode;
        pauseInput.member_count = static_cast<int>(tc.member_count);
        pauseInput.open_slot_count = pauseState.open_slot_count;
        actualPause = ShouldPauseLobbyInviteId(pauseInput);

        std::ostringstream json;
        json << "{\"scenario\":\"" << JsonEscape(tc.label)
             << "\",\"current_mode\":\"" << GlobalModeLabel(tc.current_mode)
             << "\",\"member_count\":" << tc.member_count
             << ",\"ai_ready\":" << (tc.ai_ready ? "true" : "false")
             << ",\"saved_slots\":\"" << SlotKindLabel(tc.slot0) << "+" << SlotKindLabel(tc.slot1)
             << "\",\"effective_mode\":\"" << GlobalModeLabel(pauseState.mode)
             << "\",\"open_slot_count\":" << pauseState.open_slot_count
             << ",\"should_pause\":" << (actualPause ? "true" : "false")
             << "}";
        AttachJson("Deferred modal-editor pause evaluation", json.str());
    });

    allure::step("Verify effective mode, promoted OPEN count, and pause decision", [&] {
        CheckEq("Effective mode matches expected",
                static_cast<unsigned>(pauseState.mode),
                static_cast<unsigned>(tc.want_mode));
        CheckEq("Effective open_slot_count matches expected",
                pauseState.open_slot_count, tc.want_open_slots);
        CheckEq("ShouldPauseLobbyInviteId matches expected", actualPause, tc.want_pause);
    });
}

INSTANTIATE_TEST_SUITE_P(
    DeferredEditorPauseMatrix,
    DeferredEditorPauseStateParamTest,
    ::testing::Values(
        DeferredPauseCase{"SOLO host alone never pauses while editing", LSS_MODE_SOLO, 1u, true, LSS_SLOT_AI_CUSTOM, LSS_SLOT_AI_RANDOM, LSS_MODE_SOLO, 0, false},
        DeferredPauseCase{"SOLO + 2nd human with 0 saved OPEN pauses immediately", LSS_MODE_SOLO, 2u, true, LSS_SLOT_AI_CUSTOM, LSS_SLOT_AI_RANDOM, LSS_MODE_AI, 1, true},
        DeferredPauseCase{"SOLO + 2nd human with 1 saved OPEN pauses immediately", LSS_MODE_SOLO, 2u, true, LSS_SLOT_AI_CUSTOM, LSS_SLOT_OPEN, LSS_MODE_AI, 1, true},
        DeferredPauseCase{"SOLO + 2nd human with 2 saved OPEN stays live for 3rd human", LSS_MODE_SOLO, 2u, true, LSS_SLOT_OPEN, LSS_SLOT_OPEN, LSS_MODE_AI, 2, false},
        DeferredPauseCase{"SOLO + 3rd human with 2 saved OPEN pauses immediately", LSS_MODE_SOLO, 3u, true, LSS_SLOT_OPEN, LSS_SLOT_OPEN, LSS_MODE_AI, 2, true},
        DeferredPauseCase{"SOLO + 2nd human when ai_ready is false falls back to VANILLA and stays live", LSS_MODE_SOLO, 2u, false, LSS_SLOT_AI_CUSTOM, LSS_SLOT_AI_RANDOM, LSS_MODE_VANILLA, 0, false},
        DeferredPauseCase{"SOLO + 3rd human when ai_ready is false falls back to VANILLA and pauses", LSS_MODE_SOLO, 3u, false, LSS_SLOT_AI_CUSTOM, LSS_SLOT_AI_RANDOM, LSS_MODE_VANILLA, 0, true},
        DeferredPauseCase{"AI 0-OPEN + 2nd human while editing pauses immediately", LSS_MODE_AI, 2u, true, LSS_SLOT_AI_CUSTOM, LSS_SLOT_AI_CUSTOM, LSS_MODE_AI, 1, true},
        DeferredPauseCase{"AI guest leaves while editing unpauses immediately", LSS_MODE_AI, 1u, true, LSS_SLOT_OPEN, LSS_SLOT_AI_CUSTOM, LSS_MODE_AI, 1, false},
        DeferredPauseCase{"VANILLA/FS 2 humans while editing stays live", LSS_MODE_VANILLA, 2u, true, LSS_SLOT_AI_RANDOM, LSS_SLOT_AI_RANDOM, LSS_MODE_VANILLA, 0, false},
        DeferredPauseCase{"VANILLA/FS 3 humans while editing pauses immediately", LSS_MODE_VANILLA, 3u, true, LSS_SLOT_AI_RANDOM, LSS_SLOT_AI_RANDOM, LSS_MODE_VANILLA, 0, true}));

TEST(HostGuestArrivalEditorSafetyTest, LssPromotedOpenSlotPersistsAcrossIniReloadWithoutLosingCustomBuilds) {
    allure::test()
        .name("LSS.ini persists promoted OPEN slot on guest arrival while preserving custom companion and SOLO host builds")
        .description(
            "When a second human joins a host in SOLO or AI (0 OPEN) mode, LSS must persist both "
            "`game_mode=AI` and the promoted `OPEN` companion slot to `LSS.ini` so reloading the "
            "lobby or restarting keeps the `OPEN` seat (matching `LSSFS`), while leaving all saved "
            "custom hero builds, levels, and SOLO host profiles completely intact.\n\n"
            "This test verifies that:\n\n"
            "1. promoting Slot 0 (`CUSTOM -> OPEN`) after `SOLO -> AI` passes `ValidateUpdate` and "
            "serializes `global_mode=AI`, `ai1.kind=OPEN`, and `ai2.kind=AI_RANDOM` into `LSS.ini`;\n"
            "2. reloading via `ReadV1` reports zero defaulted fields, retains `OPEN` on Slot 0, "
            "and preserves Slot 0's saved custom hero/level, Slot 1's random level, and the SOLO "
            "Captain host profile.\n\n"
            "**Technical terms:**\n\n"
            "1. `ValidateUpdate` / `WriteV1` / `ReadV1` — canonical `LSS.ini` validation and codec.\n"
            "2. `ComputePromotedAiSlotsOnGuestArrival` — shared pure OPEN-slot promotion helper.")
        .epic("Lobby Invite Links")
        .feature("Host Guest-Arrival Transitions")
        .story("LSS.ini Persistence of Promoted OPEN Slots")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp")
        .tag("lobby")
        .tag("storage");

    allure::step("Apply SOLO-to-AI and Slot 0 OPEN promotion, serialize to LSS.ini, and reload", [&] {
        const lss::LastStandSettings defaults = lss::DefaultLastStandSettings(lss::SETTINGS_RELEASE);
        lss::LastStandSettings before = defaults;
        lss::HeroGear validEmptyGear{};
        validEmptyGear.present = true;
        validEmptyGear.count = 0u;
        validEmptyGear.has_cells = false;
        validEmptyGear.validation = lss::CONFIG_VALID;

        before.game_mode = LSS_MODE_SOLO;
        before.companions[0].kind = LSS_SLOT_AI_CUSTOM;
        before.companions[0].level = 14u;
        before.companions[0].has_hero = true;
        before.companions[0].hero = lss::HERO_FARSEER;
        before.companions[0].selected_gear = validEmptyGear;
        before.companions[0].hero_loadouts[lss::HERO_FARSEER].has_loadout = true;
        before.companions[0].hero_loadouts[lss::HERO_FARSEER].level = 14u;
        before.companions[0].hero_loadouts[lss::HERO_FARSEER].gear = validEmptyGear;
        before.companions[1].kind = LSS_SLOT_AI_RANDOM;
        before.companions[1].random_level = 12u;
        before.host_profiles.solo[lss::HERO_CAPTAIN].has_loadout = true;
        before.host_profiles.solo[lss::HERO_CAPTAIN].level = 18u;
        before.host_profiles.solo[lss::HERO_CAPTAIN].gear = validEmptyGear;

        lss::LastStandSettings after = before;
        after.game_mode = ResolveHostModeOnGuestArrival(before.game_mode, 2u, true);
        const PromotedAiSlots promoted = ComputePromotedAiSlotsOnGuestArrival(
            2u, before.companions[0].kind, before.companions[1].kind);
        if (promoted.slot0_promoted) after.companions[0].kind = promoted.slot0;
        if (promoted.slot1_promoted) after.companions[1].kind = promoted.slot1;

        lss::SettingsReport report{};
        CheckEq("ValidateUpdate accepts promoted OPEN slot update",
                lss::settings_detail::ValidateUpdate(&after, &before, nullptr, &report),
                lss::CONFIG_OK);

        unsigned char buf[8192] = {};
        unsigned written = 0u;
        CheckTrue("WriteV1 succeeds for promoted LSS.ini",
                  lss::settings_detail::WriteV1(after, buf, sizeof(buf), &written));
        const std::string iniText(reinterpret_cast<const char*>(buf), written);

        lss::LastStandSettings reloaded{};
        lss::SettingsReport reloadReport{};
        CheckEq("ReadV1 reloads promoted LSS.ini cleanly",
                lss::settings_detail::ReadV1(buf, written, nullptr, &reloaded, &reloadReport),
                lss::CONFIG_OK);

        AttachJson(
            "Reloaded LSS.ini state after guest arrival promotion",
            std::string("{\"game_mode\":\"") + GlobalModeLabel(reloaded.game_mode) +
                "\",\"slot0_kind\":\"" + SlotKindLabel(reloaded.companions[0].kind) +
                "\",\"slot1_kind\":\"" + SlotKindLabel(reloaded.companions[1].kind) +
                "\",\"slot0_has_hero\":" + (reloaded.companions[0].has_hero ? "true" : "false") +
                ",\"slot0_level\":" + std::to_string(reloaded.companions[0].level) +
                ",\"slot1_random_level\":" + std::to_string(reloaded.companions[1].random_level) +
                ",\"solo_captain_level\":" + std::to_string(reloaded.host_profiles.solo[lss::HERO_CAPTAIN].level) +
                ",\"defaulted_fields\":" + std::to_string(reloadReport.defaulted_fields) +
                "}");

        CheckEq("Reloaded LSS.ini has zero defaulted fields", reloadReport.defaulted_fields, 0u);
        CheckTrue("Serialized LSS.ini writes global_mode=AI",
                  iniText.find("global_mode=AI\n") != std::string::npos);
        CheckTrue("Serialized LSS.ini writes ai1.kind=OPEN",
                  iniText.find("ai1.kind=OPEN\n") != std::string::npos);
        CheckTrue("Serialized LSS.ini preserves ai2.kind=AI_RANDOM",
                  iniText.find("ai2.kind=AI_RANDOM\n") != std::string::npos);
        CheckEq("Reloaded game_mode is AI",
                static_cast<unsigned>(reloaded.game_mode), static_cast<unsigned>(LSS_MODE_AI));
        CheckEq("Reloaded Slot 0 kind is OPEN",
                static_cast<unsigned>(reloaded.companions[0].kind), static_cast<unsigned>(LSS_SLOT_OPEN));
        CheckEq("Reloaded Slot 1 kind is RANDOM",
                static_cast<unsigned>(reloaded.companions[1].kind), static_cast<unsigned>(LSS_SLOT_AI_RANDOM));
        CheckTrue("Reloaded Slot 0 preserves saved custom Farseer hero",
                  reloaded.companions[0].has_hero && reloaded.companions[0].hero == lss::HERO_FARSEER);
        CheckEq("Reloaded Slot 0 preserves saved custom level", reloaded.companions[0].level, 14u);
        CheckTrue("Reloaded Slot 0 preserves Farseer custom loadout",
                  reloaded.companions[0].hero_loadouts[lss::HERO_FARSEER].has_loadout &&
                      reloaded.companions[0].hero_loadouts[lss::HERO_FARSEER].level == 14u);
        CheckEq("Reloaded Slot 1 preserves saved random level", reloaded.companions[1].random_level, 12u);
        CheckTrue("Reloaded SOLO Captain host profile preserved",
                  reloaded.host_profiles.solo[lss::HERO_CAPTAIN].has_loadout &&
                      reloaded.host_profiles.solo[lss::HERO_CAPTAIN].level == 18u);
    });
}

TEST(LobbyInviteUiStateTest, DeferredSoloHostArrivalResolvesEffectiveAiModeAndPromotedSlots) {
    allure::test()
        .name("Guest arrival while host stays in SOLO editor resolves effective AI mode and promoted OPEN slots")
        .description(
            "When a host is in SOLO hero select or wargear and a guest joins, host UI updates stay deferred "
            "while wire state must immediately reflect AI mode and promoted OPEN seats so guests see AI wargear.\n\n"
            "This test verifies that:\n\n"
            "1. `ResolveHostModeOnGuestArrival(LSS_MODE_SOLO, 2, true)` resolves to `LSS_MODE_AI`;\n"
            "2. `ComputePromotedAiSlotsOnGuestArrival(2, CUSTOM, RANDOM)` promotes Slot 0 to `OPEN` while preserving Slot 1;\n"
            "3. `ComputePromotedAiSlotsOnGuestArrival(3, CUSTOM, RANDOM)` promotes both slots to `OPEN`;\n"
            "4. `ResolveEffectivePauseStateOnGuestArrival` agrees with the promoted open slot count for shareable IDs.")
        .epic("Lobby Invite Links")
        .feature("Deferred SOLO->AI Host Wire Sync")
        .story("Host Modal Editor Deferred Sync")
        .label("layer", "unit")
        .label("language", "cpp")
        .owner("lss-core")
        .severity("critical")
        .tag("cpp")
        .tag("lobby");

    allure::step("Verify 2-human and 3-human SOLO->AI resolution and slot promotion", [&] {
        CheckEq("2-human SOLO->AI resolves to AI",
                static_cast<unsigned>(lss::ui::ResolveHostModeOnGuestArrival(LSS_MODE_SOLO, 2u, true)),
                static_cast<unsigned>(LSS_MODE_AI));
        const auto p2 = lss::ui::ComputePromotedAiSlotsOnGuestArrival(
            2u, LSS_SLOT_AI_CUSTOM, LSS_SLOT_AI_RANDOM);
        CheckTrue("2-human promotes Slot 0", p2.slot0_promoted);
        CheckEq("2-human Slot 0 becomes OPEN", static_cast<unsigned>(p2.slot0), static_cast<unsigned>(LSS_SLOT_OPEN));
        CheckEq("2-human preserves Slot 1 RANDOM", static_cast<unsigned>(p2.slot1), static_cast<unsigned>(LSS_SLOT_AI_RANDOM));

        const auto p3 = lss::ui::ComputePromotedAiSlotsOnGuestArrival(
            3u, LSS_SLOT_AI_CUSTOM, LSS_SLOT_AI_RANDOM);
        CheckTrue("3-human promotes both slots", p3.slot0_promoted && p3.slot1_promoted);
        CheckEq("3-human Slot 0 OPEN", static_cast<unsigned>(p3.slot0), static_cast<unsigned>(LSS_SLOT_OPEN));
        CheckEq("3-human Slot 1 OPEN", static_cast<unsigned>(p3.slot1), static_cast<unsigned>(LSS_SLOT_OPEN));

        const auto pause1Open = lss::ui::ResolveEffectivePauseStateOnGuestArrival(
            LSS_MODE_SOLO, 2u, true, LSS_SLOT_AI_CUSTOM, LSS_SLOT_AI_RANDOM);
        CheckTrue("Pause state enters AI mode", pause1Open.is_ai_mode && !pause1Open.is_solo_mode);
        CheckEq("Promoted CUSTOM+RANDOM leaves 1 OPEN slot", pause1Open.open_slot_count, 1);

        const auto pause2Open = lss::ui::ResolveEffectivePauseStateOnGuestArrival(
            LSS_MODE_SOLO, 2u, true, LSS_SLOT_OPEN, LSS_SLOT_OPEN);
        CheckTrue("Pause state detects both slots OPEN", pause2Open.is_ai_mode);
        CheckEq("2 OPEN slots keep 3rd seat shareable for 2-human party", pause2Open.open_slot_count, 2);
    });
}

} // namespace
