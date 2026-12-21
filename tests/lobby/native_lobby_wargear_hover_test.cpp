#include "tests/support/allure_test_helpers.h"
#include "../../src/adapters/dow2/ui/lobby/party/native_lobby_wargear_hover.h"

#include <cstdint>
#include <cstring>
#include <ostream>
#include <sstream>
#include <string>

namespace {

unsigned ReadU32(const unsigned char* buf, unsigned offset) {
    unsigned value = 0u;
    std::memcpy(&value, buf + offset, sizeof(value));
    return value;
}

std::string HexU32(unsigned value) {
    std::ostringstream oss;
    oss << "0x" << std::hex << std::uppercase;
    oss.width(8);
    oss.fill('0');
    oss << value;
    return oss.str();
}

std::string FormatStubBuildJson(const char* scenario,
                                unsigned stubVa,
                                unsigned helperVa,
                                unsigned resumeVa,
                                unsigned builtBytes,
                                const unsigned char* stub) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"scenario\": \"" << lss::test::JsonEscape(scenario) << "\",\n"
        << "  \"stub_va\": \"" << HexU32(stubVa) << "\",\n"
        << "  \"helper_va\": \"" << HexU32(helperVa) << "\",\n"
        << "  \"resume_va\": \"" << HexU32(resumeVa) << "\",\n"
        << "  \"built_bytes\": " << builtBytes;
    if (stub && builtBytes == lss::dow2::kNativeLobbyWargearHoverStubLength) {
        oss << ",\n"
            << "  \"call_opcode\": \"" << HexU32(stub[30]) << "\",\n"
            << "  \"helper_rel32\": \"" << HexU32(ReadU32(stub, 31u)) << "\",\n"
            << "  \"test_eax_opcode\": \"" << HexU32((static_cast<unsigned>(stub[58]) << 8u) | stub[59]) << "\",\n"
            << "  \"jmp_opcode\": \"" << HexU32(stub[60]) << "\",\n"
            << "  \"resume_rel32\": \"" << HexU32(ReadU32(stub, 61u)) << "\"\n";
    } else {
        oss << "\n";
    }
    oss << "}";
    return oss.str();
}

unsigned DummyHoverResolver(unsigned, unsigned, unsigned, unsigned, unsigned originalItem) {
    return originalItem;
}

struct Rel32RangeCase {
    const char* paramName;
    const char* descriptionLabel;
    unsigned stubVa;
    unsigned helperVa;
    unsigned resumeVa;
    unsigned expectedBytes;
};

inline void PrintTo(const Rel32RangeCase& tc, std::ostream* os) {
    *os << tc.paramName;
}

struct Rel32RangeParamName {
    std::string operator()(const ::testing::TestParamInfo<Rel32RangeCase>& info) const {
        return info.param.paramName;
    }
};

class NativeLobbyWargearHoverRel32Suite : public ::testing::TestWithParam<Rel32RangeCase> {};

TEST(NativeLobbyWargearHoverSuite, NullOutputBufferIsRejected) {
    allure::test()
        .name("Null stub output buffer is rejected safely")
        .description(
            "Before patching the lobby wargear hover site, the detour stub encoder must refuse a "
            "null destination buffer without writing bytes.\n\n"
            "**Technical terms:**\n\n"
            "1. `BuildNativeLobbyWargearHoverStub` — emits the 65-byte x86 `fxsave`/`fxrstor` hover detour.\n"
            "2. `kNativeLobbyWargearHoverStubLength` — expected 65-byte stub size.")
        .epic("Multiplayer & Native Runtime")
        .feature("Native Lobby Wargear Hover Detour Stub")
        .story("Detour stub buffer validation")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("critical")
        .tag("cpp");

    unsigned built = 999u;
    const unsigned stubVa = 0x10000000u;
    const unsigned helperVa = 0x10023450u;
    const unsigned resumeVa = 0x004904A0u;

    allure::step("Invoke stub builder with null output pointer", [&]() {
        built = lss::dow2::BuildNativeLobbyWargearHoverStub(nullptr, stubVa, helperVa, resumeVa);
        lss::test::AttachJson("Null buffer build result",
                              FormatStubBuildJson("null_output_buffer", stubVa, helperVa, resumeVa, built, nullptr));
    });

    allure::step("Verify zero bytes are emitted", [&]() {
        lss::test::CheckEq("Built byte count equals 0", built, 0u);
    });
}

