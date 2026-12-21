#include "tests/support/allure_test_helpers.h"
#include "tests/support/trace_assertions.h"
#include "../../src/adapters/dow2/ui/lobby/controls/companion_slot_controls.h"

#include <cstddef>
#include <cwchar>
#include <ostream>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

namespace {

using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckNe;
using lss::test::CheckTrace;
using lss::test::CheckTrue;
using lss::ui::CompanionPopulatePorts;
using lss::ui::CompanionSelectPorts;
using lss::ui::CompanionSlotControls;
using lss::ui::CompanionSlotStatus;
using lss::ui::CompanionVisiblePorts;
using lss::ui::VecElem;
using lss::ui::VecIn;
using lss::ui::kSlotItemCount;
using lss::ui::kSlotKindCaptions;
using lss::ui::kSlotKindLabels;

static_assert(sizeof(void*) == 4u, "native test must use the x86 ABI");
static_assert(sizeof(VecElem) == 12u && offsetof(VecElem, start) == 0u &&
              offsetof(VecElem, pad) == 4u, "native string-record stride and fields");
static_assert(sizeof(VecIn) == 8u && offsetof(VecIn, begin) == 0u &&
              offsetof(VecIn, end) == 4u, "native vector bounds layout");
static_assert(!std::is_copy_constructible<CompanionSlotControls>::value, "owner is not copied");
static_assert(!std::is_copy_assignable<CompanionSlotControls>::value, "owner is not assigned");
static_assert(!std::is_move_constructible<CompanionSlotControls>::value, "owner is not moved");
static_assert(!std::is_move_assignable<CompanionSlotControls>::value, "owner is not move assigned");

void VerifySlotStatus(const char* label,
                      CompanionSlotStatus status,
                      unsigned expectedForm,
                      int expectedAl) {
    allure::step(label, [&]() {
        CheckEq("populatedForm equals expected", status.populatedForm, expectedForm);
        CheckEq("populateAl equals expected", status.populateAl, expectedAl);
    });
}

std::string FormatControlsSnapshotJson(const CompanionSlotControls& owner) {
    const CompanionSlotStatus s0 = owner.Status(0u);
    const CompanionSlotStatus s1 = owner.Status(1u);
    std::ostringstream oss;
    oss << "{"
        << "\"built\":" << (owner.Built() ? "true" : "false") << ","
        << "\"slot_0\":{\"form\":" << s0.populatedForm << ",\"al\":" << s0.populateAl << "},"
        << "\"slot_1\":{\"form\":" << s1.populatedForm << ",\"al\":" << s1.populateAl << "}"
        << "}";
    return oss.str();
}

struct SlotControlsFixture {
    CompanionSlotControls& owner;
    bool populateReady = true;
    bool selectReady = true;
    bool retired = false;
    unsigned char populateAl = 1u;
    unsigned char selectAl = 1u;
    unsigned storeItem = 1u;
    unsigned retiredCalls = 0u;
    unsigned form = 0u;
    unsigned slot = 0u;
    unsigned item = 0u;
    const VecIn* vectors[2] = {};
    std::vector<std::string> trace;
    std::vector<CompanionSlotStatus> states;

    explicit SlotControlsFixture(CompanionSlotControls& value) : owner(value) {}

    static SlotControlsFixture& Call(void* context, const char* name, unsigned slot) {
        SlotControlsFixture& f = *static_cast<SlotControlsFixture*>(context);
        if (f.retired) {
            ++f.retiredCalls;
        }
        f.trace.emplace_back(name);
        f.states.push_back(f.owner.Status(slot));
        return f;
    }

    static bool PreparePopulate(void* context) {
        SlotControlsFixture& f = *static_cast<SlotControlsFixture*>(context);
        return Call(context, "populate.prepare", f.slot).populateReady;
    }

    static void Localize(void* context, unsigned form) {
        SlotControlsFixture& f = *static_cast<SlotControlsFixture*>(context);
        Call(context, "localize", f.slot).form = form;
    }

