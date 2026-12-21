#include "tests/support/allure_test_helpers.h"
#include "../../src/adapters/dow2/network/lobby_invite_ipc_server.h"
#include "../../src/adapters/dow2/network/open_party_sync.h"
#include "../../src/core/network/lobby_invite_ipc_protocol.h"
#include "../../src/core/network/lobby_invite_link.h"

#include <windows.h>

#include <cstdint>
#include <cstring>
#include <iomanip>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

using lss::dow2::NativeLastStandPartySnapshot;
using lss::open_sync::HostInviteSyncAction;
using lss::open_sync::HostInviteSyncPorts;
using lss::open_sync::OpenPartySyncState;
using lss::open_sync::WireTransportPorts;
using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckTrue;
using lss::test::JsonEscape;
using lss_network::BuildStaleInviteErrorStub;
using lss_network::ConsumePendingStaleInviteError;
using lss_network::DefaultLobbyInviteBaseUrl;
using lss_network::EvaluateLobbyInviteReadiness;
using lss_network::ExecuteNativeDow2PlatformLobbyJoin;
using lss_network::FormatCustomJoinUri;
using lss_network::FormatCustomJoinUriW;
using lss_network::FormatLobbyCodeHex;
using lss_network::FormatLobbyCodeHexW;
using lss_network::FormatLobbyJoinPipeName;
using lss_network::FormatShareableLobbyInvite;
using lss_network::FormatShareableLobbyInviteW;
using lss_network::InviteModTarget;
using lss_network::InviteParseError;
using lss_network::IsLobbyInviteIpcServerRunning;
using lss_network::kLobbyJoinIpcMagic;
using lss_network::kLobbyJoinIpcVersion;
using lss_network::kStaleInviteStubCodeBytes;
using lss_network::LobbyInviteJoinCallbacks;
using lss_network::LobbyInvitePauseInput;
using lss_network::LobbyInviteReadinessInput;
using lss_network::LobbyInviteRotationInput;
using lss_network::LobbyJoinIpcRequest;
using lss_network::LobbyJoinIpcResponse;
using lss_network::LobbyJoinIpcStatus;
using lss_network::ParsedLobbyInvite;
using lss_network::ParseLobbyInviteInput;
using lss_network::ParseLobbyInviteInputW;
using lss_network::ParseStrictJoinUriW;
using lss_network::PollLobbyInviteIpcServer;
using lss_network::ReadNativeHostInviteLobbyId;
using lss_network::ReadNativeHostPartyLocked;
using lss_network::RecordStaleInviteErrorForTest;
using lss_network::SendLobbyJoinIpcRequest;
using lss_network::SendLobbyJoinIpcRequestToPipe;
using lss_network::ShouldPauseLobbyInviteId;
using lss_network::ShouldRotateLobbyInviteId;
using lss_network::StartLobbyInviteIpcServerOnPipe;
using lss_network::StopLobbyInviteIpcServer;

constexpr uint32_t kValidSteamLobbyHi32 = 0x01860000u; // Chat type (0x00800000) | Lobby instance (0x00040000)

const char* ModName(InviteModTarget mod) {
    switch (mod) {
    case InviteModTarget::kUnspecified: return "Unspecified";
    case InviteModTarget::kLss: return "LSS";
    case InviteModTarget::kLssFs: return "LSSFS";
    default: return "Unknown";
    }
}

const char* ParseErrorName(InviteParseError err) {
    switch (err) {
    case InviteParseError::kNone: return "None";
    case InviteParseError::kEmpty: return "Empty";
    case InviteParseError::kTooLong: return "TooLong";
    case InviteParseError::kInvalidFormat: return "InvalidFormat";
    case InviteParseError::kInvalidHexCode: return "InvalidHexCode";
    case InviteParseError::kZeroLobbyId: return "ZeroLobbyId";
    case InviteParseError::kWrongMod: return "WrongMod";
    default: return "Unknown";
    }
}

const char* IpcStatusName(LobbyJoinIpcStatus status) {
    switch (status) {
    case LobbyJoinIpcStatus::kOkJoining: return "OkJoining";
    case LobbyJoinIpcStatus::kInMatch: return "InMatch";
    case LobbyJoinIpcStatus::kEditorActive: return "EditorActive";
    case LobbyJoinIpcStatus::kNotReady: return "NotReady";
    case LobbyJoinIpcStatus::kWrongMod: return "WrongMod";
    case LobbyJoinIpcStatus::kInvalidArgs: return "InvalidArgs";
    case LobbyJoinIpcStatus::kPipeUnavailable: return "PipeUnavailable";
    case LobbyJoinIpcStatus::kTimeout: return "Timeout";
    case LobbyJoinIpcStatus::kInternalError: return "InternalError";
    default: return "Unknown";
    }
}

std::string HexU32(uint32_t value) {
    std::ostringstream oss;
    oss << "0x" << std::hex << std::setw(8) << std::setfill('0') << value;
    return oss.str();
}

std::string HexBytes(const unsigned char* bytes, unsigned len) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned i = 0u; i < len; ++i) {
        if (i > 0u) out.push_back(' ');
        out.push_back(kHex[(bytes[i] >> 4u) & 0x0Fu]);
        out.push_back(kHex[bytes[i] & 0x0Fu]);
    }
    return out;
}

std::wstring MakeUniqueTestPipeName(const wchar_t* tag) {
    static LONG g_seq = 0;
    const LONG seq = InterlockedIncrement(&g_seq);
    return std::wstring(L"\\\\.\\pipe\\LssLobbyJoinTest_") +
           std::to_wstring(GetCurrentProcessId()) + L"_" +
           std::to_wstring(seq) + L"_" + tag;
}

struct ScopedIpcServerStop {
    ~ScopedIpcServerStop() { StopLobbyInviteIpcServer(); }
};

struct ParseCase {
    const char* case_id;
    const char* raw;
    InviteModTarget expected_mod;
    InviteParseError expected_error;
    InviteModTarget expected_parsed_mod;
    uint32_t expected_lobby_id;
};

inline void PrintTo(const ParseCase& tc, std::ostream* os) {
    *os << tc.case_id;
}

struct ParseCaseName {
    std::string operator()(const ::testing::TestParamInfo<ParseCase>& info) const {
        return info.param.case_id;
    }
};

class LobbyInviteParserSuite : public ::testing::TestWithParam<ParseCase> {};

TEST_P(LobbyInviteParserSuite, ParsesInviteLinksAndRejectsMalformedOrCrossModInputs) {
    const ParseCase& tc = GetParam();
    const std::string title = std::string("Parse lobby invite input: ") + tc.case_id;

    allure::test()
        .name(title)
        .description(
            "When a player pastes a Discord invite link, custom launcher URI, or 8-character lobby code "
            "into the launcher Join lobby field, the parser must extract the exact 32-bit lobby identifier "
            "while rejecting malformed, oversized, opposite-mod, or command-line injection inputs.\n\n"
            "This test verifies that:\n\n"
            "1. valid HTTPS/HTTP bounce URLs, custom `dow2lss://` / `dow2lssfs://` URIs, and bare hex codes "
            "decode to the exact 32-bit `platformLobbyID`;\n"
            "2. cross-mod URLs targeting the opposite mod are rejected with `kWrongMod` while preserving the detected mod;\n"
            "3. empty, oversized, zero-ID, non-hex, and shell/CLI injection strings fail closed.\n\n"
            "**Technical terms:**\n\n"
            "1. `platformLobbyID` — lower 32-bit ephemeral Steam/RelicLink lobby identifier.\n"
            "2. `InviteModTarget` — target mod enum distinguishing `kLss`, `kLssFs`, and `kUnspecified`.\n"
            "3. `kWrongMod` — refusal error returned when a link explicitly targets the opposite mod.")
        .epic("Multiplayer & Native Runtime")
        .feature("Public Lobby Invite Links")
        .story("Invite link and code parsing equivalence classes and security boundaries")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp")
        .parameter("expected_mod", ModName(tc.expected_mod))
        .parameter("expected_error", ParseErrorName(tc.expected_error))
        .hiddenParameter("value", tc.case_id);

    ParsedLobbyInvite parsed{};
    ParsedLobbyInvite parsed_wide{};

    allure::step("Parse narrow and wide representations of the invite input", [&]() {
        parsed = ParseLobbyInviteInput(tc.raw, tc.expected_mod);
        std::wstring wide;
        for (const char* p = tc.raw; *p != '\0'; ++p) {
            wide.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*p)));
        }
        parsed_wide = ParseLobbyInviteInputW(wide, tc.expected_mod);

        std::ostringstream oss;
        oss << "{"
            << "\"input\":\"" << JsonEscape(tc.raw) << "\","
            << "\"expected_mod\":\"" << ModName(tc.expected_mod) << "\","
            << "\"error\":\"" << ParseErrorName(parsed.error) << "\","
            << "\"parsed_mod\":\"" << ModName(parsed.parsed_mod) << "\","
            << "\"platform_lobby_id\":\"" << HexU32(parsed.platform_lobby_id) << "\","
            << "\"ok\":" << (parsed.ok() ? "true" : "false")
            << "}";
        AttachJson("Parsed invite result", oss.str());
    });

    allure::step("Verify narrow and wide parser outputs match expectations", [&]() {
        CheckEq(std::string("Narrow parse error equals ") + ParseErrorName(tc.expected_error),
                static_cast<unsigned>(parsed.error), static_cast<unsigned>(tc.expected_error));
        CheckEq(std::string("Narrow parsed_mod equals ") + ModName(tc.expected_parsed_mod),
                static_cast<unsigned>(parsed.parsed_mod), static_cast<unsigned>(tc.expected_parsed_mod));
        CheckEq(std::string("Narrow platform_lobby_id equals ") + HexU32(tc.expected_lobby_id),
                parsed.platform_lobby_id, tc.expected_lobby_id);
        CheckEq(std::string("Narrow ok() equals ") + (tc.expected_error == InviteParseError::kNone ? "true" : "false"),
                parsed.ok(), tc.expected_error == InviteParseError::kNone);
        CheckEq("Wide parse error matches narrow parse error",
                static_cast<unsigned>(parsed_wide.error), static_cast<unsigned>(parsed.error));
        CheckEq("Wide parsed_mod matches narrow parsed_mod",
                static_cast<unsigned>(parsed_wide.parsed_mod), static_cast<unsigned>(parsed.parsed_mod));
        CheckEq("Wide platform_lobby_id matches narrow platform_lobby_id",
                parsed_wide.platform_lobby_id, parsed.platform_lobby_id);
    });
}

