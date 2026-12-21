#include "native_lobby_preview.h"

#include "native_companion_defaults.h"
#include "../controls/lss_lobby_callbacks.h"
#include "../controls/native_lobby_localization.h"
#if !defined(LSS_LOCAL_PLAY_ONLY)
#include "../../../../adapters/dow2/network/open_party_sync.h"
#endif
#include "native_lobby_loadout.h"

#include <string.h>
#include <wchar.h>

#include "../../../../adapters/dow2/ui/controls/level_control_bridge.h"
#include "../../../../adapters/dow2/ui/lobby/controls/companion_slot_controls.h"
#include "../../../../adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"
#include "../../../../core/editor/editor_draft.h"
#include "../../../../core/model/rules/session_rules.h"
#include "../../../../core/session/profiles/companion_level_settings.h"
#include "../../../../core/session/session_coordinator.h"
#include "../../../../core/model/heroes/hero_identity.h"
#include "../../../../ui/lobby/companion_lobby_loadout_presentation.h"
#include "../../../../ui/lobby/lobby_mode_selection.h"
#include "../../../../utils/scoped_bool_flag.h"
#include "../../hero_selection/companion/lss_companion_hero_editor.h"
#include "../../runtime/game_image/native_runtime_access.h"
#include "../../runtime/native_settings.h"
#include "../../wargear/sessions/native_companion_inventory_session.h"
#include "../../wargear/sessions/native_host_inventory_session.h"