TEST(NativeLobbyWargearHoverSuite, EmitsValidFxsaveHoverDetourStubWithExactRel32Displacements) {
    allure::test()
        .name("Emits 65-byte fxsave/fxrstor hover detour stub with exact rel32 displacements")
        .description(
            "When a player hovers over a companion wargear slot in the Last Stand party lobby, "
            "the native detour stub preserves all CPU and SSE registers around the C++ resolver "
            "call, replaces `EAX` with the resolved item descriptor, replays `test eax,eax`, "
            "and jumps back to the engine's tooltip display branch.\n\n"
            "**Technical terms:**\n\n"
            "1. `BuildNativeLobbyWargearHoverStub` — emits x86 machine code and patches two `rel32` displacements.\n"
            "2. `helperRel` (offset `31`) — signed 32-bit relative offset for `call SelectLobbyWargearHoverItem`.\n"
            "3. `resumeRel` (offset `61`) — signed 32-bit relative offset for `jmp kHoverResumeVa`.")
        .epic("Multiplayer & Native Runtime")
        .feature("Native Lobby Wargear Hover Detour Stub")
        .story("Detour stub machine code emission and rel32 encoding")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("critical")
        .tag("cpp");

    unsigned char stub[lss::dow2::kNativeLobbyWargearHoverStubLength] = {};
    const unsigned stubVa = 0x10000000u;
    const unsigned helperVa = 0x10023450u;
    const unsigned resumeVa = 0x004904A0u;
    unsigned built = 0u;

    allure::step("Build 65-byte hover detour stub", [&]() {
        built = lss::dow2::BuildNativeLobbyWargearHoverStub(stub, stubVa, helperVa, resumeVa);
        lss::test::AttachJson("Emitted hover detour stub",
                              FormatStubBuildJson("valid_stub", stubVa, helperVa, resumeVa, built, stub));
    });

    allure::step("Verify stub length, x86 opcodes, and rel32 offsets", [&]() {
        lss::test::CheckEq("Emitted byte count equals 65", built, 65u);
        lss::test::CheckEq("Emitted byte count matches kNativeLobbyWargearHoverStubLength",
                           built, lss::dow2::kNativeLobbyWargearHoverStubLength);
        lss::test::CheckEq("Prologue begins with pushfd (0x9C)", stub[0], 0x9Cu);
        lss::test::CheckEq("Prologue pushes general-purpose registers (0x60)", stub[1], 0x60u);
        lss::test::CheckEq("Helper call opcode at offset 30 is 0xE8", stub[30], 0xE8u);
        lss::test::CheckEq("Epilogue pops general-purpose registers (0x61)", stub[56], 0x61u);
        lss::test::CheckEq("Epilogue restores flags (0x9D)", stub[57], 0x9Du);
        lss::test::CheckEq("Replayed test eax,eax first byte at offset 58 is 0x85", stub[58], 0x85u);
        lss::test::CheckEq("Replayed test eax,eax second byte at offset 59 is 0xC0", stub[59], 0xC0u);
        lss::test::CheckEq("Resume jmp opcode at offset 60 is 0xE9", stub[60], 0xE9u);

        const unsigned expectedHelperRel = helperVa - (stubVa + 35u);
        const unsigned expectedResumeRel = resumeVa - (stubVa + 65u);
        lss::test::CheckEq("Helper rel32 at offset 31 matches target - (stubVa + 35)",
                           ReadU32(stub, 31u), expectedHelperRel);
        lss::test::CheckEq("Resume rel32 at offset 61 matches target - (stubVa + 65)",
                           ReadU32(stub, 61u), expectedResumeRel);
    });
}

TEST_P(NativeLobbyWargearHoverRel32Suite, ValidatesRel32ReachBoundariesWithNonNullAddresses) {
    const Rel32RangeCase& tc = GetParam();
    allure::test()
        .name(std::string("Rel32 reach check: ") + tc.descriptionLabel)
        .description(
            "Because x86 `call rel32` and `jmp rel32` instructions encode signed 32-bit "
            "displacements and require valid 32-bit virtual addresses without wraparound, "
            "the detour builder must accept valid targets within `[-2147483647, +2147483647]` "
            "and fail closed on null virtual addresses, uint32 wraparound, or `rel32` overflow.\n\n"
            "**Technical terms:**\n\n"
            "1. `FitsRel32` — signed 64-bit delta check against `[-2147483647, +2147483647]`.\n"
            "2. `helperVa` — virtual address of `SelectLobbyWargearHoverItem` (`stubVa + 35 + rel32`).\n"
            "3. `resumeVa` — engine resume virtual address (`stubVa + 65 + rel32`).")
        .epic("Multiplayer & Native Runtime")
        .feature("Native Lobby Wargear Hover Detour Stub")
        .story("Rel32 displacement overflow and boundary enforcement")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("critical")
        .tag("cpp")
        .parameter("Boundary case", tc.descriptionLabel)
        .hiddenParameter("value", tc.paramName);

    unsigned char stub[lss::dow2::kNativeLobbyWargearHoverStubLength] = {};
    unsigned built = 0u;

    allure::step(std::string("Build stub for ") + tc.descriptionLabel, [&]() {
        built = lss::dow2::BuildNativeLobbyWargearHoverStub(stub, tc.stubVa, tc.helperVa, tc.resumeVa);
        lss::test::AttachJson("Rel32 boundary build result",
                              FormatStubBuildJson(tc.paramName, tc.stubVa, tc.helperVa, tc.resumeVa, built, stub));
    });

    allure::step("Verify stub emission matches rel32 reachability", [&]() {
        lss::test::CheckEq("Built byte count matches expected reach outcome", built, tc.expectedBytes);
    });
}