INSTANTIATE_TEST_SUITE_P(
    InviteParserCases,
    LobbyInviteParserSuite,
    ::testing::Values(
        ParseCase{"HttpsLssBounce", "https://owner.github.io/repo/join/lss#857f0565",
                  InviteModTarget::kLss, InviteParseError::kNone, InviteModTarget::kLss, 0x857F0565u},
        ParseCase{"HttpsLssFsBounceUppercaseHex", "https://owner.github.io/repo/join/lssfs#ABCDEF01",
                  InviteModTarget::kLssFs, InviteParseError::kNone, InviteModTarget::kLssFs, 0xABCDEF01u},
        ParseCase{"HttpLocalhostLssTrailingSlash", "http://127.0.0.1:8080/join/lss/#1",
                  InviteModTarget::kLss, InviteParseError::kNone, InviteModTarget::kLss, 0x00000001u},
        ParseCase{"HttpLocalhostLssIndexHtml", "http://127.0.0.1:8080/join/lss/index.html#ffffffff",
                  InviteModTarget::kLss, InviteParseError::kNone, InviteModTarget::kLss, 0xFFFFFFFFu},
        ParseCase{"HttpsGenericPathAllowsAnyMod", "https://example.com/invite#42",
                  InviteModTarget::kLssFs, InviteParseError::kNone, InviteModTarget::kUnspecified, 0x00000042u},
        ParseCase{"CustomUriLss", "dow2lss://join/857f0565",
                  InviteModTarget::kLss, InviteParseError::kNone, InviteModTarget::kLss, 0x857F0565u},
        ParseCase{"CustomUriLssUppercaseTrailingSlash", "  DOW2LSS://JOIN/857F0565/ \r\n",
                  InviteModTarget::kLss, InviteParseError::kNone, InviteModTarget::kLss, 0x857F0565u},
        ParseCase{"CustomUriLssFs", "dow2lssfs://join/00000001",
                  InviteModTarget::kLssFs, InviteParseError::kNone, InviteModTarget::kLssFs, 0x00000001u},
        ParseCase{"BareCodeLowercase", "857f0565",
                  InviteModTarget::kLss, InviteParseError::kNone, InviteModTarget::kUnspecified, 0x857F0565u},
        ParseCase{"BareCodeHashPrefixedTrimmed", " \t #1a2B \n ",
                  InviteModTarget::kLssFs, InviteParseError::kNone, InviteModTarget::kUnspecified, 0x00001A2Bu},
        ParseCase{"BareCodeMaxUint32", "FFFFFFFF",
                  InviteModTarget::kLss, InviteParseError::kNone, InviteModTarget::kUnspecified, 0xFFFFFFFFu},
        ParseCase{"CrossModHttpsLssFsIntoLss", "https://owner.github.io/repo/join/lssfs#857f0565",
                  InviteModTarget::kLss, InviteParseError::kWrongMod, InviteModTarget::kLssFs, 0u},
        ParseCase{"CrossModUriLssFsIntoLss", "dow2lssfs://join/857f0565",
                  InviteModTarget::kLss, InviteParseError::kWrongMod, InviteModTarget::kLssFs, 0u},
        ParseCase{"CrossModHttpsLssIntoLssFs", "https://owner.github.io/repo/join/lss#857f0565",
                  InviteModTarget::kLssFs, InviteParseError::kWrongMod, InviteModTarget::kLss, 0u},
        ParseCase{"CrossModUriLssIntoLssFs", "dow2lss://join/857f0565",
                  InviteModTarget::kLssFs, InviteParseError::kWrongMod, InviteModTarget::kLss, 0u},
        ParseCase{"EmptyInput", "",
                  InviteModTarget::kLss, InviteParseError::kEmpty, InviteModTarget::kUnspecified, 0u},
        ParseCase{"WhitespaceOnlyInput", "   \t\r\n  ",
                  InviteModTarget::kLss, InviteParseError::kEmpty, InviteModTarget::kUnspecified, 0u},
        ParseCase{"ZeroBareSingleDigit", "0",
                  InviteModTarget::kLss, InviteParseError::kZeroLobbyId, InviteModTarget::kUnspecified, 0u},
        ParseCase{"ZeroBareEightDigits", "00000000",
                  InviteModTarget::kLss, InviteParseError::kZeroLobbyId, InviteModTarget::kUnspecified, 0u},
        ParseCase{"ZeroInCustomUri", "dow2lss://join/00000000",
                  InviteModTarget::kLss, InviteParseError::kZeroLobbyId, InviteModTarget::kLss, 0u},
        ParseCase{"ZeroInHttpsUrl", "https://owner.github.io/repo/join/lss#0",
                  InviteModTarget::kLss, InviteParseError::kZeroLobbyId, InviteModTarget::kLss, 0u},
        ParseCase{"NineHexDigitsRejected", "123456789",
                  InviteModTarget::kLss, InviteParseError::kInvalidHexCode, InviteModTarget::kUnspecified, 0u},
        ParseCase{"NonHexLetterRejected", "857f056g",
                  InviteModTarget::kLss, InviteParseError::kInvalidHexCode, InviteModTarget::kUnspecified, 0u},
        ParseCase{"BareHashOnlyRejected", "#",
                  InviteModTarget::kLss, InviteParseError::kInvalidHexCode, InviteModTarget::kUnspecified, 0u},
        ParseCase{"CliFlagDashInjection", "-nomovies",
                  InviteModTarget::kLss, InviteParseError::kInvalidFormat, InviteModTarget::kUnspecified, 0u},
        ParseCase{"CliFlagPlusInjection", "+connect_lobby 1234",
                  InviteModTarget::kLss, InviteParseError::kInvalidFormat, InviteModTarget::kUnspecified, 0u},
        ParseCase{"ShellMetacharInjection", "\" ; calc",
                  InviteModTarget::kLss, InviteParseError::kInvalidFormat, InviteModTarget::kUnspecified, 0u},
        ParseCase{"InternalWhitespaceInCode", "857f 0565",
                  InviteModTarget::kLss, InviteParseError::kInvalidFormat, InviteModTarget::kUnspecified, 0u},
        ParseCase{"TrailingFlagAfterCustomUri", "dow2lss://join/857f0565 -dev",
                  InviteModTarget::kLss, InviteParseError::kInvalidFormat, InviteModTarget::kUnspecified, 0u},
        ParseCase{"UnknownSteamSchemeRejected", "steam://joinlobby/56400/109775240917155840",
                  InviteModTarget::kLss, InviteParseError::kInvalidFormat, InviteModTarget::kUnspecified, 0u},
        ParseCase{"CustomUriWrongVerbRejected", "dow2lss://open/857f0565",
                  InviteModTarget::kLss, InviteParseError::kInvalidFormat, InviteModTarget::kLss, 0u},
        ParseCase{"CustomUriDoubleTrailingSlashRejected", "dow2lss://join/857f0565//",
                  InviteModTarget::kLss, InviteParseError::kInvalidFormat, InviteModTarget::kLss, 0u},
        ParseCase{"HttpsMissingFragmentRejected", "https://owner.github.io/repo/join/lss",
                  InviteModTarget::kLss, InviteParseError::kInvalidFormat, InviteModTarget::kUnspecified, 0u},
        ParseCase{"HttpsEmptyHostRejected", "https:///join/lss#857f0565",
                  InviteModTarget::kLss, InviteParseError::kInvalidFormat, InviteModTarget::kUnspecified, 0u}
    ),
    ParseCaseName());

TEST(LobbyInviteLinkSuite, RejectsOversizedAndNonAsciiInputsAndFormatsLinksCleanly) {
    allure::test()
        .name("Formats hex codes, custom URIs, shareable URLs, pipe names, and enforces 128-char / ASCII limits")
        .description(
            "When a host clicks the in-lobby Share button, the runtime must format a clean, zero-padded "
            "8-character lobby code, custom URI, or bounce URL without leaking invalid zero IDs, while "
            "the parser must reject inputs longer than 128 characters or containing non-ASCII bytes.\n\n"
            "This test verifies that:\n\n"
            "1. `FormatLobbyCodeHex` and `FormatLobbyCodeHexW` emit exact 8-character lowercase zero-padded hex;\n"
            "2. `FormatCustomJoinUri` and `FormatShareableLobbyInvite` handle base URL overrides, trailing `#` stripping, "
            "default fallback, and zero-ID refusal;\n"
            "3. `FormatLobbyJoinPipeName` produces exact per-mod per-PID pipe names;\n"
            "4. inputs exceeding 128 characters return `kTooLong` and non-ASCII wide inputs return `kInvalidFormat`.\n\n"
            "**Technical terms:**\n\n"
            "1. `kMaxLobbyInviteInputLength` — 128-character hard upper bound on accepted invite input strings.\n"
            "2. `FormatShareableLobbyInvite` — formatter combining an optional HTTPS bounce page base URL with `#<8hex>`.\n"
            "3. `FormatLobbyJoinPipeName` — builder for `\\\\.\\pipe\\LssLobbyJoin_<mod>_<pid>`.")
        .epic("Multiplayer & Native Runtime")
        .feature("Public Lobby Invite Links")
        .story("Formatting helpers, default base URL behavior, and length/encoding limits")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("normal")
        .tag("cpp");

    allure::step("Verify hex code, custom URI, shareable URL, and pipe name formatting", [&]() {
        const std::string hex_one = FormatLobbyCodeHex(0x00000001u);
        const std::string hex_sample = FormatLobbyCodeHex(0x857F0565u);
        const std::wstring hex_sample_w = FormatLobbyCodeHexW(0x857F0565u);
        const std::string uri_lss = FormatCustomJoinUri(InviteModTarget::kLss, 0x857F0565u);
        const std::wstring uri_lssfs_w = FormatCustomJoinUriW(InviteModTarget::kLssFs, 0x0000002Au);
        const std::string share_with_base = FormatShareableLobbyInvite(
            InviteModTarget::kLss, 0x857F0565u, "https://example.github.io/mod/join/lss##");
        const std::wstring share_with_base_w = FormatShareableLobbyInviteW(
            InviteModTarget::kLssFs, 0x0000002Au, L"http://127.0.0.1:8080/join/lssfs#");
        const std::string share_default = FormatShareableLobbyInvite(InviteModTarget::kLss, 0x857F0565u);
        const std::string share_zero = FormatShareableLobbyInvite(
            InviteModTarget::kLss, 0u, "https://example.github.io/mod/join/lss");
        const std::wstring pipe_lss = FormatLobbyJoinPipeName(InviteModTarget::kLss, 4321u);
        const std::wstring pipe_lssfs = FormatLobbyJoinPipeName(InviteModTarget::kLssFs, 9876u);

        std::ostringstream oss;
        oss << "{"
            << "\"hex_one\":\"" << hex_one << "\","
            << "\"hex_sample\":\"" << hex_sample << "\","
            << "\"uri_lss\":\"" << uri_lss << "\","
            << "\"share_with_base\":\"" << share_with_base << "\","
            << "\"share_default\":\"" << share_default << "\","
            << "\"default_base_empty\":" << (DefaultLobbyInviteBaseUrl(InviteModTarget::kLss).empty() ? "true" : "false")
            << "}";
        AttachJson("Formatted invite strings", oss.str());

        CheckEq("FormatLobbyCodeHex(1) equals 00000001", hex_one, std::string("00000001"));
        CheckEq("FormatLobbyCodeHex(0x857F0565) equals 857f0565", hex_sample, std::string("857f0565"));
        CheckEq("FormatLobbyCodeHexW(0x857F0565) equals L\"857f0565\"", hex_sample_w, std::wstring(L"857f0565"));
        CheckEq("FormatCustomJoinUri(kLss) equals dow2lss://join/857f0565",
                uri_lss, std::string("dow2lss://join/857f0565"));
        CheckEq("FormatCustomJoinUriW(kLssFs) equals dow2lssfs://join/0000002a",
                uri_lssfs_w, std::wstring(L"dow2lssfs://join/0000002a"));
        CheckEq("FormatShareableLobbyInvite strips trailing # and appends #857f0565",
                share_with_base, std::string("https://example.github.io/mod/join/lss#857f0565"));
        CheckEq("FormatShareableLobbyInviteW strips trailing # and appends #0000002a",
                share_with_base_w, std::wstring(L"http://127.0.0.1:8080/join/lssfs#0000002a"));
        if (DefaultLobbyInviteBaseUrl(InviteModTarget::kLss).empty()) {
            CheckEq("Empty default base URL falls back to custom join URI",
                    share_default, std::string("dow2lss://join/857f0565"));
        }
        CheckTrue("Zero lobby ID formats to empty string", share_zero.empty());
        CheckTrue("Unspecified mod target formats custom URI to empty string",
                  FormatCustomJoinUri(InviteModTarget::kUnspecified, 1u).empty());
        CheckEq("LSS pipe name matches \\\\.\\pipe\\LssLobbyJoin_lss_4321",
                pipe_lss, std::wstring(L"\\\\.\\pipe\\LssLobbyJoin_lss_4321"));
        CheckEq("LSSFS pipe name matches \\\\.\\pipe\\LssLobbyJoin_lssfs_9876",
                pipe_lssfs, std::wstring(L"\\\\.\\pipe\\LssLobbyJoin_lssfs_9876"));
        CheckTrue("Zero PID produces empty pipe name",
                  FormatLobbyJoinPipeName(InviteModTarget::kLss, 0u).empty());
    });

    allure::step("Verify 129-character oversize and non-ASCII wide rejections", [&]() {
        const std::string oversize(129u, 'a');
        const ParsedLobbyInvite over_res = ParseLobbyInviteInput(oversize, InviteModTarget::kLss);
        const ParsedLobbyInvite non_ascii_res =
            ParseLobbyInviteInputW(L"dow2lss://join/857f0565\u0410", InviteModTarget::kLss);

        CheckEq("129-char input fails with kTooLong",
                static_cast<unsigned>(over_res.error),
                static_cast<unsigned>(InviteParseError::kTooLong));
        CheckEq("Non-ASCII wide input fails with kInvalidFormat",
                static_cast<unsigned>(non_ascii_res.error),
                static_cast<unsigned>(InviteParseError::kInvalidFormat));
    });
}

