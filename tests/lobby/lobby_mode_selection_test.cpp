#include "tests/support/allure_test_helpers.h"
#include "tests/support/trace_assertions.h"
#include "../../src/ui/lobby/lobby_mode_selection.h"

#include <ostream>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

namespace {

using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckTrace;
using lss::test::CheckTrue;
using lss::test::JsonEscape;
using lss::ui::GlobalItemFromLegacyMode;
using lss::ui::GlobalModeFromLegacy;
using lss::ui::LegacyModeFromGlobalItem;
using lss::ui::LobbyModeMirrorPorts;
using lss::ui::LobbyModePopulatePorts;
using lss::ui::LobbyModeReadPorts;
using lss::ui::LobbyModeReadResult;
using lss::ui::LobbyModeReadStatus;
using lss::ui::LobbyModeSelection;

static_assert(!std::is_copy_constructible<LobbyModeSelection>::value, "owner is not copied");
static_assert(!std::is_copy_assignable<LobbyModeSelection>::value, "owner is not assigned");
static_assert(!std::is_move_constructible<LobbyModeSelection>::value, "owner is not moved");
static_assert(!std::is_move_assignable<LobbyModeSelection>::value, "owner is not move assigned");

struct OwnerSnapshot {
    unsigned mode;
    int populate;
    int select;
    int written;
    unsigned form;
};

OwnerSnapshot CaptureSnapshot(const LobbyModeSelection& owner) {
    return OwnerSnapshot{
        owner.Mode(),
        owner.PopulateAl(),
        owner.SelectAl(),
        owner.WrittenItem(),
        owner.PopulatedForm(),
    };
}

void VerifySnapshot(const char* groupLabel,
                    const OwnerSnapshot& actual,
                    unsigned mode,
                    int populate,
                    int select,
                    int written,
                    unsigned form) {
    allure::step(groupLabel, [&]() {
        CheckEq("Mode equals expected", actual.mode, mode);
        CheckEq("PopulateAl equals expected", actual.populate, populate);
        CheckEq("SelectAl equals expected", actual.select, select);
        CheckEq("WrittenItem equals expected", actual.written, written);
        CheckEq("PopulatedForm equals expected", actual.form, form);
    });
}

std::string FormatSnapshotJson(const OwnerSnapshot& s) {
    std::ostringstream oss;
    oss << "{"
        << "\"mode\":" << s.mode << ","
        << "\"populate_al\":" << s.populate << ","
        << "\"select_al\":" << s.select << ","
        << "\"written_item\":" << s.written << ","
        << "\"populated_form\":" << s.form
        << "}";
    return oss.str();
}

const char* ReadStatusName(LobbyModeReadStatus status) {
    switch (status) {
    case LobbyModeReadStatus::IngressHeld: return "IngressHeld";
    case LobbyModeReadStatus::WrongIndex: return "WrongIndex";
    case LobbyModeReadStatus::FrozenLocalAi: return "FrozenLocalAi";
    case LobbyModeReadStatus::BeforePopulate: return "BeforePopulate";
    case LobbyModeReadStatus::ForeignForm: return "ForeignForm";
    case LobbyModeReadStatus::GetterFailed: return "GetterFailed";
    case LobbyModeReadStatus::IngressHeldAfterGet: return "IngressHeldAfterGet";
    case LobbyModeReadStatus::OutOfRange: return "OutOfRange";
    case LobbyModeReadStatus::InvalidMapping: return "InvalidMapping";
    case LobbyModeReadStatus::Unmirrored: return "Unmirrored";
    case LobbyModeReadStatus::Unchanged: return "Unchanged";
    case LobbyModeReadStatus::Changed: return "Changed";
    default: return "Unknown";
    }
}

// Synchronous port fixture recording calls made by the selection owner.
// Persistence has a void API: refusal here models an observed port outcome.
struct SelectionFixture {
    LobbyModeSelection& owner;
    bool prepare = true;
    bool frozen = false;
    bool retired = false;
    bool acceptPersistence = true;
    unsigned retiredCalls = 0u;
    unsigned ingressCalls = 0u;
    unsigned read = 0u;
    unsigned persisted = 17u;
    unsigned persistenceCalls = 0u;
    unsigned recordValue = 0xABCDEF01u;
    unsigned item = 99u;
    unsigned form = 0u;
    unsigned turn = 0u;
    unsigned callbackMode = 99u;
    unsigned oldWritten = 99u;
    unsigned char al = 1u;
    std::vector<bool> held;
    std::vector<std::string> trace;
    std::vector<OwnerSnapshot> states;

    explicit SelectionFixture(LobbyModeSelection& value) : owner(value) {}

    static SelectionFixture& Call(void* context, const char* name) {
        SelectionFixture& f = *static_cast<SelectionFixture*>(context);
        if (f.retired) {
            ++f.retiredCalls;
        }
        f.trace.emplace_back(name);
        f.states.push_back(CaptureSnapshot(f.owner));
        return f;
    }

