#include "tests/support/allure_test_helpers.h"
#include "../../src/adapters/dow2/ui/localization/native_localizer.h"
#include "../../src/ui/lobby/lobby_text_catalog.h"

#include <cstdint>
#include <cwchar>
#include <sstream>
#include <string>

namespace {

using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckTrue;

struct LookupTrace {
    unsigned count;
    unsigned ids[12];
    unsigned caps[12];
};

bool FakeLookup(void* context, unsigned id, wchar_t* out, unsigned cap) {
    LookupTrace& trace = *static_cast<LookupTrace*>(context);
    if (trace.count >= 12u) return false;
    trace.ids[trace.count] = id;
    trace.caps[trace.count++] = cap;
    if (cap < 7u) return false;
    const bool found = id != 65001008u && id != 65001010u &&
                       id != 508000u && id != 65001002u;
    if (!found) {
        // Simulate a failed partial copy: the catalog must never publish it.
        out[0] = L'?';
        out[1] = L'\0';
        return false;
    }
    const wchar_t text[] = L"copied";
    for (unsigned i = 0u; i < sizeof(text) / sizeof(text[0]); ++i) out[i] = text[i];
    return true;
}

bool WideEqual(const wchar_t* actual, const wchar_t* expected) {
    return actual && std::wcscmp(actual, expected) == 0;
}

struct LocalizerTrace {
    const wchar_t* text;
    unsigned readableBytes;
    unsigned liveStrings;
    unsigned destroyed;
};

LocalizerTrace g_nativeText = {};

void __thiscall ConstructText(void*) { ++g_nativeText.liveStrings; }
void __thiscall DestroyText(void*) {
    --g_nativeText.liveStrings;
    ++g_nativeText.destroyed;
}
const wchar_t* __thiscall ReadText(const void*) {
    return g_nativeText.liveStrings == 1u ? g_nativeText.text : nullptr;
}
bool __stdcall LookupText(int id, void*) { return id == 1; }

bool ReadableText(unsigned address, unsigned bytes) {
    const auto start = reinterpret_cast<std::uintptr_t>(g_nativeText.text);
    return address >= start && address - start < g_nativeText.readableBytes &&
        bytes <= g_nativeText.readableBytes - (address - start);
}

std::string FormatTraceJson(const LookupTrace& trace, unsigned nativeMask) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"count\": " << trace.count << ",\n"
        << "  \"native_mask\": " << nativeMask << ",\n"
        << "  \"lookups\": [";
    for (unsigned i = 0u; i < trace.count; ++i) {
        if (i > 0u) oss << ", ";
        oss << "{\"id\": " << trace.ids[i] << ", \"cap\": " << trace.caps[i] << "}";
    }
    oss << "]\n}";
    return oss.str();
}