struct StrictUriCase {
    const char* case_id;
    const wchar_t* uri;
    InviteModTarget expected_mod;
    InviteParseError expected_error;
    InviteModTarget expected_parsed_mod;
    uint32_t expected_lobby_id;
};

inline void PrintTo(const StrictUriCase& tc, std::ostream* os) {
    *os << tc.case_id;
}

struct StrictUriCaseName {
    std::string operator()(const ::testing::TestParamInfo<StrictUriCase>& info) const {
        return info.param.case_id;
    }
};

class StrictJoinUriSuite : public ::testing::TestWithParam<StrictUriCase> {};

TEST_P(StrictJoinUriSuite, ValidatesStrictCommandLineJoinUri) {
    const StrictUriCase& tc = GetParam();
    const std::string title = std::string("Strict --join-uri validation: ") + tc.case_id;

    allure::test()
        .name(title)
        .description(
            "When Windows invokes the launcher via the registered custom protocol handler (`--join-uri \"%1\"`), "
            "the strict parser must accept only exact `dow2lss://join/<1..8hex>[/]` or `dow2lssfs://join/<1..8hex>[/]` "
            "URIs for the active mod and reject everything else.\n\n"
            "This test verifies that:\n\n"
            "1. exact custom URIs with optional single trailing slash succeed for the matching mod;\n"
            "2. HTTPS URLs, bare hex codes, leading/trailing spaces, query/fragment suffixes, and opposite-mod URIs are rejected.\n\n"
            "**Technical terms:**\n\n"
            "1. `ParseStrictJoinUriW` — command-line URI validator for `--join-uri \"%1\"` invocations.\n"
            "2. `kWrongMod` — refusal returned when `dow2lssfs://` is passed to `LSS` or `dow2lss://` to `LSSFS`.")
        .epic("Multiplayer & Native Runtime")
        .feature("Public Lobby Invite Links")
        .story("Strict OS protocol handler URI validation")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp")
        .parameter("expected_mod", ModName(tc.expected_mod))
        .parameter("expected_error", ParseErrorName(tc.expected_error))
        .hiddenParameter("value", tc.case_id);

    ParsedLobbyInvite parsed{};
    allure::step("Run ParseStrictJoinUriW on command-line URI argument", [&]() {
        parsed = ParseStrictJoinUriW(tc.uri, tc.expected_mod);
        std::ostringstream oss;
        oss << "{"
            << "\"case_id\":\"" << tc.case_id << "\","
            << "\"error\":\"" << ParseErrorName(parsed.error) << "\","
            << "\"parsed_mod\":\"" << ModName(parsed.parsed_mod) << "\","
            << "\"platform_lobby_id\":\"" << HexU32(parsed.platform_lobby_id) << "\""
            << "}";
        AttachJson("Strict URI parse result", oss.str());
    });

    allure::step("Verify strict parser outcome matches expectations", [&]() {
        CheckEq(std::string("Parse error equals ") + ParseErrorName(tc.expected_error),
                static_cast<unsigned>(parsed.error), static_cast<unsigned>(tc.expected_error));
        CheckEq(std::string("parsed_mod equals ") + ModName(tc.expected_parsed_mod),
                static_cast<unsigned>(parsed.parsed_mod), static_cast<unsigned>(tc.expected_parsed_mod));
        CheckEq(std::string("platform_lobby_id equals ") + HexU32(tc.expected_lobby_id),
                parsed.platform_lobby_id, tc.expected_lobby_id);
    });
}

INSTANTIATE_TEST_SUITE_P(
    StrictUriCases,
    StrictJoinUriSuite,
    ::testing::Values(
        StrictUriCase{"ValidLss", L"dow2lss://join/857f0565",
                      InviteModTarget::kLss, InviteParseError::kNone, InviteModTarget::kLss, 0x857F0565u},
        StrictUriCase{"ValidLssTrailingSlash", L"DOW2LSS://JOIN/1/",
                      InviteModTarget::kLss, InviteParseError::kNone, InviteModTarget::kLss, 0x00000001u},
        StrictUriCase{"ValidLssFs", L"dow2lssfs://join/DEADBEEF",
                      InviteModTarget::kLssFs, InviteParseError::kNone, InviteModTarget::kLssFs, 0xDEADBEEFu},
        StrictUriCase{"WrongModLssFsIntoLss", L"dow2lssfs://join/857f0565",
                      InviteModTarget::kLss, InviteParseError::kWrongMod, InviteModTarget::kLssFs, 0u},
        StrictUriCase{"WrongModLssIntoLssFs", L"dow2lss://join/857f0565",
                      InviteModTarget::kLssFs, InviteParseError::kWrongMod, InviteModTarget::kLss, 0u},
        StrictUriCase{"RejectsHttpsUrl", L"https://owner.github.io/repo/join/lss#857f0565",
                      InviteModTarget::kLss, InviteParseError::kInvalidFormat, InviteModTarget::kUnspecified, 0u},
        StrictUriCase{"RejectsBareHexCode", L"857f0565",
                      InviteModTarget::kLss, InviteParseError::kInvalidFormat, InviteModTarget::kUnspecified, 0u},
        StrictUriCase{"RejectsLeadingWhitespace", L" dow2lss://join/857f0565",
                      InviteModTarget::kLss, InviteParseError::kInvalidFormat, InviteModTarget::kUnspecified, 0u},
        StrictUriCase{"RejectsQuerySuffix", L"dow2lss://join/857f0565?extra=1",
                      InviteModTarget::kLss, InviteParseError::kInvalidFormat, InviteModTarget::kLss, 0u},
        StrictUriCase{"RejectsFragmentSuffix", L"dow2lss://join/857f0565#abc",
                      InviteModTarget::kLss, InviteParseError::kInvalidFormat, InviteModTarget::kLss, 0u},
        StrictUriCase{"RejectsZeroLobbyId", L"dow2lss://join/00000000",
                      InviteModTarget::kLss, InviteParseError::kZeroLobbyId, InviteModTarget::kLss, 0u},
        StrictUriCase{"RejectsNineHexDigits", L"dow2lss://join/123456789",
                      InviteModTarget::kLss, InviteParseError::kInvalidHexCode, InviteModTarget::kLss, 0u},
        StrictUriCase{"RejectsEmpty", L"",
                      InviteModTarget::kLss, InviteParseError::kEmpty, InviteModTarget::kUnspecified, 0u}
    ),
    StrictUriCaseName());

struct ReadinessCase {
    const char* case_id;
    LobbyInviteReadinessInput input;
    bool expected_ready;
};

inline void PrintTo(const ReadinessCase& tc, std::ostream* os) {
    *os << tc.case_id;
}

struct ReadinessCaseName {
    std::string operator()(const ::testing::TestParamInfo<ReadinessCase>& info) const {
        return info.param.case_id;
    }
};

LobbyInviteReadinessInput MakeReadyInput() {
    LobbyInviteReadinessInput in{};
    in.service_valid = true;
    in.has_party = true;
    in.local_is_host = true;
    in.steam_create_pending = false;
    in.steam_lobby_lo32 = 0x857F0565u;
    in.steam_lobby_hi32 = kValidSteamLobbyHi32;
    in.record_platform_lobby_id = 0x857F0565u;
    in.record_lock_state = 0u;
    return in;
}

LobbyInviteReadinessInput WithField(LobbyInviteReadinessInput base, void (*mutate)(LobbyInviteReadinessInput&)) {
    mutate(base);
    return base;
}

class HostReadinessGateSuite : public ::testing::TestWithParam<ReadinessCase> {};