const Rel32RangeCase kRel32RangeCases[] = {
    {
        "helper_positive_overflow",
        "rejects helper target at +0x80000000 displacement",
        0x10000000u,
        0x90000023u,
        0x10001000u,
        0u,
    },
    {
        "helper_negative_underflow",
        "rejects helper target at -0x80000000 displacement",
        0x90000000u,
        0x10000023u,
        0x90001000u,
        0u,
    },
    {
        "resume_positive_overflow",
        "rejects resume target at +0x80000000 displacement",
        0x10000000u,
        0x10023450u,
        0x90000041u,
        0u,
    },
    {
        "resume_negative_underflow",
        "rejects resume target at -0x80000000 displacement",
        0x90000000u,
        0x90023450u,
        0x10000041u,
        0u,
    },
    {
        "max_signed_rel32_boundary",
        "accepts exact +2147483647 displacement for both helper and resume",
        0x10000000u,
        0x90000022u,
        0x90000040u,
        lss::dow2::kNativeLobbyWargearHoverStubLength,
    },
    {
        "zero_stub_va",
        "rejects null stub virtual address",
        0u,
        0x10023450u,
        0x004904A0u,
        0u,
    },
    {
        "zero_helper_va",
        "rejects null helper virtual address",
        0x10000000u,
        0u,
        0x004904A0u,
        0u,
    },
    {
        "zero_resume_va",
        "rejects null resume virtual address",
        0x10000000u,
        0x10023450u,
        0u,
        0u,
    },
    {
        "stub_va_wraparound",
        "rejects stub virtual address wrapping 32-bit address space",
        0xFFFFFFE0u,
        0xFFFF0000u,
        0xFFFF0100u,
        0u,
    },
};

INSTANTIATE_TEST_SUITE_P(
    Rel32Boundaries,
    NativeLobbyWargearHoverRel32Suite,
    ::testing::ValuesIn(kRel32RangeCases),
    Rel32RangeParamName{});

TEST(NativeLobbyWargearHoverSuite, HookInstallAndRestoreFailClosedWithoutValidGameImage) {
    allure::test()
        .name("Hover hook install rejects invalid image base or null resolver and restore is idempotent")
        .description(
            "Installing the lobby wargear hover detour must refuse a null or mismatched game "
            "executable base address and a null resolver callback without altering process code. "
            "Calling restore when no hook is installed must succeed cleanly.\n\n"
            "**Technical terms:**\n\n"
            "1. `InstallNativeLobbyWargearHoverHook` — verifies `imageBase == 0x00400000` and non-null `resolver` before probing code.\n"
            "2. `RestoreNativeLobbyWargearHoverHook` — restores saved site bytes or returns `true` when already uninstalled.")
        .epic("Multiplayer & Native Runtime")
        .feature("Native Lobby Wargear Hover Detour Stub")
        .story("Hook install/restore fail-closed guards")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("normal")
        .tag("cpp");

    bool zeroBaseOk = true;
    bool wrongBaseOk = true;
    bool nullResolverOk = true;
    bool restoreOk = false;

    allure::step("Exercise hook installation preconditions and idle restore", [&]() {
        zeroBaseOk = lss::dow2::InstallNativeLobbyWargearHoverHook(0u, &DummyHoverResolver);
        wrongBaseOk = lss::dow2::InstallNativeLobbyWargearHoverHook(0x00500000u, &DummyHoverResolver);
        nullResolverOk = lss::dow2::InstallNativeLobbyWargearHoverHook(0x00400000u, nullptr);
        restoreOk = lss::dow2::RestoreNativeLobbyWargearHoverHook();

        std::ostringstream oss;
        oss << "{\n"
            << "  \"zero_image_base_installed\": " << (zeroBaseOk ? "true" : "false") << ",\n"
            << "  \"wrong_image_base_installed\": " << (wrongBaseOk ? "true" : "false") << ",\n"
            << "  \"null_resolver_installed\": " << (nullResolverOk ? "true" : "false") << ",\n"
            << "  \"idle_restore_succeeded\": " << (restoreOk ? "true" : "false") << "\n"
            << "}";
        lss::test::AttachJson("Hook install/restore guard outcomes", oss.str());
    });

    allure::step("Verify invalid install requests fail closed and idle restore succeeds", [&]() {
        lss::test::CheckFalse("Zero imageBase is rejected", zeroBaseOk);
        lss::test::CheckFalse("Mismatched imageBase (0x00500000) is rejected", wrongBaseOk);
        lss::test::CheckFalse("Null resolver callback is rejected", nullResolverOk);
        lss::test::CheckTrue("Restore when uninstalled returns true", restoreOk);
    });
}

} // namespace
