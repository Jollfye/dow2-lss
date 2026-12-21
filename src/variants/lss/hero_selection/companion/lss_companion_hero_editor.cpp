#include "lss_companion_hero_editor.h"

#include <string.h>
#include <windows.h>

#include "../../../../adapters/dow2/runtime/services/diagnostics_sink.h"
#include "../../../../adapters/dow2/ui/controls/level_control_bridge.h"
#include "../../../../adapters/dow2/ui/hero_selection/callbacks/hero_callback_binding.h"
#include "../../../../adapters/dow2/ui/hero_selection/roster/hero_selection_roster_identity.h"
#include "../../../../adapters/dow2/ui/hero_selection/callbacks/native_hero_movie_callbacks.h"
#include "../../../../adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_wargear.h"
#include "../../../../core/editor/editor_draft.h"
#include "../../../../core/model/heroes/hero_identity.h"
#include "../../../../core/session/session_state.h"
#include "../../../../ui/controls/level_control_labels.h"
#include "../../../../ui/lobby/lobby_mode_selection.h"
#include "../../../../utils/scoped_bool_flag.h"
#include "../../lobby/lifecycle/native_lobby_lifecycle.h"
#include "../../lobby/party/native_lobby_preview.h"
#include "../../runtime/game_image/native_game_image.h"
#include "../../runtime/game_image/native_runtime_access.h"
#include "../../wargear/sessions/native_companion_inventory_session.h"
#include "../../wargear/sessions/native_host_inventory_session.h"
#include "../host/lss_host_hero_editor.h"
#include "../roster/lss_hero_roster.h"
#include "../preview/lss_hero_preview.h"
#include "native_companion_draft.h"

