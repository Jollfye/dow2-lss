#include "lss_host_hero_editor.h"

#include <string.h>
#include <windows.h>

#include "../../../../adapters/dow2/runtime/services/diagnostics_sink.h"
#include "../../../../adapters/dow2/ui/controls/level_control_bridge.h"
#include "../../../../adapters/dow2/ui/hero_selection/callbacks/hero_callback_binding.h"
#include "../../../../adapters/dow2/ui/hero_selection/roster/hero_selection_roster_identity.h"
#include "../../../../adapters/dow2/ui/hero_selection/callbacks/native_hero_movie_callbacks.h"
#include "../../../../adapters/dow2/ui/hero_selection/preview/native_last_stand_preview_paint.h"
#include "../../../../adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_wargear.h"
#include "../../../../core/editor/editor_draft.h"
#include "../../../../core/session/session_state.h"
#include "../../../../ui/controls/level_control_labels.h"
#include "../../../../utils/scoped_bool_flag.h"
#include "../../lobby/lifecycle/native_lobby_lifecycle.h"
#include "../../lobby/controls/lss_lobby_callbacks.h"
#include "../../runtime/game_image/native_game_image.h"
#include "../../runtime/game_image/native_runtime_access.h"
#include "../../wargear/sessions/native_companion_inventory_session.h"
#include "../../wargear/sessions/native_host_inventory_session.h"
#include "../../wargear/sessions/native_host_loadout.h"
#include "../companion/lss_companion_hero_editor.h"
#include "../roster/lss_hero_roster.h"
#include "../preview/lss_hero_preview.h"
#include "native_host_hero_access.h"
#include "native_host_stock_snapshot.h"