TEST(LobbyTextCatalogTest, NativeLocalizerCopiesValidUtf16AndFailsClosedOnInvalidStrings) {
    allure::test()
        .name("NativeLocalizer copies valid UTF-16 surrogate pairs and clears unreadable or broken strings")
        .description(
            "When reading localized lobby strings from `Localizer.dll`, the native adapter copies UTF-16 text into caller storage while guarding against unreadable memory or truncated surrogate pairs.\n\n"
            "This test verifies that:\n\n"
            "1. a valid UTF-16 string containing a supplementary-plane surrogate pair copies cleanly;\n"
            "2. an unreadable NUL terminator fails closed and clears the output buffer;\n"
            "3. an incomplete high surrogate before NUL fails closed and still destroys the temporary `LocString`.\n\n"
            "**Technical terms:**\n\n"
            "1. `NativeLocalizer::Copy` — memory-guarded UTF-16 copy wrapper around `Localizer::GetString`.\n"
            "2. `LocString` — `Localizer.dll` 8-byte temporary string object constructed and destroyed per lookup.\n"
            "3. `surrogatePending` — state tracking high UTF-16 surrogates (`0xD800..0xDBFF`) awaiting a low surrogate (`0xDC00..0xDFFF`).")
        .epic("Lobby & Session Rules")
        .feature("Standalone Lobby UI Text Catalog")
        .story("Native Localizer.dll UTF-16 string copy and safety guards")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp");

    const lss::dow2::NativeLocalizer localizer = {
        ConstructText, DestroyText, ReadText, LookupText, ReadableText
    };
    const wchar_t valid[] = {L'x', 0xD83Du, 0xDE00u, L'\0'};
    const wchar_t invalid[] = {L'x', 0xD83Du, L'\0'};
    wchar_t out[4] = {};

    allure::step("Copy valid UTF-16 surrogate pair string", [&]() {
        g_nativeText = {valid, sizeof(valid), 0u, 0u};
        const bool ok = localizer.Copy(1u, out, 4u);
        const bool eq = WideEqual(out, valid);
        CheckTrue("Copy succeeds for valid UTF-16 string", ok);
        CheckTrue("Copied output matches source UTF-16 units", eq);
    });

    allure::step("Reject string whose NUL terminator is unreadable", [&]() {
        g_nativeText.readableBytes -= sizeof(wchar_t);
        const bool ok = localizer.Copy(1u, out, 4u);
        CheckFalse("Copy returns false on unreadable NUL terminator", ok);
        CheckEq("Output buffer first unit is cleared to NUL", static_cast<unsigned>(out[0]), 0u);
    });

    allure::step("Reject incomplete UTF-16 surrogate pair and verify temporary cleanup", [&]() {
        g_nativeText.text = invalid;
        g_nativeText.readableBytes = sizeof(invalid);
        const bool ok = localizer.Copy(1u, out, 4u);
        std::ostringstream json;
        json << "{\n"
             << "  \"incomplete_surrogate_copy_ok\": " << (ok ? "true" : "false") << ",\n"
             << "  \"live_strings\": " << g_nativeText.liveStrings << ",\n"
             << "  \"destroyed_count\": " << g_nativeText.destroyed << "\n"
             << "}";
        AttachJson("Localizer lifetime counters", json.str());

        CheckFalse("Copy rejects incomplete surrogate pair", ok);
        CheckEq("Output buffer is cleared after surrogate rejection", static_cast<unsigned>(out[0]), 0u);
        CheckEq("Zero live LocString instances remain", g_nativeText.liveStrings, 0u);
        CheckEq("All 3 temporary LocString instances were destroyed", g_nativeText.destroyed, 3u);
        g_nativeText = {};
    });
}

