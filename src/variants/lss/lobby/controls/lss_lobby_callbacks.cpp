#include "lss_lobby_callbacks.h"

#include "../../../../adapters/dow2/runtime/services/diagnostics_sink.h"
#include "../../../../adapters/dow2/ui/controls/level_control_bridge.h"
#include "../../../../adapters/dow2/ui/hero_selection/callbacks/native_hero_movie_callbacks.h"
#include "../../../../adapters/dow2/ui/lobby/controls/last_stand_lobby_callbacks.h"
#include "../../../../adapters/dow2/ui/lobby/controls/last_stand_lobby_view.h"
#include "../../../../adapters/dow2/ui/lobby/lobby_sync_controller.h"
#include "../../../../adapters/dow2/ui/lobby/start/lobby_local_start_countdown.h"
#include "../../../../core/model/heroes/hero_identity.h"
#include "../../../../core/network/lobby_invite_link.h"
#include "../../../../core/session/profiles/host_profile_projection.h"
#include "../../../../core/session/session_coordinator.h"
#include "../../../../storage/config/lobby_invite_base_url.h"
#include "../../../../ui/lobby/guest_lobby_projection.h"
#include "../../../../ui/lobby/lobby_invite_ui_state.h"
#include "../../../../utils/scoped_bool_flag.h"
#include "../../hero_selection/companion/lss_companion_hero_editor.h"
#include "../../hero_selection/host/lss_host_hero_editor.h"
#include "../../runtime/hooks/native_last_stand_installation.h"
#include "../../runtime/game_image/native_runtime_access.h"
#include "../../runtime/native_settings.h"
#include "../../wargear/sessions/native_companion_inventory_session.h"
#include "../../wargear/sessions/native_host_inventory_session.h"
#include "../lifecycle/native_lobby_lifecycle.h"
#include "../party/native_lobby_loadout.h"
#include "../party/native_lobby_preview.h"
#include "../start/native_local_start.h"
#include "native_lobby_localization.h"
#if !defined(LSS_LOCAL_PLAY_ONLY)
#include "../../../../adapters/dow2/network/lobby_invite_ipc_server.h"
#include "../../../../adapters/dow2/network/open_party_sync.h"
#include "../../../../adapters/dow2/network/online_compatibility_identity.h"
#endif
#include <windows.h>
#include <string.h>

