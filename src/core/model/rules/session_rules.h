#ifndef LSS_SESSION_RULES_H
#define LSS_SESSION_RULES_H

#include "../../session/session_state.h"

namespace lss {

// Values borrowed from the draft supplied by the caller; this view owns no state.
struct DraftGuardView {
    bool active;
    unsigned slot, stage, generation, heroIndex, sourceHeroIndex;
    unsigned sourceLevel, level, gearCount;
};

constexpr bool IsAiCompanionKind(unsigned kind) {
    return kind == LSS_SLOT_AI_RANDOM || kind == LSS_SLOT_AI_CUSTOM;
}

constexpr bool IsVacantCompanionKind(unsigned kind) {
    return kind == LSS_SLOT_EMPTY || kind == LSS_SLOT_OPEN;
}

constexpr bool IsAiLobbySlotKind(unsigned kind) {
    return IsAiCompanionKind(kind) || IsVacantCompanionKind(kind);
}

constexpr bool AiLobbyCompositionValid(unsigned firstKind, unsigned secondKind) {
    return IsAiLobbySlotKind(firstKind) && IsAiLobbySlotKind(secondKind) &&
           !(firstKind == LSS_SLOT_EMPTY && secondKind == LSS_SLOT_EMPTY);
}

constexpr bool HasOfflineLastStandParty(const LssSessionStateV1& session) {
    if (session.start_kind != LSS_START_LOCAL ||
        (session.global_mode != LSS_MODE_SOLO && session.global_mode != LSS_MODE_AI)) return false;
    if (session.global_mode == LSS_MODE_SOLO) {
        for (const auto& slot : session.slots)
            if (slot.kind != LSS_SLOT_EMPTY) return false;
        return true;
    }
    unsigned aiCount = 0u, humanCount = 0u, openCount = 0u;
    for (const auto& slot : session.slots) {
        if (slot.kind == LSS_SLOT_HUMAN) {
            ++humanCount;
        } else if (IsAiCompanionKind(slot.kind)) {
            ++aiCount;
        } else if (slot.kind == LSS_SLOT_OPEN) {
            ++openCount;
        } else if (slot.kind != LSS_SLOT_EMPTY) {
            return false;
        }
    }
    return (humanCount == 0u && aiCount != 0u && openCount == 0u) ||
           (humanCount == 1u && openCount == 0u) ||
           (humanCount == 2u && aiCount == 0u && openCount == 0u);
}

bool AiCompositionValid(unsigned firstKind, unsigned secondKind, const char** reason);
enum class GuestModCompatStatus : unsigned {
    None = 0u,
    Checking = 1u,
    MissingMod = 2u,
    VersionOlder = 3u,
    VersionNewer = 4u,
    DifferentMod = 5u,
    Compatible = 6u,
};
enum class AiStartBlockReason : unsigned {
    None = 0u,
    OpenUnjoined = 1u,
    DualEmpty = 2u,
    NeedOpenSlotForTwoHumans = 3u,
    DualOpen = 4u,
    GuestModChecking = 5u,
    GuestMissingMod = 6u,
    GuestVersionOlder = 7u,
    GuestVersionNewer = 8u,
    GuestDifferentMod = 9u,
    GuestEditing = 10u,
    TooManyHumans = 11u,
    InvalidComposition = 12u,
};
AiStartBlockReason ClassifyAiStartBlock(unsigned firstKind, unsigned secondKind,
                                        unsigned joinedHumans,
                                        const GuestModCompatStatus* guestCompats,
                                        const bool* guestEditing,
                                        unsigned guestCount,
                                        const char** reason);
AiStartBlockReason ClassifyAiStartBlock(unsigned firstKind, unsigned secondKind,
                                        unsigned joinedHumans, GuestModCompatStatus compat,
                                        bool guestEditing, const char** reason);
bool AiStartCompositionValid(unsigned firstKind, unsigned secondKind, unsigned joinedHumans,
                             const char** reason);
bool DraftStateValid(const LssSessionStateV1* state, unsigned slot, unsigned generation);
bool DraftMatches(const DraftGuardView* draft, const LssSessionStateV1* state);

}  // namespace lss

#endif