TEST_P(HostReadinessGateSuite, EnforcesFailClosedHostReadinessTruthTable) {
    const ReadinessCase& tc = GetParam();
    const std::string title = std::string("Host invite readiness gate: ") + tc.case_id;

    allure::test()
        .name(title)
        .description(
            "The in-lobby Share button must remain hidden and disabled until all five RelicLink and Steam "
            "readiness preconditions pass, guaranteeing no player copies an unbound or locked lobby link.\n\n"
            "This test verifies that:\n\n"
            "1. a valid host party with confirmed RelicLink `platformLobbyID` bind and zero lock state passes;\n"
            "2. toggling any single precondition (service validity, host role, pending create, Steam lobby ID bits, "
            "RelicLink bind equality, or lock state) fails closed.\n\n"
            "**Technical terms:**\n\n"
            "1. `steam_create_pending` — party service byte at `[ps + 0x5C]` indicating an in-flight `CreateLobby`.\n"
            "2. `steam_lobby_hi32` — upper 32 bits of `CSteamID` checked for chat type (`0x00800000`) and lobby flag (`0x00040000`).\n"
            "3. `record_platform_lobby_id` — RelicLink-confirmed lobby token at `[chosenRecord + 0x178]`.\n"
            "4. `record_lock_state` — party advertisement lock dword at `[chosenRecord + 0x1D4]` (`0` when unlocked).")
        .epic("Multiplayer & Native Runtime")
        .feature("Public Lobby Invite Links")
        .story("Fail-closed 5-condition host readiness gate")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp")
        .parameter("expected_ready", tc.expected_ready ? "true" : "false")
        .hiddenParameter("value", tc.case_id);

    bool ready = false;
    allure::step("Evaluate host invite readiness input", [&]() {
        ready = EvaluateLobbyInviteReadiness(tc.input);
        std::ostringstream oss;
        oss << "{"
            << "\"service_valid\":" << (tc.input.service_valid ? "true" : "false") << ","
            << "\"has_party\":" << (tc.input.has_party ? "true" : "false") << ","
            << "\"local_is_host\":" << (tc.input.local_is_host ? "true" : "false") << ","
            << "\"steam_create_pending\":" << (tc.input.steam_create_pending ? "true" : "false") << ","
            << "\"steam_lobby_lo32\":\"" << HexU32(tc.input.steam_lobby_lo32) << "\","
            << "\"steam_lobby_hi32\":\"" << HexU32(tc.input.steam_lobby_hi32) << "\","
            << "\"record_platform_lobby_id\":\"" << HexU32(tc.input.record_platform_lobby_id) << "\","
            << "\"record_lock_state\":" << tc.input.record_lock_state << ","
            << "\"ready\":" << (ready ? "true" : "false")
            << "}";
        AttachJson("Readiness evaluation snapshot", oss.str());
    });

    allure::step("Verify readiness gate decision", [&]() {
        CheckEq(std::string("EvaluateLobbyInviteReadiness returns ") + (tc.expected_ready ? "true" : "false"),
                ready, tc.expected_ready);
    });
}

INSTANTIATE_TEST_SUITE_P(
    ReadinessTruthTable,
    HostReadinessGateSuite,
    ::testing::Values(
        ReadinessCase{"AllFiveChecksPass", MakeReadyInput(), true},
        ReadinessCase{"ServiceInvalidFails",
                      WithField(MakeReadyInput(), [](auto& i) { i.service_valid = false; }), false},
        ReadinessCase{"NoActivePartyFails",
                      WithField(MakeReadyInput(), [](auto& i) { i.has_party = false; }), false},
        ReadinessCase{"GuestNotHostFails",
                      WithField(MakeReadyInput(), [](auto& i) { i.local_is_host = false; }), false},
        ReadinessCase{"SteamCreatePendingFails",
                      WithField(MakeReadyInput(), [](auto& i) { i.steam_create_pending = true; }), false},
        ReadinessCase{"ZeroSteamLobbyLo32Fails",
                      WithField(MakeReadyInput(), [](auto& i) {
                          i.steam_lobby_lo32 = 0u;
                          i.record_platform_lobby_id = 0u;
                      }), false},
        ReadinessCase{"InvalidSteamAccountTypeHi32Fails",
                      WithField(MakeReadyInput(), [](auto& i) { i.steam_lobby_hi32 = 0x01140000u; }), false},
        ReadinessCase{"MissingSteamLobbyInstanceFlagHi32Fails",
                      WithField(MakeReadyInput(), [](auto& i) { i.steam_lobby_hi32 = 0x01800000u; }), false},
        ReadinessCase{"RelicLinkBindMismatchFails",
                      WithField(MakeReadyInput(), [](auto& i) { i.record_platform_lobby_id = 0x11111111u; }), false},
        ReadinessCase{"LockedPartyAdvertisementFails",
                      WithField(MakeReadyInput(), [](auto& i) { i.record_lock_state = 1u; }), false}
    ),
    ReadinessCaseName());

struct PauseCase {
    const char* case_id;
    LobbyInvitePauseInput input;
    bool expected_pause;
};

inline void PrintTo(const PauseCase& tc, std::ostream* os) {
    *os << tc.case_id;
}

struct PauseCaseName {
    std::string operator()(const ::testing::TestParamInfo<PauseCase>& info) const {
        return info.param.case_id;
    }
};

class InvitePauseDecisionSuite : public ::testing::TestWithParam<PauseCase> {};

TEST_P(InvitePauseDecisionSuite, EvaluatesReversiblePauseDecisionTable) {
    const PauseCase& tc = GetParam();
    const std::string title = std::string("Reversible invite pause decision: ") + tc.case_id;

    allure::test()
        .name(title)
        .description(
            "While a host is waiting in a lobby, public links and Steam invites must stay active whenever "
            "the host is alone (including SOLO, 0 OPEN, or editing) and pause reversibly via RelicLink "
            "`platformLobbyID = 0` only once at least one guest has joined and all open slots are filled.\n\n"
            "This test verifies that:\n\n"
            "1. non-host guests and solo hosts (`member_count < 2`) never pause regardless of mode or open slot count;\n"
            "2. AI mode pauses when `member_count >= 2` and `member_count >= 1 + open_slot_count`, and stays live when open slots remain;\n"
            "3. VANILLA / FINAL STAND mode pauses only when full (`member_count >= 3`) and stays live with 1 or 2 players.\n\n"
            "**Technical terms:**\n\n"
            "1. `ShouldPauseLobbyInviteId` — pure decision predicate driving reversible `0 <-> original_lo32` RelicLink updates.\n"
            "2. `open_slot_count` — number of companion rows set to `OPEN` in AI mode.")
        .epic("Multiplayer & Native Runtime")
        .feature("Public Lobby Invite Links")
        .story("Always-on reversible platformLobbyID pause decision table")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp")
        .parameter("expected_pause", tc.expected_pause ? "true" : "false")
        .hiddenParameter("value", tc.case_id);

    bool should_pause = false;
    allure::step("Evaluate reversible pause decision predicate", [&]() {
        should_pause = ShouldPauseLobbyInviteId(tc.input);
        std::ostringstream oss;
        oss << "{"
            << "\"local_is_host\":" << (tc.input.local_is_host ? "true" : "false") << ","
            << "\"is_ai\":" << (tc.input.is_ai_mode ? "true" : "false") << ","
            << "\"is_vanilla_or_fs\":" << (tc.input.is_vanilla_or_fs_mode ? "true" : "false") << ","
            << "\"member_count\":" << tc.input.member_count << ","
            << "\"open_slot_count\":" << tc.input.open_slot_count << ","
            << "\"should_pause\":" << (should_pause ? "true" : "false")
            << "}";
        AttachJson("Pause decision input and output", oss.str());
    });

    allure::step("Verify pause predicate outcome", [&]() {
        CheckEq(std::string("ShouldPauseLobbyInviteId returns ") + (tc.expected_pause ? "true" : "false"),
                should_pause, tc.expected_pause);
    });
}

INSTANTIATE_TEST_SUITE_P(
    PauseCases,
    InvitePauseDecisionSuite,
    ::testing::Values(
        PauseCase{"GuestNeverPauses", {false, true, false, 2, 1}, false},
        PauseCase{"HostAloneSoloNeverPauses", {true, false, false, 1, 0}, false},
        PauseCase{"HostAloneAiZeroOpenNeverPauses", {true, true, false, 1, 0}, false},
        PauseCase{"HostAloneAiOneOpenNeverPauses", {true, true, false, 1, 1}, false},
        PauseCase{"HostAloneVanillaNeverPauses", {true, false, true, 1, 0}, false},
        PauseCase{"AiOneOpenTwoMembersPauses", {true, true, false, 2, 1}, true},
        PauseCase{"AiTwoOpenTwoMembersWaitingDoesNotPause", {true, true, false, 2, 2}, false},
        PauseCase{"AiTwoOpenThreeMembersPauses", {true, true, false, 3, 2}, true},
        PauseCase{"AiZeroOpenTwoMembersPauses", {true, true, false, 2, 0}, true},
        PauseCase{"VanillaTwoMembersWaitingDoesNotPause", {true, false, true, 2, 0}, false},
        PauseCase{"VanillaThreeMembersFullPauses", {true, false, true, 3, 0}, true},
        PauseCase{"SoloModeTwoMembersTransientDoesNotPause", {true, false, false, 2, 0}, false}
    ),
    PauseCaseName());

struct RotationCase {
    const char* case_id;
    LobbyInviteRotationInput input;
    bool expected_rotate;
};

inline void PrintTo(const RotationCase& tc, std::ostream* os) {
    *os << tc.case_id;
}

struct RotationCaseName {
    std::string operator()(const ::testing::TestParamInfo<RotationCase>& info) const {
        return info.param.case_id;
    }
};

class InviteRotationDecisionSuite : public ::testing::TestWithParam<RotationCase> {};

TEST_P(InviteRotationDecisionSuite, EvaluatesStartOnlyPermanentRotationTable) {
    const RotationCase& tc = GetParam();
    const std::string title = std::string("Start-only permanent rotation decision: ") + tc.case_id;

    allure::test()
        .name(title)
        .description(
            "Permanent Steam lobby ID rotation invalidates old public links and Steam invites permanently, "
            "so it must fire exclusively when the host starts a match (`local_start_requested`) and never "
            "while configuring slots, switching modes, or filling seats in the lobby.\n\n"
            "This test verifies that:\n\n"
            "1. non-host guests never trigger permanent rotation;\n"
            "2. host `local_start_requested` triggers permanent rotation in SOLO, AI, and VANILLA / FINAL STAND "
            "whether or not the Share button was clicked;\n"
            "3. filling OPEN slots, closing OPEN slots to zero, filling 3-human VANILLA, or switching to SOLO "
            "never triggers permanent rotation while still in lobby.\n\n"
            "**Technical terms:**\n\n"
            "1. `ShouldRotateLobbyInviteId` — pure Start-only decision predicate driving `NativeRotateHostSteamLobby`.\n"
            "2. `local_start_requested` — host Start trigger indicating the lobby is entering a match or search.")
        .epic("Multiplayer & Native Runtime")
        .feature("Public Lobby Invite Links")
        .story("Start-only permanent platformLobbyID rotation decision table")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp")
        .parameter("expected_rotate", tc.expected_rotate ? "true" : "false")
        .hiddenParameter("value", tc.case_id);

    bool should_rotate = false;
    allure::step("Evaluate permanent rotation decision predicate", [&]() {
        should_rotate = ShouldRotateLobbyInviteId(tc.input);
        std::ostringstream oss;
        oss << "{"
            << "\"invite_shared\":" << (tc.input.invite_shared_for_party ? "true" : "false") << ","
            << "\"local_is_host\":" << (tc.input.local_is_host ? "true" : "false") << ","
            << "\"is_ai\":" << (tc.input.is_ai_mode ? "true" : "false") << ","
            << "\"is_solo\":" << (tc.input.is_solo_mode ? "true" : "false") << ","
            << "\"is_vanilla_or_fs\":" << (tc.input.is_vanilla_or_fs_mode ? "true" : "false") << ","
            << "\"local_start_requested\":" << (tc.input.local_start_requested ? "true" : "false") << ","
            << "\"member_count\":" << tc.input.member_count << ","
            << "\"open_slot_count\":" << tc.input.open_slot_count << ","
            << "\"should_rotate\":" << (should_rotate ? "true" : "false")
            << "}";
        AttachJson("Rotation decision input and output", oss.str());
    });

    allure::step("Verify Start-only rotation predicate outcome", [&]() {
        CheckEq(std::string("ShouldRotateLobbyInviteId returns ") + (tc.expected_rotate ? "true" : "false"),
                should_rotate, tc.expected_rotate);
    });
}

