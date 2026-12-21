#include "tests/support/allure_test_helpers.h"
#include "final_stand_version.generated.h"
#include "../../src/adapters/dow2/network/online_compatibility_identity.h"
#include "../../src/core/session/session_state.h"

#include <cstring>
#include <ostream>
#include <sstream>
#include <string>

namespace {

using lss::network::ActiveOnlineCompatibilityPolicy;
using lss::network::BuildCompatSitePatch;
using lss::network::CompatibilityIdentityMode;
using lss::network::ConfigureOnlineCompatibilityPolicy;
using lss::network::DefaultOnlineCompatibilityPolicy;
using lss::network::OnlineCompatibilityPolicy;
using lss::network::RunOnlineCompatibilityIdentitySelfTest;
using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckTrue;
using lss::test::JsonEscape;

const char* ModeName(CompatibilityIdentityMode mode) {
    switch (mode) {
    case CompatibilityIdentityMode::Disabled: return "Disabled";
    case CompatibilityIdentityMode::UnifiedDow2: return "UnifiedDow2";
    case CompatibilityIdentityMode::PinnedModAlias: return "PinnedModAlias";
    default: return "Unknown";
    }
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

std::string FormatPolicyJson(const OnlineCompatibilityPolicy& policy,
                             bool patchBuilt,
                             unsigned patchLen,
                             const unsigned char* patch,
                             const char* why) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"mode\": \"" << ModeName(policy.mode) << "\",\n"
        << "  \"source_mod\": \"" << JsonEscape(policy.sourceModName ? policy.sourceModName : "") << "\",\n"
        << "  \"target_mod\": \"" << JsonEscape(policy.targetModName ? policy.targetModName : "") << "\",\n"
        << "  \"expected_version\": \"" << JsonEscape(policy.expectedVersion ? policy.expectedVersion : "") << "\",\n"
        << "  \"use_stock_dow2_fast_path\": " << (policy.useStockDow2LiteralFastPath ? "true" : "false") << ",\n"
        << "  \"patch_built\": " << (patchBuilt ? "true" : "false") << ",\n"
        << "  \"patch_len\": " << patchLen << ",\n"
        << "  \"patch_hex\": \"" << HexBytes(patch, patchLen) << "\",\n"
        << "  \"reason\": \"" << JsonEscape(why ? why : "") << "\"\n"
        << "}";
    return oss.str();
}

struct PolicyCase {
    const char* caseId;
    const char* productLabel;
    unsigned productId;
    const char* versionOverride;
    CompatibilityIdentityMode expectedMode;
    const char* expectedSource;
    const char* expectedTarget;
    const char* expectedVersion;
    bool expectedFastPath;
    unsigned targetLiteralVa;
    bool expectPatchOk;
    unsigned expectedPatchLen;
    unsigned char expectedPatchBytes[7];
};

inline void PrintTo(const PolicyCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

struct PolicyParamName {
    std::string operator()(const ::testing::TestParamInfo<PolicyCase>& info) const {
        return info.param.caseId;
    }
};

class CompatibilityPolicySuite : public ::testing::TestWithParam<PolicyCase> {};

TEST_P(CompatibilityPolicySuite, ResolvesDefaultPolicyAndBuildsSitePatch) {
    const PolicyCase& tc = GetParam();
    const std::string title = std::string("Default compatibility policy and site patch: ") + tc.caseId;

    allure::test()
        .name(title)
        .description(
            "When a player opens multiplayer matchmaking in VANILLA mode, the mod must advertise "
            "the expected stock or Final Stand compatibility identity without altering vanilla assets.\n\n"
            "This test verifies that:\n\n"
            "1. `DefaultOnlineCompatibilityPolicy` selects the expected identity mode, source/target mod names, "
            "and descriptor version for each product;\n"
            "2. `BuildCompatSitePatch` emits the exact 2-byte `EB 00` fast-path for LSS, the 7-byte "
            "`EB 00 B8 <va>` alias patch for LSSFS, or rejects disabled products.\n\n"
            "**Technical terms:**\n\n"
            "1. `UnifiedDow2` — LSS mode that falls through to the engine's stock `\"DOW2\"` (`\"3.19\"`) literal.\n"
            "2. `PinnedModAlias` — LSSFS mode that loads `\"finalstand\"` (pinned or custom descriptor version).\n"
            "3. `BuildCompatSitePatch` — pure encoder generating the 2-byte or 7-byte x86 instruction patch.")
        .epic("Multiplayer & Native Runtime")
        .feature("Online Compatibility Identity Digest")
        .story("Product compatibility policy and site patch encoding")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp")
        .parameter("product", tc.productLabel)
        .parameter("expected_mode", ModeName(tc.expectedMode))
        .hiddenParameter("value", tc.caseId);

    OnlineCompatibilityPolicy policy = {};
    unsigned char patch[7] = {};
    unsigned patchLen = 0u;
    const char* why = nullptr;
    bool built = false;

    allure::step("Resolve default policy and build compatibility site patch", [&]() {
        policy = DefaultOnlineCompatibilityPolicy(tc.productId, tc.versionOverride);
        built = BuildCompatSitePatch(policy, tc.targetLiteralVa, patch, sizeof(patch), &patchLen, &why);
        AttachJson("Resolved policy and patch output",
                   FormatPolicyJson(policy, built, patchLen, patch, why));
    });

    allure::step("Verify policy fields and emitted patch bytes", [&]() {
        CheckEq("Policy mode matches expected mode",
                static_cast<unsigned>(policy.mode),
                static_cast<unsigned>(tc.expectedMode));
        CheckTrue("Source mod name matches expected token",
                  policy.sourceModName != nullptr &&
                  std::strcmp(policy.sourceModName, tc.expectedSource) == 0);
        CheckTrue("Target mod name matches expected token",
                  policy.targetModName != nullptr &&
                  std::strcmp(policy.targetModName, tc.expectedTarget) == 0);
        CheckTrue("Expected version matches policy version",
                  policy.expectedVersion != nullptr &&
                  std::strcmp(policy.expectedVersion, tc.expectedVersion) == 0);
        CheckEq("Stock DOW2 literal fast-path flag matches",
                policy.useStockDow2LiteralFastPath, tc.expectedFastPath);
        CheckEq("BuildCompatSitePatch return status matches expectation", built, tc.expectPatchOk);
        CheckEq("Emitted patch length matches expectation", patchLen, tc.expectedPatchLen);
        if (tc.expectPatchOk) {
            CheckTrue("Emitted patch machine bytes match expected opcode sequence",
                      std::memcmp(patch, tc.expectedPatchBytes, tc.expectedPatchLen) == 0);
        }
    });
}

INSTANTIATE_TEST_SUITE_P(
    DefaultPolicies,
    CompatibilityPolicySuite,
    ::testing::Values(
        PolicyCase{
            "LssDefaultDow2",
            "LSS",
            lss::version::kProductLss,
            nullptr,
            CompatibilityIdentityMode::UnifiedDow2,
            "LSS",
            "DOW2",
            "3.19",
            true,
            0u,
            true,
            2u,
            {0xEBu, 0x00u, 0u, 0u, 0u, 0u, 0u}
        },
        PolicyCase{
            "LssFsDefaultFinalStand",
            "LSSFS",
            lss::version::kProductLssFs,
            nullptr,
            CompatibilityIdentityMode::PinnedModAlias,
            "LSSFS",
            "finalstand",
            LSS_PINNED_FINAL_STAND_VERSION,
            false,
            0x12345678u,
            true,
            7u,
            {0xEBu, 0x00u, 0xB8u, 0x78u, 0x56u, 0x34u, 0x12u}
        },
        PolicyCase{
            "LssFsCustomDescriptorVersion",
            "LSSFS (0.684)",
            lss::version::kProductLssFs,
            "0.684",
            CompatibilityIdentityMode::PinnedModAlias,
            "LSSFS",
            "finalstand",
            "0.684",
            false,
            0x12345678u,
            true,
            7u,
            {0xEBu, 0x00u, 0xB8u, 0x78u, 0x56u, 0x34u, 0x12u}
        },
        PolicyCase{
            "ThirdVariantDisabled",
            "ThirdVariant",
            lss::version::kProductThirdVariant,
            nullptr,
            CompatibilityIdentityMode::Disabled,
            "",
            "",
            "",
            false,
            0x12345678u,
            false,
            0u,
            {0u, 0u, 0u, 0u, 0u, 0u, 0u}
        }
    ),
    PolicyParamName());

TEST(OnlineCompatibilityIdentitySuite, SitePatchAndPolicyConfigurationNegativeBoundaries) {
    allure::test()
        .name("Rejects invalid site patch buffers, null alias addresses, and malformed policies")
        .description(
            "Invalid inputs to the compatibility identity encoder must fail closed before any "
            "executable bytes or process-wide policy settings are altered.\n\n"
            "This test verifies that:\n\n"
            "1. `BuildCompatSitePatch` rejects a zero `targetLiteralVa` in `PinnedModAlias` mode;\n"
            "2. `BuildCompatSitePatch` rejects `Disabled` policies, null output buffers, and undersized capacities;\n"
            "3. `ConfigureOnlineCompatibilityPolicy` rejects oversized mod names without mutating active state.\n\n"
            "**Technical terms:**\n\n"
            "1. `compat_target_literal_null` — refusal reason when `PinnedModAlias` lacks a target string VA.\n"
            "2. `compat_patch_buffer_small` — refusal reason when output capacity is below 2 or 7 bytes.\n"
            "3. `ConfigureOnlineCompatibilityPolicy` — bounded setter updating process-lifetime policy strings.")
        .epic("Multiplayer & Native Runtime")
        .feature("Online Compatibility Identity Digest")
        .story("Negative boundaries for patch encoding and policy configuration")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("normal")
        .tag("cpp");

    const OnlineCompatibilityPolicy lssPol = DefaultOnlineCompatibilityPolicy(lss::version::kProductLss);
    const OnlineCompatibilityPolicy fsPol = DefaultOnlineCompatibilityPolicy(lss::version::kProductLssFs);
    const OnlineCompatibilityPolicy thirdPol = DefaultOnlineCompatibilityPolicy(lss::version::kProductThirdVariant);

    allure::step("Verify BuildCompatSitePatch rejects invalid arguments and capacities", [&]() {
        unsigned char patch[7] = {};
        unsigned patchLen = 99u;
        const char* why = nullptr;

        const bool nullVaOk = BuildCompatSitePatch(fsPol, 0u, patch, sizeof(patch), &patchLen, &why);
        AttachJson("Null literal VA rejection", FormatPolicyJson(fsPol, nullVaOk, patchLen, patch, why));
        CheckFalse("Alias mode rejects targetLiteralVa == 0", nullVaOk);
        CheckEq("Null literal VA resets patchLen to 0", patchLen, 0u);
        CheckTrue("Null literal VA sets compat_target_literal_null",
                  why != nullptr && std::strcmp(why, "compat_target_literal_null") == 0);

        const bool disabledOk = BuildCompatSitePatch(thirdPol, 0x12345678u, patch, sizeof(patch), &patchLen, &why);
        CheckFalse("Disabled policy is rejected", disabledOk);
        CheckTrue("Disabled policy sets compat_policy_disabled",
                  why != nullptr && std::strcmp(why, "compat_policy_disabled") == 0);

        const bool smallAliasOk = BuildCompatSitePatch(fsPol, 0x12345678u, patch, 6u, &patchLen, &why);
        CheckFalse("Undersized 6-byte buffer rejected for 7-byte alias patch", smallAliasOk);
        CheckTrue("Small alias buffer sets compat_patch_buffer_small",
                  why != nullptr && std::strcmp(why, "compat_patch_buffer_small") == 0);

        const bool smallFastOk = BuildCompatSitePatch(lssPol, 0u, patch, 1u, &patchLen, &why);
        CheckFalse("Undersized 1-byte buffer rejected for 2-byte fast-path patch", smallFastOk);

        const bool nullOutOk = BuildCompatSitePatch(lssPol, 0u, nullptr, 7u, &patchLen, &why);
        CheckFalse("Null output buffer is rejected", nullOutOk);
    });

    allure::step("Verify ConfigureOnlineCompatibilityPolicy validates string bounds and restores cleanly", [&]() {
        const OnlineCompatibilityPolicy prior = ActiveOnlineCompatibilityPolicy();
        OnlineCompatibilityPolicy badPolicy = fsPol;
        badPolicy.sourceModName = "LSSFS_MOD_NAME_EXCEEDING_THIRTY_ONE_CHARACTER_CAPACITY";
        const bool badConfigured = ConfigureOnlineCompatibilityPolicy(badPolicy);
        const OnlineCompatibilityPolicy afterBad = ActiveOnlineCompatibilityPolicy();

        CheckFalse("Oversized sourceModName is rejected", badConfigured);
        CheckEq("Failed configuration preserves prior policy mode",
                static_cast<unsigned>(afterBad.mode),
                static_cast<unsigned>(prior.mode));

        CheckTrue("Restoring default LSS policy succeeds", ConfigureOnlineCompatibilityPolicy(lssPol));
        const OnlineCompatibilityPolicy activeLss = ActiveOnlineCompatibilityPolicy();
        CheckEq("Active mode is UnifiedDow2 after restore",
                static_cast<unsigned>(activeLss.mode),
                static_cast<unsigned>(CompatibilityIdentityMode::UnifiedDow2));
    });
}

TEST(OnlineCompatibilityIdentitySuite, SyntheticIdentitySelfTest) {
    allure::test()
        .name("Synthetic engine image executes full DOW2 and finalstand identity self-test")
        .description(
            "Validates the complete online compatibility rewrite lifecycle inside an isolated synthetic "
            "executable page, verifying signature checks, record string rewrites, search dispatch "
            "transitions, and clean teardown.\n\n"
            "This test verifies that:\n\n"
            "1. `RunOnlineCompatibilityIdentitySelfTest` completes with zero failures across both "
            "Retribution (`DOW2` / `3.19`) and Final Stand (`finalstand`) paths;\n"
            "2. the diagnostic summary reports `\"ok ...\"` and restores all global state cleanly.\n\n"
            "**Technical terms:**\n\n"
            "1. `RunOnlineCompatibilityIdentitySelfTest` — synthetic `VirtualAlloc` image test for site patching "
            "and compatibility record rewrites.\n"
            "2. `RecordRewriteWith` / `RecordRestoreWith` — bounded record string swap helpers.")
        .epic("Multiplayer & Native Runtime")
        .feature("Online Compatibility Identity Digest")
        .story("Synthetic engine compatibility self-test")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-network")
        .severity("critical")
        .tag("cpp");

    char detail[256] = {};
    unsigned failCode = 1u;

    allure::step("Run synthetic online compatibility identity self-test", [&]() {
        failCode = RunOnlineCompatibilityIdentitySelfTest(detail, sizeof(detail));
        std::ostringstream oss;
        oss << "{\n"
            << "  \"fail_code\": " << failCode << ",\n"
            << "  \"detail\": \"" << JsonEscape(detail) << "\"\n"
            << "}";
        AttachJson("Synthetic self-test result", oss.str());
    });

    allure::step("Verify self-test passes with ok summary", [&]() {
        CheckEq("SelfTest failCode equals 0", failCode, 0u);
        CheckTrue("SelfTest detail begins with \"ok \"", std::strncmp(detail, "ok ", 3u) == 0);
    });
}

} // namespace
