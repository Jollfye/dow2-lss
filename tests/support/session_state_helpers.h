#pragma once

#include "../../src/core/model/rules/session_rules.h"

#include <cstring>

namespace lss { namespace test {

inline LssSessionStateV1 MakeEditableSession(
    unsigned globalMode = LSS_MODE_AI,
    unsigned generation = 1u) {
    LssSessionStateV1 state = {};
    state.abi_version = LSS_SESSION_STATE_ABI_V1;
    state.struct_size = sizeof(state);
    state.phase = LSS_SESSION_EDITABLE;
    state.start_kind = LSS_START_NONE;
    state.global_mode = globalMode;
    state.legacy_mode = 1u;
    state.generation = generation;
    state.validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID |
                     LSS_SNAPSHOT_CUSTOM_COMPLETE;
    state.slots[0].kind = LSS_SLOT_AI_CUSTOM;
    state.slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR;
    state.slots[0].level = 17u;
    state.slots[0].gear_count = 2u;
    std::memcpy(state.slots[0].hero, "farseer", sizeof("farseer"));
    state.slots[0].gear[0] = 123u;
    state.slots[0].gear[1] = 456u;
    state.slots[1].kind = LSS_SLOT_AI_RANDOM;
    state.slots[1].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
    state.slots[1].level = 9u;
    return state;
}

inline LssSessionStateV1 MakeFrozenSession(
    unsigned generation,
    unsigned globalMode = LSS_MODE_AI,
    unsigned startKind = LSS_START_LOCAL) {
    LssSessionStateV1 state = MakeEditableSession(globalMode, generation);
    state.phase = LSS_SESSION_FROZEN;
    state.start_kind = startKind;
    state.freeze_generation = generation;
    return state;
}

inline LssSessionStateV1 ExpectedEditableFromFrozen(const LssSessionStateV1& current) {
    LssSessionStateV1 expected = current;
    expected.phase = LSS_SESSION_EDITABLE;
    expected.start_kind = LSS_START_NONE;
    expected.generation++;
    expected.freeze_generation = 0u;
    return expected;
}

inline bool SameSessionState(const LssSessionStateV1& a, const LssSessionStateV1& b) {
    return std::memcmp(&a, &b, sizeof(a)) == 0;
}

} } // namespace lss::test
