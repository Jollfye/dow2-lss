#include "native_companion_inventory_session.h"

#include <string.h>
#include <windows.h>

#include "../../../../adapters/dow2/runtime/services/diagnostics_sink.h"
#include "../../../../adapters/dow2/ui/hero_selection/roster/hero_selection_roster_identity.h"
#include "../../../../adapters/dow2/ui/hero_selection/callbacks/native_hero_movie_callbacks.h"
#include "../../../../adapters/dow2/ui/hero_selection/roster/native_hero_roster.h"
#include "../../../../adapters/dow2/ui/hero_selection/preview/native_last_stand_equipment_preview.h"
#include "../../../../adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_inventory.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include "../../../../core/editor/editor_draft.h"
#include "../../../../core/model/wargear/gear_catalog.h"
#include "../../../../core/model/heroes/hero_identity.h"
#include "../../../../core/model/rules/last_stand_settings.h"
#include "../../../../core/session/session_coordinator.h"
#include "../../hero_selection/companion/native_companion_draft.h"
#include "../../hero_selection/companion/lss_companion_hero_editor.h"
#include "../../hero_selection/roster/lss_hero_roster.h"
#include "../../hero_selection/preview/lss_hero_preview.h"
#include "../../lobby/party/native_lobby_preview.h"
#include "../../lobby/party/native_companion_lobby_level.h"
#include "../../runtime/game_image/native_runtime_access.h"
#include "native_host_inventory_session.h"
#include "detached_inventory_editor.h"
#include "../catalog/native_wargear_level.h"
#include "../presentation/native_wargear_operations.h"
#include "../catalog/native_wargear_record.h"