namespace lss::ui {

extern EditorDraftOwner& g_editorDraft;

namespace {

constexpr DWORD kCompanionNextWargearRetryMs = 1000u;

struct CompanionHeroEditorState {
    bool active;
    bool pendingReady;
    bool pendingCancel;
    bool needsRepublish;
    bool nextWargearPresented;
    bool nextWargearRetryArmed;
    DWORD nextWargearRetryTick;
    unsigned parent;
    unsigned panel;
    unsigned slot;
    unsigned generation;
    unsigned memberRow;
    unsigned nativeSelection;
    unsigned originalHostNativeSelection;
    unsigned originalHostPbg;
    unsigned presentedHero;
    unsigned presentedLevel;
    lss::dow2::NativeCompanionHeroOwner owner;
    lss::dow2::NativeHeroMovieView view;
    lss::dow2::NativeLastStandReward nextReward;
    lss::dow2::NativeLastStandWargearTooltip tooltip;
};

CompanionHeroEditorState g_comp = {};
bool g_compInCall = false;

void HideCompanionRewardTooltip() {
    if (g_base) lss::dow2::HideNativeLastStandWargearTooltip(g_base, &g_comp.tooltip);
    g_comp.tooltip = {};
}

bool ReleaseCompanionPanel(bool* unbindMovieOkOut = nullptr) {
    if (unbindMovieOkOut) *unbindMovieOkOut = false;
    HideCompanionRewardTooltip();

    void* const panelPtr = reinterpret_cast<void*>(static_cast<ULONG_PTR>(g_comp.panel));
    lss::dow2::ClearNativeHeroEditorCallbacks(panelPtr);
    lss::dow2::ClearNativeCompanionCancelCallback(panelPtr);

    const ScopedLssHostRestoreBypass bypass;
    const ScopedLssCompanionPaintSync sync;
    (void)RestoreLssAiHostSelection(g_comp.panel, true);
    (void)UnbindLssCompanionPaint();
    const bool panelClosed = lss::dow2::CloseNativeCompanionHeroPanel(g_base, g_comp.owner);
    const auto unbindArg = lss::dow2::NativeLastStandMovieValue::Number(g_comp.owner.token);
    const bool movieUnbound = lss::dow2::InvokeRegisteredCompanionHeroMovie(
        g_base, g_comp.owner, "Receive_UnbindLssCompanionHero", &unbindArg, 1u);
    if (unbindMovieOkOut) *unbindMovieOkOut = movieUnbound;
    return panelClosed && movieUnbound;
}

void CloseAndDiscardDraft() {
    if (!g_comp.active && !g_comp.owner.token) return;
    bool movieUnbound = false;
    (void)ReleaseCompanionPanel(&movieUnbound);
    ClearDetachedAiDraft();
    g_comp = {};
}

void CopyCompanionLabels(unsigned parent, unsigned slot, const wchar_t* labels[kSlotLevelItemCount]) {
    if (CopyPopulatedLevelControlLabels(parent, slot, labels, kSlotLevelItemCount)) return;
    if (CopySharedLevelControlLabels(parent, labels, kSlotLevelItemCount)) return;
    for (unsigned index = 0u; index < kSlotLevelItemCount; ++index)
        labels[index] = kSlotLevelLabels[index];
}

bool PublishCompanionHeroLevel(const lss::dow2::NativeHeroMovieView& view, unsigned ownerToken,
                               unsigned parent, unsigned slot, unsigned canonicalHero,
                               unsigned level) {
    const char* blueprint = LssAuthoredHeroBlueprint(canonicalHero);
    if (!blueprint || !ownerToken || !level || level > kSlotLevelMax) return false;

    const wchar_t* labels[kSlotLevelItemCount] = {};
    CopyCompanionLabels(parent, slot, labels);

    using Value = lss::dow2::NativeLastStandMovieValue;
    Value args[4u + kSlotLevelItemCount + 1u] = {};
    args[0] = Value::Number(2u);
    args[1] = Value::Number(ownerToken);
    args[2] = Value::Number(view.nativeItem);
    args[3] = Value::Number(level);
    for (unsigned index = 0u; index < kSlotLevelItemCount; ++index)
        args[4u + index] = Value::Text(labels[index]);
    args[4u + kSlotLevelItemCount] = Value::Text(blueprint);
    return lss::dow2::InvokeNativeHeroMovie(g_base, view, "Receive_SetLssHeroLevel",
                                            args, ARRAYSIZE(args));
}

void TryPresentCompanionNextWargear(unsigned heroIndex, unsigned draftLevel) {
    if (!g_comp.active || g_comp.nextWargearPresented || heroIndex >= lss::kHeroCount) return;
    if (draftLevel >= LssAuthoredMaximumLevel()) {
        g_comp.nextWargearPresented = true;
        g_comp.nextReward = {};
        return;
    }
    const DWORD now = GetTickCount();
    if (g_comp.nextWargearRetryArmed &&
        static_cast<DWORD>(now - g_comp.nextWargearRetryTick) < kCompanionNextWargearRetryMs) {
        return;
    }
    g_comp.nextWargearRetryArmed = true;
    g_comp.nextWargearRetryTick = now;

    unsigned heroPbg = 0u;
    const char* heroBlueprint = LssAuthoredHeroBlueprint(heroIndex);
    const char* rewardBlueprint = FindLssAuthoredNextWargear(heroBlueprint, draftLevel);
    if (!heroBlueprint || !rewardBlueprint || !LssHeroPbgForCanonical(heroIndex, &heroPbg, nullptr))
        return;

    lss::dow2::NativeLastStandReward reward = {};
    if (!lss::dow2::ReadNativeLastStandReward(g_base, g_comp.view, heroPbg, draftLevel + 1u,
                                              rewardBlueprint, &reward)) {
        return;
    }

    constexpr unsigned kPrefixBytes = sizeof("img://") - 1u;
    char iconUrl[256u + kPrefixBytes] = "img://";
    if (!lss::dow2::ReadNativeLastStandWargearIcon(
            g_base, reward.nativeItem, iconUrl + kPrefixBytes, sizeof(iconUrl) - kPrefixBytes)) {
        return;
    }

    using Value = lss::dow2::NativeLastStandMovieValue;
    const Value args[] = {
        Value::Number(2u), Value::Number(g_comp.owner.token), Value::Number(g_comp.view.nativeItem),
        Value::Number(draftLevel), Value::Text(heroBlueprint), Value::Text(rewardBlueprint),
        Value::Number(reward.itemId), Value::Text(iconUrl)
    };
    if (lss::dow2::InvokeNativeHeroMovie(g_base, g_comp.view, "Receive_SetLssHeroNextWargear",
                                         args, ARRAYSIZE(args))) {
        g_comp.nextReward = reward;
        g_comp.nextWargearPresented = true;
    }
}

void OnCompanionCancelCallback(void* panel, unsigned ownerToken) {
    const DWORD uiThread = NativeEngineThreadId();
    if (!g_comp.active || !uiThread || GetCurrentThreadId() != uiThread ||
        static_cast<unsigned>(reinterpret_cast<uintptr_t>(panel)) != g_comp.panel ||
        ownerToken != g_comp.owner.token) {
        return;
    }
    g_comp.pendingCancel = true;
}

void OnCompanionHeroCallback(void* panel, const lss::dow2::HeroEditorCallbackEvent& event) {
    const DWORD uiThread = NativeEngineThreadId();
    if (!g_comp.active || g_compInCall || g_comp.pendingCancel || g_comp.pendingReady ||
        NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive() ||
        !uiThread || GetCurrentThreadId() != uiThread ||
        static_cast<unsigned>(reinterpret_cast<uintptr_t>(panel)) != g_comp.panel ||
        event.mode != 2u || event.owner != g_comp.owner.token ||
        event.nativeItem != g_comp.view.nativeItem) {
        return;
    }

    const auto& draft = g_editorDraft.Current();
    LssSessionStateV1 state = {};
    if (!ReadSessionSnapshot(&state) || state.phase != LSS_SESSION_EDITABLE ||
        state.global_mode != LSS_MODE_AI || state.generation != g_comp.generation ||
        !DetachedAiDraftStateValid(&state, g_comp.slot, g_comp.generation) ||
        !draft.active || draft.stage != 1u || draft.slot != g_comp.slot ||
        draft.generation != g_comp.generation || draft.heroIndex >= lss::kHeroCount ||
        !DetachedAiDraftMatches(&draft, &state)) {
        return;
    }

    if (event.action == lss::dow2::HeroEditorAction::Ready) {
        HideCompanionRewardTooltip();
        g_comp.pendingReady = true;
        return;
    }

    if (event.action == lss::dow2::HeroEditorAction::RewardHover) {
        if (!event.show) {
            HideCompanionRewardTooltip();
            return;
        }
        unsigned heroPbg = 0u;
        if (event.level == g_comp.presentedLevel && event.level < LssAuthoredMaximumLevel() &&
            g_comp.nextWargearPresented && event.rewardId == g_comp.nextReward.itemId &&
            LssHeroPbgForCanonical(draft.heroIndex, &heroPbg, nullptr)) {
            (void)lss::dow2::ShowNativeLastStandRewardTooltip(
                g_base, g_comp.view, heroPbg, event.level + 1u,
                g_comp.nextReward, &g_comp.tooltip);
        }
        return;
    }

    if (event.action != lss::dow2::HeroEditorAction::LevelSelected) return;
    if (event.previousLevel != draft.level || event.level == draft.level ||
        !NativeEditorInputEnabled()) {
        return;
    }

    const lss::ScopedBoolFlag call(g_compInCall);
    HideCompanionRewardTooltip();
    const unsigned priorLevel = draft.level;
    if (!ApplyDetachedAiHeroStageEvent(g_comp.panel, g_comp.slot, g_comp.generation,
                                       7u, event.level, &state)) {
        return;
    }

    using Value = lss::dow2::NativeLastStandMovieValue;
    const Value confirmArgs[] = {
        Value::Number(2u), Value::Number(g_comp.owner.token), Value::Number(g_comp.view.nativeItem),
        Value::Number(priorLevel), Value::Number(event.level)
    };
    if (!lss::dow2::InvokeNativeHeroMovie(g_base, g_comp.view, "Receive_ConfirmLssHeroLevel",
                                          confirmArgs, ARRAYSIZE(confirmArgs))) {
        g_editorDraft.RollbackLevelAfterPublishFailure(priorLevel);
        g_comp.needsRepublish = true;
        return;
    }

    g_comp.presentedLevel = event.level;
    g_comp.nextReward = {};
    g_comp.nextWargearPresented = false;
    g_comp.nextWargearRetryArmed = false;
    g_comp.nextWargearRetryTick = 0u;
    (void)PresentLssCompanionHeroPreview(g_comp.panel, "level_selected");
    TryPresentCompanionNextWargear(draft.heroIndex, event.level);
}

} // namespace

bool LssCompanionHeroEditorActive() {
    return g_comp.active;
}

bool LssCompanionHeroEditorBusy() {
    return g_compInCall;
}

unsigned LssCompanionHeroEditorPanel() {
    return g_comp.panel;
}

unsigned LssCompanionHeroEditorParent() {
    return g_comp.parent;
}

unsigned LssCompanionHeroEditorSlot() {
    return g_comp.slot;
}

unsigned LssCompanionHeroEditorGeneration() {
    return g_comp.generation;
}

unsigned LssCompanionHeroEditorMemberRow() {
    return g_comp.memberRow;
}

unsigned LssCompanionHeroEditorNativeSelection() {
    return g_comp.nativeSelection;
}

unsigned LssCompanionHeroEditorOriginalHostNativeSelection() {
    return g_comp.originalHostNativeSelection;
}

unsigned LssCompanionHeroEditorOriginalHostPbg() {
    return g_comp.originalHostPbg;
}

const lss::dow2::NativeCompanionHeroOwner& LssCompanionHeroEditorOwner() {
    return g_comp.owner;
}

bool OpenLssCompanionHeroEditor(unsigned parent, unsigned slot, unsigned requestedHero,
                                const LssSessionStateV1* currentState, bool resumeExistingDraft) {
    const auto& preview = NativeLobbyPreviewBindings();
    const DWORD uiThread = NativeEngineThreadId();
    if (g_comp.active || g_compInCall || LssHostHeroEditorActive() ||
        NativeHostInventorySessionActive() || NativeCompanionInventorySessionActive() ||
        !NativeLobbyHeroClickBindings().companionStage ||
        slot >= 2u || (requestedHero >= lss::kHeroCount && requestedHero != 9u) ||
        !currentState || !uiThread || GetCurrentThreadId() != uiThread ||
        !VerifiedStandaloneGameImage() ||
        parent != preview.lobbyMode.PopulatedForm() || preview.lobbyMode.PopulateAl() != 1 ||
        !ReadableRange(parent, sizeof(unsigned)) || *(const unsigned*)parent != FormVtableExpected() ||
        !DetachedAiDraftStateValid(currentState, slot, currentState->generation)) {
        return false;
    }

    lss::dow2::NativeLastStandLobbyMovie lobby = {};
    if (!lss::dow2::ReadCurrentNativeLastStandLobbyMovie(g_base, &lobby) ||
        static_cast<unsigned>(reinterpret_cast<uintptr_t>(lobby.form)) != parent) {
        return false;
    }

    LssSessionStateV1 entryState = {};
    if (resumeExistingDraft) {
        const auto& draft = g_editorDraft.Current();
        if (!draft.active || draft.stage != 1u || draft.slot != slot ||
            draft.generation != currentState->generation || !DetachedAiDraftMatches(&draft, currentState)) {
            return false;
        }
    } else {
        if (!PrepareNativeAiHeroEntry(parent, slot, currentState, &entryState)) return false;
        currentState = &entryState;
        const wchar_t* labels[kSlotLevelItemCount] = {};
        if (!CopyPopulatedLevelControlLabels(parent, slot, labels, kSlotLevelItemCount)) return false;
        if (!BeginDetachedAiHeroDraft(parent, slot, currentState->generation, currentState)) return false;
    }

    const unsigned token = NextLssHeroEditorOwner();
    if (!token) {
        if (!resumeExistingDraft) ClearDetachedAiDraft();
        return false;
    }

    const lss::dow2::NativeCompanionHeroOwner owner = {lobby, uiThread, currentState->generation, token};
    const auto bindArg = lss::dow2::NativeLastStandMovieValue::Number(token);
    if (!lss::dow2::InvokeRegisteredCompanionHeroMovie(
            g_base, owner, "Receive_BindLssCompanionHero", &bindArg, 1u)) {
        if (!resumeExistingDraft) ClearDetachedAiDraft();
        return false;
    }

    const lss::ScopedBoolFlag call(g_compInCall);
    lss::dow2::NativeHeroMovieView view = {};
    {
        const ScopedLssHostRestoreBypass bypass;
        if (!lss::dow2::OpenNativeCompanionHeroPanel(g_base, owner, &view)) {
            (void)lss::dow2::CloseNativeCompanionHeroPanel(g_base, owner);
            (void)lss::dow2::InvokeRegisteredCompanionHeroMovie(
                g_base, owner, "Receive_UnbindLssCompanionHero", &bindArg, 1u);
            if (!resumeExistingDraft) ClearDetachedAiDraft();
            return false;
        }
    }

    g_comp = {};
    g_comp.active = true;
    g_comp.parent = parent;
    g_comp.panel = static_cast<unsigned>(reinterpret_cast<uintptr_t>(view.panel));
    g_comp.slot = slot;
    g_comp.generation = owner.generation;
    g_comp.memberRow = view.memberRow;
    g_comp.nativeSelection = view.nativeItem;
    g_comp.originalHostNativeSelection = view.nativeItem;
    g_comp.owner = owner;
    g_comp.view = view;

    const auto& roster = LssHeroRosterBinding().roster;
    if (!SyncLssHeroRosterFromNative(owner.generation)) {
        CloseAndDiscardDraft();
        return false;
    }
    const int originalCanonical = LssHeroCanonicalForNativeIndex(view.nativeItem, owner.generation);
    if (originalCanonical >= 0 && originalCanonical < static_cast<int>(lss::kHeroCount)) {
        g_comp.originalHostPbg = roster.Pbg(static_cast<unsigned>(originalCanonical));
    }

    if (!BindLssCompanionPaint(g_comp.panel, owner.generation)) {
        CloseAndDiscardDraft();
        return false;
    }

    unsigned targetHero = g_editorDraft.Current().heroIndex;
    unsigned targetNativeItem = 0u;
    if (targetHero < lss::kHeroCount) {
        targetNativeItem = roster.NativeIndex(targetHero);
    } else if (targetHero == 9u) {
        const int firstCanonical = LssHeroCanonicalForNativeIndex(0u, owner.generation);
        if (firstCanonical < 0 || firstCanonical >= static_cast<int>(lss::kHeroCount) ||
            !ApplyDetachedAiHeroStageEvent(g_comp.panel, slot, owner.generation, 2u,
                                           static_cast<unsigned>(firstCanonical), currentState)) {
            CloseAndDiscardDraft();
            return false;
        }
        targetHero = static_cast<unsigned>(firstCanonical);
        targetNativeItem = 0u;
    } else {
        CloseAndDiscardDraft();
        return false;
    }

    const unsigned heroPbg = roster.Pbg(targetHero);
    if (!heroPbg || targetNativeItem >= kHeroSelectionRosterCount) {
        CloseAndDiscardDraft();
        return false;
    }

    if (view.nativeItem != targetNativeItem) {
        const ScopedLssCompanionPaintSync sync;
        const ScopedLssHostRestoreBypass bypass;
        if (!lss::dow2::SelectNativeCompanionHero(g_base, owner, targetNativeItem, heroPbg, &view)) {
            CloseAndDiscardDraft();
            return false;
        }
        g_comp.view = view;
        g_comp.memberRow = view.memberRow;
        g_comp.nativeSelection = view.nativeItem;
    }

    if (!EnsureLssHeroEquipmentProbe() ||
        !lss::dow2::BindNativeHeroEditorCallbacks(g_base, view.panel, &OnCompanionHeroCallback, nullptr) ||
        !lss::dow2::BindNativeCompanionCancelCallback(g_base, view.panel, &OnCompanionCancelCallback) ||
        !PresentLssCompanionHeroPreview(g_comp.panel, "initial")) {
        CloseAndDiscardDraft();
        return false;
    }

    const unsigned level = g_editorDraft.Current().level;
    if (PublishCompanionHeroLevel(g_comp.view, owner.token, parent, slot, targetHero, level)) {
        g_comp.presentedHero = targetHero;
        g_comp.presentedLevel = level;
        g_comp.needsRepublish = false;
        TryPresentCompanionNextWargear(targetHero, level);
    } else {
        g_comp.needsRepublish = true;
    }

    if (lss::runtime::LastStandDiagnostics().ShouldLog()) {
        LogToRuntime("LSS_UI LSS_COMPANION_HERO open slot=%u owner=%u generation=%u hero=%u level=%u resume=%u",
                     slot + 1u, owner.token, owner.generation, targetHero, level,
                     resumeExistingDraft ? 1u : 0u);
    }
    return true;
}

bool CloseLssCompanionHeroEditorKeepDraft() {
    if (!g_comp.active) return false;
    const DWORD uiThread = NativeEngineThreadId();
    if (!uiThread || GetCurrentThreadId() != uiThread) return false;
    bool movieUnbound = false;
    const bool closed = ReleaseCompanionPanel(&movieUnbound);
    g_comp = {};
    return closed;
}

void RefreshLssCompanionHeroEditor() {
    if (!g_comp.active || g_compInCall) return;
    const DWORD uiThread = NativeEngineThreadId();
    if (!g_installed || !VerifiedStandaloneGameImage() || !uiThread || GetCurrentThreadId() != uiThread)
        return;

    const lss::ScopedBoolFlag call(g_compInCall);
    const auto& draft = g_editorDraft.Current();
    LssSessionStateV1 state = {};
    const bool editableAi = UnifiedUiInputEnabled() && ReadSessionSnapshot(&state) &&
        state.phase == LSS_SESSION_EDITABLE && state.global_mode == LSS_MODE_AI &&
        state.generation == g_comp.generation &&
        DetachedAiDraftStateValid(&state, g_comp.slot, g_comp.generation) &&
        CanEditLssCompanionSeat(g_comp.slot, state) &&
        draft.active && draft.stage == 1u && draft.slot == g_comp.slot &&
        draft.generation == g_comp.generation && DetachedAiDraftMatches(&draft, &state);

    if (!editableAi || g_comp.pendingCancel) {
        CloseAndDiscardDraft();
        return;
    }

    if (g_comp.pendingReady) {
        g_comp.pendingReady = false;
        HideCompanionRewardTooltip();
        (void)CaptureLssCompanionCurrentPaint(g_comp.panel);
        if (!OpenNativeCompanionDetachedInventory(g_comp.panel)) {
            if (!lss::dow2::IsOwnedNativeCompanionHeroSelection(g_base, g_comp.owner, g_comp.view)) {
                CloseAndDiscardDraft();
            }
        }
        return;
    }

    lss::dow2::NativeHeroMovieView current = {};
    if (!lss::dow2::ReadCurrentNativeHeroSelection(g_base, &current) ||
        !lss::dow2::IsOwnedNativeCompanionHeroSelection(g_base, g_comp.owner, current)) {
        if (!ReadableRange(g_comp.panel + 0x7Eu, 1u) ||
            *(const unsigned char*)(g_comp.panel + 0x7Eu) == 0u) {
            CloseAndDiscardDraft();
        }
        return;
    }

    if (current.nativeItem != g_comp.view.nativeItem) {
        HideCompanionRewardTooltip();
        if (!SyncLssHeroRosterFromNative(g_comp.generation)) {
            CloseAndDiscardDraft();
            return;
        }
        const int canonicalInt = LssHeroCanonicalForNativeIndex(current.nativeItem, g_comp.generation);
        if (canonicalInt < 0 || canonicalInt >= static_cast<int>(lss::kHeroCount)) {
            CloseAndDiscardDraft();
            return;
        }
        g_comp.view = current;
        g_comp.memberRow = current.memberRow;
        g_comp.nativeSelection = current.nativeItem;
        if (!ApplyDetachedAiHeroStageEvent(g_comp.panel, g_comp.slot, g_comp.generation, 2u,
                                           static_cast<unsigned>(canonicalInt), &state)) {
            CloseAndDiscardDraft();
            return;
        }
        g_comp.nextReward = {};
        g_comp.nextWargearPresented = false;
        g_comp.nextWargearRetryArmed = false;
        g_comp.nextWargearRetryTick = 0u;
        g_comp.needsRepublish = true;
        if (!PresentLssCompanionHeroPreview(g_comp.panel, "hero_selection")) {
            CloseAndDiscardDraft();
            return;
        }
    }

    const unsigned currentHero = g_editorDraft.Current().heroIndex;
    const unsigned currentLevel = g_editorDraft.Current().level;
    if (g_comp.needsRepublish || g_comp.presentedHero != currentHero ||
        g_comp.presentedLevel != currentLevel) {
        if (PublishCompanionHeroLevel(g_comp.view, g_comp.owner.token, g_comp.parent,
                                      g_comp.slot, currentHero, currentLevel)) {
            g_comp.presentedHero = currentHero;
            g_comp.presentedLevel = currentLevel;
            g_comp.needsRepublish = false;
            g_comp.nextReward = {};
            g_comp.nextWargearPresented = false;
            g_comp.nextWargearRetryArmed = false;
            g_comp.nextWargearRetryTick = 0u;
            TryPresentCompanionNextWargear(currentHero, currentLevel);
        }
        return;
    }

    TryPresentCompanionNextWargear(currentHero, currentLevel);
}

void ResetLssCompanionHeroEditor() {
    CloseAndDiscardDraft();
}

} // namespace lss::ui