namespace lss::ui {

extern SessionCoordinator g_sessionCoordinator;

CompanionSlotControls g_companionSlotControls;
CompanionKindPersistence g_companionKindPersistence;
LobbyModeSelection g_lobbyModeSelection;
unsigned g_populates = 0u;
unsigned g_selects = 0u;
unsigned g_slotPopulates[2] = {0u, 0u};
unsigned g_slotSelects[2] = {0u, 0u};
unsigned g_slotGets = 0u;
unsigned g_slotCompositionRejects = 0u;
unsigned g_missing = 0u;
unsigned g_lastRead = 0xFFFFFFFFu;
unsigned g_frozenAiReadbackLoggedGeneration = 0xFFFFFFFFu;
unsigned g_gets = 0u;
unsigned g_picks = 0u;
const char* g_modeSrc = "default";
const char* g_stateSource = "default";
unsigned g_persistedMode = 0xFFFFFFFFu;
char g_stateSourceWhy[96] = "initial interface defaults";

namespace {

#define LSS_UI_PREPARE_LOG() lss::runtime::LastStandDiagnostics().ShouldLog()
#define Log(...) do { if (LSS_UI_PREPARE_LOG()) LogToRuntime(__VA_ARGS__); } while (0)

enum class ControlInvokeOutcome { InvokedOk, WaitForMovie, Failed };

lss::dow2::NativeLastStandLobbyMovie g_boundLobbyMovie = {};
bool g_lobbyCallbacksBound[7] = {};
unsigned g_boundPartyForm = 0u;
bool g_partyCallbacksBound[2] = {};
lss::dow2::NativeLastStandLobbyMovie g_routedLobbyMovie = {};
bool g_routedLobbyValid = false;
bool g_routedVanillaAllowed = false;
unsigned g_routedPartyForm = 0u;
bool g_routedPartyInviteAllowed = false;
unsigned g_hiddenGuestReadyForm = 0u;
lss::dow2::LobbySyncState g_lobbySyncState = {};
unsigned g_localSyncPaintForm = 0u;
bool g_localSyncPaintValid = false;
lss::LocalHostPaint g_localSyncPaint = {};
lss::ui::LobbyCopyLinkCopiedTracker g_copyLinkCopiedTracker = {};
lss::dow2::NativeLastStandLobbyMovie g_copyLinkTextMovie = {};
bool g_copyLinkTextPushed = false;
lss::dow2::NativeLastStandLobbyMovie g_copyLinkStateMovie = {};
bool g_copyLinkStatePushed = false;
bool g_lastCopyLinkShow1 = false;
bool g_lastCopyLinkShow2 = false;
bool g_lastCopyLinkCopied1 = false;
bool g_lastCopyLinkCopied2 = false;
uint32_t g_lastCopyLinkPartyLobbyId = 0u;
unsigned g_lastCopyLinkPartyMembers = 0u;
bool g_callbackDispatching = false;
unsigned g_slotDiagLastItems[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};
unsigned g_slotDiagLastForm = 0u;
bool g_waitLogged = false;
LONG g_blockedItemClickEvents = 0;
unsigned g_globalModeMaskForm = 0u;
bool g_globalSoloEnabled = true;
bool g_globalAiEnabled = true;
unsigned g_lastHostModeSynced = 0xFFFFFFFFu;
unsigned g_lastHostMemberCountSynced = 0u;
#if !defined(LSS_LOCAL_PLAY_ONLY)
bool g_pendingEditableRefreshAfterEditor = false;
bool g_hasDeferredHostSlotsSynced = false;
lss::open_sync::HostLobbySlotsSnapshot g_lastDeferredHostSlotsSynced = {};
#endif

bool ResolveLiveLobbyMovie(unsigned form, lss::dow2::NativeLastStandLobbyMovie* out) {
    if (!form || !out || !g_base) return false;
    lss::dow2::NativeLastStandLobbyMovie current = {};
    if (!lss::dow2::ReadCurrentNativeLastStandLobbyMovie(g_base, &current)) return false;
    if (reinterpret_cast<unsigned>(current.form) != form) return false;
    *out = current;
    return true;
}

void SyncGuestCompanionReadyMark(unsigned imageBase, unsigned partyForm,
                                const GuestLobbyViewInput& input, const GuestLobbyViewProjection& view) {
    // The joined human occupies the middle party row in either OPEN layout.
    const unsigned companion = view.swapRows ? 0u : 1u;
    const auto& slots = view.mirroredSession.slots;
    const bool hide = input.memberCount == 2u && view.guestReadOnly && view.desiredMode == LSS_MODE_AI &&
        slots[1u - companion].kind == LSS_SLOT_OPEN && slots[companion].kind == LSS_SLOT_AI_CUSTOM &&
        !view.mirroredCustomReady[companion];
    const bool wasHidden = g_hiddenGuestReadyForm == partyForm;
    if (!hide && !wasHidden) return;
    if (hide && wasHidden && g_routedPartyForm == partyForm) return;

    // InitPlayer repaints visibility from isInvite on every native row update. The
    // selected glyph's alpha survives that redraw while leaving native visibility in charge.
    using Value = lss::dow2::NativeLastStandMovieValue;
    const Value args[] = {Value::Text("party_mc.party_member_03_mc.ready_mc.selected"),
                          Value::Number(hide ? 0.0 : 1.0)};
    if (lss::dow2::InvokeNativeLastStandPartyMovie(imageBase, partyForm, "Receive_SetMovieClipAlpha", args, 2u))
        g_hiddenGuestReadyForm = hide ? partyForm : 0u;
}

ControlInvokeOutcome PopulateMovieDropDown(unsigned form, unsigned index, const wchar_t* caption,
                                           const lss::dow2::LobbyDropdownOption* options,
                                           unsigned optionCount) {
    lss::dow2::NativeLastStandLobbyMovie lobby = {};
    if (!ResolveLiveLobbyMovie(form, &lobby) || !options || !optionCount ||
        optionCount > lss::dow2::kMaxLobbyDropdownOptions) {
        return ControlInvokeOutcome::Failed;
    }
    lss::dow2::NativeLastStandMovieValue args[2u + lss::dow2::kMaxLobbyDropdownOptions * 2u] = {};
    args[0] = lss::dow2::NativeLastStandMovieValue::Number(index);
    args[1] = lss::dow2::NativeLastStandMovieValue::Text(caption ? caption : L"");
    for (unsigned i = 0u; i < optionCount; ++i) {
        if (!options[i].label) return ControlInvokeOutcome::Failed;
        args[2u + i * 2u] = lss::dow2::NativeLastStandMovieValue::Text(options[i].label);
        args[3u + i * 2u] = lss::dow2::NativeLastStandMovieValue::Boolean(options[i].enabled);
    }
    for (unsigned attempt = 0u; attempt < 2u; ++attempt) {
        lss::dow2::NativeLastStandMovieValue result = {};
        if (!lss::dow2::InvokeNativeLastStandLobbyMovieResult(
                g_base, lobby, "Receive_PopulateDropDownListEx", args, 2u + optionCount * 2u, &result)) {
            return ControlInvokeOutcome::Failed;
        }
        if (result.type != lss::dow2::NativeLastStandMovieValue::Type::Boolean || result.value.bits != 0u) {
            return ControlInvokeOutcome::InvokedOk;
        }
        if (attempt != 0u || index == 0u) break;
        const bool allowUnpopulatedMap = IsNativeLastStandPartyGuest();
        if (allowUnpopulatedMap) {
            if (!lss::dow2::ReadCurrentNativeLastStandPartyForm(g_base)) break;
        } else {
            int mapSelection = -1;
            if (!lss::dow2::ReadNativeLastStandLobbyDropDownSelection(g_base, lobby, 0u, &mapSelection) ||
                mapSelection < 0) {
                break;
            }
        }
        lss::dow2::NativeLastStandMovieValue bootstrapArgs[2u + lss::dow2::kMaxLobbyDropdownOptions] = {};
        bootstrapArgs[0] = lss::dow2::NativeLastStandMovieValue::Number(index);
        bootstrapArgs[1] = lss::dow2::NativeLastStandMovieValue::Text(caption ? caption : L"");
        for (unsigned i = 0u; i < optionCount; ++i) {
            bootstrapArgs[2u + i] = lss::dow2::NativeLastStandMovieValue::Text(options[i].label);
        }
        if (!lss::dow2::InvokeNativeLastStandLobbyMovie(
                g_base, lobby, "Receive_PopulateDropDownList", bootstrapArgs, 2u + optionCount)) {
            return ControlInvokeOutcome::Failed;
        }
    }
    return ControlInvokeOutcome::WaitForMovie;
}

ControlInvokeOutcome SelectMovieDropDown(unsigned form, unsigned index, unsigned item) {
    lss::dow2::NativeLastStandLobbyMovie lobby = {};
    if (!ResolveLiveLobbyMovie(form, &lobby)) return ControlInvokeOutcome::Failed;
    const lss::dow2::NativeLastStandMovieValue args[] = {
        lss::dow2::NativeLastStandMovieValue::Number(index),
        lss::dow2::NativeLastStandMovieValue::Number(item),
    };
    lss::dow2::NativeLastStandMovieValue result = {};
    if (!lss::dow2::InvokeNativeLastStandLobbyMovieResult(
            g_base, lobby, "Receive_SetDropDownSelection", args, 2u, &result)) {
        return ControlInvokeOutcome::Failed;
    }
    if (result.type == lss::dow2::NativeLastStandMovieValue::Type::Boolean && result.value.bits == 0u)
        return ControlInvokeOutcome::WaitForMovie;
    return ControlInvokeOutcome::InvokedOk;
}

const char* SlotDiagItemToken(unsigned slot, unsigned item) {
    if (slot >= 2u || item >= kSlotItemCount) return "UNKNOWN_ITEM";
    if (item == 0u) return slot == 0u ? "CAPTION_AI1" : "CAPTION_AI2";
    return item == 1u ? "RANDOM" : (item == 2u ? "CUSTOM" : (item == 3u ? "EMPTY" : "OPEN"));
}

void SlotDiagLogPayload(unsigned slot, const char* stage, const VecIn* vec) {
    if (g_slotDiag != 1u || slot >= 2u || !vec) return;
    const unsigned count = static_cast<unsigned>(vec->end - vec->begin);
    Log("LSS_UI SLOT_DIAG_PAYLOAD stage=%s slot=%u dd_index=%u count=%u",
        stage, slot + 1u, slot + 2u, count);
    for (unsigned i = 0u; i < count && i < kSlotItemCount; ++i) {
        Log("LSS_UI SLOT_DIAG_ITEM stage=%s slot=%u dd_index=%u item=%u text=%s",
            stage, slot + 1u, slot + 2u, i, SlotDiagItemToken(slot, i));
    }
}

void SlotDiagSampleSelection(unsigned form, unsigned slot, const char* stage, bool force) {
    if (g_slotDiag != 1u || slot >= 2u) return;
    if (!g_companionSlotControls.PopulatedFor(form, slot)) {
        Log("LSS_UI SLOT_DIAG_SELECTION stage=%s slot=%u dd_index=%u form=0x%08X populated=0 skipped=1",
            stage, slot + 1u, 2u + slot, form);
        return;
    }
    const unsigned item = CallGetSelectionAt(form, 2u + slot);
    SlotDiagRememberSelection(form, slot, stage, item, force);
}

bool MoviePinsReady() {
    if (!g_testEngine && !NativeRuntimeImageVerified()) {
        Refuse(kGuardWrapperUnset, "image");
        return false;
    }
    return true;
}

bool PrepareLobbyModePopulate(void*) {
    return MoviePinsReady();
}

unsigned char InvokeLobbyModePopulate(void*, unsigned form) {
    g_populates++;
    const lss::dow2::LobbyDropdownOption options[kGlobalModeCount] = {
        {kGlobalModeLabels[0], true},
        {kGlobalModeLabels[1], g_globalSoloEnabled},
        {kGlobalModeLabels[2], g_globalAiEnabled},
    };
    const ControlInvokeOutcome outcome = PopulateMovieDropDown(form, g_index, L"", options, kGlobalModeCount);
    if (outcome == ControlInvokeOutcome::WaitForMovie && !g_waitLogged) {
        g_waitLogged = true;
        Log("LSS_UI POPULATE waiting_for_dropdowns=1 form=0x%08X dd_index=%u", form, g_index);
    }
    return outcome == ControlInvokeOutcome::InvokedOk ? 1u : 0u;
}

void CompleteLobbyModePopulate(void*, unsigned form, unsigned char al) {
    Log("LSS_UI POPULATE n=%u form=0x%08X dd_index=%u items=%u bias=%u al=%u",
        g_populates, form, g_index, kItemCount, kItemBias, static_cast<unsigned>(al));
    if (al == 0u) {
        lss::dow2::NativeLastStandLobbyMovie lobby = {};
        if (!ResolveLiveLobbyMovie(form, &lobby)) {
            g_missing++;
            Refuse(kGuardDropdownMissing, "the mode drop-down host movie is unavailable");
        }
    }
}

bool PrepareCompanionPopulate(void*) {
    return MoviePinsReady();
}

void LocalizeCompanionPopulate(void*, unsigned form) {
    TryNativeSlotKindLabels(form);
}

void BeforeCompanionPopulate(void*, unsigned, unsigned slot, const VecIn* vector) {
#if defined(LSS_UNIFIED_RUNTIME)
    g_companionKindPersistence.Reset(slot);
#endif
    SlotDiagLogPayload(slot, "before_populate", vector);
}

unsigned char InvokeCompanionPopulate(void*, unsigned form, unsigned slot, const VecIn* vector) {
    const unsigned index = 2u + slot;
    g_slotPopulates[slot]++;
    if (!vector || static_cast<unsigned>(vector->end - vector->begin) < kSlotItemCount) return 0u;
    const bool openEnabled = NativeOpenSafetyAvailable(nullptr);
    lss::dow2::LobbyDropdownOption options[kSlotItemCount] = {};
    for (unsigned i = 0u; i < kSlotItemCount; ++i) {
        options[i].label = vector->begin[i].start;
        options[i].enabled = (i >= 1u && i <= 3u) || (i == 4u && openEnabled);
    }
    return PopulateMovieDropDown(form, index, L"", options, kSlotItemCount) == ControlInvokeOutcome::InvokedOk
        ? 1u : 0u;
}

void AfterCompanionPopulate(void*, unsigned form, unsigned slot, const VecIn* vector, unsigned char al) {
    const unsigned index = 2u + slot;
    SlotDiagLogPayload(slot, "after_populate", vector);
    if (al != 0u) SlotDiagSampleSelection(form, slot, "after_populate", true);
    Log("LSS_UI SLOT_POPULATE slot=%u dd_index=%u form=0x%08X items=%u caption=\"%s\" "
        "choices=RANDOM,CUSTOM,OPEN bias=1 al=%u",
        slot + 1u, index, form, kSlotItemCount,
        slot == 0u ? "AI Companion 1" : "AI Companion 2", static_cast<unsigned>(al));
    if (al == 0u) {
        lss::dow2::NativeLastStandLobbyMovie lobby = {};
        if (!ResolveLiveLobbyMovie(form, &lobby)) {
            g_missing++;
            Refuse(kGuardDropdownMissing, slot == 0u
                ? "AI Companion 1 control is absent at g_dropDownBoxes[2]"
                : "AI Companion 2 control is absent at g_dropDownBoxes[3]");
        }
    }
}

bool PrepareLobbyModeMirror(void*) {
    return MoviePinsReady();
}

unsigned char InvokeLobbyModeMirror(void*, unsigned form, unsigned item) {
    g_selects++;
    return SelectMovieDropDown(form, g_index, item) == ControlInvokeOutcome::InvokedOk ? 1u : 0u;
}

void CompleteLobbyModeMirror(void*, unsigned form, unsigned item, unsigned mode, unsigned char al) {
    Log("LSS_UI SELECT n=%u form=0x%08X dd_index=%u item=%u mode=%u name=%s bias=%u al=%u",
        g_selects, form, g_index, item, mode, mode < kModeCount ? kModeTokens[mode] : "?",
        kItemBias, static_cast<unsigned>(al));
    if (al == 0u) {
        g_missing++;
        Refuse(kGuardDropdownMissing, "the mode drop-down is not ready or missing");
    }
}

bool PrepareCompanionSelect(void*) {
    return MoviePinsReady();
}

void BeforeCompanionSelect(void*, unsigned form, unsigned slot, const VecIn* vector) {
    SlotDiagLogPayload(slot, "before_select", vector);
    SlotDiagSampleSelection(form, slot, "before_select", true);
}

unsigned char InvokeCompanionSelect(void*, unsigned form, unsigned slot, unsigned item) {
    const unsigned index = 2u + slot;
    g_slotSelects[slot]++;
    return SelectMovieDropDown(form, index, item) == ControlInvokeOutcome::InvokedOk ? 1u : 0u;
}

void AfterCompanionSelect(void*, unsigned form, unsigned slot, unsigned item,
                          const VecIn* vector, unsigned char al) {
    const unsigned index = 2u + slot;
#if defined(LSS_UNIFIED_RUNTIME)
    if (al == 1u) g_companionKindPersistence.Arm(form, slot, item);
#endif
    SlotDiagLogPayload(slot, "after_select", vector);
    Log("LSS_UI SLOT_SELECT slot=%u dd_index=%u form=0x%08X item=%u kind=%s al=%u",
        slot + 1u, index, form, item,
        item == 1u ? "AI_RANDOM" : (item == 2u ? "AI_CUSTOM" : (item == 3u ? "EMPTY" : "OPEN")),
        static_cast<unsigned>(al));
    if (al != 0u) SlotDiagSampleSelection(form, slot, "after_select", true);
    if (al == 0u) {
        g_missing++;
        Refuse(kGuardDropdownMissing, slot == 0u
            ? "AI Companion 1 selection failed at g_dropDownBoxes[2]"
            : "AI Companion 2 selection failed at g_dropDownBoxes[3]");
    }
}

bool LobbyModeReadIngressHeld(void*) {
    return LssHostHeroEditorActive() || LssCompanionHeroEditorActive() ||
        NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive();
}

bool LobbyModeReadFrozenLocalAi(void*, unsigned turn) {
    if (IsNativeLastStandPartyGuest()) return true;
    LssSessionStateV1 snapshot = {};
    if (ReadSessionSnapshot(&snapshot) &&
        snapshot.phase == LSS_SESSION_FROZEN &&
        snapshot.start_kind == LSS_START_LOCAL) {
        const unsigned gen = snapshot.generation;
        if (g_frozenAiReadbackLoggedGeneration != gen) {
            g_frozenAiReadbackLoggedGeneration = gen;
            Log("LSS_UI READBACK_FROZEN_LOCAL turn=%u generation=%u", turn, gen);
        }
        return true;
    }
    return false;
}

unsigned LobbyModeReadSelection(void*, unsigned form) {
    if (g_testEngine) return CallGetSelection(form);
    const unsigned item = CallGetSelection(form);
    if ((item != 1u && item != 2u) || item == GlobalItemFromLegacyMode(g_lobbyModeSelection.Mode()))
        return item;

    // A guest can join after the movie draws the enabled choices.
    unsigned members = 0u;
    if (lss::dow2::ReadNativeLastStandPartySize(g_base, &members) &&
        ((item == 1u && members > 1u) || (item == 2u && members > 3u))) {
        (void)CallSelect(form);
        return 0xFFFFFFFFu;
    }
    return item;
}

void LobbyModeRecordRead(void*, unsigned raw) {
    g_lastRead = raw;
}

void LobbyModeObservePick(void*, unsigned turn, unsigned item, int priorWritten, unsigned mode) {
    g_picks++;
    Log("LSS_UI PICK n=%u read=%u written=%d mode=%u name=%s global=%s bias=%u turn=%u",
        g_picks, item, priorWritten, mode, kModeTokens[mode],
        kGlobalModeLogLabels[item - kItemBias], kItemBias, turn);
}

void LobbyModePickAdopted(void*, unsigned) {
    g_modeSrc = "pick";
    g_stateSource = "movie";
    lstrcpynA(g_stateSourceWhy,
              "the global choice maps to the editable session; independent slot data is untouched",
              sizeof(g_stateSourceWhy));
}

void LobbyModePersistGlobalMode(void*, unsigned mode) {
    const bool saved = CommitGlobalMode(mode);
    if (saved) {
        g_persistedMode = mode;
        lstrcpynA(g_stateSourceWhy,
                  "lobby.game_mode was verified; independent slot data is untouched",
                  sizeof(g_stateSourceWhy));
    } else if (LSS_UI_PREPARE_LOG()) {
        wsprintfA(g_stateSourceWhy, "lobby.game_mode refused (%s); this pick is editable only",
                  g_refuseReason);
    }
    Log("LSS_UI GLOBAL_MODE_WRITE key=%s value=%s mode=%u saved=%u reason=%s",
        "game_mode", kGlobalModeLogLabels[GlobalModeFromLegacy(mode)], mode,
        saved ? 1u : 0u, saved ? "atomic_verified_or_noop" : g_refuseReason);
#if !defined(LSS_LOCAL_PLAY_ONLY)
    lvoi::NotifyModeSelection(static_cast<unsigned>(GlobalModeFromLegacy(mode)));
#endif
}

void LobbyModeFinishPick(void*, unsigned turn) {
    LogState(turn);
}

bool ValidLobbyCallbackContext(void* lobbyFormPtr, lss::dow2::NativeLastStandLobbyMovie* current) {
    if (g_callbackDispatching || g_lobbySyncState.guestLobbySuppressed ||
        !lobbyFormPtr || !g_base || !current) return false;
#if defined(LSS_UNIFIED_RUNTIME)
    if (!UnifiedUiInputEnabled()) return false;
#endif
    const auto& lifecycle = NativeLobbyLifecycleBindings();
    if (lifecycle.inHandler) return false;
    if (lifecycle.engineThread && GetCurrentThreadId() != lifecycle.engineThread) return false;
    return lss::dow2::ReadCurrentNativeLastStandLobbyMovie(g_base, current) &&
        current->form == lobbyFormPtr && *current == g_boundLobbyMovie;
}

void __fastcall HandleGlobalModeChanged(void* lobbyFormPtr, void*, const char* payload) {
    lss::dow2::NativeLastStandLobbyMovie current = {};
    unsigned item = 0u;
    if (IsNativeLastStandPartyGuest() ||
        !ValidLobbyCallbackContext(lobbyFormPtr, &current) ||
        !lss::dow2::ParseNativeLobbyIndex(payload, &item) ||
        item >= kGlobalModeCount) return;

    const lss::ScopedBoolFlag scope(g_callbackDispatching);
    const unsigned form = reinterpret_cast<unsigned>(current.form);
    if (!g_testEngine && ((item == 1u && !g_globalSoloEnabled) || (item == 2u && !g_globalAiEnabled))) {
        NativeLobbyLifecycleBindings().inHandler = true;
        (void)CallSelect(form);
        NativeLobbyLifecycleBindings().inHandler = false;
        return;
    }
    NativeLobbyLifecycleBindings().inHandler = true;
    ReadBackPick(form, g_turns);
    NativeLobbyLifecycleBindings().inHandler = false;
    RefreshEditableSession(true);
    const unsigned partyForm = lss::dow2::ReadCurrentNativeLastStandPartyForm(g_base);
    SyncLssLobbyRouting(g_base, current, partyForm);
}

void __fastcall HandleCompanionSelectorChanged(void* lobbyFormPtr, void*, const char* payload) {
    lss::dow2::NativeLastStandLobbyMovie current = {};
    unsigned item = 0u;
    if (IsNativeLastStandPartyGuest() ||
        !ValidLobbyCallbackContext(lobbyFormPtr, &current) ||
        !lss::dow2::ParseNativeLobbyIndex(payload, &item)) return;

    const lss::ScopedBoolFlag scope(g_callbackDispatching);
    RefreshEditableSession(true);
    const unsigned partyForm = lss::dow2::ReadCurrentNativeLastStandPartyForm(g_base);
    SyncLssLobbyRouting(g_base, current, partyForm);
}

void SaveRandomLobbyLevel(unsigned form, unsigned slot, unsigned item, unsigned level) {
    LssSessionStateV1 session = {};
    if (g_persist != 1u || LobbyModeReadIngressHeld(nullptr) || !ReadSessionSnapshot(&session) ||
        session.phase != LSS_SESSION_EDITABLE || session.start_kind != LSS_START_NONE ||
        session.global_mode != LSS_MODE_AI || !(session.validity & LSS_SNAPSHOT_SELECTION_VALID) ||
        session.slots[slot].kind != LSS_SLOT_AI_RANDOM || session.slots[slot].level != level ||
        !LevelControlPopulatedFor(form, slot) || CallGetSelection(form) != GlobalItemFromLegacyMode(2u) ||
        CompanionKindFromItem(CallGetSelectionAt(form, 2u + slot)) != LSS_SLOT_AI_RANDOM ||
        CallGetSelectionAt(form, 4u + slot) != item) return;

    lss::LastStandSettings settings = {};
    unsigned revision = 0u;
    if (!CopyUnifiedSettings(&settings, &revision)) return;
    auto& companion = settings.companions[slot];
    const unsigned previous = lss::CompanionLobbyLevel(companion, LSS_SLOT_AI_RANDOM);
    if (companion.kind != LSS_SLOT_AI_RANDOM || previous == level) return;
    companion.random_level = level;
    if (CommitUnifiedSettings(settings, revision) != lss::CONFIG_OK) {
        if (CallSelectSlotLevel(form, slot, previous) <= 0) InvalidateLevelControl(slot);
        RefreshEditableSession(true);
    }
}

template<unsigned Slot>
void __fastcall HandleCompanionLevelChanged(void* lobbyFormPtr, void*, const char* payload) {
    lss::dow2::NativeLastStandLobbyMovie current = {};
    unsigned item = 0u, level = 0u;
    if (IsNativeLastStandPartyGuest() || !ValidLobbyCallbackContext(lobbyFormPtr, &current) ||
        !lss::dow2::ParseNativeLobbyIndex(payload, &item) || !SlotLevelFromItem(item, &level)) return;
    const lss::ScopedBoolFlag scope(g_callbackDispatching);
    const unsigned form = reinterpret_cast<unsigned>(current.form);
    RefreshEditableSession(true);
    SaveRandomLobbyLevel(form, Slot, item, level);
    SyncLssLobbyRouting(g_base, current, lss::dow2::ReadCurrentNativeLastStandPartyForm(g_base));
}

void __fastcall HandleLocalStartClicked(void* lobbyFormPtr, void*, const char* payload) {
    lss::dow2::NativeLastStandLobbyMovie current = {};
    if (IsNativeLastStandPartyGuest() || !ValidLobbyCallbackContext(lobbyFormPtr, &current)) return;
    unsigned item = 0u;
    if (payload && payload[0] && !lss::dow2::ParseNativeLobbyIndex(payload, &item)) return;

    const lss::ScopedBoolFlag scope(g_callbackDispatching);
    (void)StartDispatch(reinterpret_cast<unsigned>(current.form));
}

struct LssCopyLinkEval {
    lss::ui::LobbyCopyLinkVisibility vis = {};
    uint32_t lobbyId = 0u;
    int memberCount = 1;
    int openSlotCount = 0;
    bool isAiMode = false;
    bool isSoloMode = false;
    bool isVanillaMode = false;
};

bool IsLssLobbyBusyForInvite() {
    LssSessionStateV1 snap = {};
    const bool hasSnap = ReadSessionSnapshot(&snap) && snap.abi_version == LSS_SESSION_STATE_ABI_V1 &&
                         snap.struct_size >= sizeof(snap);
    return g_lobbyLocalStartCountdown.IsArmed() ||
           PendingTwoHumanOrigAiSlot() != 0xFFFFFFFFu ||
           (hasSnap && (snap.phase == LSS_SESSION_FROZEN || snap.start_kind != LSS_START_NONE));
}

#if !defined(LSS_LOCAL_PLAY_ONLY)
LssSlotKindV1 ReadHostCompanionSlotKindForPause(unsigned form, unsigned slot) {
    if (slot >= 2u) return LSS_SLOT_AI_RANDOM;
    unsigned item = (form && g_companionSlotControls.PopulatedFor(form, slot))
        ? CallGetSelectionAt(form, 2u + slot)
        : 0u;
    if (item == 0u || item > 4u) item = SlotControlItemFromSettings(slot);
    const LssSlotKindV1 kind = CompanionKindFromItem(item);
    return kind != LSS_SLOT_UNKNOWN ? kind : LSS_SLOT_AI_RANDOM;
}

bool SameHostSlotsSnapshot(const lss::open_sync::HostLobbySlotsSnapshot& a,
                           const lss::open_sync::HostLobbySlotsSnapshot& b) {
    if (a.valid != b.valid) return false;
    if (!a.valid) return true;
    return a.slots[0] == b.slots[0] && a.slots[1] == b.slots[1];
}

lss::open_sync::HostLobbySlotsSnapshot BuildDeferredLssHostSlots(unsigned form, unsigned memberCount) {
    lss::open_sync::HostLobbySlotsSnapshot hs = {};
    hs.valid = true;
    const lss::ui::PromotedAiSlots promoted = lss::ui::ComputePromotedAiSlotsOnGuestArrival(
        memberCount, ReadHostCompanionSlotKindForPause(form, 0u), ReadHostCompanionSlotKindForPause(form, 1u));
    const LssSlotKindV1 effKinds[2] = {promoted.slot0, promoted.slot1};

    lss::LastStandSettings settings = {};
    const bool hasSettings = CopyUnifiedSettings(&settings, nullptr);
    for (unsigned s = 0u; s < 2u; ++s) {
        lss::open_sync::HostLobbySlotEntry& dst = hs.slots[s];
        dst.kind = static_cast<uint8_t>(effKinds[s]);
        dst.heroIndex = 0xFFu;
        if (effKinds[s] == LSS_SLOT_AI_RANDOM) {
            const unsigned rndLevel = hasSettings
                ? lss::CompanionLobbyLevel(settings.companions[s], LSS_SLOT_AI_RANDOM)
                : kSessionRandomLevelDefault;
            dst.level = static_cast<uint8_t>(
                (rndLevel >= 1u && rndLevel <= kSlotLevelMax) ? rndLevel : kSessionRandomLevelDefault);
        } else if (effKinds[s] == LSS_SLOT_AI_CUSTOM && hasSettings) {
            const unsigned cfgLevel = lss::CompanionLobbyLevel(settings.companions[s], LSS_SLOT_AI_CUSTOM);
            dst.level = static_cast<uint8_t>(
                (cfgLevel >= 1u && cfgLevel <= kSlotLevelMax) ? cfgLevel : kSessionRandomLevelDefault);
            if (settings.companions[s].has_hero && settings.companions[s].hero < lss::kHeroCount) {
                const unsigned hero = settings.companions[s].hero;
                dst.heroIndex = static_cast<uint8_t>(hero);
                StoredAiHeroProfile prof = {};
                if (ReadSettingsHeroProfile(s, hero, &prof) == AI_HERO_PROFILE_VALID) {
                    const unsigned profLevel =
                        (prof.level >= 1u && prof.level <= kSlotLevelMax) ? prof.level : cfgLevel;
                    dst.level = static_cast<uint8_t>(
                        (profLevel >= 1u && profLevel <= kSlotLevelMax) ? profLevel : kSessionRandomLevelDefault);
                    if (prof.gearCount <= LSS_FROZEN_HOST_GEAR_MAX) {
                        const bool haveCells = (prof.gearCount == 0u) || prof.hasGearCells;
                        dst.gearCount = static_cast<uint8_t>(prof.gearCount);
                        dst.hasCells = haveCells ? 1u : 0u;
                        for (unsigned k = 0u; k < prof.gearCount; ++k) {
                            dst.gear[k] = static_cast<uint16_t>(prof.gear[k]);
                            if (prof.hasGearCells) {
                                dst.cells[k] = static_cast<uint8_t>(prof.gearCells[k]);
                            }
                        }
                        dst.customReady = haveCells ? 1u : 0u;
                    }
                }
            }
        }
    }
    return hs;
}

void SyncHostEffectiveWireState(unsigned imageBase, unsigned form,
                                const lss::dow2::NativeLastStandPartySnapshot& party,
                                bool modalEditorActive, bool allowEditableRefresh) {
    if (g_testEngine || !imageBase || !party.serviceValid || !party.hasParty || !party.localIsHost) return;
    const unsigned memberCount = party.memberCount >= 1u ? party.memberCount : 1u;
    const LssGlobalModeV1 currentGlobal = GlobalModeFromLegacy(g_lobbyModeSelection.Mode());
    const LssGlobalModeV1 resolvedGlobal = ResolveHostModeOnGuestArrival(
        currentGlobal, memberCount, memberCount <= 3u);
    const unsigned effMode = static_cast<unsigned>(resolvedGlobal);
    const bool hostRoutingChanged =
        (g_lastHostModeSynced != effMode || g_lastHostMemberCountSynced != memberCount);
    if (hostRoutingChanged) {
        g_lastHostModeSynced = effMode;
        g_lastHostMemberCountSynced = memberCount;
        lss::open_sync::SetOpenSyncHostLobbyMode(imageBase, effMode);
    }
    if (resolvedGlobal == LSS_MODE_AI && memberCount >= 2u) {
        if (modalEditorActive || currentGlobal != LSS_MODE_AI || !allowEditableRefresh) {
            g_pendingEditableRefreshAfterEditor = true;
            const lss::open_sync::HostLobbySlotsSnapshot deferred =
                BuildDeferredLssHostSlots(form, memberCount);
            if (!g_hasDeferredHostSlotsSynced || !SameHostSlotsSnapshot(g_lastDeferredHostSlotsSynced, deferred)) {
                g_lastDeferredHostSlotsSynced = deferred;
                g_hasDeferredHostSlotsSynced = true;
                lss::open_sync::SetOpenSyncHostLobbySlots(imageBase, deferred);
            }
        } else {
            g_hasDeferredHostSlotsSynced = false;
            g_lastDeferredHostSlotsSynced = {};
            if (hostRoutingChanged || g_pendingEditableRefreshAfterEditor) {
                g_pendingEditableRefreshAfterEditor = false;
                RefreshEditableSession(true);
            }
        }
    } else {
        g_hasDeferredHostSlotsSynced = false;
        g_lastDeferredHostSlotsSynced = {};
        if (!modalEditorActive && allowEditableRefresh) {
            g_pendingEditableRefreshAfterEditor = false;
        }
    }

    const lss::ui::EffectiveHostPauseState pauseState =
        lss::ui::ResolveEffectivePauseStateOnGuestArrival(
            currentGlobal, memberCount, memberCount <= 3u,
            ReadHostCompanionSlotKindForPause(form, 0u),
            ReadHostCompanionSlotKindForPause(form, 1u));
    (void)lss::open_sync::EvaluateAndRotateSharedInviteLobby(
        pauseState.is_ai_mode, pauseState.is_solo_mode, pauseState.is_vanilla_or_fs_mode,
        static_cast<int>(memberCount), pauseState.open_slot_count, false, imageBase);

    bool inMatch = false;
    (void)lss_network::ReadNativeDow2InMatchFlag(imageBase, &inMatch);
    const bool busyForGuest = IsLssLobbyBusyForInvite() || inMatch;
    uint32_t shareableLobbyId = 0u;
    if (memberCount == 2u && !busyForGuest &&
        lss::network::IsOnlineCompatibilityIdentityActive() &&
        (!pauseState.is_ai_mode || NativeOpenSafetyAvailable(nullptr)) &&
        (pauseState.is_vanilla_or_fs_mode || (pauseState.is_ai_mode && pauseState.open_slot_count >= 2))) {
        uint32_t liveLo32 = 0u;
        if (lss_network::ReadNativeHostInviteLobbyId(&liveLo32, imageBase) && liveLo32 != 0u) {
            shareableLobbyId = liveLo32;
        }
    }
    lss::open_sync::SetOpenSyncHostShareableInviteLobbyId(imageBase, shareableLobbyId);
}
#endif

LssCopyLinkEval EvaluateLssCopyLink(unsigned imageBase, unsigned form,
                                    const lss::dow2::NativeLastStandPartySnapshot& party) {
    LssCopyLinkEval out = {};
    const bool isHost = !g_testEngine && party.serviceValid && party.hasParty && party.localIsHost;
    const bool isGuest = !g_testEngine && party.serviceValid && party.hasParty && !party.localIsHost;
    out.memberCount = (!g_testEngine && party.serviceValid && party.hasParty && party.memberCount >= 1u)
        ? static_cast<int>(party.memberCount) : 1;

    bool slot0Open = false;
    bool slot1Open = false;
    bool readinessOk = false;

    const bool modalEditorActive =
        LssHostHeroEditorActive() || LssCompanionHeroEditorActive() ||
        NativeHostInventorySessionActive() || NativeCompanionInventorySessionActive();
    const bool busyOrSearching = IsLssLobbyBusyForInvite();

    if (isGuest) {
#if !defined(LSS_LOCAL_PLAY_ONLY)
        unsigned hostMode = LSS_MODE_VANILLA;
        auto hostCompat = lss::GuestModCompatStatus::None;
        if (lss::open_sync::QueryGuestHostHelloMode(&hostMode, &hostCompat)) {
            if (hostCompat == lss::GuestModCompatStatus::Compatible) {
                out.isVanillaMode = (hostMode == LSS_MODE_VANILLA);
                out.isAiMode = (hostMode == LSS_MODE_AI);
                out.isSoloMode = (hostMode == LSS_MODE_SOLO);
                if (out.isAiMode) {
                    lss::open_sync::HostLobbySlotsSnapshot hostSlots = {};
                    if (lss::open_sync::ReadOpenSyncRemoteHostLobbySlots(&hostSlots) && hostSlots.valid) {
                        slot0Open = (hostSlots.slots[0].kind == LSS_SLOT_OPEN);
                        slot1Open = (hostSlots.slots[1].kind == LSS_SLOT_OPEN);
                        out.openSlotCount = (slot0Open ? 1 : 0) + (slot1Open ? 1 : 0);
                    }
                }
                if (imageBase && lss::network::IsOnlineCompatibilityIdentityActive() &&
                    (!out.isAiMode || NativeOpenSafetyAvailable(nullptr)) &&
                    lss::open_sync::QueryGuestHostInviteLobbyId(&out.lobbyId) && out.lobbyId != 0u) {
                    readinessOk = true;
                }
            }
        } else {
            out.isVanillaMode = true;
            if (imageBase && lss::network::IsOnlineCompatibilityIdentityActive() &&
                lss_network::ReadNativeGuestInviteLobbyId(&out.lobbyId, imageBase) && out.lobbyId != 0u) {
                readinessOk = true;
            }
        }
#else
        (void)imageBase;
#endif
    } else {
        const unsigned legacyMode = g_lobbyModeSelection.Mode();
        out.isVanillaMode = (legacyMode <= 1u);
        out.isSoloMode = (legacyMode == 4u);
        out.isAiMode = (legacyMode == 2u || legacyMode == 3u);

        if (out.isAiMode) {
            unsigned item0 = g_companionSlotControls.PopulatedFor(form, 0u)
                ? CallGetSelectionAt(form, 2u) : SlotControlItemFromSettings(0u);
            if (item0 == 0u || item0 > 4u) item0 = SlotControlItemFromSettings(0u);
            unsigned item1 = g_companionSlotControls.PopulatedFor(form, 1u)
                ? CallGetSelectionAt(form, 3u) : SlotControlItemFromSettings(1u);
            if (item1 == 0u || item1 > 4u) item1 = SlotControlItemFromSettings(1u);
            slot0Open = (item0 == 4u);
            slot1Open = (item1 == 4u);
            out.openSlotCount = (slot0Open ? 1 : 0) + (slot1Open ? 1 : 0);
        }

#if !defined(LSS_LOCAL_PLAY_ONLY)
        if (!g_testEngine && imageBase && lss::network::IsOnlineCompatibilityIdentityActive() &&
            (!out.isAiMode || NativeOpenSafetyAvailable(nullptr)) &&
            lss_network::ReadNativeHostInviteLobbyId(&out.lobbyId, imageBase) && out.lobbyId != 0u) {
            readinessOk = true;
        }
#else
        (void)imageBase;
#endif
    }

    out.vis = lss::ui::ComputeLobbyCopyLinkVisibility(
        isHost, readinessOk, modalEditorActive, busyOrSearching,
        out.isAiMode, out.isSoloMode, out.isVanillaMode,
        out.memberCount, slot0Open, slot1Open);
    return out;
}

void PushLssCopyLinkTextIfNeeded(unsigned imageBase, const lss::dow2::NativeLastStandLobbyMovie& lobby) {
    if (g_testEngine || !imageBase) return;
    if (g_copyLinkTextPushed && g_copyLinkTextMovie == lobby) return;
    EnsureLssInviteLinkLocalization(imageBase);
    const lss::dow2::NativeLastStandMovieValue args[2] = {
        lss::dow2::NativeLastStandMovieValue::Text(LssCopyLinkTooltip()),
        lss::dow2::NativeLastStandMovieValue::Text(LssLinkCopiedTooltip()),
    };
    if (lss::dow2::InvokeNativeLastStandLobbyMovie(
            imageBase, lobby, "Receive_SetLssCopyLinkText", args, 2u)) {
        g_copyLinkTextMovie = lobby;
        g_copyLinkTextPushed = true;
    }
}

void PushLssCopyLinkState(unsigned imageBase, const lss::dow2::NativeLastStandLobbyMovie& lobby,
                          bool show1, bool show2, bool copied1, bool copied2, bool force) {
    if (g_testEngine || !imageBase) return;
    if (!force && g_copyLinkStatePushed && g_copyLinkStateMovie == lobby &&
        g_lastCopyLinkShow1 == show1 && g_lastCopyLinkShow2 == show2 &&
        g_lastCopyLinkCopied1 == copied1 && g_lastCopyLinkCopied2 == copied2) {
        return;
    }
    const lss::dow2::NativeLastStandMovieValue args[4] = {
        lss::dow2::NativeLastStandMovieValue::Boolean(show1),
        lss::dow2::NativeLastStandMovieValue::Boolean(show2),
        lss::dow2::NativeLastStandMovieValue::Boolean(copied1),
        lss::dow2::NativeLastStandMovieValue::Boolean(copied2),
    };
    if (lss::dow2::InvokeNativeLastStandLobbyMovie(
            imageBase, lobby, "Receive_SetLssCopyLinkState", args, 4u)) {
        g_copyLinkStateMovie = lobby;
        g_copyLinkStatePushed = true;
        g_lastCopyLinkShow1 = show1;
        g_lastCopyLinkShow2 = show2;
        g_lastCopyLinkCopied1 = copied1;
        g_lastCopyLinkCopied2 = copied2;
    }
}

void __fastcall HandleCopyLobbyLinkClicked(void* lobbyFormPtr, void*, const char* payload) {
    lss::dow2::NativeLastStandLobbyMovie current = {};
    unsigned slotIdx = 0u;
    if (!ValidLobbyCallbackContext(lobbyFormPtr, &current) ||
        !lss::dow2::ParseNativeLobbyIndex(payload, &slotIdx) ||
        slotIdx >= 2u) {
        return;
    }
#if defined(LSS_LOCAL_PLAY_ONLY)
    return;
#else
    const lss::ScopedBoolFlag scope(g_callbackDispatching);
    lss::dow2::NativeLastStandPartySnapshot party = {};
    if (!lss::dow2::ReadNativeLastStandPartySnapshot(g_base, &party) ||
        !party.serviceValid || !party.hasParty) {
        return;
    }
    const unsigned form = reinterpret_cast<unsigned>(current.form);
    const LssCopyLinkEval eval = EvaluateLssCopyLink(g_base, form, party);
    const bool rowVisible = (slotIdx == 0u) ? eval.vis.show1 : eval.vis.show2;
    if (!rowVisible || eval.lobbyId == 0u) {
        PushLssCopyLinkState(g_base, current, eval.vis.show1, eval.vis.show2, false, false, true);
        return;
    }

    lss::LastStandSettings settings = {};
    const char* devOverride = "";
    if (CopyUnifiedSettings(&settings, nullptr)) {
        devOverride = settings.diagnostics.lobby_invite_base_url;
    }
    const std::wstring baseUrl = lss::ResolveLobbyInviteBaseUrlW(
        lss_network::InviteModTarget::kLss, devOverride);
    const std::wstring inviteLink = lss_network::FormatShareableLobbyInviteW(
        lss_network::InviteModTarget::kLss, eval.lobbyId, baseUrl);
    if (inviteLink.empty()) return;

    const uint32_t now = GetTickCount();
    const bool copied = lss::ui::CopyUnicodeTextToClipboard(inviteLink.c_str());
    if (copied) {
        g_copyLinkCopiedTracker.Arm(slotIdx, now);
        if (party.localIsHost) {
            (void)lss::open_sync::MarkInviteLinkSharedForActiveParty(g_base);
        }
    }
    const bool copied1 = eval.vis.show1 && g_copyLinkCopiedTracker.IsCopied(0u, now);
    const bool copied2 = eval.vis.show2 && g_copyLinkCopiedTracker.IsCopied(1u, now);
    PushLssCopyLinkTextIfNeeded(g_base, current);
    PushLssCopyLinkState(g_base, current, eval.vis.show1, eval.vis.show2, copied1, copied2, true);
#endif
}

void __fastcall HandleEditCompanionClicked(void* partyPanelPtr, void*, const char* payload) {
    if (g_callbackDispatching || g_lobbySyncState.guestLobbySuppressed || !partyPanelPtr || !g_base) return;
#if defined(LSS_UNIFIED_RUNTIME)
    if (!UnifiedUiInputEnabled()) return;
#endif
    const auto& lifecycle = NativeLobbyLifecycleBindings();
    if (lifecycle.engineThread && GetCurrentThreadId() != lifecycle.engineThread) return;
    const unsigned panel = reinterpret_cast<unsigned>(partyPanelPtr);
    if (!g_boundPartyForm || g_boundPartyForm != panel ||
        lss::dow2::ReadCurrentNativeLastStandPartyForm(g_base) != panel) return;
    unsigned row = 0u;
    if (!lss::dow2::ParseNativeLobbyIndex(payload, &row)) return;
    lss::dow2::NativeLastStandPartySnapshot party = {};
    if (!g_testEngine && lss::dow2::ReadNativeLastStandPartySnapshot(g_base, &party) &&
        party.hasParty) {
        if (!party.localIsHost) return;
        if (party.memberCount >= 3u) return;
        if (party.memberCount >= 2u) {
            if (row == 1u) return;
            if (row == 2u) {
                LssSessionStateV1 session = {};
                if (!ReadSessionSnapshot(&session) || session.phase != LSS_SESSION_EDITABLE ||
                    session.start_kind != LSS_START_NONE || session.global_mode != LSS_MODE_AI ||
                    !(session.validity & LSS_SNAPSHOT_SELECTION_VALID)) return;
                const unsigned aiSlot = session.slots[0].kind == LSS_SLOT_OPEN ? 1u : 0u;
                if (session.slots[1u - aiSlot].kind != LSS_SLOT_OPEN ||
                    session.slots[aiSlot].kind != LSS_SLOT_AI_CUSTOM) return;
                row = aiSlot + 1u;
            }
        }
    }
    char cleanRow[2] = {row <= 9u ? static_cast<char>('0' + row) : '9', '\0'};
    const lss::ScopedBoolFlag scope(g_callbackDispatching);
    (void)NativeHeroClickRoute(panel, cleanRow, nullptr);
}

void __fastcall HandlePartyItemClicked(void* partyPanelPtr, void*, const char* payload) {
    if (g_callbackDispatching || !partyPanelPtr || !g_base || IsNativeLastStandPartyGuest()) return;
    const unsigned panel = reinterpret_cast<unsigned>(partyPanelPtr);
    if (!g_boundPartyForm || g_boundPartyForm != panel ||
        lss::dow2::ReadCurrentNativeLastStandPartyForm(g_base) != panel) return;
    unsigned row = 0u;
    if (!lss::dow2::ParseNativeLobbyIndex(payload, &row)) return;
    if (LSS_UI_PREPARE_LOG()) {
        const LONG count = InterlockedIncrement(&g_blockedItemClickEvents);
        if (count <= 32) {
            Log("LSS_UI PARTY_ITEM_CLICK_CONSUMED event=%ld row=%u panel=0x%08X",
                count, row, panel);
        }
    }
}

} // namespace

unsigned SlotControlItemFromSettings(unsigned slot) {
    if (slot >= 2u) return 1u;
    lss::LastStandSettings settings;
    if (!CopyUnifiedSettings(&settings, 0)) return 1u;
    switch (settings.companions[slot].kind) {
    case LSS_SLOT_AI_CUSTOM: return 2u;
    case LSS_SLOT_EMPTY: return 3u;
    case LSS_SLOT_OPEN: return 4u;
    case LSS_SLOT_AI_RANDOM: return 1u;
    default: return 1u;
    }
}

unsigned SlotLevelControlItemFromSettings(unsigned slot) {
    if (slot >= 2u) return kSessionRandomLevelDefault;
    lss::LastStandSettings settings;
    if (!CopyUnifiedSettings(&settings, 0)) return kSessionRandomLevelDefault;
    const auto& companion = settings.companions[slot];
    const unsigned level = lss::CompanionLobbyLevel(companion, companion.kind);
    return level >= 1u && level <= kSlotLevelMax ? level : kSessionRandomLevelDefault;
}

bool CommitGlobalMode(unsigned mode) {
    if (mode >= kModeCount || g_persist != 1u) return false;
    lss::LastStandSettings candidate;
    unsigned revision = 0u;
    if (!CopyUnifiedSettings(&candidate, &revision)) {
        g_refuseReason = "configuration_owner_unavailable";
        return false;
    }
    candidate.game_mode = GlobalModeFromLegacy(mode);
    const lss::SettingsStatus status = CommitUnifiedSettings(candidate, revision);
    if (status != lss::CONFIG_OK) {
        g_refuseReason = UnifiedSettingsReason(status);
        return false;
    }
    return true;
}

bool NativeOpenSafetyAvailable(const char** reason) {
#if defined(LSS_LOCAL_PLAY_ONLY)
    if (reason) *reason = "open_slot_local_play_only";
    return false;
#else
    if (lss::open_sync::IsOpenPartySyncInstalled()) {
        if (reason) *reason = "open_party_sync_ready";
        return true;
    }
    if (reason) *reason = "open_party_sync_unavailable";
    return false;
#endif
}

void BuildItems() {
    g_companionSlotControls.EnsureBuilt();
}

const char* SlotDiagSelectionToken(unsigned item) {
    if (item == 1u) return "AI_RANDOM";
    if (item == 2u) return "AI_CUSTOM";
    if (item == 3u) return "EMPTY";
    if (item == 4u) return "OPEN";
    if (item == 0u) return "CAPTION_OR_EMPTY";
    if (item == 0xFFFFFFFFu) return "GETTER_ERROR";
    return "OUT_OF_RANGE";
}

void SlotDiagRememberSelection(unsigned form, unsigned slot, const char* stage,
                               unsigned item, bool force) {
    if (g_slotDiag != 1u || slot >= 2u) return;
    if (g_slotDiagLastForm != form) {
        g_slotDiagLastForm = form;
        g_slotDiagLastItems[0] = g_slotDiagLastItems[1] = 0xFFFFFFFFu;
    }
    const unsigned previous = g_slotDiagLastItems[slot];
    const bool changed = previous != item;
    if (force || changed) {
        Log("LSS_UI SLOT_DIAG_SELECTION stage=%s slot=%u dd_index=%u form=0x%08X "
            "item=%u kind=%s previous=%u changed=%u", stage, slot + 1u, slot + 2u,
            form, item, SlotDiagSelectionToken(item), previous, changed ? 1u : 0u);
    }
    g_slotDiagLastItems[slot] = item;
}

void LogState(unsigned turn) {
    Log("LSS_UI STATE turn=%u source=%s mode=%u name=%s item_index=%d written=%d persist=%u why=\"%s\"",
        turn, g_stateSource, g_lobbyModeSelection.Mode(),
        g_lobbyModeSelection.Mode() < kModeCount ? kModeTokens[g_lobbyModeSelection.Mode()] : "?",
        g_lobbyModeSelection.Mode() < kModeCount ? static_cast<int>(GlobalItemFromLegacyMode(g_lobbyModeSelection.Mode())) : -1,
        g_lobbyModeSelection.WrittenItem(), g_persist, g_stateSourceWhy);
}

int CallPopulate(unsigned form) {
    const LobbyModePopulatePorts ports = {0, &PrepareLobbyModePopulate, &InvokeLobbyModePopulate,
                                          &CompleteLobbyModePopulate};
    return g_lobbyModeSelection.Populate(form, ports);
}

int CallSelect(unsigned form) {
    const LobbyModeMirrorPorts ports = {0, &PrepareLobbyModeMirror, &InvokeLobbyModeMirror,
                                        &CompleteLobbyModeMirror};
    return g_lobbyModeSelection.Mirror(form, ports);
}

unsigned CallGetSelection(unsigned form) {
    return CallGetSelectionAt(form, g_index);
}

unsigned CallGetSelectionAt(unsigned form, unsigned index) {
    g_gets++;
    lss::dow2::NativeLastStandLobbyMovie lobby = {};
    int selection = -1;
    if (!ResolveLiveLobbyMovie(form, &lobby) ||
        !lss::dow2::ReadNativeLastStandLobbyDropDownSelection(g_base, lobby, index, &selection) ||
        selection < 0) {
        return 0xFFFFFFFFu;
    }
    return static_cast<unsigned>(selection);
}

CompanionPopulatePorts CompanionPopulateAdapterPorts() {
    return {0, &PrepareCompanionPopulate, &LocalizeCompanionPopulate,
            &BeforeCompanionPopulate, &InvokeCompanionPopulate, &AfterCompanionPopulate};
}

CompanionSelectPorts CompanionSelectAdapterPorts() {
    return {0, &PrepareCompanionSelect, &BeforeCompanionSelect,
            &InvokeCompanionSelect, &AfterCompanionSelect};
}

int CallPopulateSlot(unsigned form, unsigned slot) {
    return g_companionSlotControls.Populate(form, slot, CompanionPopulateAdapterPorts());
}

int CallSelectSlot(unsigned form, unsigned slot, unsigned item) {
    return g_companionSlotControls.Select(form, slot, item, CompanionSelectAdapterPorts());
}

int CallPopulateSlotLevel(unsigned form, unsigned slot) {
    if (slot >= 2u || !MoviePinsReady()) return -1;
    const VecIn* const items = PrepareLevelControlItems(form, slot);
    if (!items || static_cast<unsigned>(items->end - items->begin) < kSlotLevelItemCount) {
        RecordLevelControlPopulate(form, slot, 0u);
        return -1;
    }
    lss::dow2::LobbyDropdownOption options[kSlotLevelItemCount] = {};
    for (unsigned i = 0u; i < kSlotLevelItemCount; ++i) {
        options[i].label = items->begin[i].start;
        options[i].enabled = true;
    }
    const unsigned char al = PopulateMovieDropDown(form, 4u + slot, L"", options, kSlotLevelItemCount) ==
        ControlInvokeOutcome::InvokedOk ? 1u : 0u;
    RecordLevelControlPopulate(form, slot, al);
    Log("LSS_UI SLOT_LEVEL_POPULATE slot=%u dd_index=%u form=0x%08X items=%u choices=1..20 scroll=1 al=%u",
        slot + 1u, 4u + slot, form, kSlotLevelItemCount, static_cast<unsigned>(al));
    return static_cast<int>(al);
}

int CallSelectSlotLevel(unsigned form, unsigned slot, unsigned level) {
    unsigned item = 0u;
    if (slot >= 2u || !SlotLevelItemFromLevel(level, &item) || !MoviePinsReady()) return -1;
    const unsigned char al = SelectMovieDropDown(form, 4u + slot, item) == ControlInvokeOutcome::InvokedOk
        ? 1u : 0u;
    Log("LSS_UI SLOT_LEVEL_SELECT slot=%u dd_index=%u form=0x%08X level=%u item=%u al=%u",
        slot + 1u, 4u + slot, form, level, item, static_cast<unsigned>(al));
    return static_cast<int>(al);
}

void ReadBackPick(unsigned form, unsigned turn) {
    if (g_lobbySyncState.guestLobbySuppressed || IsNativeLastStandPartyGuest()) return;
    const LobbyModeReadPorts ports = {0, &LobbyModeReadIngressHeld, &LobbyModeReadFrozenLocalAi,
                                      &LobbyModeReadSelection, &LobbyModeRecordRead,
                                      &LobbyModeObservePick, &LobbyModePickAdopted,
                                      &LobbyModePersistGlobalMode, &LobbyModeFinishPick};
    const LobbyModeReadResult result = g_lobbyModeSelection.ReadBack(form, g_index, turn, g_persist == 1u, ports);
    switch (result.status) {
    case LobbyModeReadStatus::IngressHeld:
        Log("LSS_UI AI_GEAR_DOWNLEVEL held=1 reason=global_readback_ingress");
        break;
    case LobbyModeReadStatus::WrongIndex:
        Refuse(kGuardModeIndex, "the global selector is fixed at index 1; indices 2 and 3 belong to companion kinds");
        break;
    case LobbyModeReadStatus::BeforePopulate:
        Refuse(kGuardPickBeforePopulate, "no populate has returned al=1 in this process");
        break;
    case LobbyModeReadStatus::ForeignForm: {
        char d[256] = {};
        if (LSS_UI_PREPARE_LOG()) wsprintfA(d, "form=0x%08X has never carried a populate that returned al=1 in this process "
                     "(the populated form is 0x%08X): a rebuilt lobby front end is NOT the control "
                     "the mirror wrote, so nothing is read and nothing is written",
                  form, g_lobbyModeSelection.PopulatedForm());
        Refuse(kGuardPickFormNotPopulated, d);
        break;
    }
    case LobbyModeReadStatus::OutOfRange:
        Refuse(kGuardPickOutOfRange, "read is outside valid global mode item range");
        break;
    case LobbyModeReadStatus::InvalidMapping:
        Refuse(kGuardPickOutOfRange, "the movie item is not one of VANILLA, SOLO, or AI");
        break;
    default:
        break;
    }
}

bool BindLssLobbyCallbacks(unsigned imageBase, const lss::dow2::NativeLastStandLobbyMovie& lobby) {
    if (!imageBase || !lobby.form || !lobby.movie) return false;
    if (g_boundLobbyMovie != lobby) {
        g_boundLobbyMovie = lobby;
        memset(g_lobbyCallbacksBound, 0, sizeof(g_lobbyCallbacksBound));
        g_routedLobbyValid = false;
        g_lobbySyncState.ResetGuestMirrorOnly();
        g_lobbySyncState.routedGuestUidLo = 0u;
        g_lobbySyncState.routedGuestUidHi = 0u;
        g_waitLogged = false;
        g_globalModeMaskForm = 0u;
        g_globalSoloEnabled = true;
        g_globalAiEnabled = true;
        g_lastHostModeSynced = 0xFFFFFFFFu;
        g_lastHostMemberCountSynced = 0u;
#if !defined(LSS_LOCAL_PLAY_ONLY)
        g_pendingEditableRefreshAfterEditor = false;
        g_hasDeferredHostSlotsSynced = false;
        g_lastDeferredHostSlotsSynced = {};
#endif
        ResetLssCopyLinkUiState();
    }
    const lss::dow2::LobbyCallbackEntry entries[7] = {
        {"OnLssGlobalModeChanged", &HandleGlobalModeChanged},
        {"OnSelectAi1Kind", &HandleCompanionSelectorChanged},
        {"OnSelectAi2Kind", &HandleCompanionSelectorChanged},
        {"OnSelectAi1Level", &HandleCompanionLevelChanged<0u>},
        {"OnSelectAi2Level", &HandleCompanionLevelChanged<1u>},
        {"OnLssStartLocalMatch", &HandleLocalStartClicked},
        {"OnLssCopyLobbyLink", &HandleCopyLobbyLinkClicked},
    };
    return lss::dow2::RegisterNativeLastStandLobbyCallbacks(
        imageBase, lobby, entries, 7u, g_lobbyCallbacksBound);
}

bool BindLssPartyCallbacks(unsigned imageBase, unsigned partyForm) {
    if (!imageBase || !partyForm) return false;
    if (g_boundPartyForm != partyForm) {
        g_boundPartyForm = partyForm;
        memset(g_partyCallbacksBound, 0, sizeof(g_partyCallbacksBound));
        g_routedPartyForm = 0u;
    }
    const lss::dow2::LobbyCallbackEntry entries[2] = {
        {"OnLssEditCompanion", &HandleEditCompanionClicked},
        {"OnLssPartyItemClick", &HandlePartyItemClicked},
    };
    return lss::dow2::RegisterNativeLastStandPartyCallbacks(
        imageBase, partyForm, entries, 2u, g_partyCallbacksBound);
}

bool VanillaStartSynchronized(unsigned form) {
    if (!form || LssHostHeroEditorActive() || LssCompanionHeroEditorActive() ||
        NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive()) {
        return false;
    }
    const unsigned mode = g_lobbyModeSelection.Mode();
    if (mode > 1u || g_lobbyModeSelection.PopulatedForm() != form ||
        g_lobbyModeSelection.PopulateAl() != 1 ||
        g_lobbyModeSelection.WrittenItem() != static_cast<int>(GlobalItemFromLegacyMode(mode))) {
        return false;
    }
    LssSessionStateV1 snapshot = {};
    if (!ReadSessionSnapshot(&snapshot) ||
        snapshot.abi_version != LSS_SESSION_STATE_ABI_V1 ||
        snapshot.struct_size < sizeof(snapshot) ||
        snapshot.phase != LSS_SESSION_EDITABLE ||
        snapshot.start_kind != LSS_START_NONE ||
        snapshot.generation == 0u ||
        snapshot.freeze_generation != 0u ||
        (snapshot.validity & LSS_SNAPSHOT_SELECTION_VALID) == 0u ||
        snapshot.global_mode != LSS_MODE_VANILLA ||
        snapshot.legacy_mode > 1u) {
        return false;
    }
    lss::LastStandSettings settings = {};
    return CopyUnifiedSettings(&settings, nullptr) && settings.game_mode == LSS_MODE_VANILLA;
}

void SyncLssLobbyRouting(unsigned imageBase, const lss::dow2::NativeLastStandLobbyMovie& lobby,
                         unsigned partyForm) {
    lss::dow2::NativeLastStandPartySnapshot party = {};
    if (!g_testEngine && imageBase) {
        (void)lss::dow2::ReadNativeLastStandPartySnapshot(imageBase, &party);
    }
    const bool isGuest = !g_testEngine && party.serviceValid && party.hasParty && !party.localIsHost;
    lss::ui::GuestLobbyViewInput guestInput = {};
    guestInput.isGuest = isGuest;
    guestInput.memberCount = (!g_testEngine && party.serviceValid && party.hasParty) ? party.memberCount : 1u;
    if (isGuest) {
#if !defined(LSS_LOCAL_PLAY_ONLY)
        if (!g_testEngine && (party.memberCount == 2u || party.memberCount == 3u)) {
            unsigned hostMode = LSS_MODE_VANILLA;
            auto hostCompat = lss::GuestModCompatStatus::None;
            lss::open_sync::HostLobbySlotsSnapshot hostSlots = {};
            if (lss::open_sync::QueryGuestHostHelloMode(&hostMode, &hostCompat) &&
                hostCompat == lss::GuestModCompatStatus::Compatible) {
                guestInput.hostCompat = true;
                guestInput.hostGlobalMode = hostMode;
                if (hostMode == LSS_MODE_AI &&
                    lss::open_sync::ReadOpenSyncRemoteHostLobbySlots(&hostSlots) && hostSlots.valid) {
                    guestInput.hostSlotsValid = true;
                    for (unsigned s = 0u; s < 2u; ++s) {
                        const lss::open_sync::HostLobbySlotEntry& src = hostSlots.slots[s];
                        lss::ui::GuestLobbyHostSlotInput& dst = guestInput.hostSlots[s];
                        dst.kind = src.kind;
                        dst.level = src.level;
                        dst.heroIndex = src.heroIndex;
                        dst.customReady = (src.customReady != 0u);
                        dst.gearCount = src.gearCount;
                        dst.hasCells = (src.hasCells != 0u);
                        for (unsigned k = 0u; k < LSS_FROZEN_HOST_GEAR_MAX; ++k) {
                            dst.gear[k] = src.gear[k];
                            dst.cells[k] = src.cells[k];
                        }
                    }
                }
            }
        }
#endif
    }
    const lss::ui::GuestLobbyViewProjection guestProj = lss::ui::ProjectGuestLobbyView(guestInput);

    const unsigned form = reinterpret_cast<unsigned>(lobby.form);
    bool allLobbyRegistered = (g_boundLobbyMovie == lobby);
    for (unsigned i = 0u; i < 7u && allLobbyRegistered; ++i)
        allLobbyRegistered = g_lobbyCallbacksBound[i];
    if (allLobbyRegistered && !isGuest) {
        if (g_lobbySyncState.guestLobbySuppressed) {
            const lss::ScopedBoolFlag scope(g_callbackDispatching);
            const unsigned slotItems[2] = { SlotControlItemFromSettings(0u), SlotControlItemFromSettings(1u) };
            const bool slotPopulated[2] = {
                g_companionSlotControls.PopulatedFor(form, 0u),
                g_companionSlotControls.PopulatedFor(form, 1u)
            };
            unsigned slotLevelItems[2] = { 0u, 0u };
            const bool levelPopulated[2] = {
                LevelControlPopulatedFor(form, 0u) &&
                    SlotLevelItemFromLevel(SlotLevelControlItemFromSettings(0u), &slotLevelItems[0]),
                LevelControlPopulatedFor(form, 1u) &&
                    SlotLevelItemFromLevel(SlotLevelControlItemFromSettings(1u), &slotLevelItems[1])
            };
            if (!lss::dow2::RestoreHostLobbyFromGuestMirror(
                imageBase, lobby, GlobalItemFromLegacyMode(g_lobbyModeSelection.Mode()),
                slotItems, slotPopulated, slotLevelItems, levelPopulated, g_lobbySyncState)) return;
            RefreshEditableSession(true);
        }
        const unsigned memberCount = (!g_testEngine && party.serviceValid && party.hasParty && party.memberCount >= 1u)
            ? party.memberCount : 1u;
        const bool soloEnabled = memberCount <= 1u;
        const bool aiEnabled = memberCount <= 3u;
        const bool modalEditorActive =
            LssHostHeroEditorActive() || LssCompanionHeroEditorActive() ||
            NativeHostInventorySessionActive() || NativeCompanionInventorySessionActive();
        const unsigned currentMode = g_lobbyModeSelection.Mode();
        const LssGlobalModeV1 currentGlobal = GlobalModeFromLegacy(currentMode);
        const LssGlobalModeV1 resolvedGlobal = ResolveHostModeOnGuestArrival(
            currentGlobal, memberCount, aiEnabled);
        if (!modalEditorActive &&
            g_lobbyModeSelection.PopulatedForm() == form && g_lobbyModeSelection.PopulateAl() == 1 &&
            (g_globalModeMaskForm != form || g_globalSoloEnabled != soloEnabled ||
             g_globalAiEnabled != aiEnabled || resolvedGlobal != currentGlobal)) {
            g_globalModeMaskForm = form;
            g_globalSoloEnabled = soloEnabled;
            g_globalAiEnabled = aiEnabled;
            if (resolvedGlobal != currentGlobal) {
                const unsigned nextLegacyMode = (resolvedGlobal == LSS_MODE_AI) ? 2u : 0u;
                g_lobbyModeSelection.AdoptMode(nextLegacyMode);
                (void)CommitGlobalMode(nextLegacyMode);
            }
            (void)CallPopulate(form);
            (void)CallSelect(form);
            RefreshEditableSession(true);
#if !defined(LSS_LOCAL_PLAY_ONLY)
            g_pendingEditableRefreshAfterEditor = false;
#endif
        }
#if !defined(LSS_LOCAL_PLAY_ONLY)
        SyncHostEffectiveWireState(imageBase, form, party, modalEditorActive, true);
#endif
    }
    const bool vanillaAllowed = VanillaStartSynchronized(form);
    if (allLobbyRegistered &&
        (!g_routedLobbyValid || g_routedLobbyMovie != lobby || g_routedVanillaAllowed != vanillaAllowed)) {
#if !defined(LSS_LOCAL_PLAY_ONLY)
        lvoi::NotifyModeSelection(static_cast<unsigned>(
            vanillaAllowed ? LSS_MODE_VANILLA : LSS_MODE_SOLO));
#endif
        if (lss::dow2::InvokeNativeLastStandLobbyBoolPair(
                imageBase, lobby, "Receive_SetLssStartRouting", true, vanillaAllowed)) {
            g_routedLobbyMovie = lobby;
            g_routedVanillaAllowed = vanillaAllowed;
            g_routedLobbyValid = true;
        }
    }
    if (allLobbyRegistered) {
        if (isGuest) {
            const bool mirroredCellsChanged = lss::ui::MirroredCellsChanged(
                g_lobbySyncState.lastMirroredInit,
                g_lobbySyncState.lastMirroredHasCells,
                g_lobbySyncState.lastMirroredCustomReady,
                g_lobbySyncState.lastMirroredCells,
                guestProj);
            LssSessionStateV1 guestSnap = {};
            if (!LssHostHeroEditorActive() && !NativeHostInventorySessionActive() &&
                ReadSessionSnapshot(&guestSnap) && guestSnap.phase == LSS_SESSION_EDITABLE &&
                guestSnap.start_kind == LSS_START_NONE &&
                (mirroredCellsChanged ||
                 guestSnap.global_mode != guestProj.mirroredSession.global_mode ||
                 guestSnap.legacy_mode != guestProj.mirroredSession.legacy_mode ||
                 guestSnap.validity != guestProj.mirroredSession.validity ||
                 memcmp(guestSnap.slots, guestProj.mirroredSession.slots,
                        sizeof(guestProj.mirroredSession.slots)) != 0)) {
                LssSessionStateV1 mirrored = guestProj.mirroredSession;
                mirrored.generation = guestSnap.generation + 1u;
                for (unsigned s = 0u; s < 2u; ++s) {
                    if (guestProj.mirroredHasCells[s] && guestProj.mirroredHeroIdx[s] < lss::kHeroCount) {
                        CaptureAiCustomGearCells(s, guestProj.mirroredHeroIdx[s],
                                                 &mirrored.slots[s], guestProj.mirroredCells[s]);
                    }
                    g_lobbySyncState.lastMirroredHasCells[s] = guestProj.mirroredHasCells[s];
                    g_lobbySyncState.lastMirroredCustomReady[s] = guestProj.mirroredCustomReady[s];
                    memcpy(g_lobbySyncState.lastMirroredCells[s], guestProj.mirroredCells[s],
                           sizeof(guestProj.mirroredCells[s]));
                }
                g_lobbySyncState.lastMirroredInit = true;
                (void)g_sessionCoordinator.PublishPreview(mirrored);
            }
            const bool slotKindsReady =
                g_companionSlotControls.PopulatedFor(form, 0u) &&
                g_companionSlotControls.PopulatedFor(form, 1u);
            const bool levelPopulated[2] = {
                LevelControlPopulatedFor(form, 0u),
                LevelControlPopulatedFor(form, 1u)
            };
            const bool modePopulated = g_lobbyModeSelection.PopulatedForm() == form &&
                g_lobbyModeSelection.PopulateAl() == 1;
            const lss::ScopedBoolFlag scope(g_callbackDispatching);
            (void)lss::dow2::ApplyGuestLobbyMirror(
                imageBase, lobby, guestProj, slotKindsReady, modePopulated, g_selects,
                GuestHostControlsStartTooltip(), levelPopulated, &SlotLevelItemFromLevel,
                g_lobbySyncState);
        } else {
            unsigned memberCount = 1u;
            unsigned slot0Item = 0u;
            unsigned slot1Item = 0u;
            unsigned guestUidLo = 0u;
            unsigned guestUidHi = 0u;
            if (!g_testEngine && party.serviceValid && party.hasParty &&
                party.localIsHost && (party.memberCount == 2u || party.memberCount == 3u) &&
                (g_lobbyModeSelection.Mode() == 2u || g_lobbyModeSelection.Mode() == 3u)) {
                memberCount = party.memberCount;
                slot0Item = g_companionSlotControls.PopulatedFor(form, 0u)
                    ? CallGetSelectionAt(form, 2u) : SlotControlItemFromSettings(0u);
                if (slot0Item == 0u || slot0Item > 4u) slot0Item = SlotControlItemFromSettings(0u);
                slot1Item = g_companionSlotControls.PopulatedFor(form, 1u)
                    ? CallGetSelectionAt(form, 3u) : SlotControlItemFromSettings(1u);
                if (slot1Item == 0u || slot1Item > 4u) slot1Item = SlotControlItemFromSettings(1u);
                guestUidLo = party.members[1].uidLo;
                guestUidHi = party.members[1].uidHi;
                if (party.memberCount == 3u) {
                    guestUidLo ^= party.members[2].uidLo * 2654435761u;
                    guestUidHi ^= party.members[2].uidHi * 2654435761u;
                }
            }
            (void)lss::dow2::ApplyHostPartySlotLayout(
                imageBase, lobby, memberCount, slot0Item, slot1Item,
                guestUidLo, guestUidHi, g_selects, g_lobbySyncState);
        }
    }
    bool partyInviteAllowed = isGuest ? guestProj.partyInviteAllowed : vanillaAllowed;
    if (!partyInviteAllowed && NativeOpenSafetyAvailable(nullptr) &&
        !LssHostHeroEditorActive() && !LssCompanionHeroEditorActive() &&
        !NativeCompanionInventorySessionActive() && !NativeHostInventorySessionActive()) {
        const unsigned mode = g_lobbyModeSelection.Mode();
        LssSessionStateV1 snap = {};
        if ((mode == 2u || mode == 3u) && ReadSessionSnapshot(&snap) &&
            snap.abi_version == LSS_SESSION_STATE_ABI_V1 &&
            snap.struct_size >= sizeof(snap) &&
            snap.phase == LSS_SESSION_EDITABLE &&
            snap.start_kind == LSS_START_NONE &&
            snap.global_mode == LSS_MODE_AI &&
            party.serviceValid && party.hasParty && party.localIsHost &&
            (party.memberCount == 1u || party.memberCount == 2u)) {
            partyInviteAllowed = true;
        }
    }
    bool allPartyRegistered = partyForm && g_boundPartyForm == partyForm;
    for (unsigned i = 0u; i < 2u && allPartyRegistered; ++i)
        allPartyRegistered = g_partyCallbacksBound[i];
    if (allPartyRegistered) SyncGuestCompanionReadyMark(imageBase, partyForm, guestInput, guestProj);
    if (allPartyRegistered &&
        (g_routedPartyForm != partyForm || g_routedPartyInviteAllowed != partyInviteAllowed)) {
        const lss::dow2::NativeLastStandMovieValue arg =
            lss::dow2::NativeLastStandMovieValue::Boolean(partyInviteAllowed);
        if (lss::dow2::InvokeNativeLastStandPartyMovieVoid(
                imageBase, partyForm, "Receive_SetLssAllowNativeOpenInvite", &arg, 1u)) {
            g_routedPartyForm = partyForm;
            g_routedPartyInviteAllowed = partyInviteAllowed;
        }
    }
    if (allLobbyRegistered && !g_testEngine) {
        const LssCopyLinkEval copyEval = EvaluateLssCopyLink(imageBase, form, party);
        const unsigned memberCountU = static_cast<unsigned>(copyEval.memberCount);
        if (copyEval.lobbyId != g_lastCopyLinkPartyLobbyId ||
            memberCountU != g_lastCopyLinkPartyMembers) {
            g_copyLinkCopiedTracker.Reset();
            g_lastCopyLinkPartyLobbyId = copyEval.lobbyId;
            g_lastCopyLinkPartyMembers = memberCountU;
        }
        const uint32_t now = GetTickCount();
        const bool copied1 = copyEval.vis.show1 && g_copyLinkCopiedTracker.IsCopied(0u, now);
        const bool copied2 = copyEval.vis.show2 && g_copyLinkCopiedTracker.IsCopied(1u, now);
        PushLssCopyLinkTextIfNeeded(imageBase, lobby);
        PushLssCopyLinkState(imageBase, lobby, copyEval.vis.show1, copyEval.vis.show2,
                             copied1, copied2, false);
    }
}

void SyncLssHiddenLobbyInvitePause(unsigned imageBase, unsigned form) {
#if defined(LSS_LOCAL_PLAY_ONLY)
    (void)imageBase;
    (void)form;
#else
    if (g_testEngine || !imageBase) return;
    bool inMatch = false;
    if (lss_network::ReadNativeDow2InMatchFlag(imageBase, &inMatch) && inMatch) return;
    LssSessionStateV1 snap = {};
    if (ReadSessionSnapshot(&snap) && snap.abi_version == LSS_SESSION_STATE_ABI_V1 &&
        snap.struct_size >= sizeof(snap) && snap.phase == LSS_SESSION_FROZEN) {
        return;
    }
    lss::dow2::NativeLastStandPartySnapshot party = {};
    if (!lss::dow2::ReadNativeLastStandPartySnapshot(imageBase, &party) ||
        !party.serviceValid || !party.hasParty || !party.localIsHost) {
        return;
    }
    const bool modalEditorActive =
        LssHostHeroEditorActive() || LssCompanionHeroEditorActive() ||
        NativeHostInventorySessionActive() || NativeCompanionInventorySessionActive();
    SyncHostEffectiveWireState(imageBase, form, party, modalEditorActive, false);
#endif
}

void ResetLssCopyLinkUiState() {
    g_copyLinkCopiedTracker.Reset();
    g_copyLinkTextMovie = {};
    g_copyLinkTextPushed = false;
    g_copyLinkStateMovie = {};
    g_copyLinkStatePushed = false;
    g_lastCopyLinkShow1 = false;
    g_lastCopyLinkShow2 = false;
    g_lastCopyLinkCopied1 = false;
    g_lastCopyLinkCopied2 = false;
    g_lastCopyLinkPartyLobbyId = 0u;
    g_lastCopyLinkPartyMembers = 0u;
}

void ResetLssLobbyCallbackBindings(const lss::dow2::NativeLastStandLobbyMovie& retainedMovie) {
    g_boundLobbyMovie = retainedMovie;
    memset(g_lobbyCallbacksBound, 0, sizeof(g_lobbyCallbacksBound));
    g_boundPartyForm = 0u;
    memset(g_partyCallbacksBound, 0, sizeof(g_partyCallbacksBound));
    g_routedLobbyMovie = {};
    g_routedLobbyValid = false;
    g_routedVanillaAllowed = false;
    g_routedPartyForm = 0u;
    g_routedPartyInviteAllowed = false;
    // A temporarily unreadable selector can rebind the callbacks on the very same
    // movie. Its guest lock may still be in effect while the controls repopulate.
    const bool keepGuestControls = g_lobbySyncState.guestLobbySuppressed &&
        g_lobbySyncState.guestSuppressedLobby == retainedMovie;
    g_lobbySyncState.Reset();
    if (keepGuestControls) {
        g_lobbySyncState.guestLobbySuppressed = true;
        g_lobbySyncState.guestSuppressedLobby = retainedMovie;
    }
    g_waitLogged = false;
    g_globalModeMaskForm = 0u;
    g_globalSoloEnabled = true;
    g_globalAiEnabled = true;
    g_lastHostModeSynced = 0xFFFFFFFFu;
    g_lastHostMemberCountSynced = 0u;
#if !defined(LSS_LOCAL_PLAY_ONLY)
    g_pendingEditableRefreshAfterEditor = false;
#endif
    g_localSyncPaintForm = 0u;
    g_localSyncPaintValid = false;
    memset(&g_localSyncPaint, 0, sizeof(g_localSyncPaint));
    ResetLssCopyLinkUiState();
}

bool IsNativeLastStandPartyGuest() {
    if (g_testEngine || !g_base) return false;
    lss::dow2::NativeLastStandPartySnapshot party = {};
    return lss::dow2::ReadNativeLastStandPartySnapshot(g_base, &party) &&
        party.serviceValid && party.hasParty && !party.localIsHost;
}

bool LobbyShowsGuestControls() {
    return g_lobbySyncState.guestLobbySuppressed;
}

void SyncOpenSyncLocalLobbyProfile(unsigned imageBase, bool lobbyVisible) {
#if defined(LSS_LOCAL_PLAY_ONLY)
    (void)imageBase;
    (void)lobbyVisible;
#else
    if (g_testEngine || !imageBase) return;
    lss::dow2::NativeLastStandPartySnapshot party = {};
    if (!lss::dow2::ReadNativeLastStandPartySnapshot(imageBase, &party) ||
        !party.serviceValid || !party.hasParty || party.memberCount < 2u) {
        return;
    }
    const bool editing = LssHostHeroEditorActive() || NativeHostInventorySessionActive();
    lss::LastStandSettings settings = {};
    lss::LastStandSettingsOrigins origins = {};
    unsigned revision = 0u;
    if (!CopyUnifiedSettings(&settings, &revision, &origins)) return;

    lss::open_sync::PeerAiProfileSnapshot profile = {};
    profile.valid = true;
    profile.revision = revision;
    for (unsigned h = 0u; h < lss::kHeroCount; ++h) {
        const lss::HostHeroProfile* hp = lss::HostProfileForMode(settings, LSS_MODE_AI, h);
        const lss::SettingsOrigin* ho = lss::HostProfileOriginForMode(origins, LSS_MODE_AI, h);
        if (HostStoredProfileValid(h, hp, ho) && hp->gear.has_cells &&
            hp->gear.count <= LSS_FROZEN_HOST_GEAR_MAX) {
            lss::open_sync::PeerAiProfileEntry& dst = profile.heroes[h];
            dst.valid = true;
            dst.level = hp->level;
            dst.gearCount = hp->gear.count;
            dst.hasCells = true;
            for (unsigned i = 0u; i < hp->gear.count; ++i) {
                dst.gear[i] = hp->gear.ordinal[i];
                dst.cells[i] = hp->gear.cells[i];
            }
        }
    }

    unsigned localHeroIdx = 0u;
    if (ReadNativeLocalHostHeroIndex(imageBase, &localHeroIdx) && localHeroIdx < lss::kHeroCount) {
        profile.hasSelectedHero = true;
        profile.selectedHeroIndex = static_cast<uint8_t>(localHeroIdx);
    }

    if (lobbyVisible && !editing) {
        lss::dow2::NativeLastStandLobbyMovie lobby = {};
        if (lss::dow2::ReadCurrentNativeLastStandLobbyMovie(imageBase, &lobby)) {
            const unsigned form = reinterpret_cast<unsigned>(lobby.form);
            if (g_localSyncPaintForm != form) {
                g_localSyncPaintForm = form;
                g_localSyncPaintValid = false;
                memset(&g_localSyncPaint, 0, sizeof(g_localSyncPaint));
            }
            lss::LocalHostPaint captured = {};
            g_localSyncPaintValid = CaptureLocalHostLobbyPaint(form, &captured);
            g_localSyncPaint = captured;
        }
    }
    if (g_localSyncPaintValid && profile.hasSelectedHero &&
        g_localSyncPaint.hero_id == profile.selectedHeroIndex) {
        profile.hasPaint = true;
        profile.paint = g_localSyncPaint;
    }
    lss::open_sync::SetOpenSyncLocalLobbyProfile(imageBase, profile, editing);
#endif
}

#undef Log
#undef LSS_UI_PREPARE_LOG

} // namespace lss::ui