namespace lss::ui {

extern EditorDraftOwner& g_editorDraft;

namespace {

using lss::dow2::NativeLastStandCompanionInventoryOwner;
using lss::dow2::NativeLastStandInventoryExit;
using lss::dow2::NativeLastStandInventoryMovie;
using lss::dow2::NativeLastStandInventoryRecord;

constexpr DWORD kCompanionPreviewRetryMs = 250u;

struct CompanionInventorySessionState {
    bool active = false;
    bool lobbyHidden = false;
    bool closing = false;
    bool commitOnClose = false;
    bool returnToHeroOnClose = false;
    bool changed = false;
    bool modelDirty = false;
    bool summaryDirty = false;
    bool previewAttempted = false;
    DWORD previewTick = 0u;
    unsigned image = 0u;
    DWORD thread = 0u;
    unsigned slot = 0u;
    unsigned generation = 0u;
    unsigned hero = 0u;
    unsigned heroPbg = 0u;
    unsigned aiNativeItem = 0u;
    unsigned level = 1u;
    DetachedInventoryPresentation presentation = DetachedInventoryPresentation::Waiting;
    lss::dow2::NativeLastStandLobbyMovie lobby = {};
    NativeLastStandCompanionInventoryOwner owner = {};
    DetachedInventoryEditor editor = {};
    lss::HeroGear gear = {};
    lss::HeroGear starter = {};
    NativeLastStandInventoryRecord defaultsRecord = {};
};

CompanionInventorySessionState g_compSession;
bool g_compInCall = false;

struct DownlevelContext {
    DWORD thread = 0u;
    unsigned slot = 0u;
    unsigned generation = 0u;
    unsigned hero = 0u;
};

bool DownlevelContextStable(void* raw) {
    const auto* ctx = static_cast<const DownlevelContext*>(raw);
    const DWORD uiThread = NativeEngineThreadId();
    const auto& draft = g_editorDraft.Current();
    LssSessionStateV1 state = {};
    return ctx && uiThread && GetCurrentThreadId() == ctx->thread &&
        uiThread == ctx->thread && VerifiedStandaloneGameImage() &&
        LssCompanionHeroEditorActive() && LssCompanionHeroEditorSlot() == ctx->slot &&
        LssCompanionHeroEditorGeneration() == ctx->generation &&
        draft.active && draft.stage == 1u && draft.slot == ctx->slot &&
        draft.generation == ctx->generation && draft.heroIndex == ctx->hero &&
        ReadSessionSnapshot(&state) && state.generation == ctx->generation &&
        DetachedAiDraftMatches(&draft, &state);
}

unsigned FindDownlevelSourceLevel(const DetachedAiCustomDraft& draft) {
    unsigned sourceLevel = draft.level;
    const unsigned hero = draft.heroIndex;
    if (hero < lss::kHeroCount && draft.stagedProfileValid[hero] &&
        draft.stagedProfileLevel[hero] > sourceLevel)
        sourceLevel = draft.stagedProfileLevel[hero];
    if (draft.sourceHeroIndex == hero && draft.sourceLevel > sourceLevel)
        sourceLevel = draft.sourceLevel;
    for (unsigned i = 0u; i < draft.gearCount && i < lss::kHeroGearMax; ++i) {
        const NativeGearRule* rule = NativeGearRuleFor(draft.gear[i]);
        if (rule && rule->minLevel > sourceLevel) sourceLevel = rule->minLevel;
    }
    return sourceLevel <= 20u ? sourceLevel : 20u;
}

const void* ResolveCompanionDraftPaint(const DetachedAiCustomDraft& draft) {
    return ResolveLssCompanionDraftPaintDefinition(draft);
}

bool PresentCompanionActorAndSummary(CompanionInventorySessionState& s) {
    NativeLastStandInventoryRecord projected = {};
    if (!BuildNativeProjectedInventoryRecord(s.hero, s.level, s.gear, &projected, nullptr))
        return false;
    if (s.modelDirty) {
        const auto& draft = g_editorDraft.Current();
        const void* paint = ResolveCompanionDraftPaint(draft);
        s.modelDirty = !lss::dow2::RenderNativeLastStandCompanionInventoryEquipmentPreview(
            s.image, s.owner, s.aiNativeItem, projected, paint);
    }
    if (s.summaryDirty) {
        s.summaryDirty = !lss::dow2::RefreshNativeLastStandCompanionInventorySummary(
            s.image, s.owner, s.aiNativeItem, projected);
    }
    return !s.modelDirty && !s.summaryDirty;
}

void OnCompanionInventoryTerminal(void*, NativeLastStandInventoryExit exit,
                                  const NativeLastStandCompanionInventoryOwner& owner) {
    if (g_compInCall || !g_compSession.active || g_compSession.closing ||
        GetCurrentThreadId() != g_compSession.thread ||
        owner.token != g_compSession.owner.token || owner.generation != g_compSession.generation ||
        owner.uiThread != g_compSession.thread)
        return;
    ScopedBoolFlag call(g_compInCall);
    const bool editsRead = g_compSession.presentation == DetachedInventoryPresentation::Visible &&
        g_compSession.editor.ReadEdits(g_compSession.hero, g_compSession.heroPbg,
                                      g_compSession.level, g_compSession.starter,
                                      g_compSession.defaultsRecord,
                                      &g_compSession.gear, &g_compSession.changed);
    if (exit == NativeLastStandInventoryExit::Ready && !editsRead) return;
    g_compSession.commitOnClose = (exit == NativeLastStandInventoryExit::Ready);
    g_compSession.returnToHeroOnClose = (exit == NativeLastStandInventoryExit::Back);
    g_compSession.closing = true;
}

void FinalizeClose() {
    auto s = g_compSession;
    if (!s.active) return;

    if (s.editor.owner) {
        s.editor.End();
        g_compSession.editor.owner = 0u;
    }
    if (s.owner.token) {
        if (!lss::dow2::CloseNativeLastStandCompanionInventory(s.image, s.owner)) return;
        g_compSession.owner = {};
    }
    if (s.lobbyHidden) {
        if (!lss::dow2::SetNativeLastStandCompanionLobbyVisible(s.image, s.thread, s.lobby, true))
            return;
        g_compSession.lobbyHidden = false;
    }

    const auto beforeDraft = g_editorDraft.Current();
    g_compSession = {};

    LssSessionStateV1 state = {};
    if (!beforeDraft.active || beforeDraft.stage != 2u || !ReadSessionSnapshot(&state) ||
        state.generation != s.generation || !DetachedAiDraftMatches(&beforeDraft, &state) ||
        !CanEditLssCompanionSeat(s.slot, state)) {
        ClearDetachedAiDraft();
        return;
    }
    if (s.commitOnClose) {
        g_editorDraft.StageNativeCurrentRecord(beforeDraft, s.gear.ordinal, s.gear.count, s.gear.cells);
        if (!DispatchDetachedAiEditorEvent(0u, s.slot, 6u, 2u, s.hero, 0u, &state) &&
            !CanEditLssCompanionSeat(s.slot, state)) {
            ClearDetachedAiDraft();
            return;
        }
        (void)SyncNativeAiCommittedLevelToLobby(reinterpret_cast<unsigned>(s.lobby.form),
                                                s.slot, s.generation, s.hero);
        RefreshEditableSession(true);
        return;
    }

    if (s.returnToHeroOnClose) {
        g_editorDraft.StageNativeCurrentRecord(beforeDraft, s.gear.ordinal, s.gear.count, s.gear.cells);
        g_editorDraft.ReturnToHeroAfterNativeBack();
        (void)OpenLssCompanionHeroEditor(static_cast<unsigned>(reinterpret_cast<uintptr_t>(s.lobby.form)),
                                         s.slot, s.hero, &state, true);
        return;
    }

    ClearDetachedAiDraft();
}

}  // namespace

bool OpenNativeCompanionDetachedInventory(unsigned heroPanel) {
    if (g_compInCall || g_compSession.active) return false;
    ScopedBoolFlag call(g_compInCall);

    const auto& draft = g_editorDraft.Current();
    const DWORD uiThread = NativeEngineThreadId();
    const unsigned slot = LssCompanionHeroEditorSlot();
    const unsigned generation = LssCompanionHeroEditorGeneration();
    if (!LssCompanionHeroEditorActive() || LssCompanionHeroEditorPanel() != heroPanel ||
        !draft.active || draft.stage != 1u ||
        draft.heroIndex >= lss::kHeroCount || draft.slot != slot ||
        draft.generation != generation || !uiThread ||
        GetCurrentThreadId() != uiThread || !VerifiedStandaloneGameImage())
        return false;

    const unsigned image = NativeLobbyPreviewBindings().imageBase;
    const DWORD thread = uiThread;
    const unsigned heroIndex = draft.heroIndex;
    const unsigned aiNativeItem = LssCompanionHeroEditorNativeSelection();
    const unsigned heroPbg = LssHeroRosterBinding().roster.Pbg(heroIndex);
    if (!image || !heroPbg || aiNativeItem >= 8u) return false;

    // Normalize locked items down to draft.level on stack before closing Hero Select.
    bool hasLockedItem = false;
    if (draft.hasGear && draft.gearCount <= lss::kHeroGearMax) {
        for (unsigned i = 0u; i < draft.gearCount; ++i) {
            const NativeGearRule* rule = NativeGearRuleFor(draft.gear[i]);
            if (rule && rule->hero == heroIndex && rule->minLevel > draft.level) {
                hasLockedItem = true;
                break;
            }
        }
    }
    if (hasLockedItem) {
        const unsigned sourceLevel = FindDownlevelSourceLevel(draft);
        lss::HeroGear sourceGear = {};
        sourceGear.present = true;
        sourceGear.count = draft.gearCount;
        sourceGear.has_cells = draft.hasGearCells;
        memcpy(sourceGear.ordinal, draft.gear, sizeof(sourceGear.ordinal));
        memcpy(sourceGear.cells, draft.gearCells, sizeof(sourceGear.cells));
        DownlevelContext ctx = { thread, slot, generation, heroIndex };
        lss::HeroGear normalized = {};
        const char* why = nullptr;
        if (!NormalizeNativeLevelGear(&ctx, &DownlevelContextStable, heroIndex, sourceLevel,
                                      draft.level, sourceGear, &normalized, &why, nullptr)) {
            if (lss::runtime::LastStandDiagnostics().ShouldLog()) {
                LogToRuntime("LSS_UI AI_GEAR_DOWNLEVEL phase=hero_ready accepted=0 reason=%s",
                             why ? why : "normalize_failed");
            }
            return false;
        }
        g_editorDraft.AdoptNormalizedGear(draft, normalized.ordinal, normalized.count, normalized.cells);
    }

    const auto& currentDraft = g_editorDraft.Current();
    lss::HeroGear starter = {};
    NativeLastStandInventoryRecord defaultsRecord = {};
    if (!BuildNativeStarterGear(heroIndex, currentDraft.level, &starter, &defaultsRecord, nullptr))
        return false;

    lss::HeroGear seedGear = starter;
    if (currentDraft.hasGear && currentDraft.gearCount >= 2u) {
        seedGear = {};
        seedGear.present = true;
        seedGear.count = currentDraft.gearCount;
        seedGear.has_cells = currentDraft.hasGearCells;
        memcpy(seedGear.ordinal, currentDraft.gear, sizeof(seedGear.ordinal));
        memcpy(seedGear.cells, currentDraft.gearCells, sizeof(seedGear.cells));
        if (!EnsureNativeHeroGearCells(heroIndex, heroPbg, currentDraft.level, &seedGear) ||
            !ValidateNativeDetachedLoadout(nullptr, heroIndex, currentDraft.level, seedGear))
            seedGear = starter;
    }

    lss::dow2::NativeLastStandLobbyMovie lobby = {};
    lss::dow2::NativeLastStandHostLoadout hostLoadout = {};
    NativeLastStandInventoryMovie invMovie = {};
    HeroSelectionCopiedRow rows[lss::dow2::kNativeHeroSelectorCapacity] = {};
    unsigned rowCount = 0u;
    if (!lss::dow2::ReadCurrentNativeLastStandLobbyMovie(image, &lobby) ||
        !lss::dow2::ReadNativeLastStandHostLoadout(image, &hostLoadout) ||
        !lss::dow2::ReadRegisteredNativeLastStandInventoryMovie(image, thread, &invMovie) ||
        !lss::dow2::CopyNativeHeroRoster(image, rows, ARRAYSIZE(rows), &rowCount))
        return false;

    unsigned hostNativeItem = 0u;
    while (hostNativeItem < rowCount && rows[hostNativeItem].pbg != hostLoadout.heroPbg) ++hostNativeItem;
    if (hostNativeItem == rowCount || !hostLoadout.heroPbg) return false;

    if (!RestoreLssAiHostSelection(heroPanel, true)) return false;

    const unsigned token = NextDetachedInventoryOwner();
    if (!token) return false;
    LssSessionStateV1 state = {};
    if (!ReadSessionSnapshot(&state) || state.generation != generation ||
        !DispatchDetachedAiEditorEvent(heroPanel, slot, 3u, 2u, heroIndex, 0u, &state))
        return false;

    // Close Hero Select without discarding the stage=2 draft we just entered.
    if (!CloseLssCompanionHeroEditorKeepDraft()) {
        g_editorDraft.ReturnToHeroAfterNativeBack();
        return false;
    }

    ResetNativeHostInventorySession();
    const NativeLastStandCompanionInventoryOwner owner = { lobby, invMovie, thread, generation, token };
    if (!lss::dow2::BindNativeLastStandCompanionInventory(image, owner, hostNativeItem, hostLoadout.heroPbg,
                                                          &g_compSession, &OnCompanionInventoryTerminal)) {
        ClearDetachedAiDraft();
        return false;
    }

    if (!lss::ui::SetDetachedInventoryStockInput(image, thread, invMovie, false) ||
        !lss::dow2::ShowNativeLastStandCompanionInventory(image, owner)) {
        (void)lss::dow2::CloseNativeLastStandCompanionInventory(image, owner);
        ClearDetachedAiDraft();
        return false;
    }

    g_compSession.active = true;
    g_compSession.lobbyHidden = lss::dow2::SetNativeLastStandCompanionLobbyVisible(image, thread, lobby, false);
    g_compSession.closing = false;
    g_compSession.commitOnClose = false;
    g_compSession.returnToHeroOnClose = false;
    g_compSession.changed = false;
    g_compSession.modelDirty = true;
    g_compSession.summaryDirty = true;
    g_compSession.previewAttempted = false;
    g_compSession.previewTick = 0u;
    g_compSession.image = image;
    g_compSession.thread = thread;
    g_compSession.slot = slot;
    g_compSession.generation = generation;
    g_compSession.hero = heroIndex;
    g_compSession.heroPbg = heroPbg;
    g_compSession.aiNativeItem = aiNativeItem;
    g_compSession.level = currentDraft.level;
    g_compSession.presentation = DetachedInventoryPresentation::Waiting;
    g_compSession.lobby = lobby;
    g_compSession.owner = owner;
    g_compSession.editor = { image, thread, invMovie, token };
    g_compSession.gear = seedGear;
    g_compSession.starter = starter;
    g_compSession.defaultsRecord = defaultsRecord;

    g_compSession.presentation = g_compSession.editor.Begin(
        g_compSession.hero, g_compSession.heroPbg, g_compSession.level,
        g_compSession.gear, g_compSession.starter, g_compSession.defaultsRecord);
    if (g_compSession.presentation == DetachedInventoryPresentation::Visible) {
        (void)PresentCompanionActorAndSummary(g_compSession);
        g_compSession.previewAttempted = true;
        g_compSession.previewTick = GetTickCount();
    }
    return true;
}

void RefreshNativeCompanionInventorySession() {
    if (g_compInCall || !g_compSession.active) return;
    ScopedBoolFlag call(g_compInCall);

    if (GetCurrentThreadId() != g_compSession.thread) return;

    const auto& lobbyBindings = NativeLobbyPreviewBindings();
    const LssSessionStateV1& session = lobbyBindings.session.Current();
    if (!g_compSession.closing &&
        (session.phase != LSS_SESSION_EDITABLE || session.global_mode != LSS_MODE_AI ||
         session.generation != g_compSession.generation ||
         !CanEditLssCompanionSeat(g_compSession.slot, session) ||
         !lss::dow2::IsCurrentNativeLastStandCompanionInventory(g_compSession.image, g_compSession.owner))) {
        g_compSession.closing = true;
        g_compSession.commitOnClose = false;
        g_compSession.returnToHeroOnClose = false;
    }

    if (g_compSession.closing) {
        FinalizeClose();
        return;
    }

    bool edited = false;
    if (g_compSession.presentation != DetachedInventoryPresentation::Visible) {
        g_compSession.presentation = g_compSession.editor.Begin(
            g_compSession.hero, g_compSession.heroPbg, g_compSession.level,
            g_compSession.gear, g_compSession.starter, g_compSession.defaultsRecord);
        if (g_compSession.presentation == DetachedInventoryPresentation::Visible) {
            g_compSession.modelDirty = true;
            g_compSession.summaryDirty = true;
        }
    } else if (!g_compSession.editor.ReadEdits(
            g_compSession.hero, g_compSession.heroPbg, g_compSession.level,
            g_compSession.starter, g_compSession.defaultsRecord,
            &g_compSession.gear, &edited)) {
        g_compSession.closing = true;
        g_compSession.commitOnClose = false;
        g_compSession.returnToHeroOnClose = false;
        FinalizeClose();
        return;
    }

    g_compSession.changed |= edited;
    g_compSession.modelDirty |= edited;
    g_compSession.summaryDirty |= edited;

    const DWORD now = GetTickCount();
    if (g_compSession.presentation == DetachedInventoryPresentation::Visible &&
        (g_compSession.modelDirty || g_compSession.summaryDirty) &&
        (edited || !g_compSession.previewAttempted ||
         static_cast<DWORD>(now - g_compSession.previewTick) >= kCompanionPreviewRetryMs)) {
        (void)PresentCompanionActorAndSummary(g_compSession);
        g_compSession.previewAttempted = true;
        g_compSession.previewTick = now;
    }
}

bool NativeCompanionInventorySessionActive() {
    return g_compSession.active;
}

bool ReadLssCompanionDraftLobbyGear(const DetachedAiCustomDraft& draft, lss::HeroGear* gear) {
    if (!gear || !draft.active || draft.heroIndex >= lss::kHeroCount) return false;
    if (draft.stage == 2u) {
        const auto& s = g_compSession;
        // Open seeds this working record before the movie first draws it.
        // Back and Ready keep it until the current owner is released.
        if (!s.active || s.thread != GetCurrentThreadId() || s.slot != draft.slot ||
            s.generation != draft.generation || s.hero != draft.heroIndex || s.level != draft.level) return false;
        *gear = s.gear;
        return true;
    }
    if (draft.stage != 1u || !LssCompanionHeroEditorActive() || LssCompanionHeroEditorSlot() != draft.slot ||
        LssCompanionHeroEditorGeneration() != draft.generation) return false;
    // The inventory changes independently in stage 2. Hero Select's draft
    // revision covers all its gear, level and hero changes in stage 1.
    static unsigned cachedRevision = 0u;
    static lss::HeroGear cachedGear = {};
    if (cachedRevision && draft.revision == cachedRevision) {
        *gear = cachedGear;
        return true;
    }
    lss::HeroGear selected = {};
    if (draft.hasGear) {
        unsigned heroPbg = 0u;
        selected.present = true;
        selected.count = draft.gearCount;
        selected.has_cells = draft.hasGearCells;
        memcpy(selected.ordinal, draft.gear, sizeof(selected.ordinal));
        memcpy(selected.cells, draft.gearCells, sizeof(selected.cells));
        if (!LssHeroPbgForCanonical(draft.heroIndex, &heroPbg) ||
            !EnsureNativeHeroGearCells(draft.heroIndex, heroPbg, draft.level, &selected) ||
            !ValidateNativeDetachedLoadout(nullptr, draft.heroIndex, draft.level, selected)) return false;
    } else if (!BuildNativeStarterGear(draft.heroIndex, draft.level, &selected)) return false;
    cachedRevision = draft.revision;
    cachedGear = selected;
    *gear = selected;
    return true;
}

void ResetNativeCompanionInventorySession() {
    if (g_compInCall || !g_compSession.active) return;
    ScopedBoolFlag call(g_compInCall);
    g_compSession.closing = true;
    g_compSession.commitOnClose = false;
    g_compSession.returnToHeroOnClose = false;
    FinalizeClose();
}

}  // namespace lss::ui