    static bool Prepare(void* p) { return Call(p, "prepare").prepare; }

    static unsigned char Populate(void* p, unsigned form) {
        SelectionFixture& f = Call(p, "populate");
        f.form = form;
        return f.al;
    }

    static void Populated(void* p, unsigned form, unsigned char al) {
        SelectionFixture& f = Call(p, "populated");
        f.form = form;
        f.al = al;
    }

    static unsigned char Mirror(void* p, unsigned form, unsigned item) {
        SelectionFixture& f = Call(p, "mirror");
        f.form = form;
        f.item = item;
        return f.al;
    }

    static void Mirrored(void* p, unsigned form, unsigned item, unsigned mode, unsigned char al) {
        SelectionFixture& f = Call(p, "mirrored");
        f.form = form;
        f.item = item;
        f.callbackMode = mode;
        f.al = al;
    }

    static bool Ingress(void* p) {
        SelectionFixture& f = Call(p, "ingress");
        const unsigned n = f.ingressCalls++;
        return n < f.held.size() && f.held[n];
    }

    static bool Frozen(void* p, unsigned turn) {
        SelectionFixture& f = Call(p, "frozen");
        f.turn = turn;
        return f.frozen;
    }

    static unsigned Get(void* p, unsigned form) {
        SelectionFixture& f = Call(p, "get");
        f.form = form;
        return f.read;
    }

    static void Record(void* p, unsigned raw) {
        Call(p, "record").recordValue = raw;
    }

    static void Observe(void* p, unsigned turn, unsigned item, int written, unsigned mode) {
        SelectionFixture& f = Call(p, "observe");
        f.turn = turn;
        f.item = item;
        f.oldWritten = static_cast<unsigned>(written);
        f.callbackMode = mode;
    }

    static void Adopted(void* p, unsigned mode) {
        Call(p, "adopted").callbackMode = mode;
    }

    static void Persist(void* p, unsigned mode) {
        SelectionFixture& f = Call(p, "persist");
        ++f.persistenceCalls;
        if (f.acceptPersistence) {
            f.persisted = mode;
        }
    }

    static void Finish(void* p, unsigned turn) {
        Call(p, "finish").turn = turn;
    }

    LobbyModePopulatePorts PopulatePorts() {
        return {this, Prepare, Populate, Populated};
    }

    LobbyModeMirrorPorts MirrorPorts() {
        return {this, Prepare, Mirror, Mirrored};
    }

    LobbyModeReadPorts ReadPorts() {
        return {this, Ingress, Frozen, Get, Record, Observe, Adopted, Persist, Finish};
    }

