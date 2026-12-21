#include "session_coordinator.h"
#include "../model/heroes/hero_identity.h"
#include "../model/rules/session_rules.h"
#include <string.h>

namespace lss::ui {

SessionCoordinator::SessionCoordinator(EditorDraftPorts draftPorts, SessionStartPorts startPorts,
                                       SessionEditorPorts editorPorts, SessionPublicationPorts publicationPorts)
    : startPorts_(startPorts), editorPorts_(editorPorts), publisher_(publicationPorts), editorDraft_(draftPorts) {}

bool SessionCoordinator::Snapshot(LssSessionStateV1* out) {
    return publisher_.Snapshot(out);
}

int SessionCoordinator::ReadCustomPaint(unsigned worldSlot, LssFrozenAiPaintV1* out,
                                        unsigned outSize) {
    return publisher_.ReadCustomPaint(worldSlot, out, outSize);
}

int SessionCoordinator::ReadRandomPaint(unsigned worldSlot, unsigned hero,
                                        LssFrozenRandomPaintV1* out, unsigned size) {
    return publisher_.ReadRandomPaint(worldSlot, hero, out, size);
}

int SessionCoordinator::ReadHostProfileBank(LssFrozenHostProfileBankV1* out, unsigned size) {
    return publisher_.ReadHostProfileBank(out, size);
}

bool SessionCoordinator::ReadHostPaint(const LssSessionStateV1& session, lss::LocalHostPaint* out) {
    return publisher_.ReadHostPaint(session, out);
}

bool SessionCoordinator::BeginHostEditor(const HostEditorContext& context,
                                         const HostEditorPorts& ports, const char** whyOut) {
    if (editorDraft_.Current().active) {
        if (whyOut) *whyOut = "companion_editor_active";
        return false;
    }
    return hostEditorDraft_.Begin(context, ports, whyOut);
}

void SessionCoordinator::PublishReady(const LssSessionStateV1& next) {
    publisher_.PublishReady(next);
}

bool SessionCoordinator::PublishPreview(LssSessionStateV1& preview) {
    return publisher_.PublishPreview(preview);
}

bool SessionCoordinator::PrepareStartCandidate(unsigned mode, LssGlobalModeV1 globalMode,
                                               LssStartKindV1 startKind, LssSessionStateV1* next) const {
    if (!next || startKind == LSS_START_NONE || Current().phase != LSS_SESSION_EDITABLE) return false;
    memset(next, 0, sizeof(*next));
    next->abi_version = LSS_SESSION_STATE_ABI_V1;
    next->struct_size = sizeof(*next);
    next->phase = LSS_SESSION_EDITABLE;
    next->start_kind = startKind;
    next->global_mode = static_cast<unsigned>(globalMode);
    next->legacy_mode = mode;
    next->generation = Current().generation + 1u;
    next->validity = LSS_SNAPSHOT_SELECTION_VALID;
    return true;
}

bool SessionCoordinator::CommitStart(LssSessionStateV1* next) {
    return CommitStartInternal(next, 0, 0, 0);
}

bool SessionCoordinator::CommitStart(LssSessionStateV1* next,
                                     const HostProfileFreezeInput& host,
                                     const StartSettingsValidation& validation,
                                     const char** whyOut) {
    return CommitStartInternal(next, &host, &validation, whyOut);
}

bool SessionCoordinator::CommitStartInternal(LssSessionStateV1* next,
                                             const HostProfileFreezeInput* host,
                                             const StartSettingsValidation* validation,
                                             const char** whyOut) {
    if (whyOut) *whyOut = "invalid_session";
    LssSessionStateV1 editable = {};
    if (!next || !publisher_.Snapshot(&editable) || editable.phase != LSS_SESSION_EDITABLE ||
        next->abi_version != LSS_SESSION_STATE_ABI_V1 || next->struct_size < sizeof(*next) ||
        next->phase != LSS_SESSION_EDITABLE || next->start_kind == LSS_START_NONE ||
        !(next->validity & LSS_SNAPSHOT_SELECTION_VALID)) return false;
    LssFrozenHostProfileBankV1 hostSnapshot = {};
    if (next->start_kind == LSS_START_LOCAL) {
        if (!host || !validation || !validation->validate) {
            if (whyOut) *whyOut = "configuration_owner_unavailable";
            return false;
        }
        if (hostEditorDraft_.active() || editorDraft_.Current().active) {
            if (whyOut) *whyOut = "editor_active";
            return false;
        }
        if (!ProjectFrozenHostBank(editable, *next, *host, &hostSnapshot)) {
            if (whyOut) *whyOut = "host_bank_unavailable";
            return false;
        }
    } else if (host || validation) {
        return false;
    }
    if (next->start_kind == LSS_START_LOCAL) {
        next->phase = LSS_SESSION_FROZEN;
        if (!LssSessionAllowsLocalWritesV1(next)) { next->phase = LSS_SESSION_EDITABLE; return false; }
    } else if (next->start_kind == LSS_START_VANILLA_SEARCH) {
        next->phase = LSS_SESSION_FROZEN;
    } else return false;
    LssFrozenAiPaintV1 paintSnapshot[2] = {};
    if (!startPorts_.freezeCustomPaint || !startPorts_.freezeCustomPaint(next, paintSnapshot)) {
        next->phase = LSS_SESSION_EDITABLE;
        if (startPorts_.reportInvalidPaint) startPorts_.reportInvalidPaint(next->generation);
        return false;
    }
    LssFrozenRandomPaintV1 randomSnapshot[2][LSS_FROZEN_RANDOM_HERO_COUNT] = {};
    if (!startPorts_.freezeRandomPaint || !startPorts_.freezeRandomPaint(next, randomSnapshot)) {
        next->phase = LSS_SESSION_EDITABLE;
        return false;
    }
    lss::LocalHostPaint hostPaint = {};
    if (host && validation->captureHostPaint && lss::HasOfflineLastStandParty(*next) &&
        !validation->captureHostPaint(validation->context, &hostPaint)) hostPaint = {};
    // Paint builders can reenter the engine. Recapture the complete source and
    // recheck the editable session and both drafts before the publication window.
    if (host && !validation->validate(validation->context, *host)) {
        next->phase = LSS_SESSION_EDITABLE;
        if (whyOut) *whyOut = "configuration_changed_during_freeze";
        return false;
    }
    LssSessionStateV1 finalEditable = {};
    if (!publisher_.Snapshot(&finalEditable) || memcmp(&editable, &finalEditable, sizeof(editable)) != 0 ||
        (host && (hostEditorDraft_.active() || editorDraft_.Current().active))) {
        next->phase = LSS_SESSION_EDITABLE;
        if (whyOut) *whyOut = "session_or_editor_changed_during_freeze";
        return false;
    }
    next->freeze_generation = next->generation;
    publisher_.PublishFrozen(next, paintSnapshot, randomSnapshot,
                             hostSnapshot.abi_version ? &hostSnapshot : 0, hostPaint);
    if (startPorts_.reportPublished) startPorts_.reportPublished(publisher_.Current());
    if (whyOut) *whyOut = host ? "host_bank_frozen" : "vanilla_search_frozen";
    return true;
}

bool SessionCoordinator::PublishFreshLobby(const LssSessionStateV1* next) {
    return publisher_.PublishFreshLobby(next);
}

bool SessionCoordinator::EditorCanReady(const LssSessionStateV1* eventState,
                             LssSessionStateV1* currentOut, const char** whyOut) {
    const char* why = "invalid_draft";
    if (!editorDraft_.Current().active || editorDraft_.Current().slot >= 2u || editorDraft_.Current().stage != 2u ||
        editorDraft_.Current().heroIndex >= lss::kHeroCount || !editorDraft_.Current().hasGear || editorDraft_.Current().gearCount > 7u) {
        if (whyOut) *whyOut = why;
        return false;
    }
    LssSessionStateV1 current;
    if (!Snapshot(&current) || !eventState ||
        !lss::DraftStateValid(&current, editorDraft_.Current().slot, editorDraft_.Current().generation) ||
        current.generation != eventState->generation ||
        current.slots[editorDraft_.Current().slot].level != editorDraft_.Current().sourceLevel ||
        !DetachedAiDraftMatches(&editorDraft_.Current(), &current)) {
        why = "stale_generation_slot_or_level";
        if (whyOut) *whyOut = why;
        return false;
    }
    if (!editorPorts_.validateReady || !editorPorts_.validateReady(editorDraft_.Current(), whyOut)) return false;
    if (currentOut) *currentOut = current;
    if (whyOut) *whyOut = "ready";
    return true;
}


bool SessionCoordinator::ApplyEditorGearClick(unsigned heroIndex, unsigned ordinal,
                                               bool nativeStageValid) {
    return editorDraft_.ApplyGearClick(heroIndex, ordinal, nativeStageValid);
}

bool SessionCoordinator::CommitEditorReady(unsigned slot, const LssSessionStateV1* eventState,
                          const char** whyOut) {
    LssSessionStateV1 current;
    if (!editorDraft_.Current().active || editorDraft_.Current().slot != slot ||
        !EditorCanReady(eventState, &current, whyOut)) return false;
    if (!editorPorts_.captureReadyCells || !editorPorts_.persistReady || !editorPorts_.clearDraft) return false;
    const char* hero = lss::HeroToken(editorDraft_.Current().heroIndex);
    // Capture and persist synchronously before publishing the updated session.
    if (!editorPorts_.captureReadyCells(whyOut)) return false;
    if (!editorPorts_.persistReady(current, slot, editorDraft_.Current(), hero, whyOut)) return false;

    // The configuration owner has verified persistence before publication.
    // Publication cannot fail and changes only this companion, preserving its
    // sibling and unrelated session data.
    LssSessionStateV1 next = current;
    LssSessionSlotV1* ready = &next.slots[slot];
    lstrcpynA(ready->hero, hero, sizeof(ready->hero));
    ready->fields |= LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR | LSS_SLOT_HAS_LEVEL;
    ready->level = editorDraft_.Current().level;
    ready->gear_count = editorDraft_.Current().gearCount;
    memset(ready->gear, 0, sizeof(ready->gear));
    if (ready->gear_count)
        memcpy(ready->gear, editorDraft_.Current().gear, ready->gear_count * sizeof(ready->gear[0]));
    next.generation = current.generation + 1u;
    next.freeze_generation = 0u;
    bool tupleValid = true, hasCustom = false, customComplete = true;
    for (unsigned i = 0u; i < 2u; ++i) {
        LssSessionSlotV1* candidate = &next.slots[i];
        if ((candidate->fields & LSS_SLOT_HAS_KIND) == 0u) { tupleValid = false; continue; }
        if (lss::IsVacantCompanionKind(candidate->kind)) continue;
        if ((candidate->fields & LSS_SLOT_HAS_LEVEL) == 0u ||
            candidate->level < 1u || candidate->level > 20u) tupleValid = false;
        if (candidate->kind == LSS_SLOT_AI_RANDOM) continue;
        if (candidate->kind != LSS_SLOT_AI_CUSTOM) { tupleValid = false; continue; }
        hasCustom = true;
        if ((candidate->fields & (LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR)) !=
                (LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR) ||
            !SessionCustomHeroTokenValid(candidate->hero) || candidate->gear_count > 7u) {
            tupleValid = false;
            customComplete = false;
        }
    }
    if (!lss::AiCompositionValid(next.slots[0].kind, next.slots[1].kind, nullptr))
        tupleValid = false;
    next.validity &= ~(LSS_SNAPSHOT_TUPLE_VALID | LSS_SNAPSHOT_CUSTOM_COMPLETE);
    if (tupleValid) next.validity |= LSS_SNAPSHOT_TUPLE_VALID;
    if (tupleValid && hasCustom && customComplete)
        next.validity |= LSS_SNAPSHOT_CUSTOM_COMPLETE;
    if (editorPorts_.capturePresentation)
        editorPorts_.capturePresentation(slot, editorDraft_.Current(), ready);
    PublishReady(next);
    editorPorts_.clearDraft();
    if (whyOut) *whyOut = "committed_and_read_back";
    return true;
}


bool SessionCoordinator::DispatchEditorCommand(unsigned slot, unsigned action,
                                               unsigned stage, unsigned heroIndex,
                                               unsigned gearOrdinal,
                                               const LssSessionStateV1* state) {
    if (!state || slot >= 2u || !lss::DraftStateValid(state, slot, state->generation))
        return false;
    if (action == 1u) return !hostEditorDraft_.active() && editorDraft_.Begin(slot, heroIndex, state);
    if (action == 4u) {
        if (!editorDraft_.Current().active || editorDraft_.Current().slot != slot ||
            stage != editorDraft_.Current().stage ||
            (heroIndex != 9u && heroIndex != editorDraft_.Current().heroIndex)) return false;
        if (!editorPorts_.clearDraft) return false;
        editorPorts_.clearDraft();
        return true;
    }
    if (!editorDraft_.Current().active || editorDraft_.Current().slot != slot ||
        !DetachedAiDraftMatches(&editorDraft_.Current(), state)) return false;
    if (action == 2u) {
        if (stage != 1u || heroIndex >= lss::kHeroCount) return false;
        return editorDraft_.SelectHero(slot, heroIndex, state);
    }
    if (action == 3u) return editorDraft_.EnterGear(stage, heroIndex);
    if (action == 5u) {
        if (stage != 2u || editorDraft_.Current().stage != 2u || heroIndex != editorDraft_.Current().heroIndex ||
            heroIndex >= lss::kHeroCount) return false;
        return ApplyEditorGearClick(heroIndex, gearOrdinal, false);
    }
    if (action == 6u) {
        if (stage != 2u || editorDraft_.Current().stage != 2u || heroIndex != editorDraft_.Current().heroIndex ||
            heroIndex >= lss::kHeroCount || gearOrdinal != 0u) return false;
        const char* why = "not_committed";
        const bool ready = CommitEditorReady(slot, state, &why);
        if (editorPorts_.reportReady)
            editorPorts_.reportReady(ready, slot, ready ? Current().generation : state->generation, why);
        return ready;
    }
    if (action == 7u) return editorDraft_.SetLevel(stage, heroIndex, gearOrdinal);
    return false;
}


}  // namespace lss::ui