TEST(LobbyTextCatalogTest, NativeAttemptGuardAndPerItemLookupWithFallbacks) {
    allure::test()
        .name("LobbyTextCatalog guards one-time native lookup, stabilizes pointers, and keeps per-string fallbacks")
        .description(
            "In the Last Stand lobby, localized labels and tooltips are fetched from native `.ucs` resources once per session while falling back per string to English defaults when a lookup fails.\n\n"
            "This test verifies that:\n\n"
            "1. `BeginNativeAttempt` ignores test-engine mode and allows only one live attempt;\n"
            "2. slot-kind and lobby-text pointers remain stable across subsequent lookups even when partial lookups fail;\n"
            "3. failed direct lookups use English fallbacks, failed tooltip lookups keep `$65001001..$65001006` or English defaults per ID, and the lookup order/capacities (`256` vs `512`) match the catalog contract.\n\n"
            "**Technical terms:**\n\n"
            "1. `LobbyTextCatalog` — static UI-thread cache owning native UTF-16 buffers and stable pointers.\n"
            "2. `NativeMask` — bitmask recording which of the 8 lobby text slots resolved from native resources.\n"
            "3. `LookupSlotKind` — resolver for `65001007..65001010` using 256-wchar buffers.")
        .epic("Lobby & Session Rules")
        .feature("Standalone Lobby UI Text Catalog")
        .story("Native localization attempt latch, pointer stability, and per-string fallbacks")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp");

    lss::ui::LobbyTextCatalog catalog = {};
    LookupTrace trace = {};

    allure::step("Verify BeginNativeAttempt ignores test engine and latches first live attempt", [&]() {
        CheckFalse("Test engine call does not consume native attempt", catalog.BeginNativeAttempt(true));
        CheckTrue("First non-test call consumes native attempt", catalog.BeginNativeAttempt(false));
        CheckFalse("Second non-test call is rejected", catalog.BeginNativeAttempt(false));
    });

    const wchar_t* slotLabels[lss::ui::kLobbySlotKindCount] = {};
    const wchar_t* stableSlot = nullptr;
    const wchar_t* stableDirect = nullptr;

    allure::step("Resolve slot-kind labels and lobby locale texts", [&]() {
        for (unsigned i = 0u; i < lss::ui::kLobbySlotKindCount; ++i)
            slotLabels[i] = catalog.LookupSlotKind(i, FakeLookup, &trace);
        stableSlot = slotLabels[0];

        catalog.LookupLobbyText(0u, FakeLookup, &trace);
        stableDirect = catalog.Text(0u);
        for (unsigned i = 1u; i < lss::ui::kLobbyLocaleTextCount; ++i)
            catalog.LookupLobbyText(i, FakeLookup, &trace);

        AttachJson("Lobby text lookup trace", FormatTraceJson(trace, catalog.NativeMask()));

        allure::step("Verify per-slot results and pointer stability", [&]() {
            CheckTrue("Slot 0 resolved to copied text", WideEqual(slotLabels[0], L"copied"));
            CheckTrue("Slot 1 failed lookup returns nullptr", slotLabels[1] == nullptr);
            CheckTrue("Slot 2 resolved to copied text", WideEqual(slotLabels[2], L"copied"));
            CheckTrue("Slot 3 failed lookup returns nullptr", slotLabels[3] == nullptr);
            CheckTrue("Direct text 0 pointer stays identical after subsequent lookups",
                      stableDirect == catalog.Text(0u) && WideEqual(stableDirect, L"copied"));
            CheckTrue("Slot 0 pointer stays intact", WideEqual(stableSlot, L"copied"));
        });

        allure::step("Verify fallback text, tooltip references, and NativeMask 0xF5", [&]() {
            CheckTrue("Failed direct lookup item 1 falls back to L\"Start\"",
                      WideEqual(catalog.Text(1u), L"Start"));
            CheckTrue("Tooltip item 2 resolves to $65001001", WideEqual(catalog.Text(2u), L"$65001001"));
            lss::ui::LobbyTextCatalog fallbackOnly = {};
            fallbackOnly.LookupLobbyText(2u, nullptr, nullptr);
            CheckTrue("Failed tooltip item 2 uses unified English Start fallback",
                      WideEqual(fallbackOnly.Text(2u), L"Start a match on the selected map."));
            CheckTrue("Failed tooltip item 3 uses English random-hero fallback",
                      WideEqual(catalog.Text(3u),
                                L"Random race and hero.\nA hero will be chosen when the battle begins."));
            CheckTrue("Tooltip item 4 resolves to $65001003", WideEqual(catalog.Text(4u), L"$65001003"));
            CheckTrue("Tooltip item 5 resolves to $65001004", WideEqual(catalog.Text(5u), L"$65001004"));
            CheckTrue("Tooltip item 6 resolves to $65001005", WideEqual(catalog.Text(6u), L"$65001005"));
            CheckTrue("Tooltip item 7 resolves to $65001006", WideEqual(catalog.Text(7u), L"$65001006"));
            CheckEq("NativeMask records per-string success bits 0xF5", catalog.NativeMask(), 0xF5u);
        });

        allure::step("Verify exact resource ID sequence and buffer capacities", [&]() {
            const unsigned expectedIds[] = {
                65001007u, 65001008u, 65001009u, 65001010u,
                65001011u, 508000u, 65001001u, 65001002u,
                65001003u, 65001004u, 65001005u, 65001006u
            };
            CheckEq("Total lookup trace count equals 12", trace.count, 12u);
            bool orderAndCapacity = trace.count == 12u;
            for (unsigned i = 0u; i < 12u && orderAndCapacity; ++i)
                orderAndCapacity = trace.ids[i] == expectedIds[i] &&
                                   trace.caps[i] == (i < 4u ? 256u : 512u);
            CheckTrue("All 12 resource IDs and capacities (256/512) match", orderAndCapacity);
        });
    });
}