    void Clear() {
        trace.clear();
        states.clear();
        ingressCalls = 0u;
        held.clear();
    }
};

void SeedOwner(LobbyModeSelection& owner,
               SelectionFixture& f,
               unsigned mode = 4u,
               unsigned form = 42u) {
    owner.AdoptMode(mode);
    f.al = 1u;
    CheckEq("Seed populate returns AL = 1", owner.Populate(form, f.PopulatePorts()), 1);
    CheckEq("Seed mirror returns AL = 1", owner.Mirror(form, f.MirrorPorts()), 1);
    f.Clear();
}

TEST(LobbyModeSelectionTest, DefaultsAndModeCodecMapping) {
    allure::test()
        .name("Default selector state and global dropdown item codec mappings")
        .description(
            "In the Find a Game lobby, the global mode dropdown presents three player choices (`VANILLA`, `SOLO`, and `AI`) while stored settings and session snapshots retain legacy numeric mode tokens.\n\n"
            "This test verifies that:\n\n"
            "1. a newly constructed selection owner starts unpopulated with default scalars (`mode = 0`, `populateAl = -1`, `selectAl = -1`, `written = -1`, `populatedForm = 0`);\n"
            "2. dropdown items `0..2` round-trip to legacy tokens `{0, 4, 2}` and `GlobalModeFromLegacy` maps legacy tokens cleanly;\n"
            "3. out-of-range indices and null output pointers are rejected without modifying caller memory, while unknown legacy values fall back safely.\n\n"
            "**Technical terms:**\n\n"
            "1. `LegacyModeFromGlobalItem` — maps dropdown item `0..2` to legacy mode `{0, 4, 2}`.\n"
            "2. `GlobalItemFromLegacyMode` — maps legacy mode values back to dropdown item `0..2`.\n"
            "3. `GlobalModeFromLegacy` — converts legacy mode values to `LssGlobalModeV1`.")
        .epic("Lobby & Session Rules")
        .feature("Global Mode Dropdown Control")
        .story("Default state and legacy-to-dropdown codec")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("normal")
        .tag("cpp");

    LobbyModeSelection owner;
    allure::step("Inspect newly constructed selection owner defaults", [&]() {
        const OwnerSnapshot snap = CaptureSnapshot(owner);
        AttachJson("Initial owner defaults", FormatSnapshotJson(snap));
        VerifySnapshot("Verify five default scalar fields", snap, 0u, -1, -1, -1, 0u);
    });

    allure::step("Verify valid dropdown item and legacy mode round-trips", [&]() {
        const unsigned expectedLegacy[] = {0u, 4u, 2u};
        std::ostringstream oss;
        oss << "[";
        for (unsigned i = 0u; i < 3u; ++i) {
            unsigned out = 99u;
            const bool mapped = LegacyModeFromGlobalItem(i, &out);
            const unsigned reverse = GlobalItemFromLegacyMode(expectedLegacy[i]);
            if (i > 0u) {
                oss << ",";
            }
            oss << "{\"item\":" << i << ",\"mapped\":" << (mapped ? "true" : "false")
                << ",\"legacy\":" << out << ",\"reverse_item\":" << reverse << "}";
            allure::step("Verify item index " + std::to_string(i), [&]() {
                CheckTrue("LegacyModeFromGlobalItem succeeds", mapped);
                CheckEq("Mapped legacy mode matches table", out, expectedLegacy[i]);
                CheckEq("GlobalItemFromLegacyMode reverses back to item", reverse, i);
            });
        }
        oss << "]";
        AttachJson("Valid global mode codec round-trips", oss.str());
    });

    allure::step("Verify out-of-range, null, and fallback mode mappings", [&]() {
        unsigned out = 99u;
        const bool outOfRange = LegacyModeFromGlobalItem(3u, &out);
        const bool nullOut = LegacyModeFromGlobalItem(0u, nullptr);
        const unsigned humanLegacy = GlobalItemFromLegacyMode(1u);
        const unsigned customLegacy = GlobalItemFromLegacyMode(3u);
        const unsigned unknownLegacy = GlobalItemFromLegacyMode(123u);

        std::ostringstream oss;
        oss << "{"
            << "\"out_of_range_ok\":" << (outOfRange ? "true" : "false") << ","
            << "\"untouched_out\":" << out << ","
            << "\"null_out_ok\":" << (nullOut ? "true" : "false") << ","
            << "\"human_legacy_item\":" << humanLegacy << ","
            << "\"custom_legacy_item\":" << customLegacy << ","
            << "\"unknown_legacy_item\":" << unknownLegacy
            << "}";
        AttachJson("Codec boundary and fallback outcomes", oss.str());

        CheckFalse("Item index 3 is rejected", outOfRange);
        CheckEq("Rejected mapping leaves output variable at 99", out, 99u);
        CheckFalse("Null output pointer is rejected", nullOut);
        CheckEq("Legacy HUMAN (1) displays as VANILLA (0)", humanLegacy, 0u);
        CheckEq("Legacy AI_CUSTOM (3) displays as AI (2)", customLegacy, 2u);
        CheckEq("Unknown legacy (123) falls back to VANILLA (0)", unknownLegacy, 0u);
        CheckEq("GlobalModeFromLegacy(0) returns VANILLA",
                static_cast<unsigned>(GlobalModeFromLegacy(0u)),
                static_cast<unsigned>(LSS_MODE_VANILLA));
        CheckEq("GlobalModeFromLegacy(1) returns VANILLA",
                static_cast<unsigned>(GlobalModeFromLegacy(1u)),
                static_cast<unsigned>(LSS_MODE_VANILLA));
        CheckEq("GlobalModeFromLegacy(4) returns SOLO",
                static_cast<unsigned>(GlobalModeFromLegacy(4u)),
                static_cast<unsigned>(LSS_MODE_SOLO));
        CheckEq("GlobalModeFromLegacy(2) returns AI",
                static_cast<unsigned>(GlobalModeFromLegacy(2u)),
                static_cast<unsigned>(LSS_MODE_AI));
        CheckEq("GlobalModeFromLegacy(3) returns AI",
                static_cast<unsigned>(GlobalModeFromLegacy(3u)),
                static_cast<unsigned>(LSS_MODE_AI));
    });
}

TEST(LobbyModeSelectionTest, PopulateAndMirrorProtocolAndStateInvalidation) {
    allure::test()
        .name("Populate and mirror protocol preserves ordering and invalidates stale item state")
        .description(
            "When the lobby screen opens, LSS populates the global mode dropdown and mirrors the active mode into it before accepting player clicks.\n\n"
            "This test verifies that:\n\n"
            "1. a `prepare` refusal on populate keeps all previously recorded state intact without invoking native callbacks;\n"
            "2. populating invalidates `written` only after `prepare` succeeds, and `AL = 0` keeps the prior `populatedForm`;\n"
            "3. mirroring invalidates `written` before `prepare`, records `selectAl` before `mirrored`, and commits `written` only when `AL != 0`.\n\n"
            "**Technical terms:**\n\n"
            "1. `LobbyModeSelection::Populate` — injects the dropdown items on a lobby form and tracks `populateAl` and `populatedForm`.\n"
            "2. `LobbyModeSelection::Mirror` — selects the active mode item in the populated dropdown.\n"
            "3. `AL` — x86 return status byte from the native UI helper (`1` = ready, `0` = failed, `>1` = non-ready nonzero).")
        .epic("Lobby & Session Rules")
        .feature("Global Mode Dropdown Control")
        .story("Dropdown population and state mirroring protocol")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp");

    LobbyModeSelection owner;
    SelectionFixture f(owner);
    allure::step("Seed owner in mode 2 on form 42", [&]() {
        SeedOwner(owner, f, 2u, 42u);
        AttachJson("Seeded owner snapshot", FormatSnapshotJson(CaptureSnapshot(owner)));
    });

    allure::step("Refuse populate during prepare", [&]() {
        f.prepare = false;
        const int rc = owner.Populate(88u, f.PopulatePorts());
        AttachJson("Owner after populate prepare refusal", FormatSnapshotJson(CaptureSnapshot(owner)));
        CheckEq("Populate returns -1 on prepare refusal", rc, -1);
        CheckTrace("Populate refusal trace calls only prepare", f.trace, {"prepare"});
        CheckEq("Captured 1 state before prepare", f.states.size(), size_t(1));
        if (!f.states.empty()) {
            VerifySnapshot("State at prepare preserves seeded values", f.states[0], 2u, 1, 1, 2, 42u);
        }
        VerifySnapshot("Owner preserves all state after prepare refusal",
                       CaptureSnapshot(owner), 2u, 1, 1, 2, 42u);
    });

    allure::step("Populate with zero AL invalidates written item without replacing form", [&]() {
        f.Clear();
        f.prepare = true;
        f.al = 0u;
        const int rc = owner.Populate(88u, f.PopulatePorts());
        AttachJson("Owner after zero-AL populate", FormatSnapshotJson(CaptureSnapshot(owner)));
        CheckEq("Populate returns 0 on zero AL", rc, 0);
        CheckTrace("Populate callback order", f.trace, {"prepare", "populate", "populated"});
        CheckEq("Form passed to populate equals 88", f.form, 88u);
        CheckEq("Captured 3 callback states", f.states.size(), size_t(3));
        if (f.states.size() == 3u) {
            VerifySnapshot("State at prepare precedes invalidation", f.states[0], 2u, 1, 1, 2, 42u);
            VerifySnapshot("State at populate sees written invalidated to -1",
                           f.states[1], 2u, 1, 1, -1, 42u);
            VerifySnapshot("State at populated sees populateAl = 0 and prior form 42",
                           f.states[2], 2u, 0, 1, -1, 42u);
        }
    });

    allure::step("Populate with nonzero AL = 2 records new form 88 and seed mirror", [&]() {
        f.Clear();
        f.al = 2u;
        const int popRc = owner.Populate(88u, f.PopulatePorts());
        f.al = 1u;
        const int mirRc = owner.Mirror(88u, f.MirrorPorts());
        AttachJson("Owner after AL=2 populate and AL=1 mirror", FormatSnapshotJson(CaptureSnapshot(owner)));
        CheckEq("Populate returns 2", popRc, 2);
        CheckEq("PopulatedForm equals 88", owner.PopulatedForm(), 88u);
        CheckEq("PopulateAl equals 2", owner.PopulateAl(), 2);
        CheckEq("Seed mirror returns 1", mirRc, 1);
        CheckEq("WrittenItem equals 2 before mirror refusal test", owner.WrittenItem(), 2);
    });

    allure::step("Refuse mirror during prepare after invalidating written item", [&]() {
        f.Clear();
        f.prepare = false;
        const int rc = owner.Mirror(88u, f.MirrorPorts());
        AttachJson("Owner after mirror prepare refusal", FormatSnapshotJson(CaptureSnapshot(owner)));
        CheckEq("Mirror returns -1 on prepare refusal", rc, -1);
        CheckTrace("Mirror refusal trace calls only prepare", f.trace, {"prepare"});
        CheckEq("Captured 1 state before prepare", f.states.size(), size_t(1));
        if (!f.states.empty()) {
            VerifySnapshot("Mirror invalidates written item to -1 before prepare",
                           f.states[0], 2u, 2, 1, -1, 88u);
        }
    });

    allure::step("Mirror with nonzero AL = 2 updates selectAl and written item", [&]() {
        f.Clear();
        f.prepare = true;
        f.al = 2u;
        const int rc = owner.Mirror(88u, f.MirrorPorts());
        AttachJson("Owner after AL=2 mirror", FormatSnapshotJson(CaptureSnapshot(owner)));
        CheckEq("Mirror returns 2", rc, 2);
        CheckTrace("Mirror callback order", f.trace, {"prepare", "mirror", "mirrored"});
        CheckEq("Callback item equals 2", f.item, 2u);
        CheckEq("Callback mode equals 2", f.callbackMode, 2u);
        CheckEq("Captured 3 callback states", f.states.size(), size_t(3));
        if (f.states.size() == 3u) {
            VerifySnapshot("State at mirror sees prior selectAl = 1", f.states[1], 2u, 2, 1, -1, 88u);
            VerifySnapshot("State at mirrored sees selectAl = 2 before written update",
                           f.states[2], 2u, 2, 2, -1, 88u);
        }
        VerifySnapshot("Owner after mirror commits written item = 2",
                       CaptureSnapshot(owner), 2u, 2, 2, 2, 88u);
    });

    allure::step("Mirror with zero AL leaves written item invalid", [&]() {
        f.Clear();
        f.al = 0u;
        const int rc = owner.Mirror(88u, f.MirrorPorts());
        AttachJson("Owner after zero-AL mirror", FormatSnapshotJson(CaptureSnapshot(owner)));
        CheckEq("Mirror returns 0", rc, 0);
        CheckEq("SelectAl equals 0", owner.SelectAl(), 0);
        CheckEq("WrittenItem remains -1", owner.WrittenItem(), -1);
    });
}

struct ReadGateCase {
    const char* caseId;
    const char* scenarioTitle;
    const char* gateSummary;
    int setupPopulateAl;
    bool mirrorAfterPopulate;
    bool resetWritten;
    unsigned readForm;
    unsigned readIndex;
    unsigned turn;
    bool persist;
    bool heldFirst;
    bool heldSecond;
    bool frozen;
    unsigned rawRead;
    LobbyModeReadStatus expectedStatus;
    unsigned expectedRaw;
    unsigned expectedRecordValue;
    unsigned expectedMode;
    int expectedWritten;
    std::vector<const char*> expectedTrace;
};

inline void PrintTo(const ReadGateCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

struct ReadGateParamName {
    std::string operator()(const ::testing::TestParamInfo<ReadGateCase>& info) const {
        return info.param.caseId;
    }
};

std::vector<ReadGateCase> BuildReadGateCases() {
    return {
        {
            "IngressHeldBeforeIndex",
            "ReadBack gate: initial ingress hold suppresses index and getter checks",
            "First ingress gate is held before index validation.",
            1, true, false, 42u, 9u, 11u, true, true, false, false, 0u,
            LobbyModeReadStatus::IngressHeld, 0xFFFFFFFFu, 0xABCDEF01u, 4u, 1,
            {"ingress"}
        },
        {
            "WrongControlIndex",
            "ReadBack gate: non-mode control index short-circuits before frozen check",
            "Control index is 9 instead of 1.",
            1, true, false, 42u, 9u, 11u, true, false, false, false, 0u,
            LobbyModeReadStatus::WrongIndex, 0xFFFFFFFFu, 0xABCDEF01u, 4u, 1,
            {"ingress"}
        },
        {
            "FrozenLocalAi",
            "ReadBack gate: frozen local AI session suppresses dropdown readback",
            "Session is frozen for local AI start on turn 11.",
            1, true, false, 42u, 1u, 11u, true, false, false, true, 0u,
            LobbyModeReadStatus::FrozenLocalAi, 0xFFFFFFFFu, 0xABCDEF01u, 4u, 1,
            {"ingress", "frozen"}
        },
        {
            "BeforePopulateNonOneAl",
            "ReadBack gate: populate AL = 2 does not satisfy exact-one populate gate",
            "Populate AL is 2 instead of exact 1.",
            2, false, false, 42u, 1u, 11u, true, false, false, false, 0u,
            LobbyModeReadStatus::BeforePopulate, 0xFFFFFFFFu, 0xABCDEF01u, 4u, -1,
            {"ingress", "frozen"}
        },
        {
            "BeforePopulateZeroAl",
            "ReadBack gate: populate AL = 0 refuses readback before getter",
            "Populate AL is 0.",
            0, false, false, 42u, 1u, 11u, true, false, false, false, 0u,
            LobbyModeReadStatus::BeforePopulate, 0xFFFFFFFFu, 0xABCDEF01u, 4u, -1,
            {"ingress", "frozen"}
        },
        {
            "ForeignForm",
            "ReadBack gate: mismatched form handle refuses readback before getter",
            "Read form 99 does not match populated form 42.",
            1, true, false, 99u, 1u, 11u, true, false, false, false, 0u,
            LobbyModeReadStatus::ForeignForm, 0xFFFFFFFFu, 0xABCDEF01u, 4u, 1,
            {"ingress", "frozen"}
        },
        {
            "GetterFailedSentinel",
            "ReadBack gate: getter sentinel 0xFFFFFFFF short-circuits before second ingress",
            "Native getter returns 0xFFFFFFFF failure sentinel.",
            1, true, false, 42u, 1u, 11u, true, false, false, false, 0xFFFFFFFFu,
            LobbyModeReadStatus::GetterFailed, 0xFFFFFFFFu, 0xABCDEF01u, 4u, 1,
            {"ingress", "frozen", "get"}
        },
        {
            "IngressHeldAfterGet",
            "ReadBack gate: second ingress hold blocks raw value recording",
            "Second ingress hold fires after native getter returns 2.",
            1, true, false, 42u, 1u, 11u, true, false, true, false, 2u,
            LobbyModeReadStatus::IngressHeldAfterGet, 2u, 0xABCDEF01u, 4u, 1,
            {"ingress", "frozen", "get", "ingress"}
        },
        {
            "OutOfRangeRawItem",
            "ReadBack gate: out-of-range raw item 3 is recorded then rejected",
            "Raw item 3 exceeds max global mode index 2.",
            1, true, false, 42u, 1u, 11u, true, false, false, false, 3u,
            LobbyModeReadStatus::OutOfRange, 3u, 3u, 4u, 1,
            {"ingress", "frozen", "get", "ingress", "record"}
        },
        {
            "UnmirroredDropdown",
            "ReadBack gate: raw zero is ignored while dropdown remains unmirrored",
            "Written item was reset to -1 so raw 0 is not treated as a player pick.",
            1, true, true, 42u, 1u, 11u, true, false, false, false, 0u,
            LobbyModeReadStatus::Unmirrored, 0u, 0u, 4u, -1,
            {"ingress", "frozen", "get", "ingress", "record"}
        },
        {
            "UnchangedItem",
            "ReadBack gate: unchanged item 1 produces no adoption or persistence",
            "Raw item 1 matches currently mirrored SOLO item.",
            1, true, false, 42u, 1u, 11u, true, false, false, false, 1u,
            LobbyModeReadStatus::Unchanged, 1u, 1u, 4u, 1,
            {"ingress", "frozen", "get", "ingress", "record"}
        },
        {
            "ChangedToVanilla",
            "ReadBack gate: mirrored raw zero switches global mode to VANILLA",
            "Raw item 0 differs from mirrored item 1 and persist=false skips persistence.",
            1, true, false, 42u, 1u, 11u, false, false, false, false, 0u,
            LobbyModeReadStatus::Changed, 0u, 0u, 0u, 0,
            {"ingress", "frozen", "get", "ingress", "record", "observe", "adopted", "finish"}
        },
    };
}

class LobbyModeReadGateSuite : public ::testing::TestWithParam<ReadGateCase> {};

TEST_P(LobbyModeReadGateSuite, EnforcesReadBackGateSequence) {
    const ReadGateCase& tc = GetParam();
    allure::test()
        .name(tc.scenarioTitle)
        .description(
            std::string("When reading the player's global mode selection from the lobby UI, a strict sequence of safety gates guards against stale forms, frozen local AI starts, and unmirrored default values.\n\n") +
            "Scenario under test: " + tc.gateSummary + "\n\n"
            "This test verifies that:\n\n"
            "1. the read-back pipeline stops at the exact expected gate status (`" + ReadStatusName(tc.expectedStatus) + "`);\n"
            "2. only the ports preceding that gate are invoked, in exact call order;\n"
            "3. `recordRead`, effective `mode`, and `written` item reflect whether the read passed recording and adoption.\n\n"
            "**Technical terms:**\n\n"
            "1. `LobbyModeSelection::ReadBack` — gated UI poll reading the global mode dropdown selection.\n"
            "2. `LobbyModeReadStatus` — enumeration identifying which gate accepted or rejected the read.\n"
            "3. `populateAl == 1` — exact-one readiness witness required before reading from a form.")
        .epic("Lobby & Session Rules")
        .feature("Global Mode Dropdown Control")
        .story("Global mode read-back gate sequence")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp")
        .parameter("gate", tc.caseId)
        .parameter("expected_status", ReadStatusName(tc.expectedStatus))
        .hiddenParameter("value", tc.caseId);

    LobbyModeSelection owner;
    SelectionFixture f(owner);

    allure::step("Configure seeded owner and gate precondition", [&]() {
        SeedOwner(owner, f, 4u, 42u);
        if (tc.setupPopulateAl != 1) {
            f.al = static_cast<unsigned char>(tc.setupPopulateAl);
            owner.Populate(42u, f.PopulatePorts());
            if (tc.mirrorAfterPopulate) {
                owner.Mirror(42u, f.MirrorPorts());
            }
            f.Clear();
        }
        if (tc.resetWritten) {
            owner.ResetWrittenItem();
        }
        f.held = {tc.heldFirst, tc.heldSecond};
        f.frozen = tc.frozen;
        f.read = tc.rawRead;
    });

    allure::step("Execute ReadBack and verify status, trace, and owner state", [&]() {
        const LobbyModeReadResult result =
            owner.ReadBack(tc.readForm, tc.readIndex, tc.turn, tc.persist, f.ReadPorts());

        std::ostringstream oss;
        oss << "{"
            << "\"gate\":\"" << JsonEscape(tc.caseId) << "\","
            << "\"status\":\"" << ReadStatusName(result.status) << "\","
            << "\"raw\":" << result.raw << ","
            << "\"record_value\":" << f.recordValue << ","
            << "\"turn\":" << f.turn << ","
            << "\"owner\":" << FormatSnapshotJson(CaptureSnapshot(owner)) << ","
            << "\"trace\":" << lss::test::TraceToJsonArray(f.trace)
            << "}";
        AttachJson("ReadBack gate evaluation", oss.str());

        allure::step("Verify ReadBack result status and raw value", [&]() {
            CheckEq("ReadBack status matches expected gate",
                    static_cast<unsigned>(result.status),
                    static_cast<unsigned>(tc.expectedStatus));
            CheckEq("ReadBack raw matches expected", result.raw, tc.expectedRaw);
        });

        allure::step("Verify callback trace order", [&]() {
            CheckEq("Trace size matches expected", f.trace.size(), tc.expectedTrace.size());
            const size_t n = f.trace.size() < tc.expectedTrace.size()
                ? f.trace.size()
                : tc.expectedTrace.size();
            for (size_t i = 0u; i < n; ++i) {
                CheckEq("Trace entry [" + std::to_string(i) + "] equals expected",
                        f.trace[i], std::string(tc.expectedTrace[i]));
            }
        });

        allure::step("Verify recorded read and owner mode state", [&]() {
            CheckEq("recordRead value equals expected", f.recordValue, tc.expectedRecordValue);
            CheckEq("Owner Mode() equals expected", owner.Mode(), tc.expectedMode);
            CheckEq("Owner WrittenItem() equals expected", owner.WrittenItem(), tc.expectedWritten);
            if (tc.expectedStatus == LobbyModeReadStatus::FrozenLocalAi) {
                CheckEq("Frozen callback received expected turn", f.turn, tc.turn);
            }
        });
    });
}

INSTANTIATE_TEST_SUITE_P(
    AllReadBackGates,
    LobbyModeReadGateSuite,
    ::testing::ValuesIn(BuildReadGateCases()),
    ReadGateParamName());

TEST(LobbyModeSelectionTest, AdoptionPersistenceAndSingleInvocationContext) {
    allure::test()
        .name("Mode adoption preserves choice on refused persistence and borrows ports per call")
        .description(
            "Changing the global mode updates the live lobby state, optionally persists to configuration, and borrows native port contexts only for the duration of a single synchronous call.\n\n"
            "This test verifies that:\n\n"
            "1. when persistence refuses a write, the editable choice remains active (`mode = 2`, `written = 2`) and subsequent unchanged reads do not retry persistence;\n"
            "2. `observePick` sees the prior owner state while `adopted`, `persistGlobalMode`, and `finishPick` see the newly adopted state;\n"
            "3. later `ReadBack`, `Populate`, and `Mirror` calls borrow only the current invocation's ports and never call a retired context.\n\n"
            "**Technical terms:**\n\n"
            "1. `observePick` — pre-adoption callback receiving `priorWritten` and candidate `mode`.\n"
            "2. `persistGlobalMode` — optional configuration write callback invoked only when `persist == true`.\n"
            "3. `retiredCalls` — counter confirming zero dangling callbacks hit an expired invocation context.")
        .epic("Lobby & Session Rules")
        .feature("Global Mode Dropdown Control")
        .story("Mode adoption, persistence outcome, and port lifetime")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp");

    LobbyModeSelection owner;
    SelectionFixture first(owner);
    SeedOwner(owner, first);

    allure::step("Adopt AI mode (raw 2) with persistence refusing write", [&]() {
        first.read = 2u;
        first.acceptPersistence = false;
        const LobbyModeReadResult res = owner.ReadBack(42u, 1u, 73u, true, first.ReadPorts());
        AttachJson("Owner state after refused persistence", FormatSnapshotJson(CaptureSnapshot(owner)));

        CheckEq("ReadBack returns Changed despite persistence refusal",
                static_cast<unsigned>(res.status),
                static_cast<unsigned>(LobbyModeReadStatus::Changed));
        CheckTrace("Full change effect trace order",
                   first.trace,
                   {"ingress", "frozen", "get", "ingress", "record", "observe", "adopted", "persist", "finish"});

        allure::step("Verify observe sees old state while post-adoption hooks see new state", [&]() {
            CheckEq("Captured 9 trace states", first.states.size(), size_t(9));
            if (first.states.size() == 9u) {
                VerifySnapshot("observe sees prior mode 4 and written 1",
                               first.states[5], 4u, 1, 1, 1, 42u);
                VerifySnapshot("adopted sees new mode 2 and written 2",
                               first.states[6], 2u, 1, 1, 2, 42u);
                VerifySnapshot("persist sees new mode 2 and written 2",
                               first.states[7], 2u, 1, 1, 2, 42u);
                VerifySnapshot("finish sees new mode 2 and written 2",
                               first.states[8], 2u, 1, 1, 2, 42u);
            }
            CheckEq("observe item equals 2", first.item, 2u);
            CheckEq("observe oldWritten equals 1", first.oldWritten, 1u);
            CheckEq("adopted callbackMode equals 2", first.callbackMode, 2u);
            CheckEq("finish turn equals 73", first.turn, 73u);
        });

        allure::step("Verify refused persistence leaves editable choice active", [&]() {
            CheckEq("Persistence was attempted once", first.persistenceCalls, 1u);
            CheckEq("Persisted store remained untouched at 17", first.persisted, 17u);
            CheckEq("Owner Mode() equals 2", owner.Mode(), 2u);
            CheckEq("Owner WrittenItem() equals 2", owner.WrittenItem(), 2);
        });
    });

    allure::step("Verify subsequent unchanged read does not retry refused persistence", [&]() {
        first.Clear();
        const LobbyModeReadResult res = owner.ReadBack(42u, 1u, 74u, true, first.ReadPorts());
        CheckEq("Unchanged read returns Unchanged",
                static_cast<unsigned>(res.status),
                static_cast<unsigned>(LobbyModeReadStatus::Unchanged));
        CheckEq("Persistence call count remains 1", first.persistenceCalls, 1u);
    });

    first.retired = true;
    SelectionFixture second(owner);
    allure::step("Switch to second non-persisting context for VANILLA selection", [&]() {
        second.read = 0u;
        const LobbyModeReadResult res = owner.ReadBack(42u, 1u, 75u, false, second.ReadPorts());
        CheckEq("ReadBack returns Changed",
                static_cast<unsigned>(res.status),
                static_cast<unsigned>(LobbyModeReadStatus::Changed));
        CheckTrace("Non-persisting trace omits persist callback",
                   second.trace,
                   {"ingress", "frozen", "get", "ingress", "record", "observe", "adopted", "finish"});
        CheckEq("Retired first context received zero calls", first.retiredCalls, 0u);
        CheckEq("Second context persistenceCalls equals 0", second.persistenceCalls, 0u);
        CheckEq("Owner Mode() equals 0 (VANILLA)", owner.Mode(), 0u);
    });

    second.Clear();
    second.retired = true;
    SelectionFixture third(owner);
    allure::step("Populate and Mirror on form 66 using third context", [&]() {
        third.al = 1u;
        owner.Populate(66u, third.PopulatePorts());
        owner.Mirror(66u, third.MirrorPorts());
        AttachJson("Owner after third context Populate+Mirror",
                   FormatSnapshotJson(CaptureSnapshot(owner)));

        CheckEq("Retired first context received zero calls", first.retiredCalls, 0u);
        CheckEq("Retired second context received zero calls", second.retiredCalls, 0u);
        CheckEq("PopulatedForm updated to 66", owner.PopulatedForm(), 66u);
    });
}

TEST(LobbyModeSelectionTest, NarrowResetsPreserveIndependentState) {
    allure::test()
        .name("Narrow reset helpers clear only their targeted observation fields")
        .description(
            "When a lobby screen closes or resets partial UI state, each reset helper clears only its own observation field without erasing the active player mode.\n\n"
            "This test verifies that:\n\n"
            "1. `ResetPopulatedForm` clears only `populatedForm` to `0`;\n"
            "2. `ResetPopulationAls` clears only `populateAl` and `selectAl` to `-1`;\n"
            "3. `ResetWrittenItem` clears only `written` to `-1` while preserving the effective `mode`.\n\n"
            "**Technical terms:**\n\n"
            "1. `ResetPopulatedForm` — clears the tracked native form handle.\n"
            "2. `ResetPopulationAls` — resets `populateAl` and `selectAl` to `-1`.\n"
            "3. `ResetWrittenItem` — resets `written` to `-1` without changing `mode`.")
        .epic("Lobby & Session Rules")
        .feature("Global Mode Dropdown Control")
        .story("Independent scalar state resets")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("normal")
        .tag("cpp");

    LobbyModeSelection owner;
    SelectionFixture f(owner);
    SeedOwner(owner, f, 2u, 42u);

    allure::step("Reset populated form only", [&]() {
        owner.ResetPopulatedForm();
        const OwnerSnapshot snap = CaptureSnapshot(owner);
        AttachJson("Snapshot after ResetPopulatedForm", FormatSnapshotJson(snap));
        VerifySnapshot("Only populatedForm becomes 0", snap, 2u, 1, 1, 2, 0u);
    });

    allure::step("Reset population AL witnesses only", [&]() {
        owner.ResetPopulationAls();
        const OwnerSnapshot snap = CaptureSnapshot(owner);
        AttachJson("Snapshot after ResetPopulationAls", FormatSnapshotJson(snap));
        VerifySnapshot("Only populateAl and selectAl become -1", snap, 2u, -1, -1, 2, 0u);
    });

    allure::step("Reset written item while preserving mode", [&]() {
        owner.ResetWrittenItem();
        const OwnerSnapshot snap = CaptureSnapshot(owner);
        AttachJson("Snapshot after ResetWrittenItem", FormatSnapshotJson(snap));
        VerifySnapshot("Written item becomes -1 while mode stays 2", snap, 2u, -1, -1, -1, 0u);
    });
}

} // namespace