    static void BeforePopulate(void* context, unsigned form, unsigned slot, const VecIn* vec) {
        SlotControlsFixture& f = Call(context, "populate.before", slot);
        f.form = form;
        f.slot = slot;
        f.vectors[slot] = vec;
    }

    static unsigned char InvokePopulate(void* context,
                                        unsigned form,
                                        unsigned slot,
                                        const VecIn* vec) {
        SlotControlsFixture& f = Call(context, "populate.invoke", slot);
        f.form = form;
        f.slot = slot;
        f.vectors[slot] = vec;
        return f.populateAl;
    }

    static void AfterPopulate(void* context,
                              unsigned form,
                              unsigned slot,
                              const VecIn* vec,
                              unsigned char al) {
        SlotControlsFixture& f = Call(context, "populate.after", slot);
        f.form = form;
        f.slot = slot;
        f.vectors[slot] = vec;
        f.populateAl = al;
    }

    static bool PrepareSelect(void* context) {
        SlotControlsFixture& f = *static_cast<SlotControlsFixture*>(context);
        return Call(context, "select.prepare", f.slot).selectReady;
    }

    static void BeforeSelect(void* context, unsigned form, unsigned slot, const VecIn* vec) {
        SlotControlsFixture& f = Call(context, "select.before", slot);
        f.form = form;
        f.slot = slot;
        f.vectors[slot] = vec;
    }

    static unsigned char InvokeSelect(void* context, unsigned form, unsigned slot, unsigned item) {
        SlotControlsFixture& f = Call(context, "select.invoke", slot);
        f.form = form;
        f.slot = slot;
        f.item = item;
        return f.selectAl;
    }

    static void AfterSelect(void* context,
                            unsigned form,
                            unsigned slot,
                            unsigned item,
                            const VecIn* vec,
                            unsigned char al) {
        SlotControlsFixture& f = Call(context, "select.after", slot);
        f.form = form;
        f.slot = slot;
        f.item = item;
        f.vectors[slot] = vec;
        f.selectAl = al;
    }

    static unsigned ItemFromStore(void* context, unsigned slot) {
        return Call(context, "store.item", slot).storeItem;
    }

    static void Reused(void* context, unsigned form, unsigned slot) {
        SlotControlsFixture& f = Call(context, "reused", slot);
        f.form = form;
        f.slot = slot;
    }

    CompanionPopulatePorts PopulatePorts() {
        return {this, PreparePopulate, Localize, BeforePopulate, InvokePopulate, AfterPopulate};
    }

    CompanionSelectPorts SelectPorts() {
        return {this, PrepareSelect, BeforeSelect, InvokeSelect, AfterSelect};
    }

    CompanionVisiblePorts VisiblePorts() {
        return {PopulatePorts(), SelectPorts(), this, ItemFromStore, Reused};
    }