namespace lss::ui {

const char* SlotDiagSelectionToken(unsigned item);
bool CompanionKindCopySettings(void*, lss::LastStandSettings*, unsigned* revision);
bool CompanionKindCommitSettings(void*, const lss::LastStandSettings&, unsigned revision, const char** why);
bool ReconcileCustomLobbyLevel(unsigned form, unsigned slot, unsigned selected);
bool NativeOpenSafetyAvailable(const char** reason);

namespace {

#if !defined(LSS_LOCAL_PLAY_ONLY)
lss::open_sync::HostLobbySlotsSnapshot tentativeSlots = {};
bool restoreCommittedSlots = false;
unsigned tentativeGeneration = 0u;
unsigned tentativePartyLo = 0u;
unsigned tentativePartyHi = 0u;

void WithdrawCompanionDraftSlots(const NativeLobbyPreviewPorts& native) {
    if (!tentativeSlots.valid) return;
    tentativeSlots = {};
    lss::open_sync::SetOpenSyncHostLobbySlots(native.imageBase, tentativeSlots);
}

void PublishCommittedHostSlots(const NativeLobbyPreviewPorts& native) {
    const auto& published = native.session.Current();
    lss::open_sync::HostLobbySlotsSnapshot hostSlots = {};
    if (published.global_mode == LSS_MODE_AI) {
        hostSlots.valid = true;
        for (unsigned s = 0u; s < 2u; ++s) {
            const LssSessionSlotV1& src = published.slots[s];
            lss::open_sync::HostLobbySlotEntry& dst = hostSlots.slots[s];
            dst.kind = static_cast<uint8_t>(src.kind);
            dst.level = static_cast<uint8_t>((src.fields & LSS_SLOT_HAS_LEVEL) ? src.level : 0u);
            dst.heroIndex = 0xFFu;
            if (src.kind == LSS_SLOT_AI_CUSTOM) {
                const int hero = CompanionLobbyHeroIndex(src.hero);
                if (hero >= 0 && hero < static_cast<int>(lss::kHeroCount)) {
                    dst.heroIndex = static_cast<uint8_t>(hero);
                    if ((src.fields & LSS_SLOT_HAS_GEAR) &&
                        src.gear_count <= LSS_FROZEN_HOST_GEAR_MAX) {
                        dst.gearCount = static_cast<uint8_t>(src.gear_count);
                        bool haveCells = true;
                        if (src.gear_count > 0u) {
                            unsigned cells[LSS_FROZEN_HOST_GEAR_MAX] = {};
                            haveCells = ReadAiCustomGearCells(
                                s + 1u, published.generation, static_cast<unsigned>(hero),
                                src.gear, src.gear_count, cells) == 1;
                            if (haveCells) {
                                for (unsigned k = 0u; k < src.gear_count; ++k) {
                                    dst.cells[k] = static_cast<uint8_t>(cells[k]);
                                }
                            }
                        }
                        dst.hasCells = haveCells ? 1u : 0u;
                        for (unsigned k = 0u; k < src.gear_count; ++k) {
                            dst.gear[k] = static_cast<uint16_t>(src.gear[k]);
                        }
                        dst.customReady = ((src.fields & LSS_SLOT_HAS_HERO) && haveCells) ? 1u : 0u;
                    }
                }
            }
        }
    }
    lss::open_sync::SetOpenSyncHostLobbySlots(native.imageBase, hostSlots);
    tentativeSlots = {};
    restoreCommittedSlots = false;
}

bool PublishCompanionDraftSlots(const NativeLobbyPreviewPorts& native) {
    const auto& draft = native.companionDraft.Current();
    const auto& session = native.session.Current();
    if (native.testEngine || !native.engineThread || GetCurrentThreadId() != native.engineThread ||
        !DetachedAiDraftMatches(&draft, &session)) return false;
    lss::dow2::NativeLastStandPartySnapshot party = {};
    if (!lss::dow2::ReadNativeLastStandPartySnapshot(native.imageBase, &party) ||
        !party.serviceValid || !party.hasParty || !party.localIsHost || party.memberCount != 2u) return false;
    if (restoreCommittedSlots && tentativeGeneration == draft.generation &&
        (tentativePartyLo != party.partyUidLo || tentativePartyHi != party.partyUidHi)) return false;
    const unsigned guestSlot = session.slots[1].kind == LSS_SLOT_OPEN ? 1u : 0u;
    if (draft.slot == guestSlot) return false;
    // Hero Select and Wargear release their own panels during Back/Ready.
    // The matching live draft still owns this seat across that handoff.
    if (!LssCompanionHeroEditorActive() && !NativeCompanionInventorySessionActive())
        return tentativeSlots.valid && tentativeGeneration == draft.generation &&
            tentativeSlots.slots[draft.slot].kind == LSS_SLOT_AI_CUSTOM;
    if (draft.stage == 1u && (!LssCompanionHeroEditorActive() || LssCompanionHeroEditorSlot() != draft.slot ||
        LssCompanionHeroEditorGeneration() != draft.generation ||
        LssCompanionHeroEditorParent() != native.lobbyMode.PopulatedForm())) return false;
    lss::HeroGear gear = {};
    const bool hasGear = ReadLssCompanionDraftLobbyGear(draft, &gear);
    if (draft.stage == 2u && !hasGear) return false;

    lss::open_sync::HostLobbySlotsSnapshot slots = {};
    slots.valid = true;
    slots.slots[guestSlot].kind = LSS_SLOT_OPEN;
    slots.slots[guestSlot].heroIndex = 0xFFu;
    auto& card = slots.slots[draft.slot];
    card.kind = LSS_SLOT_AI_CUSTOM;
    card.level = static_cast<uint8_t>(draft.level);
    card.heroIndex = draft.heroIndex < lss::kHeroCount ? static_cast<uint8_t>(draft.heroIndex) : 0xFFu;
    if (hasGear && gear.present && gear.has_cells && gear.count <= lss::kHeroGearMax) {
        card.hasCells = 1u;
        card.gearCount = static_cast<uint8_t>(gear.count);
        for (unsigned i = 0u; i < gear.count; ++i) {
            if (gear.ordinal[i] > UINT16_MAX || gear.cells[i] >= lss::kHeroGearMax) return false;
            card.gear[i] = static_cast<uint16_t>(gear.ordinal[i]);
            card.cells[i] = static_cast<uint8_t>(gear.cells[i]);
        }
    }
    if (!lss::open_sync::HostLobbySlotsEqual(tentativeSlots, slots))
        lss::open_sync::SetOpenSyncHostLobbySlots(native.imageBase, slots);
    tentativeSlots = slots;
    tentativeGeneration = draft.generation;
    tentativePartyLo = party.partyUidLo;
    tentativePartyHi = party.partyUidHi;
    restoreCommittedSlots = true;
    return true;
}
#endif

void SetAiCompositionStartBlocked(const NativeLobbyPreviewPorts& native, unsigned form, bool blocked) {
    static bool restrictionActive = false;
    // An active restriction is projected again if the engine recreates the movie.
    if ((!blocked && !restrictionActive) || native.testEngine ||
        !native.engineThread || GetCurrentThreadId() != native.engineThread) return;

    lss::dow2::NativeLastStandLobbyMovie lobby = {};
    if (!lss::dow2::ReadCurrentNativeLastStandLobbyMovie(native.imageBase, &lobby) ||
        lobby.form != reinterpret_cast<void*>(form)) return;
    const auto value = lss::dow2::NativeLastStandMovieValue::Boolean(blocked);
    if (lss::dow2::InvokeNativeLastStandLobbyMovie(native.imageBase, lobby, "Receive_SetLssAiCompositionBlocked", &value, 1u))
        restrictionActive = blocked;
}

void SetAiStartTooltipOverride(const NativeLobbyPreviewPorts& native, unsigned form,
                               const wchar_t* text) {
    static unsigned lastForm = 0u;
    static wchar_t lastText[256] = L"";
    const wchar_t* nextText = (text && text[0]) ? text : L"";
    if (native.testEngine || !native.engineThread || GetCurrentThreadId() != native.engineThread)
        return;
    if (lastForm == form && wcscmp(lastText, nextText) == 0) return;
    lss::dow2::NativeLastStandLobbyMovie lobby = {};
    if (!lss::dow2::ReadCurrentNativeLastStandLobbyMovie(native.imageBase, &lobby) ||
        lobby.form != reinterpret_cast<void*>(form)) return;
    const auto value = lss::dow2::NativeLastStandMovieValue::Text(nextText);
    if (lss::dow2::InvokeNativeLastStandLobbyMovie(
            native.imageBase, lobby, "Receive_SetLssStartTooltipOverride", &value, 1u)) {
        lastForm = form;
        lstrcpynW(lastText, nextText, ARRAYSIZE(lastText));
    }
}

} // namespace

// Route the stock rows only after the current lobby and session agree.
unsigned AiLobbyRowClickDisposition(unsigned form, unsigned slot, bool context,
                                    const LssSessionStateV1* state, bool snapshotValid) {
    const auto& native = NativeLobbyPreviewBindings();
    const bool knownAi = native.lobbyMode.Mode() == 2u || native.lobbyMode.Mode() == 3u ||
                         (snapshotValid && state && state->global_mode == LSS_MODE_AI);
    if (slot >= 2u) return 0u;
    if (!context) return 1u;
    const unsigned globalItem = CallGetSelectionAt(form, 1u);
    if (globalItem == 0u || globalItem == 1u) return knownAi ? 1u : 0u;
    if (globalItem != 2u) return 1u;
    if (!snapshotValid || !state || state->global_mode != LSS_MODE_AI ||
        state->phase != LSS_SESSION_EDITABLE || state->start_kind != LSS_START_NONE ||
        !(state->validity & LSS_SNAPSHOT_SELECTION_VALID)) return 1u;

    for (unsigned i = 0u; i < 2u; ++i) {
        if (!native.companionSlots.PopulatedFor(form, i)) return 1u;
        const unsigned expectedKind = CompanionKindFromItem(CallGetSelectionAt(form, 2u + i));
        const LssSessionSlotV1* tuple = &state->slots[i];
        if (expectedKind == LSS_SLOT_UNKNOWN || !(tuple->fields & LSS_SLOT_HAS_KIND) ||
            tuple->kind != expectedKind) return 1u;
        if (lss::IsVacantCompanionKind(expectedKind)) {
            if (tuple->fields != LSS_SLOT_HAS_KIND || tuple->level || tuple->gear_count) return 1u;
            for (unsigned j = 0u; j < sizeof(tuple->hero); ++j) if (tuple->hero[j]) return 1u;
            for (unsigned j = 0u; j < 7u; ++j) if (tuple->gear[j]) return 1u;
        }
    }
    if (!lss::AiLobbyCompositionValid(state->slots[0].kind, state->slots[1].kind)) return 1u;
    LssSessionStateV1 confirmed;
    if (!ReadSessionSnapshot(&confirmed) || memcmp(state, &confirmed, sizeof(confirmed)) != 0)
        return 1u;
    if (state->slots[slot].kind == LSS_SLOT_OPEN)
        return NativeOpenSafetyAvailable(0) ? 2u : 1u;
    if (state->slots[slot].kind == LSS_SLOT_AI_CUSTOM) return 3u;
    return 1u;
}

unsigned __attribute__((force_align_arg_pointer)) __cdecl NativeHeroClickRoute(unsigned panel,
                                                                         const char* rowPayload,
                                                                         unsigned* saved) {
    (void)saved;
    const auto& native = NativeLobbyPreviewBindings();
    const auto& click = NativeLobbyHeroClickBindings();
    // The host and companion share this movie. Do not let any lobby click reach
    // the stock editor until the companion owner and terminal recovery retire.
    if (click.hostTransitionActive()) return 1u;
    if (LssCompanionHeroEditorActive()) return 1u;
    if (!click.inputEnabled()) {
        const unsigned rowVa = (unsigned)(ULONG_PTR)rowPayload;
        const bool aiRow = rowPayload && (ULONG_PTR)rowPayload == (ULONG_PTR)rowVa &&
            rowVa <= 0xFFFFFFFEu && ReadableRange(rowVa, 2u) && rowPayload[1] == '\0' &&
            (rowPayload[0] == '1' || rowPayload[0] == '2');
        return aiRow ? 1u : 0u; // keep the native host route intact
    }
    if (NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive()) return 1u;

    if (click.companionStage == 1u && click.stockBackHold) {
        native.log("LSS_UI AI_HERO_CLICK decision=consume_refused reason=stock_back_diagnostic_hold "
            "panel=0x%08X owner_retained=1", panel);
        return 1u;
    }
    const LONG eventNumber = InterlockedIncrement(&click.eventCount);
    unsigned row = 0xFFFFFFFFu;
    bool payloadValid = false;
    const unsigned payloadVa = (unsigned)(ULONG_PTR)rowPayload;
    if (rowPayload && (ULONG_PTR)rowPayload == (ULONG_PTR)payloadVa &&
        payloadVa <= 0xFFFFFFFEu && ReadableRange(payloadVa, 2u)) {
        const char first = rowPayload[0];
        const char terminator = rowPayload[1];
        if (terminator == '\0' && first >= '0' && first <= '2') {
            row = (unsigned)(first - '0');
            payloadValid = true;
        }
    }

    const DWORD threadId = GetCurrentThreadId();
    const bool engineThreadMatch = native.engineThread != 0u && threadId == native.engineThread;
    const bool panelReadable = panel != 0u && panel <= 0xFFFFFFFFu - 0x2Fu &&
                               ReadableRange(panel, 0x30u);
    const unsigned parent = panelReadable ? *(const unsigned*)(panel + 0x2Cu) : 0u;
    const bool parentMatches = panelReadable && parent != 0u && parent == native.lobbyMode.PopulatedForm();
    const bool formValid = parentMatches && native.lobbyMode.PopulateAl() == 1 &&
                           parent <= 0xFFFFFFFFu - 3u && ReadableRange(parent, 4u) &&
                           *(const unsigned*)parent == FormVtableExpected();

    LssSessionStateV1 state;
    const bool snapshotRead = ReadSessionSnapshot(&state);
    const bool snapshotValid = snapshotRead &&
        state.abi_version == LSS_SESSION_STATE_ABI_V1 && state.struct_size >= sizeof(state);
    const bool selectionValid = snapshotValid &&
        (state.validity & LSS_SNAPSHOT_SELECTION_VALID) != 0u;
    const bool editableAi = selectionValid && state.phase == LSS_SESSION_EDITABLE &&
        state.start_kind == LSS_START_NONE && state.global_mode == LSS_MODE_AI;
    const bool aiRow = payloadValid && (row == 1u || row == 2u);
    const unsigned slot = aiRow ? row - 1u : 0xFFFFFFFFu;
    const bool kindPresent = snapshotValid && aiRow &&
        (state.slots[slot].fields & LSS_SLOT_HAS_KIND) != 0u;
    const bool aiCustom = snapshotValid && state.global_mode == LSS_MODE_AI && kindPresent &&
                          state.slots[slot].kind == LSS_SLOT_AI_CUSTOM;
    const bool passiveAi = snapshotValid && state.global_mode == LSS_MODE_AI && kindPresent &&
        (state.slots[slot].kind == LSS_SLOT_AI_RANDOM ||
         state.slots[slot].kind == LSS_SLOT_EMPTY);
    const bool panelPinned = panelReadable && native.imageBase >= click.preferredImageBase &&
        *(const unsigned*)panel == click.receiverVtableEntry + (native.imageBase - click.preferredImageBase);
    const bool clickContext = engineThreadMatch && panelPinned && parentMatches && formValid;
    const unsigned rowDisposition = aiRow ?
        AiLobbyRowClickDisposition(parent, slot, clickContext, &state, snapshotValid) : 0u;

    if (!payloadValid) {
        const bool knownAi = native.lobbyMode.Mode() == 2u || native.lobbyMode.Mode() == 3u ||
                             (snapshotValid && state.global_mode == LSS_MODE_AI);
        if (eventNumber > 0 && eventNumber <= click.logCap)
            native.log("LSS_UI AI_HERO_CLICK event=%ld decision=%s reason=payload_not_single_row "
                "payload=0x%08X thread=%lu engine_thread=%u", eventNumber,
                knownAi ? "consume" : "stock", payloadVa, threadId, engineThreadMatch ? 1u : 0u);
        return knownAi ? 1u : 0u;
    }
    if (aiRow && IsNativeLastStandPartyGuest()) {
        if (row == 2u && snapshotValid && state.global_mode == LSS_MODE_AI) {
            if (eventNumber > 0 && eventNumber <= click.logCap)
                native.log("LSS_UI AI_HERO_CLICK event=%ld row=%u decision=consume_guest_readonly",
                    eventNumber, row);
            return 1u;
        }
        return 0u;
    }
    if (aiRow && rowDisposition == 1u) {
        if (eventNumber > 0 && eventNumber <= click.logCap)
            native.log("LSS_UI AI_HERO_CLICK event=%ld row=%u decision=consume_refused reason=unverified_ai_row", eventNumber, row);
        return 1u;
    }
    if (aiRow && (rowDisposition == 0u || rowDisposition == 2u)) return 0u;
    if (aiRow && click.companionStage != 1u) return 1u;
    if (passiveAi) {
        // A neutral RANDOM or absent companion never falls through to the host editor,
        // including a stale click arriving after its portrait button was disabled.
        if (eventNumber > 0 && eventNumber <= click.logCap)
            native.log("LSS_UI AI_HERO_CLICK event=%ld row=%u slot=%u decision=consume_passive "
                "mode=%u phase=%u kind=%u route_attempted=0",
                eventNumber, row, slot + 1u, state.global_mode, state.phase,
                state.slots[slot].kind);
        return 1u;
    }
    if (!aiCustom) {
        if (eventNumber > 0 && eventNumber <= click.logCap)
            native.log("LSS_UI AI_HERO_CLICK event=%ld row=%u decision=stock mode=%u phase=%u "
                "snapshot=%u selection=%u kind=%u kind_present=%u",
                eventNumber, row, snapshotValid ? state.global_mode : 0xFFFFFFFFu,
                snapshotValid ? state.phase : 0xFFFFFFFFu, snapshotValid ? 1u : 0u,
                selectionValid ? 1u : 0u,
                kindPresent ? state.slots[slot].kind : static_cast<unsigned>(LSS_SLOT_UNKNOWN),
                kindPresent ? 1u : 0u);
        return 0u;
    }

    // Once the incoming row and AI_CUSTOM slot are proven, consume this native host route even
    // if editability or an owner/thread guard refuses to open the AI editor. Falling through here
    // would send that AI portrait into the stock host-profile editor.
    if (!editableAi || !engineThreadMatch || !panelReadable || !parentMatches || !formValid) {
        if (eventNumber > 0 && eventNumber <= click.logCap)
            native.log("LSS_UI AI_HERO_CLICK event=%ld row=%u slot=%u decision=consume_refused "
                "thread=%u panel_readable=%u parent_match=%u form_valid=%u panel=0x%08X "
                "parent=0x%08X populated_form=0x%08X",
                eventNumber, row, slot + 1u, engineThreadMatch ? 1u : 0u,
                panelReadable ? 1u : 0u, parentMatches ? 1u : 0u, formValid ? 1u : 0u,
                panel, parent, native.lobbyMode.PopulatedForm());
        return 1u;
    }

    const bool opened = OpenLssCompanionHeroEditor(parent, slot, 9u, &state);
    if (eventNumber > 0 && eventNumber <= click.logCap)
        native.log("LSS_UI AI_HERO_CLICK event=%ld row=%u slot=%u decision=consume route_attempted=1 "
            "opened=%u panel=0x%08X parent=0x%08X generation=%u kind=AI_CUSTOM",
            eventNumber, row, slot + 1u, opened ? 1u : 0u, panel, parent, state.generation);
    return 1u;
}

bool CanEditLssCompanionSeat(unsigned slot, const LssSessionStateV1& session) {
    if (slot >= 2u || session.slots[slot].kind != LSS_SLOT_AI_CUSTOM) return false;
    const auto& native = NativeLobbyPreviewBindings();
    if (native.testEngine) return true;
    lss::dow2::NativeLastStandPartySnapshot party = {};
    if (!lss::dow2::ReadNativeLastStandPartySnapshot(native.imageBase, &party) || !party.serviceValid)
        return false;
    if (!party.hasParty) return !party.partyRecordCount;
    if (!party.localIsHost) return false;
    if (party.memberCount == 1u) return true;
    if (party.memberCount != 2u) return false;
    // The editor holds the pre-join lobby selection. An existing OPEN takes
    // the guest; with two CUSTOM slots the lobby opens AI1 on arrival.
    const unsigned guestSlot = session.slots[1].kind == LSS_SLOT_OPEN ? 1u : 0u;
    return slot != guestSlot;
}

static bool KeepJoinedPlayersOpen(unsigned form, unsigned memberCount,
                                 const LssSessionStateV1& previous, unsigned items[2],
                                 bool& inHandler, bool promotedOut[2]) {
    promotedOut[0] = false;
    promotedOut[1] = false;
    if (memberCount != 2u && memberCount != 3u) return true;
    // A click from the last visible frame can arrive as the guest joins.
    // The previous AI selection identifies the seat before that click.
    unsigned occupied = items[1] == 4u && items[0] != 4u ? 1u : 0u;
    if (previous.global_mode == LSS_MODE_AI && previous.phase == LSS_SESSION_EDITABLE &&
        (previous.validity & LSS_SNAPSHOT_SELECTION_VALID)) {
        if (previous.slots[0].kind == LSS_SLOT_OPEN) occupied = 0u;
        else if (previous.slots[1].kind == LSS_SLOT_OPEN) occupied = 1u;
    }
    for (unsigned slot = 0u; slot < 2u; ++slot) {
        if ((memberCount == 2u && slot != occupied) || items[slot] == 4u) continue;
        const lss::ScopedBoolFlag scope(inHandler);
        if (CallSelectSlot(form, slot, 4u) <= 0 || CallGetSelectionAt(form, 2u + slot) != 4u)
            return false;
        items[slot] = 4u;
        promotedOut[slot] = true;
    }
    return true;
}

void RefreshEditableSession(bool force) {
    const auto& native = NativeLobbyPreviewBindings();
    if ((native.entryRefreshActive && !force) || native.inHandler || native.startInHandler) return;
    // The host editor carries this session until it returns to the lobby.
    if (native.hostOwnsSession() || LobbyShowsGuestControls()) {
#if !defined(LSS_LOCAL_PLAY_ONLY)
        WithdrawCompanionDraftSlots(native);
#endif
        return;
    }
#if !defined(LSS_LOCAL_PLAY_ONLY)
    if (native.companionDraft.Current().active) {
        const DWORD now = GetTickCount();
        if (!force && native.lastPoll && now - native.lastPoll < 200u) return;
        native.lastPoll = now;
        if (!PublishCompanionDraftSlots(native)) WithdrawCompanionDraftSlots(native);
        return;
    }
    if (restoreCommittedSlots) force = true;
#endif
    if (NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive()) return;
    // The editor owns its entry tuple until Cancel or the committed-level handoff completes.
    if (!CanObserveCompanionLobbyLevels(LssCompanionHeroEditorActive(),
                                        NativeCompanionInventorySessionActive(),
                                        native.companionDraft.Current().active)) return;
    if (native.session.Current().phase != LSS_SESSION_EDITABLE || !native.lobbyMode.PopulatedForm() || native.lobbyMode.PopulateAl() != 1 ||
        native.lobbyMode.WrittenItem() < 0) return;
    lss::dow2::NativeLastStandPartySnapshot party = {};
    if (!native.testEngine &&
        lss::dow2::ReadNativeLastStandPartySnapshot(native.imageBase, &party) &&
        party.hasParty && !party.localIsHost) {
        return;
    }
    const DWORD now = GetTickCount();
    if (!force && native.lastPoll && (DWORD)(now - native.lastPoll) < 200u) return;
    native.lastPoll = now;
    const unsigned form = native.lobbyMode.PopulatedForm();
    if (!ReadableRange(form, 4u) || *(const unsigned*)form != FormVtableExpected()) return;
    // Read the current mode before previewing. Initial and unchanged picks do not write,
    // and persist=0 bypasses the preference writer.
    const unsigned picksBefore = native.picks;
    native.inHandler = true;
    ReadBackPick(form, native.turns);
    native.inHandler = false;
    if (NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive()) return;
    if (native.picks != picksBefore)
        native.log("LSS_UI GLOBAL_MODE_POLL source=editable_poll form=0x%08X item=%u mode=%u "
            "persist=%u generation=%u", form, native.lastRead, native.lobbyMode.Mode(), native.persist,
            native.session.Current().generation);
    const unsigned item = CallGetSelection(form);
    if (NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive()) return;
    unsigned mode = 0u;
    if (!LegacyModeFromGlobalItem(item, &mode) ||
        item != GlobalItemFromLegacyMode(native.lobbyMode.Mode())) return;
    LssSessionStateV1 preview;
    memset(&preview, 0, sizeof(preview));
    preview.abi_version = LSS_SESSION_STATE_ABI_V1;
    preview.struct_size = sizeof(preview);
    preview.phase = LSS_SESSION_EDITABLE;
    preview.start_kind = LSS_START_NONE;
    preview.global_mode = GlobalModeFromLegacy(mode);
    if (preview.global_mode != LSS_MODE_AI) {
        SetAiCompositionStartBlocked(native, form, false);
        SetAiStartTooltipOverride(native, form, L"");
        RefreshNativeCustomDefaultValues(preview.global_mode, NULL, NULL);
    }
    preview.legacy_mode = mode;
    preview.generation = native.session.Current().generation;
    preview.validity = LSS_SNAPSHOT_SELECTION_VALID;
    if (mode <= 1u) preview.validity |= LSS_SNAPSHOT_TUPLE_VALID;
    else if (mode == 2u || mode == 3u) {
        const bool slotControlsReady =
            native.companionSlots.PopulatedFor(form, 0u) &&
            native.companionSlots.PopulatedFor(form, 1u) &&
            LevelControlPopulatedFor(form, 0u) &&
            LevelControlPopulatedFor(form, 1u);
        if (slotControlsReady) {
            unsigned slotItems[2] = {
                CallGetSelectionAt(form, 2u), CallGetSelectionAt(form, 3u)
            };
            const unsigned levelItems[2] = {
                CallGetSelectionAt(form, 4u), CallGetSelectionAt(form, 5u)
            };
            unsigned slotLevels[2] = { 0u, 0u };
            if (native.slotDiagnostics == 1u) {
                SlotDiagRememberSelection(form, 0u, "editable_poll", slotItems[0], false);
                SlotDiagRememberSelection(form, 1u, "editable_poll", slotItems[1], false);
            }
            if (slotItems[0] == 0u || slotItems[0] > kSlotItemMaxIndex ||
                slotItems[1] == 0u || slotItems[1] > kSlotItemMaxIndex) {
                native.log("LSS_UI PREVIEW refused=slot_item_invalid form=0x%08X item1=%u item2=%u",
                    form, slotItems[0], slotItems[1]);
                return;
            }
            const unsigned joinedHumans = (!native.testEngine && party.hasParty && party.memberCount >= 1u)
                ? party.memberCount : 1u;
            bool promotedSlots[2] = { false, false };
            if (!KeepJoinedPlayersOpen(form, joinedHumans, native.session.Current(), slotItems,
                                       native.inHandler, promotedSlots)) return;
            const auto firstKind = CompanionKindFromItem(slotItems[0]);
            const auto secondKind = CompanionKindFromItem(slotItems[1]);
            lss::AiStartBlockReason blockReason = lss::AiStartBlockReason::None;
            if (!native.testEngine && joinedHumans >= 2u) {
#if !defined(LSS_LOCAL_PLAY_ONLY)
                lss::GuestModCompatStatus guestCompats[lss::open_sync::kMaxSyncedGuests] = {};
                bool guestEditing[lss::open_sync::kMaxSyncedGuests] = {};
                unsigned compatCount = 0u;
                lss::open_sync::QueryHostGuestModCompatList(guestCompats, guestEditing, &compatCount);
                blockReason = lss::ClassifyAiStartBlock(
                    firstKind, secondKind, joinedHumans, guestCompats, guestEditing, compatCount, nullptr);
#else
                blockReason = lss::ClassifyAiStartBlock(
                    firstKind, secondKind, joinedHumans, lss::GuestModCompatStatus::MissingMod, false, nullptr);
#endif
            } else {
                blockReason = lss::ClassifyAiStartBlock(
                    firstKind, secondKind, joinedHumans, lss::GuestModCompatStatus::Compatible, false, nullptr);
            }
            if (preview.global_mode == LSS_MODE_AI && blockReason != lss::AiStartBlockReason::None) {
                SetAiCompositionStartBlocked(native, form, true);
                SetAiStartTooltipOverride(native, form, StartBlockTooltipForReason(blockReason));
            }
            const bool levelsValid[2] = {
                SlotLevelFromItem(levelItems[0], &slotLevels[0]),
                SlotLevelFromItem(levelItems[1], &slotLevels[1])
            };
            if (!levelsValid[0] || !levelsValid[1]) {
                for (unsigned slot = 0u; slot < 2u; ++slot)
                    if (!levelsValid[slot] && slotItems[slot] == 2u)
                        (void)ReconcileCustomLobbyLevel(form, slot, 0u);
                native.log("LSS_UI PREVIEW refused=slot_level_item_invalid form=0x%08X item1=%u item2=%u",
                    form, levelItems[0], levelItems[1]);
                return;
            }
            const char* kinds[2] = {
                SlotDiagSelectionToken(slotItems[0]), SlotDiagSelectionToken(slotItems[1])
            };
            if (!lss::AiLobbyCompositionValid(firstKind, secondKind)) {
                native.log("LSS_UI PREVIEW refused=invalid_lobby_composition form=0x%08X ai1_kind=%s ai2_kind=%s",
                    form, kinds[0], kinds[1]);
                return;
            }
            if (NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive()) return;
            // The movie reuses one level control for RANDOM and CUSTOM. Restore
            // the incoming kind's level before interpreting that control as an edit.
            for (unsigned slot = 0u; slot < 2u; ++slot) {
                const auto kind = CompanionKindFromItem(slotItems[slot]);
                if ((kind != LSS_SLOT_AI_RANDOM && kind != LSS_SLOT_AI_CUSTOM) ||
                    !native.kindPreferences.KindChanged(form, slot, slotItems[slot])) continue;
                lss::LastStandSettings saved = {};
                if (!CopyUnifiedSettings(&saved, nullptr)) return;
                const unsigned incoming = lss::CompanionLobbyLevel(saved.companions[slot], kind);
                if (slotLevels[slot] == incoming) continue;
                const lss::ScopedBoolFlag scope(native.inHandler);
                if (CallSelectSlotLevel(form, slot, incoming) <= 0 ||
                    !SlotLevelFromItem(CallGetSelectionAt(form, 4u + slot), &slotLevels[slot]) ||
                    slotLevels[slot] != incoming) return;
            }
            const CompanionKindPersistencePorts kindPorts = {
                0, &CompanionKindCopySettings, &CompanionKindCommitSettings
            };
            const char* kindWhy = 0;
            const CompanionKindPersistenceResult kindResult = native.kindPreferences.Observe(
                form, slotItems, native.persist == 1u, kindPorts, &kindWhy);
            if (kindResult == CompanionKindPersistenceResult::Refused)
                native.log("LSS_UI SLOT_KIND_WRITE saved=0 form=0x%08X reason=%s",
                    form, kindWhy ? kindWhy : "configuration_refused");
            // Programmatic guest-arrival promotion arms g_companionKindPersistence via
            // AfterCompanionSelect before Observe runs, so persist promoted OPEN seats
            // explicitly to LSS.ini while preserving all saved companion builds.
            if ((promotedSlots[0] || promotedSlots[1]) && native.persist == 1u) {
                lss::LastStandSettings promotedSettings = {};
                unsigned promotedRevision = 0u;
                const char* promoteWhy = 0;
                if (CompanionKindCopySettings(0, &promotedSettings, &promotedRevision)) {
                    bool needsWrite = false;
                    for (unsigned slot = 0u; slot < 2u; ++slot) {
                        if (promotedSlots[slot] && promotedSettings.companions[slot].kind != LSS_SLOT_OPEN) {
                            promotedSettings.companions[slot].kind = LSS_SLOT_OPEN;
                            needsWrite = true;
                        }
                    }
                    if (needsWrite &&
                        lss::AiLobbyCompositionValid(promotedSettings.companions[0].kind,
                                                     promotedSettings.companions[1].kind) &&
                        !CompanionKindCommitSettings(0, promotedSettings, promotedRevision, &promoteWhy)) {
                        native.log("LSS_UI SLOT_KIND_WRITE saved=0 form=0x%08X reason=%s",
                            form, promoteWhy ? promoteWhy : "configuration_refused");
                    }
                }
            }
            for (unsigned slot = 0u; slot < 2u; ++slot)
                if (slotItems[slot] == 2u &&
                    !ReconcileCustomLobbyLevel(form, slot, slotLevels[slot])) return;
            RefreshNativeCustomDefaultValues(preview.global_mode, slotItems, slotLevels);
            (void)FillSessionTupleForSelectedKinds(kinds, &preview);
            bool tupleValid = true;
            bool hasCustom = false;
            bool customComplete = true;
            for (unsigned slot = 0u; slot < 2u; ++slot) {
                LssSessionSlotV1* tupleSlot = &preview.slots[slot];
                if (lss::IsVacantCompanionKind(tupleSlot->kind)) continue;
                if (!FreshCustomIdentityOnlyTuple(slot, tupleSlot) &&
                    !NativeCustomEffectiveDefaultTuple(slot, tupleSlot)) {
                    tupleSlot->level = slotLevels[slot];
                    tupleSlot->fields |= LSS_SLOT_HAS_LEVEL;
                }
                if (tupleSlot->kind == LSS_SLOT_AI_RANDOM) continue;
                hasCustom = true;
                if ((tupleSlot->fields & (LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR)) !=
                    (LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR)) {
                    tupleValid = false;
                    customComplete = false;
                }
            }
            preview.validity &= ~(LSS_SNAPSHOT_TUPLE_VALID | LSS_SNAPSHOT_CUSTOM_COMPLETE);
            if (tupleValid) preview.validity |= LSS_SNAPSHOT_TUPLE_VALID;
            if (tupleValid && hasCustom && customComplete)
                preview.validity |= LSS_SNAPSHOT_CUSTOM_COMPLETE;
            if (preview.global_mode == LSS_MODE_AI) {
                if (blockReason == lss::AiStartBlockReason::None && !tupleValid) {
                    blockReason = lss::AiStartBlockReason::InvalidComposition;
                }
                const bool blocked = (blockReason != lss::AiStartBlockReason::None);
                SetAiCompositionStartBlocked(native, form, blocked);
                SetAiStartTooltipOverride(
                    native, form, blocked ? StartBlockTooltipForReason(blockReason) : L"");
            }
            native.log("LSS_UI PREVIEW_LEVELS form=0x%08X ai1=%u ai2=%u source=dropdown",
                form, slotLevels[0], slotLevels[1]);
        } else {
            // Before both controls were populated on this exact form, retain the established
            // preset/store preview rather than reading an uninitialized native dropdown.
            (void)FillSessionTuple(mode, &preview);
        }
    } else (void)FillSessionTuple(mode, &preview);
    if (NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive()) return;
    const bool changed = native.session.PublishPreview(preview);
#if !defined(LSS_LOCAL_PLAY_ONLY)
    if (!native.testEngine && (changed || restoreCommittedSlots)) PublishCommittedHostSlots(native);
#endif
    if (!changed) return;
    native.lobbyMode.AdoptMode(mode);
    native.modeSource = "preview";
    native.log("LSS_UI PREVIEW phase=EDITABLE generation=%u legacy_mode=%u global_mode=%u validity=0x%X "
        "ai1_kind=%u ai2_kind=%u",
        native.session.Current().generation, native.session.Current().legacy_mode, native.session.Current().global_mode, native.session.Current().validity,
        native.session.Current().slots[0].kind, native.session.Current().slots[1].kind);
}

bool PrepareNativeAiHeroEntry(unsigned form, unsigned slot,
                              const LssSessionStateV1* previous, LssSessionStateV1* accepted) {
    const auto& native = NativeLobbyPreviewBindings();
    if (!previous || !accepted || slot >= 2u || native.entryRefreshActive || native.inHandler ||
        native.startInHandler || NativeCompanionInventorySessionActive() ||
        NativeHostInventorySessionActive() ||
        !native.engineThread || GetCurrentThreadId() != native.engineThread ||
        !CanObserveCompanionLobbyLevels(LssCompanionHeroEditorActive(),
                                        NativeCompanionInventorySessionActive(),
                                        native.companionDraft.Current().active) ||
        !form || form != native.lobbyMode.PopulatedForm() ||
        native.lobbyMode.PopulateAl() != 1 || !ReadableRange(form, sizeof(unsigned)) ||
        *(const unsigned*)form != FormVtableExpected() ||
        !native.companionSlots.PopulatedFor(form, slot) || !LevelControlPopulatedFor(form, slot))
        return false;
    LssSessionStateV1 before;
    if (!ReadSessionSnapshot(&before) || memcmp(&before, previous, sizeof(before)) != 0 ||
        !lss::DraftStateValid(&before, slot, before.generation)) return false;
    struct EntryRefreshScope {
        explicit EntryRefreshScope(bool& active) : active_(active) { active_ = true; }
        EntryRefreshScope(const EntryRefreshScope&) = delete;
        EntryRefreshScope& operator=(const EntryRefreshScope&) = delete;
        ~EntryRefreshScope() { active_ = false; }
        bool& active_;
    } refreshScope(native.entryRefreshActive);
    if (CallGetSelectionAt(form, 2u + slot) != 2u) return false;
    unsigned selected = 0u;
    if (!SlotLevelFromItem(CallGetSelectionAt(form, 4u + slot), &selected)) {
        (void)ReconcileCustomLobbyLevel(form, slot, 0u);
        return false;
    }
    LssSessionStateV1 stableBeforeRefresh;
    if (!ReadSessionSnapshot(&stableBeforeRefresh) ||
        memcmp(&before, &stableBeforeRefresh, sizeof(before)) != 0) return false;
    RefreshEditableSession(true);
    if (NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive() ||
        native.inHandler || native.startInHandler ||
        !CanObserveCompanionLobbyLevels(LssCompanionHeroEditorActive(),
                                        NativeCompanionInventorySessionActive(),
                                        native.companionDraft.Current().active) ||
        form != native.lobbyMode.PopulatedForm() || native.lobbyMode.PopulateAl() != 1 ||
        !ReadableRange(form, sizeof(unsigned)) || *(const unsigned*)form != FormVtableExpected() ||
        !native.companionSlots.PopulatedFor(form, slot) || !LevelControlPopulatedFor(form, slot))
        return false;
    unsigned selectedAfter = 0u;
    LssSessionStateV1 after;
    lss::LastStandSettings settings;
    lss::LastStandSettingsOrigins origins;
    unsigned settingsRevision = 0u;
    if (!SlotLevelFromItem(CallGetSelectionAt(form, 4u + slot), &selectedAfter) ||
        selectedAfter != selected || !ReadSessionSnapshot(&after) || !after.generation ||
        (after.generation != before.generation && after.generation != before.generation + 1u) ||
        !lss::DraftStateValid(&after, slot, after.generation) ||
        after.slots[slot].level != selected ||
        !CopyUnifiedSettings(&settings, &settingsRevision, &origins) ||
        !CustomCompanionLevelAccepted(settings, origins, slot, selected) ||
        AiLobbyRowClickDisposition(form, slot, true, &after, true) != 3u)
        return false;
    unsigned confirmed = 0u;
    if (!LevelControlPopulatedFor(form, slot) ||
        !SlotLevelFromItem(CallGetSelectionAt(form, 4u + slot), &confirmed) || confirmed != selected)
        return false;
    lss::LastStandSettings confirmedSettings;
    lss::LastStandSettingsOrigins confirmedOrigins;
    unsigned confirmedRevision = 0u;
    if (!CopyUnifiedSettings(&confirmedSettings, &confirmedRevision, &confirmedOrigins) ||
        confirmedRevision != settingsRevision ||
        !CustomCompanionLevelAccepted(confirmedSettings, confirmedOrigins, slot, selected)) return false;
    LssSessionStateV1 finalState;
    if (!ReadSessionSnapshot(&finalState) || memcmp(&after, &finalState, sizeof(after)) != 0) return false;
    *accepted = finalState;
    return true;
}

} // namespace lss::ui
