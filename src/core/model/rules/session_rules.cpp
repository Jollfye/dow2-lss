#include "session_rules.h"
#include "../heroes/hero_identity.h"

namespace lss {

bool AiCompositionValid(unsigned firstKind, unsigned secondKind, const char** reason) {
    if (reason) *reason = "slot_kind_invalid";
    if (!IsAiLobbySlotKind(firstKind) || !IsAiLobbySlotKind(secondKind)) return false;
    if (firstKind == LSS_SLOT_EMPTY && secondKind == LSS_SLOT_EMPTY) {
        if (reason) *reason = "at_least_one_ai_required";
        return false;
    }
    if (reason) *reason = "valid";
    return true;
}

namespace {

unsigned CompatSeverityRank(GuestModCompatStatus compat) {
    switch (compat) {
    case GuestModCompatStatus::MissingMod: return 5u;
    case GuestModCompatStatus::DifferentMod: return 4u;
    case GuestModCompatStatus::VersionOlder: return 3u;
    case GuestModCompatStatus::VersionNewer: return 2u;
    case GuestModCompatStatus::None:
    case GuestModCompatStatus::Checking: return 1u;
    case GuestModCompatStatus::Compatible:
    default: return 0u;
    }
}

AiStartBlockReason BlockReasonForCompat(GuestModCompatStatus compat, const char** reason) {
    switch (compat) {
    case GuestModCompatStatus::Compatible:
        if (reason) *reason = "valid";
        return AiStartBlockReason::None;
    case GuestModCompatStatus::MissingMod:
        if (reason) *reason = "guest_missing_mod";
        return AiStartBlockReason::GuestMissingMod;
    case GuestModCompatStatus::VersionOlder:
        if (reason) *reason = "guest_version_older";
        return AiStartBlockReason::GuestVersionOlder;
    case GuestModCompatStatus::VersionNewer:
        if (reason) *reason = "guest_version_newer";
        return AiStartBlockReason::GuestVersionNewer;
    case GuestModCompatStatus::DifferentMod:
        if (reason) *reason = "guest_different_mod";
        return AiStartBlockReason::GuestDifferentMod;
    case GuestModCompatStatus::None:
    case GuestModCompatStatus::Checking:
    default:
        if (reason) *reason = "guest_mod_checking";
        return AiStartBlockReason::GuestModChecking;
    }
}

}  // namespace

AiStartBlockReason ClassifyAiStartBlock(unsigned firstKind, unsigned secondKind,
                                        unsigned joinedHumans,
                                        const GuestModCompatStatus* guestCompats,
                                        const bool* guestEditing,
                                        unsigned guestCount,
                                        const char** reason) {
    if (joinedHumans == 0u || joinedHumans > 3u) {
        if (reason) *reason = "party_human_count_invalid";
        return joinedHumans > 3u ? AiStartBlockReason::TooManyHumans : AiStartBlockReason::InvalidComposition;
    }
    if (!IsAiLobbySlotKind(firstKind) || !IsAiLobbySlotKind(secondKind)) {
        if (reason) *reason = "slot_kind_invalid";
        return AiStartBlockReason::InvalidComposition;
    }
    if (firstKind == LSS_SLOT_EMPTY && secondKind == LSS_SLOT_EMPTY) {
        if (reason) *reason = "at_least_one_ai_required";
        return AiStartBlockReason::DualEmpty;
    }
    const unsigned openCount = (firstKind == LSS_SLOT_OPEN ? 1u : 0u) +
                               (secondKind == LSS_SLOT_OPEN ? 1u : 0u);
    const unsigned neededOpen = joinedHumans - 1u;
    if (openCount < neededOpen) {
        if (reason) *reason = "open_slot_required";
        return AiStartBlockReason::NeedOpenSlotForTwoHumans;
    }
    if (openCount > neededOpen) {
        if (reason) *reason = "open_slot_unjoined";
        return AiStartBlockReason::OpenUnjoined;
    }
    if (neededOpen == 0u) {
        if (reason) *reason = "valid";
        return AiStartBlockReason::None;
    }
    GuestModCompatStatus worstCompat = GuestModCompatStatus::Compatible;
    unsigned worstRank = 0u;
    bool anyEditing = false;
    for (unsigned i = 0u; i < neededOpen; ++i) {
        const GuestModCompatStatus compat = (i < guestCount && guestCompats)
            ? guestCompats[i]
            : GuestModCompatStatus::Checking;
        const unsigned rank = CompatSeverityRank(compat);
        if (rank > worstRank) {
            worstRank = rank;
            worstCompat = compat;
        }
        if (i < guestCount && guestEditing && guestEditing[i]) {
            anyEditing = true;
        }
    }
    if (worstRank != 0u) {
        return BlockReasonForCompat(worstCompat, reason);
    }
    if (anyEditing) {
        if (reason) *reason = "guest_editing";
        return AiStartBlockReason::GuestEditing;
    }
    if (reason) *reason = "valid";
    return AiStartBlockReason::None;
}

AiStartBlockReason ClassifyAiStartBlock(unsigned firstKind, unsigned secondKind,
                                        unsigned joinedHumans, GuestModCompatStatus compat,
                                        bool guestEditing, const char** reason) {
    const unsigned count = joinedHumans >= 2u ? 1u : 0u;
    return ClassifyAiStartBlock(firstKind, secondKind, joinedHumans, &compat, &guestEditing,
                                count, reason);
}

bool AiStartCompositionValid(unsigned firstKind, unsigned secondKind, unsigned joinedHumans,
                             const char** reason) {
    const GuestModCompatStatus compats[2] = {
        GuestModCompatStatus::Compatible, GuestModCompatStatus::Compatible
    };
    const bool editing[2] = { false, false };
    const unsigned count = joinedHumans > 1u ? (joinedHumans - 1u) : 0u;
    return ClassifyAiStartBlock(firstKind, secondKind, joinedHumans, compats, editing,
                                count <= 2u ? count : 2u, reason) ==
           AiStartBlockReason::None;
}

bool DraftStateValid(const LssSessionStateV1* state, unsigned slot, unsigned generation) {
    if (!state || slot >= 2u || state->abi_version != LSS_SESSION_STATE_ABI_V1 ||
        state->struct_size < sizeof(*state) || state->phase != LSS_SESSION_EDITABLE ||
        state->start_kind != LSS_START_NONE || state->global_mode != LSS_MODE_AI ||
        (state->validity & LSS_SNAPSHOT_SELECTION_VALID) == 0u ||
        state->generation != generation) return false;
    const LssSessionSlotV1* configured = &state->slots[slot];
    return configured->kind == LSS_SLOT_AI_CUSTOM &&
           (configured->fields & (LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL)) ==
               (LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL) &&
           configured->level >= 1u && configured->level <= 20u;
}

bool DraftMatches(const DraftGuardView* draft, const LssSessionStateV1* state) {
    if (!draft || !draft->active || !state || draft->slot >= 2u ||
        draft->stage < 1u || draft->stage > 2u || draft->generation != state->generation ||
        (draft->heroIndex >= kHeroCount && draft->heroIndex != 9u) ||
        (draft->sourceHeroIndex >= kHeroCount && draft->sourceHeroIndex != 9u) ||
        draft->sourceLevel < 1u || draft->sourceLevel > 20u || draft->level < 1u ||
        draft->level > 20u || draft->gearCount > 7u ||
        state->phase != LSS_SESSION_EDITABLE || state->start_kind != LSS_START_NONE ||
        state->global_mode != LSS_MODE_AI ||
        (state->validity & LSS_SNAPSHOT_SELECTION_VALID) == 0u) return false;
    const LssSessionSlotV1* slot = &state->slots[draft->slot];
    return slot->kind == LSS_SLOT_AI_CUSTOM &&
           (slot->fields & (LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL)) ==
               (LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL) &&
           slot->level == draft->sourceLevel;
}

}  // namespace lss