INSTANTIATE_TEST_SUITE_P(
    RotationCases,
    InviteRotationDecisionSuite,
    ::testing::Values(
        RotationCase{"GuestStartNeverRotates", {true, false, true, false, false, true, 3, 0}, false},
        RotationCase{"HostStartUnsharedAiRotates", {false, true, true, false, false, true, 1, 1}, true},
        RotationCase{"HostStartSharedAiRotates", {true, true, true, false, false, true, 2, 1}, true},
        RotationCase{"HostStartSoloRotates", {false, true, false, true, false, true, 1, 0}, true},
        RotationCase{"HostStartVanillaRotates", {true, true, false, false, true, true, 1, 0}, true},
        RotationCase{"AiOneOpenWaitingDoesNotRotate", {true, true, true, false, false, false, 1, 1}, false},
        RotationCase{"AiOneOpenFilledDoesNotRotate", {true, true, true, false, false, false, 2, 1}, false},
        RotationCase{"AiTwoOpenOneGuestDoesNotRotate", {true, true, true, false, false, false, 2, 2}, false},
        RotationCase{"AiTwoOpenBothFilledDoesNotRotate", {true, true, true, false, false, false, 3, 2}, false},
        RotationCase{"AiZeroOpenInLobbyDoesNotRotate", {true, true, true, false, false, false, 1, 0}, false},
        RotationCase{"SoloInLobbyDoesNotRotate", {true, true, false, true, false, false, 1, 0}, false},
        RotationCase{"VanillaTwoMembersInLobbyDoesNotRotate", {true, true, false, false, true, false, 2, 0}, false},
        RotationCase{"VanillaThreeMembersInLobbyDoesNotRotate", {true, true, false, false, true, false, 3, 0}, false}
    ),
    RotationCaseName());

TEST(LobbyInviteLinkSuite, OpenPartySyncReversiblePauseUnpauseAndStartRotationLifecycle) {
    allure::test()
        .name("OpenPartySyncState pauses and unpauses RelicLink platformLobbyID reversibly and rotates permanently only on Start")
        .description(
            "When a host runs an AI or VANILLA/Final Stand lobby, filling open seats must pause joinability "
            "via RelicLink `platformLobbyID = 0` without rotating the Steam lobby ID, restore the exact same "
            "`original_lo32` when a guest leaves or another slot is opened, rotate permanently only on Start, "
            "and reset cleanly when entering a new party.\n\n"
            "This test verifies that:\n\n"
            "1. a solo host in AI (including 0 OPEN) or SOLO never pauses;\n"
            "2. guest arrival in 1-OPEN AI pauses to `0` once, and guest departure restores the exact `original_lo32`;\n"
            "3. reopening a 2nd OPEN slot while 2 humans are seated unpauses to `original_lo32`, and 3rd human arrival pauses again;\n"
            "4. VANILLA mode pauses at 3 members and unpauses back to `original_lo32` when dropping to 2 members;\n"
            "5. Start triggers permanent rotation once while held, clears pause state, and party UID changes reset pause cleanly.\n\n"
            "**Technical terms:**\n\n"
            "1. `HostInviteSyncAction` — state-machine action enum (`kNone`, `kPauseZero`, `kUnpauseRestore`, `kRotatePermanent`).\n"
            "2. `ExecuteHostInviteSync` — testable coordinator invoking `setRelicPlatformLobbyId` and `rotateHostSteamLobby` ports.\n"
            "3. `original_lo32` — host's lower 32-bit Steam/RelicLink lobby ID preserved across pause and unpause cycles.")
        .epic("Multiplayer & Native Runtime")
        .feature("Public Lobby Invite Links")
        .story("Stateful reversible pause/unpause and Start-only rotation lifecycle")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp");

    struct MockSyncTransport {
        bool allow_set = true;
        bool allow_rotate = true;
        std::vector<uint32_t> sent_ids;
        std::vector<uint32_t> sent_party_los;
        int rotate_calls = 0;
    };

    MockSyncTransport mock{};
    HostInviteSyncPorts ports{};
    ports.context = &mock;
    ports.setRelicPlatformLobbyId = [](void* ctx, uint32_t partyLo, uint32_t, uint32_t lobbyId) -> bool {
        auto* m = static_cast<MockSyncTransport*>(ctx);
        if (!m->allow_set) return false;
        m->sent_party_los.push_back(partyLo);
        m->sent_ids.push_back(lobbyId);
        return true;
    };
    ports.rotateHostSteamLobby = [](void* ctx) -> bool {
        auto* m = static_cast<MockSyncTransport*>(ctx);
        if (!m->allow_rotate) return false;
        ++m->rotate_calls;
        return true;
    };

    constexpr uint32_t kOriginalLo32 = 0x857F0565u;
    OpenPartySyncState state;

    NativeLastStandPartySnapshot party_a{};
    party_a.serviceValid = true;
    party_a.hasParty = true;
    party_a.localIsHost = true;
    party_a.partyUidLo = 0x11112222u;
    party_a.partyUidHi = 0x33334444u;
    party_a.memberCount = 1u;

    allure::step("Verify solo host never pauses in AI (1 OPEN or 0 OPEN) or SOLO mode", [&]() {
        CheckFalse("AI 1-member 1-OPEN stays live",
                   state.ExecuteHostInviteSync(party_a, kOriginalLo32, true, false, false, 1, 1, false, ports));
        CheckFalse("AI 1-member 0-OPEN stays live",
                   state.ExecuteHostInviteSync(party_a, kOriginalLo32, true, false, false, 1, 0, false, ports));
        CheckFalse("SOLO 1-member stays live",
                   state.ExecuteHostInviteSync(party_a, kOriginalLo32, false, true, false, 1, 0, false, ports));
        CheckEq("No RelicLink updates sent while alone", mock.sent_ids.size(), static_cast<size_t>(0u));
        CheckFalse("Party A is not paused", state.IsInvitePausedForParty(party_a));
    });

    allure::step("Pause when 2nd human fills 1-OPEN AI slot and restore same original_lo32 when guest leaves", [&]() {
        party_a.memberCount = 2u;
        mock.allow_set = false;
        const bool failed_pause = state.ExecuteHostInviteSync(
            party_a, kOriginalLo32, true, false, false, 2, 1, false, ports);
        CheckFalse("Failed RelicLink pause call does not mark party paused", failed_pause);
        CheckFalse("Party A remains unpaused after transient failure", state.IsInvitePausedForParty(party_a));

        mock.allow_set = true;
        const bool paused = state.ExecuteHostInviteSync(
            party_a, kOriginalLo32, true, false, false, 2, 1, false, ports);
        const bool paused_repeat = state.ExecuteHostInviteSync(
            party_a, kOriginalLo32, true, false, false, 2, 1, false, ports);
        CheckTrue("2nd human filling 1-OPEN pauses RelicLink ID", paused);
        CheckFalse("Repeated tick while already paused is a no-op", paused_repeat);
        CheckTrue("Party A is tracked as paused", state.IsInvitePausedForParty(party_a));
        CheckEq("Saved original_lo32 equals 0x857F0565", state.InvitePausedOriginalLo32(), kOriginalLo32);
        CheckEq("Exactly 1 RelicLink update sent", mock.sent_ids.size(), static_cast<size_t>(1u));
        CheckEq("Pause update sent platformLobbyID = 0", mock.sent_ids[0], 0u);
        CheckEq("No Steam lobby rotation occurred on pause", mock.rotate_calls, 0);

        party_a.memberCount = 1u;
        const bool unpaused = state.ExecuteHostInviteSync(
            party_a, kOriginalLo32, true, false, false, 1, 1, false, ports);
        const bool unpaused_repeat = state.ExecuteHostInviteSync(
            party_a, kOriginalLo32, true, false, false, 1, 1, false, ports);
        CheckTrue("Guest leaving triggers reversible unpause", unpaused);
        CheckFalse("Repeated tick after unpause is a no-op", unpaused_repeat);
        CheckFalse("Party A is no longer paused", state.IsInvitePausedForParty(party_a));
        CheckEq("2 RelicLink updates sent total", mock.sent_ids.size(), static_cast<size_t>(2u));
        CheckEq("Unpause restored exact original_lo32", mock.sent_ids[1], kOriginalLo32);
    });

    allure::step("Pause on rejoin, unpause when host opens 2nd slot, and pause again at 3 members", [&]() {
        party_a.memberCount = 2u;
        CheckTrue("Guest rejoin pauses to 0 again",
                  state.ExecuteHostInviteSync(party_a, kOriginalLo32, true, false, false, 2, 1, false, ports));
        CheckEq("Rejoin pause sent 0", mock.sent_ids.back(), 0u);

        CheckTrue("Opening 2nd OPEN slot unpauses back to original_lo32",
                  state.ExecuteHostInviteSync(party_a, kOriginalLo32, true, false, false, 2, 2, false, ports));
        CheckEq("Opening 2nd slot restored original_lo32", mock.sent_ids.back(), kOriginalLo32);
        CheckFalse("Party A is live with 2nd OPEN slot available", state.IsInvitePausedForParty(party_a));

        party_a.memberCount = 3u;
        CheckTrue("3rd human filling 2nd OPEN slot pauses to 0",
                  state.ExecuteHostInviteSync(party_a, kOriginalLo32, true, false, false, 3, 2, false, ports));
        CheckEq("3-human AI pause sent 0", mock.sent_ids.back(), 0u);
    });

    allure::step("Verify VANILLA 3->2 unpause and 2->3 pause transitions", [&]() {
        party_a.memberCount = 2u;
        CheckTrue("VANILLA drop to 2 members unpauses back to original_lo32",
                  state.ExecuteHostInviteSync(party_a, kOriginalLo32, false, false, true, 2, 0, false, ports));
        CheckEq("VANILLA 2-member unpause restored original_lo32", mock.sent_ids.back(), kOriginalLo32);

        party_a.memberCount = 3u;
        CheckTrue("VANILLA full 3 members pauses to 0",
                  state.ExecuteHostInviteSync(party_a, kOriginalLo32, false, false, true, 3, 0, false, ports));
        CheckEq("VANILLA 3-member pause sent 0", mock.sent_ids.back(), 0u);

        party_a.memberCount = 2u;
        CheckTrue("VANILLA 3->2 departure unpauses back to original_lo32",
                  state.ExecuteHostInviteSync(party_a, kOriginalLo32, false, false, true, 2, 0, false, ports));
        CheckEq("VANILLA 3->2 unpause restored original_lo32", mock.sent_ids.back(), kOriginalLo32);
    });

    allure::step("Verify Start triggers permanent rotation once while held and clears pause/shared state", [&]() {
        party_a.memberCount = 3u;
        CheckTrue("Re-pause at 3 members before Start",
                  state.ExecuteHostInviteSync(party_a, kOriginalLo32, false, false, true, 3, 0, false, ports));
        CheckTrue("Arm invite-shared marker on party A", state.MarkInviteLinkSharedForActiveParty(party_a));

        const bool rotated_once = state.ExecuteHostInviteSync(
            party_a, 0u, false, false, true, 3, 0, true, ports);
        const bool rotated_while_held = state.ExecuteHostInviteSync(
            party_a, 0u, false, false, true, 3, 0, true, ports);
        CheckTrue("Start triggers permanent Steam lobby rotation even if party is locked (originalLo32=0)",
                  rotated_once);
        CheckFalse("Held local_start_requested does not spam repeated rotations", rotated_while_held);
        CheckEq("rotateHostSteamLobby called exactly once", mock.rotate_calls, 1);
        CheckFalse("Pause state cleared on permanent Start rotation", state.IsInvitePausedForParty(party_a));
        CheckFalse("Shared marker cleared on permanent Start rotation", state.IsInviteLinkSharedForParty(party_a));

        // Returning to lobby clears the Start edge latch so a later Start can rotate the fresh lobby ID.
        party_a.memberCount = 1u;
        CheckFalse("Lobby tick after match returns kNone",
                   state.ExecuteHostInviteSync(party_a, 0x99990001u, false, true, false, 1, 0, false, ports));
        CheckTrue("Subsequent Start in same party rotates the fresh lobby ID",
                  state.ExecuteHostInviteSync(party_a, 0x99990001u, false, true, false, 1, 0, true, ports));
        CheckEq("rotateHostSteamLobby increments to 2 on second match Start", mock.rotate_calls, 2);
    });

    allure::step("Verify entering a new party UID resets pause state without leaking old lobby ID", [&]() {
        party_a.memberCount = 2u;
        CheckTrue("Pause party A before switching parties",
                  state.ExecuteHostInviteSync(party_a, kOriginalLo32, true, false, false, 2, 1, false, ports));
        CheckTrue("Party A is paused", state.IsInvitePausedForParty(party_a));

        const size_t sent_before_switch = mock.sent_ids.size();
        NativeLastStandPartySnapshot party_b = party_a;
        party_b.partyUidLo = 0x55556666u;
        party_b.memberCount = 1u;

        WireTransportPorts wire_ports{};
        state.Tick(party_b, 1000u, wire_ports);
        CheckFalse("Tick on new party UID clears old party A pause state", state.IsInvitePausedForParty(party_a));
        CheckFalse("Party B is not paused", state.IsInvitePausedForParty(party_b));
        CheckFalse("Party B 1-member evaluation does not emit stale unpause",
                   state.ExecuteHostInviteSync(party_b, 0xBBBB2222u, true, false, false, 1, 1, false, ports));
        CheckEq("No stale RelicLink unpause sent after party switch", mock.sent_ids.size(), sent_before_switch);

        std::ostringstream oss;
        oss << "{"
            << "\"relic_updates_sent\":" << mock.sent_ids.size() << ","
            << "\"permanent_rotations\":" << mock.rotate_calls
            << "}";
        AttachJson("Lifecycle transition totals", oss.str());
    });
}

