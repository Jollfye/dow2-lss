#include "tests/support/allure_test_helpers.h"
#include "tests/support/session_state_helpers.h"
#include "../../src/ui/lobby/companion_lobby_loadout_presentation.h"
#include "../../src/core/model/rules/last_stand_settings.h"

#include <cstring>
#include <sstream>
#include <string>

namespace {

using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckTrue;
using lss::test::JsonEscape;
using lss::test::MakeEditableSession;
using lss::test::MakeFrozenSession;
using lss::ui::CompanionLobbyHeroIndex;
using lss::ui::CompanionLobbyLoadoutHoverPorts;
using lss::ui::CompanionLobbyHoverResult;
using lss::ui::CompanionLobbyLoadoutPresentation;
using lss::ui::CompanionLobbyLoadoutReadPorts;

static_assert(lss::HERO_FARSEER == 0u && lss::HERO_MEKBOY == 1u &&
              lss::HERO_CAPTAIN == 2u && lss::HERO_HIVE_TYRANT == 3u &&
              lss::HERO_CHAOS_SORCERER == 4u && lss::HERO_LORD_GENERAL == 5u &&
              lss::HERO_SHAS_O_COMMANDER == 6u && lss::HERO_OVERLORD == 7u &&
              lss::kHeroCount == 8u, "persisted companion hero IDs changed");

struct PresentationFake {
    CompanionLobbyLoadoutPresentation owner;
    LssSessionStateV1 state = {};
    unsigned snapshotCalls = 0u;
    unsigned mutateAt = 0u;
    bool engine = false;
    bool memory = false;
    bool nativeOwner = false;
    bool lookup = false;
    bool mutateOnLookup = false;
};

bool PortEngine(void* p) {
    return static_cast<PresentationFake*>(p)->engine;
}

bool PortReadable(void* p, const unsigned*, unsigned) {
    return static_cast<PresentationFake*>(p)->memory;
}

bool PortWritable(void* p, unsigned*, unsigned) {
    return static_cast<PresentationFake*>(p)->memory;
}

bool PortSnapshot(void* p, LssSessionStateV1* out) {
    PresentationFake& f = *static_cast<PresentationFake*>(p);
    if (++f.snapshotCalls == f.mutateAt) {
        ++f.state.generation;
    }
    *out = f.state;
    return true;
}

CompanionLobbyLoadoutReadPorts MakeReadPorts(PresentationFake& f) {
    return {&f, PortEngine, PortReadable, PortWritable, PortSnapshot};
}

bool PortNativeCell(void*, unsigned panel, unsigned, unsigned* out) {
    if (!panel) {
        return false;
    }
    *out = 0x1000u;
    return true;
}

bool PortAdmit(void* p, unsigned, const char** reason) {
    if (!static_cast<PresentationFake*>(p)->nativeOwner) {
        *reason = "panel_or_parent_identity";
        return false;
    }
    return true;
}

int PortReadCells(void* p,
                  unsigned slot,
                  unsigned generation,
                  unsigned hero,
                  const unsigned* gear,
                  unsigned count,
                  unsigned* cells) {
    PresentationFake& f = *static_cast<PresentationFake*>(p);
    const char* reason = nullptr;
    return f.owner.Read(slot, generation, hero, gear, count, cells, MakeReadPorts(f), &reason);
}

bool PortLookup(void* p, unsigned ordinal, unsigned* item, const char** reason) {
    PresentationFake& f = *static_cast<PresentationFake*>(p);
    if (!f.lookup) {
        *reason = "native_catalogue_functions";
        return false;
    }
    if (f.mutateOnLookup) {
        ++f.state.generation;
    }
    *item = 0x2000u + ordinal;
    return true;
}

CompanionLobbyLoadoutHoverPorts MakeHoverPorts(PresentationFake& f) {
    return {&f, PortNativeCell, PortSnapshot, PortAdmit, PortReadCells, PortLookup};
}

void SeedCustomAiSession(PresentationFake& f) {
    f.engine = true;
    f.memory = true;
    f.nativeOwner = true;
    f.lookup = true;
    f.state = MakeEditableSession(LSS_MODE_AI, 11u);
    f.state.legacy_mode = 0u;
    f.state.validity = LSS_SNAPSHOT_SELECTION_VALID;
    for (unsigned i = 0u; i < 2u; ++i) {
        LssSessionSlotV1& slot = f.state.slots[i];
        slot.kind = LSS_SLOT_AI_CUSTOM;
        slot.fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR;
        slot.level = 20u;
        slot.gear_count = 2u;
        const char* token = (i != 0u) ? "FARSEER" : "farseer";
        std::memcpy(slot.hero, token, std::strlen(token) + 1u);
        slot.gear[0] = 0u;
        slot.gear[1] = 1u;
        const unsigned cells[2] = {3u, 5u};
        f.owner.Capture(i, lss::HERO_FARSEER, &slot, cells);
    }
    f.owner.Bind(&f.state);
}

std::string FormatHoverResultJson(unsigned panel,
                                  unsigned flatCell,
                                  const CompanionLobbyHoverResult& hover,
                                  unsigned snapshotCalls) {
    std::ostringstream oss;
    oss << "{"
        << "\"panel\":" << panel << ","
        << "\"flat_cell\":" << flatCell << ","
        << "\"original\":" << hover.original << ","
        << "\"resolved\":" << hover.resolved << ","
        << "\"ordinal\":" << hover.ordinal << ","
        << "\"generation\":" << hover.generation << ","
        << "\"snapshot_calls\":" << snapshotCalls << ","
        << "\"refusal\":\"" << JsonEscape(hover.refusal ? hover.refusal : "<null>") << "\""
        << "}";
    return oss.str();
}

TEST(CompanionLobbyLoadoutPresentationTest, HeroTokenAndCaseInsensitiveIndexMapping) {
    allure::test()
        .name("Production companion hero tokens and case-insensitive index lookup stay aligned")
        .description(
            "Companion loadout presentation matches persisted hero tokens in `LssSessionSlotV1` against the 8 production Last Stand hero IDs.\n\n"
            "This test verifies that:\n\n"
            "1. `HeroToken(0..7)` returns the exact persisted token order and `HeroToken(8)` returns null;\n"
            "2. `CompanionLobbyHeroIndex` matches tokens case-insensitively (`\"FARSEER\"` -> `0`, `\"NeCrOn_OvErLoRd\"` -> `7`) and rejects partial prefixes, empty strings, and null pointers.\n\n"
            "**Technical terms:**\n\n"
            "1. `HeroToken` — canonical lowercase string identifier for hero indices `0..7`.\n"
            "2. `CompanionLobbyHeroIndex` — case-insensitive exact lookup returning `0..7` or `-1`.")
        .epic("Lobby & Session Rules")
        .feature("Companion Lobby Loadout Presentation")
        .story("Hero token order and case-insensitive lookup")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("normal")
        .tag("cpp");

    allure::step("Verify HeroToken indices 0..8", [&]() {
        const char* const expected[] = {
            "farseer", "mekboy", "tacmarine", "hive_tyrant",
            "chaos_sorcerer", "ig_commander", "tau_commander", "necron_overlord"
        };
        std::ostringstream oss;
        oss << "[";
        for (unsigned i = 0u; i < lss::kHeroCount; ++i) {
            const char* tok = lss::HeroToken(i);
            if (i > 0u) {
                oss << ",";
            }
            oss << "{\"index\":" << i << ",\"token\":\"" << JsonEscape(tok ? tok : "<null>") << "\"}";
            CheckTrue("HeroToken(" + std::to_string(i) + ") matches expected",
                      tok != nullptr && std::strcmp(tok, expected[i]) == 0);
        }
        oss << "]";
        AttachJson("Production HeroToken mapping", oss.str());
        CheckEq("HeroToken(8) returns nullptr", lss::HeroToken(8u), static_cast<const char*>(nullptr));
    });

    allure::step("Verify CompanionLobbyHeroIndex exact case-insensitive matching", [&]() {
        CheckEq("FARSEER maps to 0", CompanionLobbyHeroIndex("FARSEER"), 0);
        CheckEq("NeCrOn_OvErLoRd maps to 7", CompanionLobbyHeroIndex("NeCrOn_OvErLoRd"), 7);
        CheckEq("Partial prefix farseer_extra returns -1", CompanionLobbyHeroIndex("farseer_extra"), -1);
        CheckEq("Null pointer returns -1", CompanionLobbyHeroIndex(nullptr), -1);
        CheckEq("Empty string returns -1", CompanionLobbyHeroIndex(""), -1);
    });
}

TEST(CompanionLobbyLoadoutPresentationTest, CaptureBindPromoteAndReadSafetyGates) {
    allure::test()
        .name("Presentation Read validates thread, memory, ordinal sequence, generation, and slot lifecycle")
        .description(
            "Before displaying saved wargear cells on a companion card, `CompanionLobbyLoadoutPresentation::Read` verifies engine-thread admission, readable/writable buffers, matching session generation, and exact ordered ordinals.\n\n"
            "This test verifies that:\n\n"
            "1. a bound custom AI slot returns its captured physical cells `{3, 5}` after confirming two matching session snapshots;\n"
            "2. wrong ordinal order, wrong hero ID, wrong thread, inaccessible buffers, and mid-read generation drift refuse cleanly without touching `outCells`;\n"
            "3. `Bind` advances generation and also supports frozen local AI starts, while invalid recapture retires only its own slot, `PromoteSlot` moves metadata cleanly, and `Retire` / non-AI `Bind` clears all slots.\n\n"
            "**Technical terms:**\n\n"
            "1. `CompanionLobbyLoadoutPresentation::Read` — gated reader returning `1` on success or `0` with a refusal string.\n"
            "2. `Bind` — synchronizes captured slot metadata against an editable or frozen local-AI `LssSessionStateV1`.\n"
            "3. `PromoteSlot` — moves captured cell metadata between slot 0 and slot 1 without copying stale state.")
        .epic("Lobby & Session Rules")
        .feature("Companion Lobby Loadout Presentation")
        .story("Captured cell validation, binding, promotion, and read gates")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp");

    PresentationFake f;
    SeedCustomAiSession(f);

    const char* reason = nullptr;
    unsigned out[2] = {99u, 99u};

    allure::step("Read captured slot 2 cells and verify snapshot confirmation", [&]() {
        const int rc = f.owner.Read(
            2u, 11u, 0u, f.state.slots[1].gear, 2u, out, MakeReadPorts(f), &reason);
        CheckEq("Read returns 1", rc, 1);
        CheckEq("out[0] equals 3", out[0], 3u);
        CheckEq("out[1] equals 5", out[1], 5u);
        CheckEq("Read checked two snapshots", f.snapshotCalls, 2u);
        CheckEq("Refusal reason is none", std::string(reason ? reason : ""), std::string("none"));
    });

    allure::step("Refuse mismatched ordinals and hero ID without overwriting outCells", [&]() {
        const unsigned wrongOrder[2] = {1u, 0u};
        out[0] = out[1] = 99u;
        const int orderRc = f.owner.Read(
            1u, 11u, 0u, wrongOrder, 2u, out, MakeReadPorts(f), &reason);
        CheckEq("Wrong ordinal order returns 0", orderRc, 0);
        CheckEq("Refusal equals ordered_ordinals_mismatch",
                std::string(reason ? reason : ""), std::string("ordered_ordinals_mismatch"));
        CheckEq("out[0] remains 99", out[0], 99u);
        CheckEq("out[1] remains 99", out[1], 99u);

        const int heroRc = f.owner.Read(
            1u, 11u, 1u, f.state.slots[0].gear, 2u, out, MakeReadPorts(f), &reason);
        CheckEq("Wrong hero returns 0", heroRc, 0);
        CheckEq("out[0] remains 99", out[0], 99u);
        CheckEq("out[1] remains 99", out[1], 99u);
    });

    allure::step("Refuse wrong thread, inaccessible memory, and mid-read session mutation", [&]() {
        f.snapshotCalls = 0u;
        f.engine = false;
        CheckEq("Non-engine thread returns 0",
                f.owner.Read(1u, 11u, 0u, f.state.slots[0].gear, 2u, out, MakeReadPorts(f), &reason),
                0);
        CheckEq("Thread refusal occurs before snapshot", f.snapshotCalls, 0u);
        CheckEq("out[0] remains 99", out[0], 99u);

        f.engine = true;
        f.memory = false;
        CheckEq("Unreadable/unwritable memory returns 0",
                f.owner.Read(1u, 11u, 0u, f.state.slots[0].gear, 2u, out, MakeReadPorts(f), &reason),
                0);
        CheckEq("Memory refusal occurs before snapshot", f.snapshotCalls, 0u);
        CheckEq("out[0] remains 99", out[0], 99u);

        f.memory = true;
        f.snapshotCalls = 0u;
        f.mutateAt = 2u;
        CheckEq("Session drift returns 0",
                f.owner.Read(1u, 11u, 0u, f.state.slots[0].gear, 2u, out, MakeReadPorts(f), &reason),
                0);
        CheckEq("Refusal equals session_changed",
                std::string(reason ? reason : ""), std::string("session_changed"));
        CheckEq("out[0] remains 99", out[0], 99u);
        CheckEq("out[1] remains 99", out[1], 99u);
    });

    allure::step("Verify Bind generation advance, frozen local AI bind, slot retirement, and promotion", [&]() {
        f.mutateAt = 0u;
        f.owner.Bind(&f.state);
        CheckEq("Stale generation 11 is refused",
                f.owner.Read(1u, 11u, 0u, f.state.slots[0].gear, 2u, out, MakeReadPorts(f), &reason),
                0);
        CheckEq("Bound generation 12 succeeds",
                f.owner.Read(1u, 12u, 0u, f.state.slots[0].gear, 2u, out, MakeReadPorts(f), &reason),
                1);

        f.owner.Capture(0u, 0u, nullptr, nullptr);
        out[0] = out[1] = 99u;
        CheckEq("Invalid recapture retires slot 0",
                f.owner.Read(1u, 12u, 0u, f.state.slots[0].gear, 2u, out, MakeReadPorts(f), &reason),
                0);
        CheckEq("out[0] untouched after slot 0 retirement", out[0], 99u);
        CheckEq("Slot 1 remains readable",
                f.owner.Read(2u, 12u, 0u, f.state.slots[1].gear, 2u, out, MakeReadPorts(f), &reason),
                1);

        f.owner.PromoteSlot(1u, 0u);
        f.state.slots[0] = f.state.slots[1];
        f.owner.Bind(&f.state);
        CheckEq("Promoted slot 0 succeeds after Bind",
                f.owner.Read(1u, 12u, 0u, f.state.slots[0].gear, 2u, out, MakeReadPorts(f), &reason),
                1);
        CheckEq("Source slot 1 was cleared by PromoteSlot",
                f.owner.Read(2u, 12u, 0u, f.state.slots[1].gear, 2u, out, MakeReadPorts(f), &reason),
                0);

        LssSessionStateV1 frozen = MakeFrozenSession(12u, LSS_MODE_AI, LSS_START_LOCAL);
        frozen.legacy_mode = 0u;
        frozen.validity = LSS_SNAPSHOT_SELECTION_VALID;
        frozen.slots[0] = f.state.slots[0];
        f.state = frozen;
        f.owner.Bind(&f.state);
        CheckEq("Frozen local AI Bind keeps slot 0 readable",
                f.owner.Read(1u, 12u, 0u, f.state.slots[0].gear, 2u, out, MakeReadPorts(f), &reason),
                1);

        f.owner.Retire();
        CheckEq("Retire clears slot 0",
                f.owner.Read(1u, 12u, 0u, f.state.slots[0].gear, 2u, out, MakeReadPorts(f), &reason),
                0);
    });
}

TEST(CompanionLobbyLoadoutPresentationTest, HoverResolutionAndRefusalIsolation) {
    allure::test()
        .name("Lobby wargear hover resolves custom AI items and isolates passive/non-AI rows")
        .description(
            "When a player hovers over one of the 21 wargear cells in the lobby (`3 rows x 7 cells`), `ResolveHover` must resolve custom AI wargear through the native catalogue while retaining native items on host/vanilla/open rows and clearing stale items on passive or refused AI rows.\n\n"
            "This test verifies that:\n\n"
            "1. a custom AI hover validates four ordered snapshots and resolves `0x2000` for ordinal `0`;\n"
            "2. session mutation during lookup (`session_changed`), native owner refusal, passive `AI_RANDOM`, and retired cell metadata clear `resolved` to `0`;\n"
            "3. host row 0, `LSS_MODE_VANILLA`, and `LSS_SLOT_OPEN` retain the original native item `0x1000`, `row2SlotOverride = 0` reads slot 0 cells from row 2, and `flatCell >= 21` refuses cleanly.\n\n"
            "**Technical terms:**\n\n"
            "1. `ResolveHover` — translates a flat lobby cell (`0..20`) into a native item handle or refusal token.\n"
            "2. `row2SlotOverride` — maps visual row 2 back to logical slot `0` when slot 1 is `OPEN` and rows are swapped.\n"
            "3. `flatCell` — zero-based index `row * 7 + cell` across the 3x7 lobby wargear grid.")
        .epic("Lobby & Session Rules")
        .feature("Companion Lobby Loadout Presentation")
        .story("Hover resolution and stale-item isolation")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp");

    PresentationFake f;
    SeedCustomAiSession(f);

    allure::step("Resolve custom AI hover and reject session drift or owner refusal", [&]() {
        f.snapshotCalls = 0u;
        const CompanionLobbyHoverResult ok = f.owner.ResolveHover(1u, 10u, MakeHoverPorts(f));
        AttachJson("Custom AI hover result", FormatHoverResultJson(1u, 10u, ok, f.snapshotCalls));
        CheckEq("Resolved native item equals 0x2000", ok.resolved, 0x2000u);
        CheckEq("Resolved ordinal equals 0", ok.ordinal, 0u);
        CheckEq("Validated four ordered snapshots", f.snapshotCalls, 4u);

        f.snapshotCalls = 0u;
        f.mutateOnLookup = true;
        const CompanionLobbyHoverResult drifted = f.owner.ResolveHover(1u, 10u, MakeHoverPorts(f));
        AttachJson("Session drift hover result",
                   FormatHoverResultJson(1u, 10u, drifted, f.snapshotCalls));
        CheckEq("Drifted hover clears resolved to 0", drifted.resolved, 0u);
        CheckEq("Refusal equals session_changed",
                std::string(drifted.refusal ? drifted.refusal : ""), std::string("session_changed"));
        CheckEq("Snapshot calls equal 4", f.snapshotCalls, 4u);

        f.mutateOnLookup = false;
        f.owner.Bind(&f.state);
        f.nativeOwner = false;
        const CompanionLobbyHoverResult denied = f.owner.ResolveHover(1u, 10u, MakeHoverPorts(f));
        CheckEq("Owner refusal clears resolved to 0", denied.resolved, 0u);
        f.nativeOwner = true;
    });

    allure::step("Verify host, VANILLA, OPEN, and passive AI hover retention rules", [&]() {
        const CompanionLobbyHoverResult hostRes = f.owner.ResolveHover(1u, 3u, MakeHoverPorts(f));
        CheckEq("Host row 0 retains native item 0x1000", hostRes.resolved, 0x1000u);

        f.state.global_mode = LSS_MODE_VANILLA;
        const CompanionLobbyHoverResult vanillaRes = f.owner.ResolveHover(1u, 10u, MakeHoverPorts(f));
        CheckEq("VANILLA retains native item 0x1000", vanillaRes.resolved, 0x1000u);

        f.state.global_mode = LSS_MODE_AI;
        f.state.slots[1].kind = LSS_SLOT_OPEN;
        f.state.slots[1].fields = LSS_SLOT_HAS_KIND;
        const CompanionLobbyHoverResult openRes = f.owner.ResolveHover(1u, 17u, MakeHoverPorts(f));
        CheckEq("OPEN slot retains native item 0x1000", openRes.resolved, 0x1000u);

        f.state.slots[1].kind = LSS_SLOT_AI_RANDOM;
        const CompanionLobbyHoverResult randomRes = f.owner.ResolveHover(1u, 17u, MakeHoverPorts(f));
        CheckEq("AI_RANDOM clears native item to 0", randomRes.resolved, 0u);
    });

    allure::step("Verify slot retirement, row2SlotOverride=0, and flatCell bounds", [&]() {
        const char* reason = nullptr;
        unsigned out[2] = {99u, 99u};
        f.owner.Capture(0u, 0u, nullptr, nullptr);
        CheckEq("Invalid recapture retires slot 0",
                f.owner.Read(1u, f.state.generation, 0u, f.state.slots[0].gear, 2u, out,
                             MakeReadPorts(f), &reason),
                0);
        CheckEq("out[0] remains 99", out[0], 99u);

        const unsigned cells[2] = {3u, 5u};
        f.owner.Capture(0u, 0u, &f.state.slots[0], cells);
        f.owner.Bind(&f.state);
        f.state.slots[1].kind = LSS_SLOT_OPEN;
        f.state.slots[1].fields = LSS_SLOT_HAS_KIND;
        const CompanionLobbyHoverResult overrideRes =
            f.owner.ResolveHover(2u, 17u, MakeHoverPorts(f), 0u);
        AttachJson("row2SlotOverride=0 hover result",
                   FormatHoverResultJson(2u, 17u, overrideRes, f.snapshotCalls));
        CheckEq("row2SlotOverride=0 resolves 0x2000 from slot 0", overrideRes.resolved, 0x2000u);
        CheckEq("row2SlotOverride=0 resolves ordinal 0", overrideRes.ordinal, 0u);

        const CompanionLobbyHoverResult boundsRes = f.owner.ResolveHover(1u, 21u, MakeHoverPorts(f));
        CheckEq("Out-of-bounds flatCell 21 clears resolved to 0", boundsRes.resolved, 0u);
        CheckEq("Out-of-bounds refusal equals native_cell_bounds",
                std::string(boundsRes.refusal ? boundsRes.refusal : ""),
                std::string("native_cell_bounds"));
    });
}

} // namespace