    void Clear(unsigned forSlot) {
        slot = forSlot;
        trace.clear();
        states.clear();
    }
};

struct CompanionSlotParam {
    const char* caseId;
    unsigned slot;
};

inline void PrintTo(const CompanionSlotParam& p, std::ostream* os) {
    *os << p.caseId;
}

struct CompanionSlotParamName {
    std::string operator()(const ::testing::TestParamInfo<CompanionSlotParam>& info) const {
        return info.param.caseId;
    }
};

TEST(CompanionSlotControlsTest, InitialStateAndBoundaryGuards) {
    allure::test()
        .name("Uninitialized companion slot controls reject invalid slots and out-of-range items")
        .description(
            "In AI lobby mode, two companion dropdown controls (`AI Companion 1` and `AI Companion 2`) expose items `1..4` (`RANDOM`, `CUSTOM`, `EMPTY`, `OPEN`) below a non-selectable caption at index `0`.\n\n"
            "This test verifies that:\n\n"
            "1. a freshly constructed owner has `!Built()` and reports `{form = 0, al = -1}` for both valid slots and out-of-range slot `2`;\n"
            "2. `Populate`, `Select`, and `PopulateOrReuse` reject out-of-range slot `2` without invoking ports or building native vectors;\n"
            "3. `Select` rejects caption index `0` and out-of-range index `5` before calling `prepare`.\n\n"
            "**Technical terms:**\n\n"
            "1. `CompanionSlotControls` — owner of the two native dropdown string vectors and per-slot readiness witnesses.\n"
            "2. `kSlotItemMaxIndex` — maximum selectable companion dropdown index (`4`).\n"
            "3. `VecIn` / `VecElem` — x86 native vector header and 12-byte string record structs.")
        .epic("Lobby & Session Rules")
        .feature("AI Companion Slot Dropdown Controls")
        .story("Initialization and boundary argument guards")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("normal")
        .tag("cpp");

    CompanionSlotControls owner;
    SlotControlsFixture f(owner);

    allure::step("Verify zero-initialized unbuilt status across slots 0, 1, and 2", [&]() {
        AttachJson("Initial controls snapshot", FormatControlsSnapshotJson(owner));
        CheckFalse("Owner starts unbuilt", owner.Built());
        VerifySlotStatus("Slot 0 initial status", owner.Status(0u), 0u, -1);
        VerifySlotStatus("Slot 1 initial status", owner.Status(1u), 0u, -1);
        VerifySlotStatus("Out-of-range slot 2 status", owner.Status(2u), 0u, -1);
    });

    allure::step("Reject out-of-range slot 2 before invoking ports or building vectors", [&]() {
        const int popRc = owner.Populate(11u, 2u, f.PopulatePorts());
        const int selRc = owner.Select(11u, 2u, 1u, f.SelectPorts());
        owner.PopulateOrReuse(11u, 2u, f.VisiblePorts());

        CheckEq("Populate(slot=2) returns -1", popRc, -1);
        CheckEq("Select(slot=2) returns -1", selRc, -1);
        CheckTrue("No ports were invoked for slot 2", f.trace.empty());
        CheckFalse("Vectors remain unbuilt after slot 2 refusals", owner.Built());
    });

    allure::step("Reject caption item 0 and out-of-range item 5 before prepare", [&]() {
        for (unsigned slot = 0u; slot < 2u; ++slot) {
            f.Clear(slot);
            const int capRc = owner.Select(11u, slot, 0u, f.SelectPorts());
            const int highRc = owner.Select(11u, slot, 5u, f.SelectPorts());
            allure::step("Verify slot " + std::to_string(slot) + " item bounds", [&]() {
                CheckEq("Select(item=0) returns -1", capRc, -1);
                CheckEq("Select(item=5) returns -1", highRc, -1);
                CheckTrue("No select ports invoked", f.trace.empty());
                CheckFalse("Vectors remain unbuilt", owner.Built());
            });
        }
    });
}

class CompanionSlotLifecycleSuite : public ::testing::TestWithParam<CompanionSlotParam> {};

TEST_P(CompanionSlotLifecycleSuite, PopulateAndSelectWitnessTransitions) {
    const CompanionSlotParam& p = GetParam();
    const unsigned slot = p.slot;
    const unsigned other = 1u - slot;

    allure::test()
        .name(std::string("Companion slot ") + std::to_string(slot) + " populate, select, and witness isolation transitions")
        .description(
            "Each companion dropdown tracks its own form handle and native `AL` return byte independently so populating one slot never corrupts its sibling.\n\n"
            "This test verifies that:\n\n"
            "1. prepare refusals on `Populate` and `Select` leave the owner unbuilt and preserve prior status;\n"
            "2. direct `Select` on an unbuilt owner runs its four ports in order without implicitly building native vectors;\n"
            "3. `Populate` with `AL = 1` grants `PopulatedFor`, updates witness after `invoke` and before `after`, and isolates the sibling slot;\n"
            "4. `AL = 0` retains the prior form while revoking readiness, `AL = 2` updates form without readiness, and `form == 0` remains a valid identity when `AL = 1`.\n\n"
            "**Technical terms:**\n\n"
            "1. `PopulatedFor(form, slot)` — witness predicate true only when `populatedForm[slot] == form` and `populateAl[slot] == 1`.\n"
            "2. `populateAl` — native return byte recorded from `populate.invoke`.\n"
            "3. `CompanionPopulatePorts` — borrowed synchronous callback table for dropdown population.")
        .epic("Lobby & Session Rules")
        .feature("AI Companion Slot Dropdown Controls")
        .story("Per-slot populate and select witness transitions")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp")
        .parameter("slot", std::to_string(slot))
        .hiddenParameter("value", p.caseId);

    CompanionSlotControls owner;
    SlotControlsFixture f(owner);

    allure::step("Verify prepare refusals on unbuilt slot", [&]() {
        f.Clear(slot);
        f.populateReady = false;
        const int popRc = owner.Populate(11u, slot, f.PopulatePorts());
        CheckEq("Populate returns -1 on prepare refusal", popRc, -1);
        CheckFalse("Owner remains unbuilt", owner.Built());
        VerifySlotStatus("Slot status stays {0, -1}", owner.Status(slot), 0u, -1);
        CheckTrace("Populate refusal trace", f.trace, {"populate.prepare"});

        f.Clear(slot);
        f.selectReady = false;
        const int selRc = owner.Select(11u, slot, 1u, f.SelectPorts());
        CheckEq("Select returns -1 on prepare refusal", selRc, -1);
        CheckFalse("Owner remains unbuilt", owner.Built());
        VerifySlotStatus("Slot status stays {0, -1}", owner.Status(slot), 0u, -1);
        CheckTrace("Select refusal trace", f.trace, {"select.prepare"});
    });

    allure::step("Verify direct Select succeeds without building native vectors", [&]() {
        f.Clear(slot);
        f.selectReady = true;
        f.selectAl = 1u;
        const int selRc = owner.Select(11u, slot, 1u, f.SelectPorts());
        CheckEq("Direct Select returns 1", selRc, 1);
        CheckFalse("Direct Select does not initialize vectors", owner.Built());
        CheckTrace("Direct Select callback order",
                   f.trace,
                   {"select.prepare", "select.before", "select.invoke", "select.after"});
    });

    allure::step("Populate with AL = 1 and verify witness timing and sibling isolation", [&]() {
        f.populateReady = true;
        const CompanionSlotStatus siblingBefore = owner.Status(other);
        f.Clear(slot);
        f.populateAl = 1u;
        const int rc = owner.Populate(11u + slot, slot, f.PopulatePorts());
        AttachJson("Controls snapshot after AL=1 populate", FormatControlsSnapshotJson(owner));

        CheckEq("Populate returns 1", rc, 1);
        VerifySlotStatus("Slot records populated form and AL = 1", owner.Status(slot), 11u + slot, 1);
        CheckTrue("PopulatedFor matches populated form", owner.PopulatedFor(11u + slot, slot));
        CheckFalse("PopulatedFor rejects foreign form 99", owner.PopulatedFor(99u, slot));
        CheckEq("Callback form matches", f.form, 11u + slot);
        CheckEq("Callback slot matches", f.slot, slot);
        CheckTrue("Native vector pointer passed to callbacks", f.vectors[slot] != nullptr);
        CheckTrace("Populate callback order",
                   f.trace,
                   {"populate.prepare", "localize", "populate.before", "populate.invoke", "populate.after"});

        CheckEq("Captured 5 states during populate", f.states.size(), size_t(5));
        if (f.states.size() == 5u) {
            VerifySlotStatus("Witness before invoke is {0, -1}", f.states[2], 0u, -1);
            VerifySlotStatus("Witness at invoke is still {0, -1}", f.states[3], 0u, -1);
            VerifySlotStatus("Witness at after is updated to {form, 1}", f.states[4], 11u + slot, 1);
        }
        VerifySlotStatus("Sibling slot status remains untouched",
                         owner.Status(other),
                         siblingBefore.populatedForm,
                         siblingBefore.populateAl);
    });

    allure::step("Verify AL = 0, AL = 2, and form 0 witness transitions", [&]() {
        f.Clear(slot);
        f.populateAl = 0u;
        CheckEq("Populate with AL = 0 returns 0", owner.Populate(99u, slot, f.PopulatePorts()), 0);
        VerifySlotStatus("AL = 0 preserves previous form while setting AL = 0",
                         owner.Status(slot), 11u + slot, 0);
        CheckFalse("PopulatedFor(prior form) is false when AL = 0", owner.PopulatedFor(11u + slot, slot));
        CheckFalse("PopulatedFor(99) is false when AL = 0", owner.PopulatedFor(99u, slot));
        if (f.states.size() == 5u) {
            VerifySlotStatus("At invoke, state is still {priorForm, 1}", f.states[3], 11u + slot, 1);
            VerifySlotStatus("At after, state reflects {priorForm, 0}", f.states[4], 11u + slot, 0);
        }

        f.Clear(slot);
        f.populateAl = 2u;
        CheckEq("Populate with AL = 2 returns 2", owner.Populate(99u, slot, f.PopulatePorts()), 2);
        VerifySlotStatus("AL = 2 updates form to 99 with AL = 2", owner.Status(slot), 99u, 2);
        CheckFalse("AL = 2 does not grant PopulatedFor readiness", owner.PopulatedFor(99u, slot));

        f.Clear(slot);
        f.populateAl = 1u;
        CheckEq("Populate with form 0 and AL = 1 returns 1",
                owner.Populate(0u, slot, f.PopulatePorts()), 1);
        CheckTrue("Form 0 grants PopulatedFor when AL = 1", owner.PopulatedFor(0u, slot));
    });
}

INSTANTIATE_TEST_SUITE_P(
    BothCompanionSlots,
    CompanionSlotLifecycleSuite,
    ::testing::Values(
        CompanionSlotParam{"Slot0", 0u},
        CompanionSlotParam{"Slot1", 1u}),
    CompanionSlotParamName());

class CompanionSlotReuseSuite : public ::testing::TestWithParam<CompanionSlotParam> {};

TEST_P(CompanionSlotReuseSuite, SelectAndPopulateOrReuseFlows) {
    const CompanionSlotParam& p = GetParam();
    const unsigned slot = p.slot;
    const unsigned form = 31u + slot;

    allure::test()
        .name(std::string("Companion slot ") + std::to_string(slot) + " selection and PopulateOrReuse gating")
        .description(
            "On repeated lobby UI refreshes, `PopulateOrReuse` avoids re-populating a dropdown that is already ready on the active form, and mirrors the stored slot kind only after a fresh `AL = 1` or nonzero populate.\n\n"
            "This test verifies that:\n\n"
            "1. valid selections across items `1..4` preserve the `AL = 1` populate witness across every callback;\n"
            "2. failed select preparation or failed mirror (`AL = 0`) retains the populate witness so the next `PopulateOrReuse` reuses without retrying select;\n"
            "3. `AL = 2` repopulates and mirrors valid stored items (`1..4`) without granting reuse, whereas `AL = 0`, prepare refusal, or invalid stored items (`0`, `5`) skip `Select`.\n\n"
            "**Technical terms:**\n\n"
            "1. `PopulateOrReuse` — visible-sync helper that either emits `reused` or performs `Populate` + `itemFromStore` + `Select`.\n"
            "2. `store.item` — port callback reading the desired item index (`1..4`) from the lobby store.")
        .epic("Lobby & Session Rules")
        .feature("AI Companion Slot Dropdown Controls")
        .story("Dropdown selection and PopulateOrReuse gating")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp")
        .parameter("slot", std::to_string(slot))
        .hiddenParameter("value", p.caseId);

    CompanionSlotControls owner;
    SlotControlsFixture f(owner);

    allure::step("Seed exact-one witness and verify selections 1..4", [&]() {
        f.Clear(slot);
        f.populateAl = 1u;
        CheckEq("Seed Populate returns 1", owner.Populate(form, slot, f.PopulatePorts()), 1);

        for (unsigned item = 1u; item <= 4u; ++item) {
            f.Clear(slot);
            f.selectAl = static_cast<unsigned char>(item == 4u ? 2u : 1u);
            const int rc = owner.Select(form, slot, item, f.SelectPorts());
            allure::step("Verify Select for item " + std::to_string(item), [&]() {
                CheckEq("Select return matches selectAl", rc, static_cast<int>(f.selectAl));
                CheckEq("Callback form equals seeded form", f.form, form);
                CheckEq("Callback slot equals target slot", f.slot, slot);
                CheckEq("Callback item equals requested item", f.item, item);
                VerifySlotStatus("Owner witness remains {form, 1}", owner.Status(slot), form, 1);
                CheckTrace("Select callback order",
                           f.trace,
                           {"select.prepare", "select.before", "select.invoke", "select.after"});
                for (size_t i = 0u; i < f.states.size(); ++i) {
                    VerifySlotStatus("Callback sees original witness", f.states[i], form, 1);
                }
            });
        }
    });

    allure::step("Failed select prepare or mirror retains witness for reuse", [&]() {
        f.Clear(slot);
        f.selectReady = false;
        CheckEq("Select prepare refusal returns -1",
                owner.Select(form, slot, 1u, f.SelectPorts()), -1);
        CheckTrue("Witness retained after prepare refusal", owner.PopulatedFor(form, slot));

        f.selectReady = true;
        f.Clear(slot);
        f.selectAl = 0u;
        CheckEq("Select mirror AL = 0 returns 0",
                owner.Select(form, slot, 2u, f.SelectPorts()), 0);
        CheckTrue("Witness retained after zero-AL mirror", owner.PopulatedFor(form, slot));

        f.Clear(slot);
        owner.PopulateOrReuse(form, slot, f.VisiblePorts());
        CheckTrace("PopulateOrReuse emits reused without retrying select", f.trace, {"reused"});
    });

    allure::step("AL = 2 repopulates and mirrors stored item 4 without authorizing reuse", [&]() {
        f.Clear(slot);
        f.populateAl = 2u;
        f.selectAl = 1u;
        f.storeItem = 4u;
        owner.PopulateOrReuse(form + 100u, slot, f.VisiblePorts());
        CheckTrace("AL=2 PopulateOrReuse runs populate + store + select",
                   f.trace,
                   {"populate.prepare", "localize", "populate.before", "populate.invoke",
                    "populate.after", "store.item", "select.prepare", "select.before",
                    "select.invoke", "select.after"});
        CheckEq("Select received stored item 4", f.item, 4u);
        VerifySlotStatus("Status records new form and AL = 2", owner.Status(slot), form + 100u, 2);
        CheckFalse("AL = 2 does not authorize reuse", owner.PopulatedFor(form + 100u, slot));
    });

    allure::step("AL = 0, prepare refusal, and invalid stored items skip select", [&]() {
        f.Clear(slot);
        f.populateAl = 0u;
        owner.PopulateOrReuse(form + 100u, slot, f.VisiblePorts());
        CheckTrace("AL = 0 skips store.item and select",
                   f.trace,
                   {"populate.prepare", "localize", "populate.before", "populate.invoke", "populate.after"});
        VerifySlotStatus("AL = 0 retains prior nonzero form", owner.Status(slot), form + 100u, 0);

        f.Clear(slot);
        f.populateReady = false;
        owner.PopulateOrReuse(form, slot, f.VisiblePorts());
        CheckTrace("Prepare refusal stops after populate.prepare", f.trace, {"populate.prepare"});

        f.populateReady = true;
        f.Clear(slot);
        f.populateAl = 1u;
        f.storeItem = 0u;
        owner.PopulateOrReuse(form, slot, f.VisiblePorts());
        CheckTrace("Stored item 0 skips select",
                   f.trace,
                   {"populate.prepare", "localize", "populate.before", "populate.invoke",
                    "populate.after", "store.item"});

        f.Clear(slot);
        f.storeItem = 5u;
        owner.PopulateOrReuse(form + 200u, slot, f.VisiblePorts());
        CheckTrace("Stored item 5 skips select",
                   f.trace,
                   {"populate.prepare", "localize", "populate.before", "populate.invoke",
                    "populate.after", "store.item"});
    });
}

INSTANTIATE_TEST_SUITE_P(
    BothCompanionSlots,
    CompanionSlotReuseSuite,
    ::testing::Values(
        CompanionSlotParam{"Slot0", 0u},
        CompanionSlotParam{"Slot1", 1u}),
    CompanionSlotParamName());

TEST(CompanionSlotControlsTest, NativeVectorsLocalizedLabelsAndIndependentResets) {
    allure::test()
        .name("Native string vectors preserve stable addresses across localization and resets")
        .description(
            "Because the game's native dropdown widget caches raw pointers to the `VecIn` headers and `VecElem` records, `CompanionSlotControls` must keep those addresses stable while updating localized strings in place.\n\n"
            "This test verifies that:\n\n"
            "1. `ApplyLocalizedLabel` is a safe no-op before `EnsureBuilt` and for out-of-range indices or null pointers;\n"
            "2. `EnsureBuilt` populates 5 native records per slot with slot-specific captions, zero padding, and distinct per-slot storage;\n"
            "3. progressive `ApplyLocalizedLabel` calls update both slots in place while unapplied entries retain fallback strings;\n"
            "4. `ResetPopulatedForms` and `ResetPopulateAls` act independently while preserving vector addresses, captions, and localized strings, and later calls never invoke a retired context.\n\n"
            "**Technical terms:**\n\n"
            "1. `EnsureBuilt` — idempotently initializes `VecIn` and `VecElem` arrays for both companion slots.\n"
            "2. `ApplyLocalizedLabel` — updates an entry's `start` pointer across both slots once built.\n"
            "3. `ResetPopulatedForms` / `ResetPopulateAls` — independent observation reset methods.")
        .epic("Lobby & Session Rules")
        .feature("AI Companion Slot Dropdown Controls")
        .story("Stable native vector storage, localization, and resets")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp");

    static const wchar_t* const localized[] = {
        L"localized random", L"localized custom", L"localized empty", L"localized open"
    };

    CompanionSlotControls owner;
    SlotControlsFixture first(owner);

    allure::step("Verify ApplyLocalizedLabel before EnsureBuilt is ignored and EnsureBuilt initializes vectors", [&]() {
        owner.ApplyLocalizedLabel(1u, localized[1]);
        owner.EnsureBuilt();
        CheckTrue("EnsureBuilt sets Built() == true", owner.Built());

        for (unsigned slot = 0u; slot < 2u; ++slot) {
            first.Clear(slot);
            first.populateAl = 1u;
            owner.Populate(41u + slot, slot, first.PopulatePorts());
            const VecIn* vec = first.vectors[slot];
            allure::step("Verify slot " + std::to_string(slot) + " vector layout", [&]() {
                CheckTrue("Vector header and begin pointer are non-null", vec && vec->begin);
                if (!vec || !vec->begin) {
                    return;
                }
                CheckEq("Vector end equals begin + kSlotItemCount",
                        vec->end, vec->begin + kSlotItemCount);
                CheckEq("Record 0 uses slot-specific caption",
                        vec->begin[0].start, kSlotKindCaptions[slot]);
                for (unsigned item = 0u; item < kSlotItemCount; ++item) {
                    CheckEq("Record pad[0] is 0", vec->begin[item].pad[0], 0u);
                    CheckEq("Record pad[1] is 0", vec->begin[item].pad[1], 0u);
                    if (item > 0u) {
                        CheckEq("Item " + std::to_string(item) + " uses fallback label",
                                vec->begin[item].start, kSlotKindLabels[item - 1u]);
                    }
                }
            });
        }
    });

    const VecIn* vectors[2] = {first.vectors[0], first.vectors[1]};
    ASSERT_TRUE(vectors[0] != nullptr && vectors[1] != nullptr);
    ASSERT_TRUE(vectors[0]->begin != nullptr && vectors[1]->begin != nullptr);
    const VecElem* records[2] = {vectors[0]->begin, vectors[1]->begin};
    const wchar_t* captions[2] = {records[0][0].start, records[1][0].start};

    allure::step("Apply localized labels progressively and verify guard cases", [&]() {
        CheckNe("Slots have distinct VecIn header addresses", vectors[0], vectors[1]);
        CheckNe("Slots have distinct VecElem array addresses", records[0], records[1]);

        owner.ApplyLocalizedLabel(4u, localized[0]);
        owner.ApplyLocalizedLabel(0u, nullptr);
        for (unsigned slot = 0u; slot < 2u; ++slot) {
            for (unsigned item = 0u; item < 4u; ++item) {
                CheckEq("Invalid ApplyLocalizedLabel leaves fallback intact",
                        records[slot][item + 1u].start, kSlotKindLabels[item]);
            }
        }

        for (unsigned selected = 0u; selected < 4u; ++selected) {
            owner.ApplyLocalizedLabel(selected, localized[selected]);
            for (unsigned slot = 0u; slot < 2u; ++slot) {
                for (unsigned item = 0u; item < 4u; ++item) {
                    const wchar_t* expectedPtr =
                        (item <= selected) ? localized[item] : kSlotKindLabels[item];
                    CheckEq("Slot " + std::to_string(slot) + " item " + std::to_string(item + 1u) +
                            " pointer matches expected",
                            records[slot][item + 1u].start, expectedPtr);
                }
            }
        }
    });

    allure::step("Reset forms and ALs independently and verify pointer stability with new context", [&]() {
        first.retired = true;
        SlotControlsFixture second(owner);

        owner.ResetPopulatedForms();
        AttachJson("Snapshot after ResetPopulatedForms", FormatControlsSnapshotJson(owner));
        VerifySlotStatus("Slot 0 form reset preserves AL = 1", owner.Status(0u), 0u, 1);
        VerifySlotStatus("Slot 1 form reset preserves AL = 1", owner.Status(1u), 0u, 1);

        owner.ResetPopulateAls();
        AttachJson("Snapshot after ResetPopulateAls", FormatControlsSnapshotJson(owner));
        VerifySlotStatus("Slot 0 AL reset sets AL = -1", owner.Status(0u), 0u, -1);
        VerifySlotStatus("Slot 1 AL reset sets AL = -1", owner.Status(1u), 0u, -1);

        for (unsigned slot = 0u; slot < 2u; ++slot) {
            owner.EnsureBuilt();
            second.Clear(slot);
            owner.Populate(71u + slot, slot, second.PopulatePorts());
            second.Clear(slot);
            owner.PopulateOrReuse(71u + slot, slot, second.VisiblePorts());

            allure::step("Verify slot " + std::to_string(slot) + " reuse and stable pointers", [&]() {
                CheckTrace("Built vector is reused after observation reset", second.trace, {"reused"});
                CheckEq("VecIn header address unchanged", second.vectors[slot], vectors[slot]);
                CheckEq("VecElem begin address unchanged", vectors[slot]->begin, records[slot]);
                CheckEq("VecElem end address unchanged",
                        vectors[slot]->end, records[slot] + kSlotItemCount);
                CheckEq("Caption pointer unchanged", records[slot][0].start, captions[slot]);
                for (unsigned item = 0u; item < 4u; ++item) {
                    CheckEq("Localized pointer " + std::to_string(item) + " survives reset",
                            records[slot][item + 1u].start, localized[item]);
                }
            });
        }
        CheckEq("Retired first context received zero calls", first.retiredCalls, 0u);
    });
}

} // namespace