TEST(LobbyInviteLinkSuite, StaleInviteErrorStubAndPendingFlagWorkWithoutGameImage) {
    allure::test()
        .name("Encodes ScaleformFrontEnd stale-invite error detour stub and tracks pending error codes")
        .description(
            "When a player clicks a dead or expired invite link, DOW2's `ScaleformFrontEnd::OnInvitationEvent` "
            "normally drops non-zero errors silently. The detour trampoline must preserve all registers and flags "
            "while recording the non-zero error code so the UI pump can display a localized error popup.\n\n"
            "This test verifies that:\n\n"
            "1. `BuildStaleInviteErrorStub` emits the exact 29-byte machine code trampoline replaying "
            "`mov eax, [ebx+0x24]; cmp eax, 2` before resuming at `0x0045CD01`;\n"
            "2. undersized buffers and zero addresses are rejected safely;\n"
            "3. `RecordStaleInviteErrorForTest` and `ConsumePendingStaleInviteError` report non-zero errors once "
            "and clear on consumption or subsequent zero-error success.\n\n"
            "**Technical terms:**\n\n"
            "1. `BuildStaleInviteErrorStub` — pure x86 encoder for the 29-byte `0x0045CCFB` observation trampoline.\n"
            "2. `ConsumePendingStaleInviteError` — single-shot consumer read by the UI pump to raise the popup.")
        .epic("Multiplayer & Native Runtime")
        .feature("Public Lobby Invite Links")
        .story("Stale-link error hook stub encoding and pending error state")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("normal")
        .tag("cpp");

    allure::step("Encode 29-byte stale-invite detour stub and verify machine bytes", [&]() {
        unsigned char stub[64] = {};
        const unsigned stub_va = 0x10000000u;
        const unsigned handler_va = 0x12345678u;
        const unsigned resume_va = 0x0045CD01u;
        const unsigned written = BuildStaleInviteErrorStub(stub, sizeof(stub), stub_va, handler_va, resume_va);
        const unsigned too_small = BuildStaleInviteErrorStub(stub, kStaleInviteStubCodeBytes - 1u,
                                                             stub_va, handler_va, resume_va);

        std::ostringstream oss;
        oss << "{\"written\":" << written << ",\"hex\":\"" << HexBytes(stub, written) << "\"}";
        AttachJson("Encoded stale-invite error stub", oss.str());

        CheckEq("Stub length equals 29 bytes", written, kStaleInviteStubCodeBytes);
        CheckEq("Undersized buffer is rejected (returns 0)", too_small, 0u);
        CheckEq("Byte 0 is pushfd (0x9C)", static_cast<unsigned>(stub[0]), 0x9Cu);
        CheckEq("Byte 1 is pushad (0x60)", static_cast<unsigned>(stub[1]), 0x60u);
        CheckTrue("Bytes 2..5 read [ebx+0x24] and push eax (8B 43 24 50)",
                  stub[2] == 0x8Bu && stub[3] == 0x43u && stub[4] == 0x24u && stub[5] == 0x50u);
        CheckTrue("Bytes 6..12 load handler_va and call eax (B8 78 56 34 12 FF D0)",
                  stub[6] == 0xB8u && stub[7] == 0x78u && stub[8] == 0x56u &&
                  stub[9] == 0x34u && stub[10] == 0x12u && stub[11] == 0xFFu && stub[12] == 0xD0u);
        CheckTrue("Bytes 18..23 replay stolen 6 bytes (8B 43 24 83 F8 02)",
                  stub[18] == 0x8Bu && stub[19] == 0x43u && stub[20] == 0x24u &&
                  stub[21] == 0x83u && stub[22] == 0xF8u && stub[23] == 0x02u);
        CheckEq("Byte 24 is jmp rel32 (0xE9)", static_cast<unsigned>(stub[24]), 0xE9u);
    });

    allure::step("Verify pending stale-invite error record and single-shot consumption", [&]() {
        RecordStaleInviteErrorForTest(0);
        int code = -1;
        CheckFalse("No pending error initially", ConsumePendingStaleInviteError(&code));
        CheckEq("Cleared error code is 0", code, 0);

        RecordStaleInviteErrorForTest(2);
        CheckTrue("Non-zero error code 2 is reported once", ConsumePendingStaleInviteError(&code));
        CheckEq("Consumed error code equals 2", code, 2);
        CheckFalse("Second consumption returns false", ConsumePendingStaleInviteError(&code));

        RecordStaleInviteErrorForTest(5);
        RecordStaleInviteErrorForTest(0);
        CheckFalse("Subsequent zero-error success clears pending stale error",
                   ConsumePendingStaleInviteError(&code));
    });
}

struct ClientCallArgs {
    std::wstring pipe_name;
    InviteModTarget mod = InviteModTarget::kLss;
    uint32_t lobby_id = 0u;
    uint32_t timeout_ms = 2500u;
    LobbyJoinIpcStatus result = LobbyJoinIpcStatus::kInternalError;
};

DWORD WINAPI RunIpcClientThread(LPVOID param) {
    auto* args = static_cast<ClientCallArgs*>(param);
    args->result = SendLobbyJoinIpcRequestToPipe(
        args->pipe_name, args->mod, args->lobby_id, args->timeout_ms);
    return 0u;
}

struct MockJoinHost {
    LobbyJoinIpcStatus can_join_result = LobbyJoinIpcStatus::kOkJoining;
    bool execute_result = true;
    int can_join_calls = 0;
    int execute_calls = 0;
    uint32_t joined_lobby_id = 0u;
};

LobbyInviteJoinCallbacks MakeMockCallbacks(MockJoinHost* host) {
    LobbyInviteJoinCallbacks cb{};
    cb.context = host;
    cb.can_join_now = [](void* ctx) -> LobbyJoinIpcStatus {
        auto* h = static_cast<MockJoinHost*>(ctx);
        ++h->can_join_calls;
        return h->can_join_result;
    };
    cb.execute_native_join = [](void* ctx, uint32_t lo32) -> bool {
        auto* h = static_cast<MockJoinHost*>(ctx);
        ++h->execute_calls;
        h->joined_lobby_id = lo32;
        return h->execute_result;
    };
    return cb;
}

LobbyJoinIpcStatus RunUiPolledIpcRoundtrip(const std::wstring& pipe_name,
                                           InviteModTarget client_mod,
                                           uint32_t lobby_id,
                                           const LobbyInviteJoinCallbacks& callbacks) {
    ClientCallArgs args{};
    args.pipe_name = pipe_name;
    args.mod = client_mod;
    args.lobby_id = lobby_id;
    args.timeout_ms = 2500u;

    HANDLE thread = CreateThread(nullptr, 0u, &RunIpcClientThread, &args, 0u, nullptr);
    if (!thread) return LobbyJoinIpcStatus::kInternalError;

    const DWORD deadline = GetTickCount() + 2500u;
    while (WaitForSingleObject(thread, 5u) == WAIT_TIMEOUT) {
        (void)PollLobbyInviteIpcServer(callbacks);
        if (static_cast<int32_t>(deadline - GetTickCount()) <= 0) {
            break;
        }
    }
    WaitForSingleObject(thread, 2500u);
    CloseHandle(thread);
    return args.result;
}

LobbyJoinIpcResponse SendRawPacketToPipe(const std::wstring& pipe_name,
                                         const void* payload,
                                         DWORD payload_len,
                                         DWORD* out_bytes_read) {
    if (out_bytes_read) *out_bytes_read = 0u;
    LobbyJoinIpcResponse resp{0u, 0u, 0u, 0u};

    HANDLE pipe = INVALID_HANDLE_VALUE;
    const DWORD deadline = GetTickCount() + 1500u;
    for (;;) {
        pipe = CreateFileW(pipe_name.c_str(), GENERIC_READ | GENERIC_WRITE, 0u,
                           nullptr, OPEN_EXISTING, 0u, nullptr);
        if (pipe != INVALID_HANDLE_VALUE) break;
        if (GetLastError() != ERROR_PIPE_BUSY) return resp;
        const int32_t rem = static_cast<int32_t>(deadline - GetTickCount());
        if (rem <= 0) return resp;
        (void)WaitNamedPipeW(pipe_name.c_str(), static_cast<DWORD>(rem));
    }
    DWORD mode = PIPE_READMODE_MESSAGE;
    (void)SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr);
    DWORD written = 0u;
    if (WriteFile(pipe, payload, payload_len, &written, nullptr) && written == payload_len) {
        DWORD read = 0u;
        if (ReadFile(pipe, &resp, static_cast<DWORD>(sizeof(resp)), &read, nullptr)) {
            if (out_bytes_read) *out_bytes_read = read;
        }
    }
    CloseHandle(pipe);
    return resp;
}

