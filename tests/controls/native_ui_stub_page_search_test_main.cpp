#include "tests/support/allure_test_helpers.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "native_ui_stub_page_search_selftest.h"
#include "../../src/adapters/dow2/ui/controls/native_stub_page_allocator.h"

#include <sstream>
#include <string>

namespace lss::ui {

const unsigned kLogLineBytes = 2048u;

// The allocator's production log port is optional; the test makes no log.
void Log(const char*, ...) {}

void SetDetail(char* detail, unsigned cap, const char* text) {
    if (!detail || cap == 0u) return;
    lstrcpynA(detail, text, static_cast<int>(cap));
}

bool StrContains(const char* hay, const char* needle) {
    if (!hay || !needle || !needle[0]) return false;
    for (const char* p = hay; *p; ++p) {
        const char* a = p;
        const char* b = needle;
        while (*a && *b && *a == *b) { ++a; ++b; }
        if (*b == '\0') return true;
    }
    return false;
}

void TestSearchHandler() {}

StubSearchPinsForTest ReadStubSearchPinsForTest() {
    StubSearchPinsForTest pins = {};
    pins.siteVa = kSiteVa; pins.resumeVa = kResumeVa;
    pins.handlerVa = static_cast<unsigned>(reinterpret_cast<ULONG_PTR>(&TestSearchHandler));
    pins.walkSpan = kStubWalkSpan; pins.lowestVa = kStubLowestVa;
    pins.pageBytes = kStubPageBytes; pins.stubLength = kStubLength;
    pins.callDispOffset = kStubOffCallDisp; pins.resumeOffset = kStubOffResume;
    pins.legacyBandBase = kLegacyBandBase; pins.legacyBandGranules = kLegacyBandGranules;
    pins.logLineBytes = kLogLineBytes;
    lstrcpynA(pins.callField, kStubFieldCall, sizeof(pins.callField));
    lstrcpynA(pins.stubPageGuard, kStubPageGuard, sizeof(pins.stubPageGuard));
    return pins;
}

void* AllocateStubPageForTest(unsigned siteVa, unsigned handlerVa, unsigned resumeVa,
                              char* detail, unsigned cap, StubSearchStatsForTest* stats) {
    void* page = AllocStubPageFor(siteVa, handlerVa, resumeVa, detail, cap);
    stats->candidates = g_stubStats.candidates; stats->inReach = g_stubStats.inReach;
    stats->freeSeen = g_stubStats.freeSeen; stats->occupied = g_stubStats.occupied;
    stats->rejectCall = g_stubStats.rejectCall; stats->delta = g_stubStats.delta;
    stats->side = g_stubStats.side;
    return page;
}

}  // namespace lss::ui

extern "C" int __cdecl LssUiStubPageSearchSelfTest(char*, unsigned);

namespace {

std::string HexU32(unsigned value) {
    std::ostringstream oss;
    oss << "0x" << std::hex << std::uppercase;
    oss.width(8);
    oss.fill('0');
    oss << value;
    return oss.str();
}

std::string FormatSelfTestSummaryJson(int result,
                                      int attempts,
                                      const char* detail,
                                      const lss::ui::StubSearchPinsForTest& pins) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"return_code\": " << result << ",\n"
        << "  \"attempts\": " << attempts << ",\n"
        << "  \"detail\": \"" << lss::test::JsonEscape(detail ? detail : "") << "\",\n"
        << "  \"site_va\": \"" << HexU32(pins.siteVa) << "\",\n"
        << "  \"resume_va\": \"" << HexU32(pins.resumeVa) << "\",\n"
        << "  \"handler_va\": \"" << HexU32(pins.handlerVa) << "\",\n"
        << "  \"walk_span\": \"" << HexU32(pins.walkSpan) << "\",\n"
        << "  \"legacy_band_base\": \"" << HexU32(pins.legacyBandBase) << "\",\n"
        << "  \"legacy_band_granules\": " << pins.legacyBandGranules << "\n"
        << "}";
    return oss.str();
}

TEST(NativeUiStubPageSearchSuite, AllocatesRel32ReachableStubPageAndRefusesExhaustedSpace) {
    allure::test()
        .name("Live 32-bit VA space walk finds rel32-reachable stub page and refuses exhausted space")
        .description(
            "When hooking UI visibility in a live 32-bit Windows process, the stub allocator must "
            "walk outward from the hook site across the 2 GB `rel32` window, verify reachability for "
            "all three jump/call displacements (`site`, `call`, `resume`), bypass blocked or "
            "out-of-reach address bands, and report structured candidate/occupied refusal counts if "
            "the entire `rel32` address space is exhausted.\n\n"
            "**Technical terms:**\n\n"
            "1. `LssUiStubPageSearchSelfTest` — synchronous live `VirtualQuery`/`VirtualAlloc` VA-space walk test.\n"
            "2. `AllocStubPageFor` — searches free granules outward from `kSiteVa` within `kStubWalkSpan`.\n"
            "3. `StubFieldReject` — classifies the first `rel32` field (`site`, `call`, or `resume`) out of reach.")
        .epic("Multiplayer & Native Runtime")
        .feature("Live 32-bit VA Space Stub-Page Allocator")
        .story("Rel32 stub-page walk, counterfactual fixed-band reservation, and exhausted VA refusal")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-native")
        .severity("critical")
        .tag("cpp");

    char detail[1024] = {};
    int result = -1;
    int attempts = 0;

    allure::step("Execute live 32-bit VA space stub-page search self-test", [&]() {
        // Code 150 occurs only when concurrent CRT/Win32 allocations unmap a transient VA region
        // during full-space reservation; retry solely on 150 up to 3 times without masking real failures.
        constexpr int kMaxAttempts = 3;
        do {
            detail[0] = '\0';
            ++attempts;
            result = LssUiStubPageSearchSelfTest(detail, sizeof(detail));
        } while (result == 150 && attempts < kMaxAttempts);

        const lss::ui::StubSearchPinsForTest pins = lss::ui::ReadStubSearchPinsForTest();
        lss::test::AttachJson("Stub page search self-test summary",
                              FormatSelfTestSummaryJson(result, attempts, detail, pins));

        allure::step("Verify all five live VA walk stages pass with diagnostic summary", [&]() {
            lss::test::CheckEq("LssUiStubPageSearchSelfTest returns 0", result, 0);
            lss::test::CheckTrue("Self-test emits diagnostic summary detail", detail[0] != '\0');
        });
    });
}

}  // namespace