namespace lss::ui {

const HostNativeEditorPorts& LssHostEditorPorts();
const wchar_t* const* LssHostPreparedLevelLabels(bool* readyOut);
extern EditorDraftOwner& g_editorDraft;

namespace {

constexpr DWORD kHostNextWargearRetryMs = 1000u;
constexpr DWORD kHostInventoryHandoffTimeoutMs = 5000u;

struct HostHeroEditorState {
    bool inCall;
    bool callbacksBound;
    bool readyForInventory;
    bool inventorySeen;
    bool needRepublish;
    bool nextWargearPresented;
    bool nextWargearRetryArmed;
    DWORD readyTick;
    DWORD nextWargearRetryTick;
    void* panel;
    lss::dow2::NativeHeroMovieView view;
    unsigned displayOwner;
    unsigned presentedHero;
    unsigned presentedLevel;
    unsigned actualLevel;
    lss::dow2::NativeLastStandReward nextReward;
    lss::dow2::NativeLastStandWargearTooltip tooltip;
};

HostHeroEditorState g_host = {};
unsigned g_hostOpenSerial = 0u;

void BumpHostOpenSerial() {
    ++g_hostOpenSerial;
    if (!g_hostOpenSerial) ++g_hostOpenSerial;
}

void HideRewardTooltip() {
    if (g_base) lss::dow2::HideNativeLastStandWargearTooltip(g_base, &g_host.tooltip);
    g_host.tooltip = {};
}

void ClearMovieLevelOwner(const lss::dow2::NativeHeroMovieView& view, unsigned displayOwner) {
    if (!displayOwner || !view.panel || !lss::dow2::IsInitializedNativeHeroMoviePanel(g_base, view.panel))
        return;
    const auto arg = lss::dow2::NativeLastStandMovieValue::Number(displayOwner);
    (void)lss::dow2::InvokeNativeHeroMovie(g_base, view, "Receive_ClearLssHeroLevel", &arg, 1u);
}

void ClearLocalUiState(bool clearMovie) {
    HideRewardTooltip();
    if (clearMovie && g_host.callbacksBound)
        ClearMovieLevelOwner(g_host.view, g_host.displayOwner);
    if (g_host.panel) lss::dow2::ClearNativeHeroEditorCallbacks(g_host.panel);
    g_host.callbacksBound = false;
    g_host.readyForInventory = false;
    g_host.inventorySeen = false;
    g_host.needRepublish = false;
    g_host.nextWargearPresented = false;
    g_host.nextWargearRetryArmed = false;
    g_host.readyTick = 0u;
    g_host.nextWargearRetryTick = 0u;
    g_host.panel = nullptr;
    g_host.view = {};
    g_host.displayOwner = 0u;
    g_host.presentedHero = 0u;
    g_host.presentedLevel = 0u;
    g_host.actualLevel = 0u;
    g_host.nextReward = {};
}

void RetireHostEditor(bool clearMovie = true) {
    auto& editor = LssHostEditorInstance();
    ClearLocalUiState(clearMovie);
    if (editor.active()) {
        const char* why = nullptr;
        (void)editor.CancelOrClose(&why);
    }
}

void CopyLevelLabels(unsigned parent, const wchar_t* labels[kSlotLevelItemCount]) {
    if (CopySharedLevelControlLabels(parent, labels, kSlotLevelItemCount)) return;
    bool preparedReady = false;
    const wchar_t* const* prepared = LssHostPreparedLevelLabels(&preparedReady);
    if (preparedReady && prepared) {
        memcpy(labels, prepared, sizeof(const wchar_t*) * kSlotLevelItemCount);
        return;
    }
    for (unsigned index = 0u; index < kSlotLevelItemCount; ++index)
        labels[index] = kSlotLevelLabels[index];
}

bool PublishHostHeroLevel(const lss::dow2::NativeHeroMovieView& view, unsigned owner,
                          unsigned canonicalHero, unsigned draftLevel, unsigned actualLevel) {
    const char* blueprint = LssAuthoredHeroBlueprint(canonicalHero);
    if (!blueprint || !owner || !draftLevel || draftLevel > kSlotLevelMax) return false;

    const wchar_t* labels[kSlotLevelItemCount] = {};
    CopyLevelLabels(static_cast<unsigned>(reinterpret_cast<uintptr_t>(view.lobby)), labels);

    using Value = lss::dow2::NativeLastStandMovieValue;
    Value args[4u + kSlotLevelItemCount + 2u] = {};
    args[0] = Value::Number(1u);
    args[1] = Value::Number(owner);
    args[2] = Value::Number(view.nativeItem);
    args[3] = Value::Number(draftLevel);
    for (unsigned index = 0u; index < kSlotLevelItemCount; ++index)
        args[4u + index] = Value::Text(labels[index]);
    args[4u + kSlotLevelItemCount] = Value::Text(blueprint);
    unsigned count = 4u + kSlotLevelItemCount + 1u;
    if (actualLevel >= 1u && actualLevel <= LssAuthoredMaximumLevel()) {
        args[count++] = Value::Number(actualLevel);
    }
    return lss::dow2::InvokeNativeHeroMovie(g_base, view, "Receive_SetLssHeroLevel", args, count);
}

void TryPresentNextWargear(const HostNativeEditorIdentity& id, unsigned draftLevel) {
    if (!g_host.callbacksBound || g_host.nextWargearPresented) return;
    if (draftLevel >= LssAuthoredMaximumLevel()) {
        g_host.nextWargearPresented = true;
        g_host.nextReward = {};
        return;
    }
    const DWORD now = GetTickCount();
    if (g_host.nextWargearRetryArmed &&
        static_cast<DWORD>(now - g_host.nextWargearRetryTick) < kHostNextWargearRetryMs) {
        return;
    }
    g_host.nextWargearRetryArmed = true;
    g_host.nextWargearRetryTick = now;

    const char* heroBlueprint = LssAuthoredHeroBlueprint(id.draft.hero);
    const char* rewardBlueprint = FindLssAuthoredNextWargear(heroBlueprint, draftLevel);
    if (!heroBlueprint || !rewardBlueprint) return;

    lss::dow2::NativeLastStandReward reward = {};
    if (!lss::dow2::ReadNativeLastStandReward(g_base, g_host.view, id.heroPbg, draftLevel + 1u,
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
        Value::Number(1u), Value::Number(g_host.displayOwner), Value::Number(g_host.view.nativeItem),
        Value::Number(draftLevel), Value::Text(heroBlueprint), Value::Text(rewardBlueprint),
        Value::Number(reward.itemId), Value::Text(iconUrl)
    };
    if (lss::dow2::InvokeNativeHeroMovie(g_base, g_host.view, "Receive_SetLssHeroNextWargear",
                                         args, ARRAYSIZE(args))) {
        g_host.nextReward = reward;
        g_host.nextWargearPresented = true;
    }
}

void OnHostPaintReady(void* panel) {
    const DWORD uiThread = NativeEngineThreadId();
    if (!g_installed || !VerifiedStandaloneGameImage() || !uiThread || GetCurrentThreadId() != uiThread ||
        !panel || panel != g_host.panel || LssCompanionHeroEditorActive()) {
        return;
    }
    (void)lss::dow2::CaptureNativeLastStandHostPaint(g_base, uiThread, panel);
}

void OnHostHeroCallback(void* panel, const lss::dow2::HeroEditorCallbackEvent& event) {
    auto& editor = LssHostEditorInstance();
    const DWORD uiThread = NativeEngineThreadId();
    if (g_host.inCall || LssHeroPreviewHostBusy() || LssCompanionHeroEditorActive() ||
        NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive() ||
        !uiThread || GetCurrentThreadId() != uiThread || !g_host.callbacksBound ||
        panel != g_host.panel || event.mode != 1u || event.owner != g_host.displayOwner ||
        event.nativeItem != g_host.view.nativeItem || editor.phase() != HOST_NATIVE_HERO) {
        return;
    }
    const lss::ScopedBoolFlag call(g_host.inCall);
    const HostNativeEditorIdentity identity = editor.identity();
    lss::dow2::NativeHeroMovieView current = {};
    if (static_cast<unsigned>(reinterpret_cast<uintptr_t>(panel)) != identity.panel ||
        identity.selectorIndex != event.nativeItem ||
        !NativeHostIdentityMatches(identity) ||
        !lss::dow2::ReadCurrentNativeHeroSelection(g_base, &current) || !(current == g_host.view) ||
        !lss::dow2::IsLocalNativeHeroMemberRow(g_base, current.memberRow)) {
        return;
    }

    if (event.action == lss::dow2::HeroEditorAction::Ready) {
        HideRewardTooltip();
        g_host.readyForInventory = true;
        g_host.inventorySeen = false;
        g_host.readyTick = GetTickCount();
        return;
    }

    if (event.action == lss::dow2::HeroEditorAction::RewardHover) {
        if (!event.show) {
            HideRewardTooltip();
            return;
        }
        if (event.level == g_host.presentedLevel && event.level < LssAuthoredMaximumLevel() &&
            g_host.nextWargearPresented && event.rewardId == g_host.nextReward.itemId) {
            (void)lss::dow2::ShowNativeLastStandRewardTooltip(
                g_base, g_host.view, identity.heroPbg, event.level + 1u,
                g_host.nextReward, &g_host.tooltip);
        }
        return;
    }

    if (event.action != lss::dow2::HeroEditorAction::LevelSelected) return;
    lss::HostHeroProfile currentProfile = {};
    if (!editor.CopyCurrent(identity, &currentProfile, nullptr) ||
        event.previousLevel != currentProfile.level ||
        event.level == currentProfile.level) {
        return;
    }

    HideRewardTooltip();
    const char* why = nullptr;
    if (!editor.SetLevel(identity, event.level, &why)) {
        if (!editor.active() || !editor.CopyCurrent(identity, &currentProfile, nullptr) ||
            !PublishHostHeroLevel(g_host.view, g_host.displayOwner, identity.draft.hero,
                                  currentProfile.level, g_host.actualLevel)) {
            RetireHostEditor(true);
        }
        return;
    }

    using Value = lss::dow2::NativeLastStandMovieValue;
    const Value confirmArgs[] = {
        Value::Number(1u), Value::Number(g_host.displayOwner), Value::Number(g_host.view.nativeItem),
        Value::Number(event.previousLevel), Value::Number(event.level)
    };
    if (!lss::dow2::InvokeNativeHeroMovie(g_base, g_host.view, "Receive_ConfirmLssHeroLevel",
                                          confirmArgs, ARRAYSIZE(confirmArgs))) {
        g_host.needRepublish = true;
        return;
    }

    g_host.presentedLevel = event.level;
    g_host.nextReward = {};
    g_host.nextWargearPresented = false;
    g_host.nextWargearRetryArmed = false;
    g_host.nextWargearRetryTick = 0u;
    TryPresentNextWargear(identity, event.level);
    (void)RefreshLssHostHeroEquipmentPreview(identity, "level_selected");
}

} // namespace

bool LssHostHeroEditorActive() {
    return LssHostEditorInstance().active() || g_host.callbacksBound;
}

unsigned LssHostOpenSerial() {
    return g_hostOpenSerial;
}

bool NativeHostIdentityMatches(const HostNativeEditorIdentity& identity) {
    const auto& editor = LssHostEditorInstance();
    const DWORD uiThread = NativeEngineThreadId();
    return editor.active() && uiThread && GetCurrentThreadId() == uiThread &&
        identity.ownerToken != 0u && SameHostNativeEditorIdentity(identity, editor.identity());
}

bool LssHostHeroCleanup(void*, const HostNativeEditorIdentity& id, HostNativeEditorCleanup kind,
                        const char** why) {
    if (LssHeroPreviewHostBusy()) {
        if (why) *why = "host_hero_preview_in_flight";
        return false;
    }
    if (kind != HOST_NATIVE_CLEANUP_ALL || !NativeHostIdentityMatches(id)) {
        if (why) *why = "host_hero_cleanup_identity";
        return false;
    }
    HideRewardTooltip();
    if (g_host.callbacksBound && g_host.panel == reinterpret_cast<void*>(static_cast<ULONG_PTR>(id.panel))) {
        ClearMovieLevelOwner(g_host.view, g_host.displayOwner);
        lss::dow2::ClearNativeHeroEditorCallbacks(g_host.panel);
    }
    if (ReadableRange(id.panel + 0x7Eu, 1u) && *(const unsigned char*)(id.panel + 0x7Eu) == 1u) {
        (void)HideLssNativeHeroPanel(id.panel);
    }
    g_host.callbacksBound = false;
    g_host.readyForInventory = false;
    g_host.inventorySeen = false;
    g_host.needRepublish = false;
    g_host.nextWargearPresented = false;
    g_host.nextWargearRetryArmed = false;
    g_host.readyTick = 0u;
    g_host.nextWargearRetryTick = 0u;
    g_host.panel = nullptr;
    g_host.view = {};
    g_host.displayOwner = 0u;
    g_host.presentedHero = 0u;
    g_host.presentedLevel = 0u;
    g_host.actualLevel = 0u;
    g_host.nextReward = {};
    if (why) *why = "host_hero_cleanup_complete";
    return true;
}

void RepublishLssHostHeroAfterInventoryBack() {
    g_host.readyForInventory = false;
    g_host.inventorySeen = false;
    g_host.needRepublish = true;
    g_host.nextWargearPresented = false;
    g_host.nextWargearRetryArmed = false;
    g_host.nextWargearRetryTick = 0u;
}

void RefreshLssHostHeroEditor() {
    if (g_host.inCall || LssHeroPreviewHostBusy()) return;
    const DWORD uiThread = NativeEngineThreadId();
    if (!g_installed || !VerifiedStandaloneGameImage() || !uiThread || GetCurrentThreadId() != uiThread)
        return;

    const lss::ScopedBoolFlag call(g_host.inCall);
    auto& editor = LssHostEditorInstance();

    if (LssCompanionHeroEditorActive() || NativeCompanionInventorySessionActive() ||
        g_editorDraft.Current().active) {
        if (editor.active() || g_host.callbacksBound) RetireHostEditor(false);
        return;
    }

    LssSessionStateV1 session = {};
    const bool editableLocal = UnifiedUiInputEnabled() && ReadSessionSnapshot(&session) &&
        session.phase == LSS_SESSION_EDITABLE && session.start_kind == LSS_START_NONE &&
        (session.global_mode == LSS_MODE_SOLO || session.global_mode == LSS_MODE_AI) &&
        !NativeLobbyLifecycleBindings().inHandler;

    if (NativeHostInventorySessionActive()) {
        g_host.inventorySeen = true;
        HideRewardTooltip();
        return;
    }

    lss::dow2::NativeHeroMovieView current = {};
    const bool heroVisible = editableLocal &&
        lss::dow2::ReadCurrentNativeHeroSelection(g_base, &current) &&
        lss::dow2::IsLocalNativeHeroMemberRow(g_base, current.memberRow) &&
        HostHeroAccessPorts().lobbyReady(static_cast<unsigned>(reinterpret_cast<uintptr_t>(current.lobby)));

    if (!heroVisible) {
        if (editableLocal && editor.active() && g_host.readyForInventory && !g_host.inventorySeen &&
            static_cast<DWORD>(GetTickCount() - g_host.readyTick) < kHostInventoryHandoffTimeoutMs) {
            return;
        }
        if (editor.active() || g_host.callbacksBound) RetireHostEditor(true);
        return;
    }

    g_host.readyForInventory = false;
    g_host.inventorySeen = false;

    if (!SyncLssHeroRosterFromNative(session.generation)) return;
    const int canonicalInt = LssHeroCanonicalForNativeIndex(current.nativeItem, session.generation);
    if (canonicalInt < 0 || canonicalInt >= static_cast<int>(lss::kHeroCount)) return;
    const unsigned hero = static_cast<unsigned>(canonicalInt);

    unsigned heroPbg = 0u;
    unsigned actualLevel = 0u;
    if (!LssHeroPbgForCanonical(hero, &heroPbg, nullptr) ||
        !lss::dow2::ReadNativeHeroMovieLevel(g_base, current, heroPbg, &actualLevel) ||
        actualLevel < 1u || actualLevel > LssAuthoredMaximumLevel()) {
        return;
    }

    const unsigned parent = static_cast<unsigned>(reinterpret_cast<uintptr_t>(current.lobby));
    const unsigned panel = static_cast<unsigned>(reinterpret_cast<uintptr_t>(current.panel));

    if (editor.active()) {
        const auto& activeId = editor.identity();
        if (activeId.parent != parent || activeId.panel != panel ||
            activeId.draft.mode != static_cast<LssGlobalModeV1>(session.global_mode) ||
            activeId.draft.generation != session.generation) {
            RetireHostEditor(true);
        }
    }

    HostNativeEditorIdentity candidate = {};
    candidate.parent = parent;
    candidate.panel = panel;
    candidate.draft.mode = static_cast<LssGlobalModeV1>(session.global_mode);
    candidate.draft.generation = session.generation;
    candidate.draft.hero = hero;
    candidate.ownerToken = editor.active() ? editor.identity().ownerToken : NextLssHeroEditorOwner();
    candidate.selectorIndex = current.nativeItem;
    candidate.heroPbg = heroPbg;
    if (!candidate.ownerToken) return;

    const char* why = nullptr;
    bool newlyPresented = false;
    if (!editor.active()) {
        g_nativeHostProfileContext.identity = candidate;
        if (!editor.Begin(candidate, LssHostEditorPorts(), &why)) {
            if (editor.active()) RetireHostEditor(true);
            return;
        }
        BumpHostOpenSerial();
        newlyPresented = true;
    } else if (!SameHostNativeEditorIdentity(editor.identity(), candidate)) {
        HideRewardTooltip();
        g_nativeHostProfileContext.identity = candidate;
        if (!editor.SelectAfterStock(candidate, &why)) {
            RetireHostEditor(true);
            return;
        }
        newlyPresented = true;
    }

    lss::HostHeroProfile profile = {};
    if (!editor.CopyCurrent(candidate, &profile, &why) ||
        !lss::dow2::BindNativeHeroEditorCallbacks(g_base, current.panel, &OnHostHeroCallback, &OnHostPaintReady)) {
        RetireHostEditor(true);
        return;
    }

    const bool mustPublish = newlyPresented || !g_host.callbacksBound || g_host.needRepublish ||
        !(g_host.view == current) || g_host.presentedHero != hero ||
        g_host.presentedLevel != profile.level || g_host.actualLevel != actualLevel;
    if (mustPublish) {
        const unsigned nextDisplayOwner = NextLssHeroEditorOwner();
        if (!nextDisplayOwner ||
            !PublishHostHeroLevel(current, nextDisplayOwner, hero, profile.level, actualLevel)) {
            return;
        }
        g_host.callbacksBound = true;
        g_host.panel = current.panel;
        g_host.view = current;
        g_host.displayOwner = nextDisplayOwner;
        g_host.presentedHero = hero;
        g_host.presentedLevel = profile.level;
        g_host.actualLevel = actualLevel;
        g_host.needRepublish = false;
        g_host.nextReward = {};
        g_host.nextWargearPresented = false;
        g_host.nextWargearRetryArmed = false;
        g_host.nextWargearRetryTick = 0u;
        TryPresentNextWargear(candidate, profile.level);
        (void)RefreshLssHostHeroEquipmentPreview(candidate, newlyPresented ? "open_or_hero" : "republish");
        if (lss::runtime::LastStandDiagnostics().ShouldLog()) {
            LogToRuntime("LSS_UI LSS_HOST_HERO owner=%u mode=%u generation=%u hero=%u level=%u actual=%u",
                         nextDisplayOwner, static_cast<unsigned>(candidate.draft.mode),
                         candidate.draft.generation, hero, profile.level, actualLevel);
        }
        return;
    }

    TryPresentNextWargear(candidate, profile.level);
}

void ResetLssHostHeroEditor() {
    RetireHostEditor(true);
}

} // namespace lss::ui