TEST(LobbyInviteIpcIntegrationSuite, NamedPipeRoundtripHandlesValidJoinRefusalsAndErrors) {
    allure::test()
        .name("Named-pipe IPC server and client handle valid join, in-match, editor-active, wrong-mod, invalid-args, and unavailable pipe")
        .description(
            "When a player clicks a lobby invite link while the game is already running (or after cold-start "
            "readiness), the launcher sends the validated 32-bit lobby ID to the runtime DLL over a current-user "
            "named pipe and receives an immediate structured outcome.\n\n"
            "This test verifies that:\n\n"
            "1. connecting to a non-existent pipe returns `kPipeUnavailable` cleanly;\n"
            "2. a valid request is dispatched on the UI-thread poll, invokes `execute_native_join(0x857F0565)`, "
            "and replies `kOkJoining`;\n"
            "3. `kInMatch` and `kEditorActive` readiness refusals return the exact status without calling `execute_native_join`;\n"
            "4. an opposite-mod request returns `kWrongMod`, while zero lobby IDs and raw malformed packets return `kInvalidArgs`.\n\n"
            "**Technical terms:**\n\n"
            "1. `StartLobbyInviteIpcServerOnPipe` — named-pipe server protected by a current-user SDDL DACL.\n"
            "2. `PollLobbyInviteIpcServer` — UI-thread pump dequeuing validated join requests and returning structured status.\n"
            "3. `SendLobbyJoinIpcRequestToPipe` — pure Win32 overlapped client using `TransactNamedPipe`.")
        .epic("Multiplayer & Native Runtime")
        .feature("Public Lobby Invite Links")
        .story("Live Windows named-pipe IPC join roundtrip")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp");

    const std::wstring missing_pipe = MakeUniqueTestPipeName(L"missing");
    allure::step("Verify client reports kPipeUnavailable when no server is listening", [&]() {
        const LobbyJoinIpcStatus status =
            SendLobbyJoinIpcRequestToPipe(missing_pipe, InviteModTarget::kLss, 0x857F0565u, 500u);
        const LobbyJoinIpcStatus bad_pid =
            SendLobbyJoinIpcRequest(InviteModTarget::kLss, 0u, 0x857F0565u, 500u);
        CheckEq("Missing pipe returns kPipeUnavailable",
                static_cast<unsigned>(status),
                static_cast<unsigned>(LobbyJoinIpcStatus::kPipeUnavailable));
        CheckEq("Zero PID returns kInvalidArgs",
                static_cast<unsigned>(bad_pid),
                static_cast<unsigned>(LobbyJoinIpcStatus::kInvalidArgs));
    });

    const std::wstring live_pipe = MakeUniqueTestPipeName(L"live");
    ScopedIpcServerStop stop_guard;

    allure::step("Start current-user named-pipe server for LSS", [&]() {
        const bool started = StartLobbyInviteIpcServerOnPipe(live_pipe, InviteModTarget::kLss);
        CheckTrue("IPC server starts cleanly", started);
        CheckTrue("IsLobbyInviteIpcServerRunning returns true", IsLobbyInviteIpcServerRunning());
    });

    allure::step("Send valid join request and verify UI-thread dispatch returns kOkJoining", [&]() {
        MockJoinHost host{};
        host.can_join_result = LobbyJoinIpcStatus::kOkJoining;
        host.execute_result = true;
        const LobbyJoinIpcStatus status = RunUiPolledIpcRoundtrip(
            live_pipe, InviteModTarget::kLss, 0x857F0565u, MakeMockCallbacks(&host));

        std::ostringstream oss;
        oss << "{"
            << "\"status\":\"" << IpcStatusName(status) << "\","
            << "\"can_join_calls\":" << host.can_join_calls << ","
            << "\"execute_calls\":" << host.execute_calls << ","
            << "\"joined_lobby_id\":\"" << HexU32(host.joined_lobby_id) << "\""
            << "}";
        AttachJson("Valid join IPC roundtrip", oss.str());

        CheckEq("Client receives kOkJoining",
                static_cast<unsigned>(status),
                static_cast<unsigned>(LobbyJoinIpcStatus::kOkJoining));
        CheckEq("can_join_now invoked exactly once", host.can_join_calls, 1);
        CheckEq("execute_native_join invoked exactly once", host.execute_calls, 1);
        CheckEq("execute_native_join received 0x857F0565", host.joined_lobby_id, 0x857F0565u);
    });

    allure::step("Verify kInMatch and kEditorActive block native join execution", [&]() {
        MockJoinHost in_match_host{};
        in_match_host.can_join_result = LobbyJoinIpcStatus::kInMatch;
        const LobbyJoinIpcStatus match_status = RunUiPolledIpcRoundtrip(
            live_pipe, InviteModTarget::kLss, 0x12345678u, MakeMockCallbacks(&in_match_host));

        MockJoinHost editor_host{};
        editor_host.can_join_result = LobbyJoinIpcStatus::kEditorActive;
        const LobbyJoinIpcStatus editor_status = RunUiPolledIpcRoundtrip(
            live_pipe, InviteModTarget::kLss, 0x12345678u, MakeMockCallbacks(&editor_host));

        CheckEq("In-match refusal returns kInMatch",
                static_cast<unsigned>(match_status),
                static_cast<unsigned>(LobbyJoinIpcStatus::kInMatch));
        CheckEq("execute_native_join not invoked while in match", in_match_host.execute_calls, 0);
        CheckEq("Editor-active refusal returns kEditorActive",
                static_cast<unsigned>(editor_status),
                static_cast<unsigned>(LobbyJoinIpcStatus::kEditorActive));
        CheckEq("execute_native_join not invoked while editor is open", editor_host.execute_calls, 0);
    });

    allure::step("Verify kWrongMod and kInvalidArgs (zero ID and raw malformed packets)", [&]() {
        const LobbyJoinIpcStatus wrong_mod = SendLobbyJoinIpcRequestToPipe(
            live_pipe, InviteModTarget::kLssFs, 0x857F0565u, 1500u);
        const LobbyJoinIpcStatus zero_id = SendLobbyJoinIpcRequestToPipe(
            live_pipe, InviteModTarget::kLss, 0u, 1500u);

        LobbyJoinIpcRequest bad_magic{};
        bad_magic.magic = 0xDEADBEEFu;
        bad_magic.version = kLobbyJoinIpcVersion;
        bad_magic.mod_target = static_cast<uint8_t>(InviteModTarget::kLss);
        bad_magic.platform_lobby_id = 0x857F0565u;
        DWORD bad_magic_read = 0u;
        const LobbyJoinIpcResponse bad_magic_resp =
            SendRawPacketToPipe(live_pipe, &bad_magic, static_cast<DWORD>(sizeof(bad_magic)), &bad_magic_read);

        const unsigned char truncated[4] = {0x4Eu, 0x4Au, 0x53u, 0x4Cu};
        DWORD trunc_read = 0u;
        const LobbyJoinIpcResponse trunc_resp =
            SendRawPacketToPipe(live_pipe, truncated, static_cast<DWORD>(sizeof(truncated)), &trunc_read);

        std::ostringstream oss;
        oss << "{"
            << "\"wrong_mod\":\"" << IpcStatusName(wrong_mod) << "\","
            << "\"zero_id\":\"" << IpcStatusName(zero_id) << "\","
            << "\"bad_magic_status\":" << bad_magic_resp.status << ","
            << "\"truncated_status\":" << trunc_resp.status
            << "}";
        AttachJson("Protocol rejection outcomes", oss.str());

        CheckEq("Opposite mod request returns kWrongMod",
                static_cast<unsigned>(wrong_mod),
                static_cast<unsigned>(LobbyJoinIpcStatus::kWrongMod));
        CheckEq("Zero lobby ID request returns kInvalidArgs",
                static_cast<unsigned>(zero_id),
                static_cast<unsigned>(LobbyJoinIpcStatus::kInvalidArgs));
        CheckEq("Bad magic packet returns full 12-byte response",
                bad_magic_read, static_cast<DWORD>(sizeof(LobbyJoinIpcResponse)));
        CheckEq("Bad magic packet status equals kInvalidArgs",
                bad_magic_resp.status, static_cast<uint32_t>(LobbyJoinIpcStatus::kInvalidArgs));
        CheckEq("Truncated packet returns full 12-byte response",
                trunc_read, static_cast<DWORD>(sizeof(LobbyJoinIpcResponse)));
        CheckEq("Truncated packet status equals kInvalidArgs",
                trunc_resp.status, static_cast<uint32_t>(LobbyJoinIpcStatus::kInvalidArgs));
#ifndef LSS_ENABLE_DEVELOPMENT_PROFILE
        LobbyJoinIpcRequest dev_pause{};
        dev_pause.magic = kLobbyJoinIpcMagic;
        dev_pause.version = kLobbyJoinIpcVersion;
        dev_pause.mod_target = 0xFEu;
        dev_pause.platform_lobby_id = 0u;
        DWORD dev_pause_read = 0u;
        const LobbyJoinIpcResponse dev_pause_resp =
            SendRawPacketToPipe(live_pipe, &dev_pause, static_cast<DWORD>(sizeof(dev_pause)), &dev_pause_read);

        LobbyJoinIpcRequest dev_unpause{};
        dev_unpause.magic = kLobbyJoinIpcMagic;
        dev_unpause.version = kLobbyJoinIpcVersion;
        dev_unpause.mod_target = 0xFDu;
        dev_unpause.platform_lobby_id = 0x857F0565u;
        DWORD dev_unpause_read = 0u;
        const LobbyJoinIpcResponse dev_unpause_resp =
            SendRawPacketToPipe(live_pipe, &dev_unpause, static_cast<DWORD>(sizeof(dev_unpause)), &dev_unpause_read);

        CheckEq("Release build rejects dev pause opcode (0xFE) with kInvalidArgs",
                dev_pause_resp.status, static_cast<uint32_t>(LobbyJoinIpcStatus::kInvalidArgs));
        CheckEq("Release build rejects dev unpause opcode (0xFD) with kInvalidArgs",
                dev_unpause_resp.status, static_cast<uint32_t>(LobbyJoinIpcStatus::kInvalidArgs));
#endif
    });

    allure::step("Stop IPC server and verify clean shutdown", [&]() {
        StopLobbyInviteIpcServer();
        CheckFalse("IsLobbyInviteIpcServerRunning returns false after stop",
                   IsLobbyInviteIpcServerRunning());
        const LobbyJoinIpcStatus after_stop =
            SendLobbyJoinIpcRequestToPipe(live_pipe, InviteModTarget::kLss, 0x857F0565u, 500u);
        CheckEq("Post-shutdown pipe returns kPipeUnavailable",
                static_cast<unsigned>(after_stop),
                static_cast<unsigned>(LobbyJoinIpcStatus::kPipeUnavailable));
    });
}

