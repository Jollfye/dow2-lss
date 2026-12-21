#include "native_companion_draft.h"

#include <cstring>
#include <windows.h>

#include "../../../../adapters/dow2/runtime/services/diagnostics_sink.h"
#include "../../../../core/editor/companion_ready_settings.h"
#include "../../../../core/editor/editor_draft.h"
#include "../../../../core/model/heroes/hero_identity.h"
#include "../../../../core/model/rules/session_rules.h"
#include "../../../../core/session/profiles/companion_settings_projection.h"
#include "../../../../core/session/session_coordinator.h"
#include "../../../../ui/lobby/companion_lobby_loadout_presentation.h"
#include "../../lobby/party/native_companion_defaults.h"
#include "../../lobby/party/native_lobby_loadout.h"
#include "../../lobby/party/native_lobby_preview.h"
#include "../../runtime/game_image/native_runtime_access.h"
#include "../../runtime/native_settings.h"
#include "../../wargear/catalog/native_wargear_catalogue.h"
#include "../../wargear/presentation/native_wargear_operations.h"
#include "../../wargear/catalog/native_wargear_record.h"
#include "../preview/lss_hero_preview.h"

namespace lss::ui {

extern EditorDraftOwner& g_editorDraft;

#define Log(...) do { if (lss::runtime::LastStandDiagnostics().ShouldLog()) LogToRuntime(__VA_ARGS__); } while (0)

int DetachedAiHeroIndex(const char* token) {
    return CompanionLobbyHeroIndex(token);
}

static unsigned g_lssExplicitPaintCaptures = 0u;

static void EditorDraftBeforeRevision() {
}

static void EditorDraftExplicitPaintPreviewCaptured() {
    ++g_lssExplicitPaintCaptures;
}

void ClearDetachedAiDraft() {
    memset(&g_nativeAiHeroEquipment, 0, sizeof(g_nativeAiHeroEquipment));
    g_editorDraft.ClearAfterNativeGuard();
}

const char* DetachedAiHeroToken(unsigned index) {
    return lss::HeroToken(index);
}

bool DetachedAiDraftStateValid(const LssSessionStateV1* state, unsigned slot,
                               unsigned generation) {
    return lss::DraftStateValid(state, slot, generation);
}

static bool EditorReadyNativeValid(const DetachedAiCustomDraft& draft, const char** whyOut) {
    const char* hero = DetachedAiHeroToken(draft.heroIndex);
    const char* gearWhy = "loadout_invalid";
    if (!hero || !SessionCustomHeroTokenValid(hero) ||
        !NativeCustomLoadoutValid(draft.heroIndex, draft.level,
                                  draft.gear, draft.gearCount, &gearWhy,
                                  draft.hasGearCells ? draft.gearCells : NULL)) {
        if (whyOut) *whyOut = gearWhy ? gearWhy : "loadout_invalid";
        return false;
    }
    if (draft.hasGearCells && draft.gearCount >= 2u && draft.gearCount <= lss::kHeroGearMax) {
        lss::HeroGear candidate = {};
        candidate.present = true;
        candidate.count = draft.gearCount;
        candidate.has_cells = true;
        memcpy(candidate.ordinal, draft.gear, sizeof(candidate.ordinal));
        memcpy(candidate.cells, draft.gearCells, sizeof(candidate.cells));
        if (!ValidateNativeDetachedLoadout(nullptr, draft.heroIndex, draft.level, candidate)) {
            if (whyOut) *whyOut = "native_detached_loadout_invalid";
            return false;
        }
    }
    if (draft.hasPaint &&
        !ValidateLssCompanionPaint(draft.heroIndex, LssCompanionDraftPaint(draft))) {
        if (whyOut) *whyOut = "paint_identity_invalid";
        return false;
    }
    return true;
}

static bool EditorCaptureReadyPaint(const char**) {
    const auto& draft = g_editorDraft.Current();
    if (draft.hasPaint && draft.paintScheme.kind == lss::HeroPaintKind::Legacy) {
        lss::HeroPaint current = {};
        if (const void* paint = ResolveLssCompanionDraftPaintDefinition(draft, &current))
            g_editorDraft.CaptureNativePaint(draft.heroIndex, current.race, current.ordinal,
                current.definition, paint, false, current.scheme);
    }
    return true;
}

#if defined(LSS_UNIFIED_RUNTIME)
static bool CompanionReadyCopySettings(void*, lss::LastStandSettings* value, unsigned* revision,
                                       lss::LastStandSettingsOrigins* origins) {
    return CopyUnifiedSettings(value, revision, origins);
}

struct CompanionReadySeat {
    const LssSessionStateV1& session;
    unsigned slot;
};

static bool CompanionReadyCommitSettings(void* context, const lss::LastStandSettings& value,
                                         unsigned revision, const char** whyOut) {
    const auto& seat = *static_cast<const CompanionReadySeat*>(context);
    if (!CanEditLssCompanionSeat(seat.slot, seat.session)) {
        if (whyOut) *whyOut = "companion_seat_unavailable";
        return false;
    }
    const lss::SettingsStatus status = CommitUnifiedSettings(value, revision);
    if (status != lss::CONFIG_OK) {
        if (whyOut) *whyOut = UnifiedSettingsReason(status);
        return false;
    }
    return true;
}

static int CompanionReadyHeroIndex(void*, const char* token) {
    return DetachedAiHeroIndex(token);
}

static bool CompanionReadyGearValid(void*, unsigned hero, unsigned level, const unsigned* gear,
                                    unsigned count, const char** why, const unsigned* cells) {
    return NativeCustomLoadoutValid(hero, level, gear, count, why, cells);
}

static bool CompanionReadyPaintValid(void*, unsigned hero, const lss::HeroPaint& paint) {
    return ValidateLssCompanionPaint(hero, paint);
}

static bool CompanionReadyProfileWhollyAbsent(
        void*, const lss::CompanionSettingsOrigins& origin) {
    return CompanionProfileWhollyAbsent(origin);
}

static bool CompanionReadyStarterGear(void*, unsigned hero, unsigned level, lss::HeroGear* out, const char** why) {
    return BuildNativeStarterGear(hero, level, out, nullptr, why);
}
#endif

static bool EditorWriteReady(const LssSessionStateV1& current, unsigned slot,
                      const DetachedAiCustomDraft& draft, const char* hero, const char** whyOut) {
    const auto& owner = g_editorDraft;
    if (slot >= 2u || !draft.active || draft.slot != slot || draft.heroIndex >= lss::kHeroCount ||
        draft.generation != current.generation || draft.revision != owner.Revision() ||
        !hero || lstrcmpA(hero, lss::HeroToken(draft.heroIndex)) != 0 ||
        !draft.hasGear || draft.gearCount > lss::kHeroGearMax) {
        if (whyOut) *whyOut = "configuration_draft_owner_changed";
        return false;
    }
    CompanionReadySeat seat{current, slot};
    const CompanionReadySettingsPorts ports = {
        &seat, &CompanionReadyCopySettings, &CompanionReadyCommitSettings,
        &CompanionReadyHeroIndex, &CompanionReadyGearValid, &CompanionReadyPaintValid,
        &CompanionReadyProfileWhollyAbsent, &CompanionReadyStarterGear
    };
    return WriteCompanionReadySettings(current, slot, draft, ports, whyOut);
}

static void EditorCaptureReadyPresentation(unsigned slot, const DetachedAiCustomDraft& draft,
                                    const LssSessionSlotV1* ready) {
    CaptureAiCustomGearCells(slot, draft.heroIndex, ready,
        draft.hasGearCells ? draft.gearCells : NULL);
}

static void EditorLogReady(bool ready, unsigned slot, unsigned generation, const char* why) {
    if (!ready)
        Log("LSS_UI DETACHED_AI_EDITOR final_ready=0 slot=%u generation=%u reason=%s",
            slot + 1u, generation, why ? why : "unknown");
    else
        Log("LSS_UI DETACHED_AI_EDITOR final_ready=1 slot=%u generation=%u reason=%s",
            slot + 1u, generation, why);
}

bool DispatchDetachedAiEditorEvent(unsigned, unsigned slot, unsigned action,
                                   unsigned stage, unsigned heroIndex, unsigned gearOrdinal,
                                   const LssSessionStateV1* state) {
#if defined(LSS_UNIFIED_RUNTIME)
    // Existing Cancel remains available to release a retained editor; new draft
    // commands and Ready cannot enter after shutdown.
    if (!NativeEditorInputEnabled() && action != 4u) return false;
#endif
    return NativeLobbyPreviewBindings().session.DispatchEditorCommand(slot, action, stage,
        heroIndex, gearOrdinal, state);
}

bool BeginDetachedAiHeroDraft(unsigned form, unsigned slot, unsigned expectedGeneration,
                              const LssSessionStateV1* currentState) {
    const DWORD uiThread = NativeEngineThreadId();
    // The route calls this exactly once when it opens the AI-owned native hero panel. Reuse the
    // existing action-1 initialization so the draft captures this AI slot's current generation,
    // source level, saved hero, and gear. A duplicate/open-while-active route refuses in the
    // established handler; hero/level callbacks must never reinitialize or advance that tuple.
    if (!uiThread || GetCurrentThreadId() != uiThread ||
        g_editorDraft.Current().active ||
        !currentState || currentState->generation != expectedGeneration ||
        !DetachedAiDraftStateValid(currentState, slot, expectedGeneration)) return false;
    return DispatchDetachedAiEditorEvent(form, slot, 1u, 1u, 9u, 0u, currentState);
}

bool ApplyDetachedAiHeroStageEvent(unsigned form, unsigned slot, unsigned expectedGeneration,
                                   unsigned action, unsigned pick,
                                   const LssSessionStateV1* currentState) {
    const DWORD uiThread = NativeEngineThreadId();
    // The private hero callback carries a canonical hero pick (action 2) or level pick
    // (action 7). Translate those shapes into the existing stage-1 draft protocol only after
    // matching the latched owner to the live tuple and the one draft begun on native entry.
    if (!uiThread || GetCurrentThreadId() != uiThread ||
        !currentState || currentState->generation != expectedGeneration ||
        !DetachedAiDraftStateValid(currentState, slot, expectedGeneration) ||
        !g_editorDraft.Current().active || g_editorDraft.Current().slot != slot ||
        g_editorDraft.Current().generation != expectedGeneration || g_editorDraft.Current().stage != 1u ||
        !DetachedAiDraftMatches(&g_editorDraft.Current(), currentState)) return false;
    if (action == 2u) {
        if (pick >= lss::kHeroCount) return false;
        return DispatchDetachedAiEditorEvent(form, slot, 2u, 1u, pick, 0u, currentState);
    }
    if (action == 7u) {
        if (pick < 1u || pick > 20u) return false;
        return DispatchDetachedAiEditorEvent(form, slot, 7u, 1u,
                                             g_editorDraft.Current().heroIndex, pick, currentState);
    }
    return false;
}

const EditorDraftPorts kCompanionDraftPorts{
    &ReadSettingsHeroProfile, &DetachedAiHeroIndex, &NativeCustomEffectiveDefaultTuple,
    &EditorDraftBeforeRevision, &EditorDraftExplicitPaintPreviewCaptured
};
const SessionEditorPorts kCompanionReadyPorts{
    &EditorReadyNativeValid, &EditorCaptureReadyPaint, &EditorWriteReady,
    &EditorCaptureReadyPresentation, &ClearDetachedAiDraft, &EditorLogReady
};

}  // namespace lss::ui