TEST(LobbyTextCatalogTest, StartBlockTooltipsMapResourcesAndStandaloneFallbacks) {
    allure::test()
        .name("Standalone start-block tooltips resolve 65001012..65001022 and provide English fallbacks")
        .description(
            "When the Start button is disabled due to party composition, mod mismatch, or host-only rules, the lobby displays a contextual tooltip explaining why.\n\n"
            "This test verifies that:\n\n"
            "1. all 11 start-block tooltips (`65001012..65001022`) resolve with 512-wchar buffers and stable non-empty pointers;\n"
            "2. out-of-range tooltip indices are ignored safely and return `nullptr`;\n"
            "3. standalone English fallbacks carry the expected player guidance for OPEN slots, 3-player cap, and party-host authority.\n\n"
            "**Technical terms:**\n\n"
            "1. `kStartBlockTooltipCount` — 11 start-block reasons (`65001012..65001022`).\n"
            "2. `kLssStartBlockTooltipBaseId` — base `.ucs` resource ID `65001012` for standalone LSS.")
        .epic("Lobby & Session Rules")
        .feature("Standalone Lobby UI Text Catalog")
        .story("Standalone LSS start-block tooltip references and English fallbacks")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("normal")
        .tag("cpp");

    static_assert(lss::ui::kStartBlockTooltipCount == 11u,
                  "start block tooltip count includes 65001022");

    LookupTrace tipTrace = {};
    lss::ui::LobbyTextCatalog catalog = {};
    lss::ui::LobbyTextCatalog fallbackCatalog = {};

    allure::step("Resolve all 11 start-block tooltips with native lookup and fallback-only catalog", [&]() {
        bool allValid = true;
        for (unsigned i = 0u; i < lss::ui::kStartBlockTooltipCount; ++i) {
            catalog.LookupStartBlockTooltip(i, FakeLookup, &tipTrace);
            fallbackCatalog.LookupStartBlockTooltip(i, nullptr, nullptr);
            const wchar_t* tip = catalog.StartBlockTooltip(i);
            const wchar_t* fb = fallbackCatalog.StartBlockTooltip(i);
            if (tip == nullptr || tip[0] == L'\0' || catalog.StartBlockTooltip(i) != tip ||
                fb == nullptr || fb[0] == L'\0' || fallbackCatalog.StartBlockTooltip(i) != fb) {
                allValid = false;
            }
        }
        catalog.LookupStartBlockTooltip(lss::ui::kStartBlockTooltipCount, FakeLookup, &tipTrace);
        AttachJson("Standalone start-block tooltip trace", FormatTraceJson(tipTrace, 0u));

        allure::step("Verify pointer stability, bounds guard, and resource IDs", [&]() {
            CheckTrue("All 11 native and fallback start-block tooltips are non-empty and pointer-stable",
                      allValid);
            CheckTrue("Out-of-range start-block tooltip index returns nullptr",
                      catalog.StartBlockTooltip(lss::ui::kStartBlockTooltipCount) == nullptr);
            CheckEq("Out-of-range lookup does not invoke callback",
                    tipTrace.count, lss::ui::kStartBlockTooltipCount);
            bool tipOrderAndCap = tipTrace.count == lss::ui::kStartBlockTooltipCount;
            for (unsigned i = 0u; i < lss::ui::kStartBlockTooltipCount && tipOrderAndCap; ++i)
                tipOrderAndCap = tipTrace.ids[i] == 65001012u + i && tipTrace.caps[i] == 512u;
            CheckTrue("Start-block tooltip IDs equal 65001012..65001022 with capacity 512", tipOrderAndCap);
        });

        allure::step("Verify standalone English fallback phrasing contracts", [&]() {
            CheckTrue("Tooltip 0 fallback contains slot separator ' / '",
                      std::wcsstr(fallbackCatalog.StartBlockTooltip(0u), L" / ") != nullptr);
            CheckTrue("Tooltip 5 fallback contains variant separator ' / '",
                      std::wcsstr(fallbackCatalog.StartBlockTooltip(5u), L" / ") != nullptr);
            CheckTrue("Tooltip 8 fallback mentions 'at most 3 players'",
                      std::wcsstr(fallbackCatalog.StartBlockTooltip(8u), L"at most 3 players") != nullptr);
            CheckTrue("Tooltip 10 fallback mentions 'party host'",
                      std::wcsstr(fallbackCatalog.StartBlockTooltip(10u), L"party host") != nullptr);
        });
    });
}