struct SyntheticNativePartyFixture {
    std::vector<unsigned char> image;
    std::vector<unsigned char> manager;
    unsigned char account_record[lss::dow2::kAccountRecordStatusOffset + sizeof(unsigned)] = {};
    unsigned char party_record[lss_network::kPartyRecordLockStateOffset + sizeof(unsigned)] = {};
    unsigned char party_link[lss::dow2::kPartyLinkLocalIsHostOffset + 1u] = {};
    unsigned char party_entries[lss::dow2::kPartyEntryStride] = {};
    unsigned dummy_session = 1u;
    unsigned base = 0u;

    static void WriteU32(unsigned char* buf, unsigned offset, unsigned value) {
        std::memcpy(buf + offset, &value, sizeof(value));
    }

    static unsigned Addr(const void* ptr) {
        return static_cast<unsigned>(reinterpret_cast<uintptr_t>(ptr));
    }

    SyntheticNativePartyFixture()
        : image(lss::dow2::kPartyManagerRva + sizeof(unsigned), 0u),
          manager(lss_network::kPlatformInviteManagerSubOffset +
                      lss_network::kPlatformInviteManagerSubBytes, 0u),
          base(Addr(image.data())) {
        using namespace lss::dow2;
        WriteU32(image.data(), kPartyManagerRva, Addr(manager.data()));

        unsigned char* ps = manager.data() + kPartyServiceOffset;
        WriteU32(ps, 0u, base + kPartyServiceVtableRva);
        WriteU32(ps, kPartyArrayOffset, Addr(party_entries));
        WriteU32(ps, kPartyRosterCountOffset, 1u);
        ps[lss_network::kPartySteamCreatePendingOffset] = 0u;
        WriteU32(ps, lss_network::kPartySteamLobbyLoOffset, 0x857F0565u);
        WriteU32(ps, lss_network::kPartySteamLobbyHiOffset, kValidSteamLobbyHi32);

        unsigned char* acct = manager.data() + kAccountServiceOffset;
        WriteU32(acct, 0u, base + kAccountServiceVtableRva);
        WriteU32(acct, kAccountSessionPtrOffset, Addr(&dummy_session));
        WriteU32(acct, kAccountRecordPtrOffset, Addr(account_record));
        WriteU32(account_record, kAccountRecordStatusOffset, 0u);
        WriteU32(account_record, kAccountRecordUidLoOffset, 0x1001u);
        WriteU32(account_record, kAccountRecordUidHiOffset, 0x2002u);

        WriteU32(party_entries, 0u, Addr(party_record));
        WriteU32(party_record, kPartyRecordStateOffset, kPartyRecordStateActive);
        WriteU32(party_record, kPartyRecordUidLoOffset, 0xAAAABBBBu);
        WriteU32(party_record, kPartyRecordUidHiOffset, 0xCCCCDDDDu);
        WriteU32(party_record, kPartyRecordLinkOffset, Addr(party_link));
        WriteU32(party_record, lss_network::kPartyRecordPlatformLobbyIdOffset, 0x857F0565u);
        WriteU32(party_record, lss_network::kPartyRecordLockStateOffset, 0u);
        party_link[kPartyLinkLocalIsHostOffset] = 1u;
    }
};

TEST(LobbyInviteLinkSuite, NativeHostPartyGuardsRejectPreLoginAndReadLockStateCleanly) {
    allure::test()
        .name("Native party lock reader and pre-login join guard fail closed before Relic Online login and report host lock state")
        .description(
            "During cold game startup before Relic Online finishes logging in, the native party manager or "
            "account session is not yet initialized; attempting to invoke `0x005A8010` early would dereference "
            "a null manager pointer. In addition, Final Stand lobby auto-rotation must detect when the host's "
            "active party advertisement enters the locked state on Start.\n\n"
            "This test verifies that:\n\n"
            "1. `ReadNativeHostInviteLobbyId` reads `0x857F0565` when unlocked and fails closed once locked;\n"
            "2. `ReadNativeHostPartyLocked` reports `false` when unlocked, `true` when locked, and fails closed "
            "for non-host guests or null pointers;\n"
            "3. `ExecuteNativeDow2PlatformLobbyJoin` pins the verified `0x0109BA44` -> `0x010A963C` -> `0x005A8010` "
            "chain and fails closed without crashing when the party manager or Relic Online session is not ready.\n\n"
            "**Technical terms:**\n\n"
            "1. `ReadNativeHostPartyLocked` — page-guarded reader for `[chosenRecord + 0x1D4] != 0` on active host parties.\n"
            "2. `IsRelicOnlineAccountReady` — pre-join guard verifying `*(0x01335030)`, `0x010C`/`0x0B10`/`0x1C10` readability, "
            "party service vtable, and active Relic account session before calling `0x005A8010`.")
        .epic("Multiplayer & Native Runtime")
        .feature("Public Lobby Invite Links")
        .story("Native party lock-state reader and pre-login Relic Online safety guard")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp");

    SyntheticNativePartyFixture fx;

    allure::step("Verify unlocked host party returns invite lobby ID and locked=false", [&]() {
        uint32_t lobby_id = 0u;
        bool locked = true;
        const bool got_id = ReadNativeHostInviteLobbyId(&lobby_id, fx.base);
        const bool got_lock = ReadNativeHostPartyLocked(&locked, fx.base);
        CheckTrue("ReadNativeHostInviteLobbyId succeeds on ready unlocked host party", got_id);
        CheckEq("ReadNativeHostInviteLobbyId returns 0x857F0565", lobby_id, 0x857F0565u);
        CheckTrue("ReadNativeHostPartyLocked succeeds on active host party", got_lock);
        CheckFalse("Unlocked party reports locked=false", locked);
    });

    allure::step("Lock party advertisement and verify locked=true blocks invite sharing", [&]() {
        SyntheticNativePartyFixture::WriteU32(
            fx.party_record, lss_network::kPartyRecordLockStateOffset, 1u);
        uint32_t lobby_id = 0xDEADBEEFu;
        bool locked = false;
        const bool got_id = ReadNativeHostInviteLobbyId(&lobby_id, fx.base);
        const bool got_lock = ReadNativeHostPartyLocked(&locked, fx.base);
        CheckFalse("ReadNativeHostInviteLobbyId fails closed when party is locked", got_id);
        CheckEq("Failed ReadNativeHostInviteLobbyId zeros output", lobby_id, 0u);
        CheckTrue("ReadNativeHostPartyLocked succeeds when host party is locked", got_lock);
        CheckTrue("Locked party reports locked=true", locked);
    });

    allure::step("Verify non-host guest and null pointers fail closed in ReadNativeHostPartyLocked", [&]() {
        fx.party_link[lss::dow2::kPartyLinkLocalIsHostOffset] = 0u;
        bool locked = true;
        CheckFalse("ReadNativeHostPartyLocked rejects non-host guest party",
                   ReadNativeHostPartyLocked(&locked, fx.base));
        CheckFalse("Failed ReadNativeHostPartyLocked resets out_locked to false", locked);
        CheckFalse("ReadNativeHostPartyLocked rejects null output pointer",
                   ReadNativeHostPartyLocked(nullptr, fx.base));
    });

    allure::step("Verify ExecuteNativeDow2PlatformLobbyJoin pins and fails closed before Relic Online login", [&]() {
        // Verify exact pinned DOW2.exe RVAs for the Main Menu + Lobby join chain
        // (0x0045B553 -> 0x0109BA44[+0x40]=0x004C90A0 -> 0x010A963C[+0x18]=0x005A8010 -> [+0x20]=0x005A6D00).
        CheckEq("Online root vtable RVA equals 0x00C9BA44",
                lss_network::kOnlineRootVtableRva, 0x00C9BA44u);
        CheckEq("Online root GetPlatformInviteService RVA equals 0x000C90A0",
                lss_network::kOnlineRootGetPlatformInviteSvcRva, 0x000C90A0u);
        CheckEq("WorldwideInvitationService vtable RVA equals 0x00CA963C",
                lss_network::kPlatformInviteSvcVtableRva, 0x00CA963Cu);
        CheckEq("WorldwideInvitationService join slot RVA equals 0x001A8010",
                lss_network::kPlatformInviteSvcJoinRva, 0x001A8010u);
        CheckEq("WorldwidePlatformInvitationAccepted slot RVA equals 0x001A6D00",
                lss_network::kPlatformInviteSvcAcceptedRva, 0x001A6D00u);
        CheckEq("WorldwideAdvertisementService offset equals 0x16E8",
                lss::open_sync::kAdvertisementServiceOffset, 0x16E8u);
        CheckEq("WorldwideAdvertisementService vtable RVA equals 0x00CAF73C",
                lss::open_sync::kAdvertisementServiceVtableRva, 0x00CAF73Cu);
        CheckEq("WorldwideUpdatePlatformLobbyIDAsync RVA equals 0x001E7C20",
                lss::open_sync::kUpdatePlatformLobbyIdAsyncRva, 0x001E7C20u);
        CheckEq("AsyncJobDriver::StartDynamic RVA equals 0x00158E00",
                lss::open_sync::kAsyncJobDriverStartDynamicRva, 0x00158E00u);
        CheckEq("RelicLink manager lock offset equals 0x010C",
                lss::open_sync::kRelicLinkManagerLockOffset, 0x010Cu);
        CheckEq("AsyncJobDriver offset equals 0x0B10",
                lss::open_sync::kAsyncJobDriverOffset, 0x0B10u);

        // Account record status != 0 (not logged in) -> must refuse before touching online_root.
        SyntheticNativePartyFixture::WriteU32(
            fx.account_record, lss::dow2::kAccountRecordStatusOffset, 1u);
        const bool join_not_logged_in = ExecuteNativeDow2PlatformLobbyJoin(fx.base, 0x857F0565u);

        // Null AccountService session pointer -> must refuse (matches AccountService::IsLoggedIn).
        SyntheticNativePartyFixture::WriteU32(
            fx.account_record, lss::dow2::kAccountRecordStatusOffset, 0u);
        SyntheticNativePartyFixture::WriteU32(
            fx.manager.data() + lss::dow2::kAccountServiceOffset,
            lss::dow2::kAccountSessionPtrOffset, 0u);
        const bool join_null_session = ExecuteNativeDow2PlatformLobbyJoin(fx.base, 0x857F0565u);

        // Null party manager pointer at kPartyManagerRva -> must refuse cleanly without deref.
        SyntheticNativePartyFixture::WriteU32(fx.image.data(), lss::dow2::kPartyManagerRva, 0u);
        const bool join_null_manager = ExecuteNativeDow2PlatformLobbyJoin(fx.base, 0x857F0565u);

        // Zero platform lobby ID -> must refuse immediately.
        const bool join_zero_id = ExecuteNativeDow2PlatformLobbyJoin(fx.base, 0u);

        CheckFalse("Join refuses when Relic Online account status is non-zero", join_not_logged_in);
        CheckFalse("Join refuses when AccountService session pointer is null", join_null_session);
        CheckFalse("Join refuses when party manager pointer is null", join_null_manager);
        CheckFalse("Join refuses when platform_lobby_id is zero", join_zero_id);
    });
}

} // namespace