TEST(LobbyTextCatalogTest, FinalStandStartBlockTooltipsUseLssfsBaseIdWithoutVanilla) {
    allure::test()
        .name("Final Stand start-block tooltips switch to 65002012..65002022 and reference FINAL STAND without VANILLA")
        .description(
            "In the Final Stand add-on (`LSSFS`), the mode selector labels vanilla mode as `FINAL STAND` instead of `VANILLA`, and tooltips must use the `65002012..65002022` resource range.\n\n"
            "This test verifies that:\n\n"
            "1. configuring `SetStartBlockBaseId(kLssFsStartBlockTooltipBaseId)` resolves `$65002012..$65002022` with 512-wchar buffers;\n"
            "2. Final Stand fallback tooltips mention `LSSFS` and `FINAL STAND` and omit `VANILLA`.\n\n"
            "**Technical terms:**\n\n"
            "1. `kLssFsStartBlockTooltipBaseId` — base `.ucs` resource ID `65002012` for LSSFS tooltips.\n"
            "2. `SetStartBlockBaseId` — method switching tooltip base ID and resetting cached start-block pointers.")
        .epic("Lobby & Session Rules")
        .feature("Standalone Lobby UI Text Catalog")
        .story("Final Stand start-block tooltip base ID switching and LSSFS fallback copy")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("normal")
        .tag("cpp");

    lss::ui::LobbyTextCatalog fsCatalog = {};
    lss::ui::LobbyTextCatalog fsFallback = {};
    LookupTrace fsTrace = {};

    allure::step("Configure LSSFS base ID and resolve all 11 tooltips", [&]() {
        fsCatalog.SetStartBlockBaseId(lss::ui::kLssFsStartBlockTooltipBaseId);
        fsFallback.SetStartBlockBaseId(lss::ui::kLssFsStartBlockTooltipBaseId);
        for (unsigned i = 0u; i < lss::ui::kStartBlockTooltipCount; ++i) {
            fsCatalog.LookupStartBlockTooltip(i, FakeLookup, &fsTrace);
            fsFallback.LookupStartBlockTooltip(i, nullptr, nullptr);
        }
        AttachJson("LSSFS start-block tooltip trace", FormatTraceJson(fsTrace, 0u));

        allure::step("Verify LSSFS resource IDs, references, and fallback copy", [&]() {
            CheckEq("LSSFS lookup count equals 11", fsTrace.count, lss::ui::kStartBlockTooltipCount);
            bool fsIdsOk = fsTrace.count == lss::ui::kStartBlockTooltipCount;
            for (unsigned i = 0u; i < lss::ui::kStartBlockTooltipCount && fsIdsOk; ++i)
                fsIdsOk = fsTrace.ids[i] == lss::ui::kLssFsStartBlockTooltipBaseId + i &&
                          fsTrace.caps[i] == 512u;
            CheckTrue("LSSFS IDs equal 65002012..65002022 with capacity 512", fsIdsOk);
            CheckTrue("LSSFS tooltip 0 resolves to $65002012",
                      WideEqual(fsCatalog.StartBlockTooltip(0u), L"$65002012"));
            CheckTrue("LSSFS tooltip 10 resolves to $65002022",
                      WideEqual(fsCatalog.StartBlockTooltip(10u), L"$65002022"));
            CheckTrue("LSSFS fallback 0 mentions LSSFS",
                      std::wcsstr(fsFallback.StartBlockTooltip(0u), L"LSSFS") != nullptr);
            CheckTrue("LSSFS fallback 0 contains slot separator ' / '",
                      std::wcsstr(fsFallback.StartBlockTooltip(0u), L" / ") != nullptr);
            CheckTrue("LSSFS fallback 2 mentions FINAL STAND",
                      std::wcsstr(fsFallback.StartBlockTooltip(2u), L"FINAL STAND") != nullptr);
            CheckTrue("LSSFS fallback 8 mentions FINAL STAND",
                      std::wcsstr(fsFallback.StartBlockTooltip(8u), L"FINAL STAND") != nullptr);
            CheckTrue("LSSFS fallback 8 does not mention VANILLA",
                      std::wcsstr(fsFallback.StartBlockTooltip(8u), L"VANILLA") == nullptr);
        });
    });
}

} // namespace
