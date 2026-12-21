#include "lobby_sync_controller.h"

#include <cstring>

#include "controls/last_stand_lobby_view.h"

namespace lss::dow2 {

void LobbySyncState::Reset() {
    ResetGuestMirrorOnly();
    std::memset(lastMirroredHasCells, 0, sizeof(lastMirroredHasCells));
    std::memset(lastMirroredCustomReady, 0, sizeof(lastMirroredCustomReady));
    std::memset(lastMirroredCells, 0, sizeof(lastMirroredCells));
    lastMirroredInit = false;
    routedGuestUidLo = 0u;
    routedGuestUidHi = 0u;
}

void LobbySyncState::ResetGuestMirrorOnly() {
    guestLobbySuppressed = false;
    guestSuppressedLobby = {};
    guestSuppressedSelectCount = 0u;
    mirrorRepaint = {};
    routedSlotLayoutValid = false;
    routedSlotLayoutMovie = {};
    routedHideRow1 = false;
    routedSwapSlotRows = false;
    routedLockBothOpen = false;
    routedLayoutSelectCount = 0u;
}

bool ApplyGuestLobbyMirror(unsigned imageBase,
                           const NativeLastStandLobbyMovie& lobby,
                           const lss::ui::GuestLobbyViewProjection& proj,
                           bool slotKindsReady,
                           bool modePopulated,
                           unsigned selectCount,
                           const wchar_t* startTooltipText,
                           const bool levelPopulated[2],
                           bool (*slotLevelItemLookup)(unsigned level, unsigned* itemOut),
                           LobbySyncState& state) {
    const unsigned form = reinterpret_cast<unsigned>(lobby.form);
    const unsigned movie = lobby.movie;
    if (!modePopulated) {
        state.mirrorRepaint.active = false;
        return false;
    }
    // The level lists can populate on different frames from the kind lists.
    const bool haveLevel[2] = {
        levelPopulated && levelPopulated[0], levelPopulated && levelPopulated[1]
    };
    const unsigned companionControls = (slotKindsReady ? 1u : 0u) |
        (haveLevel[0] ? 2u : 0u) | (haveLevel[1] ? 4u : 0u);
    if (!lss::ui::ShouldRepaintGuestMirror(
            state.mirrorRepaint, form, movie, selectCount, proj, companionControls)) return false;

    // Even an incomplete repaint may have locked the mode or changed a selection.
    state.guestLobbySuppressed = true;
    state.guestSuppressedLobby = lobby;
    state.guestSuppressedSelectCount = selectCount;
    state.mirrorRepaint.active = false;
    state.routedSlotLayoutValid = false;

    const auto emptyText = NativeLastStandMovieValue::Text(L"");
    const auto guestTip = NativeLastStandMovieValue::Text(
        startTooltipText ? startTooltipText : L"");
    const bool visible = SetNativeLastStandLobbyDropDownVisible(imageBase, lobby, 1u, true);
    const bool disabledMode = SetNativeLastStandLobbyDropDownEnabled(imageBase, lobby, 1u, false);
    const bool selectedMode = SelectNativeLastStandLobbyDropDown(
        imageBase, lobby, 1u, proj.modeItem);
    bool companionControlsSet = true;
    for (unsigned slot = 0u; slot < 2u; ++slot) {
        if (slotKindsReady) {
            if (proj.desiredMode == LSS_MODE_AI)
                companionControlsSet &= SelectNativeLastStandLobbyDropDown(
                    imageBase, lobby, 2u + slot, proj.slotItems[slot]);
            companionControlsSet &= SetNativeLastStandLobbyDropDownEnabled(imageBase, lobby, 2u + slot, false);
        }
        if (!haveLevel[slot]) continue;
        if (proj.desiredMode == LSS_MODE_AI && slotLevelItemLookup) {
            unsigned levelItem = 0u;
            companionControlsSet &= slotLevelItemLookup(proj.slotLevels[slot], &levelItem) &&
                SelectNativeLastStandLobbyDropDown(imageBase, lobby, 4u + slot, levelItem);
        }
        companionControlsSet &= SetNativeLastStandLobbyDropDownEnabled(imageBase, lobby, 4u + slot, true);
        companionControlsSet &= SetNativeLastStandLobbyDropDownVisible(imageBase, lobby, 4u + slot, false);
    }
    const bool setGuestRo = InvokeNativeLastStandLobbyBool(
        imageBase, lobby, "Receive_SetLssGuestReadOnly", true);
    const bool setBlocked = InvokeNativeLastStandLobbyBool(
        imageBase, lobby, "Receive_SetLssAiCompositionBlocked", proj.aiCompositionBlocked);
    const bool setTip = InvokeNativeLastStandLobbyMovie(
        imageBase, lobby, "Receive_SetLssStartTooltipOverride", &guestTip, 1u);
    const bool lockBothOpen = proj.hideOpenArrows[0] && proj.hideOpenArrows[1];
    const bool setLayout = InvokeNativeLastStandLobbyBoolTriple(
        imageBase, lobby, "Receive_SetLssPartySlotLayout", proj.hideRow1, proj.swapRows, lockBothOpen);
    const bool resetText = InvokeNativeLastStandLobbyMovie(
        imageBase, lobby, "Receive_SetStartButtonText", &emptyText, 1u);
    if (!(visible && disabledMode && selectedMode && companionControlsSet && setGuestRo && setBlocked &&
          setTip && setLayout && resetText)) {
        return false;
    }

    state.mirrorRepaint.active = true;
    state.mirrorRepaint.form = form;
    state.mirrorRepaint.movie = movie;
    state.mirrorRepaint.selectCount = selectCount;
    state.mirrorRepaint.syncedMode = proj.desiredMode;
    state.mirrorRepaint.syncedSlotItems[0] = proj.slotItems[0];
    state.mirrorRepaint.syncedSlotItems[1] = proj.slotItems[1];
    state.mirrorRepaint.syncedSlotLevels[0] = proj.slotLevels[0];
    state.mirrorRepaint.syncedSlotLevels[1] = proj.slotLevels[1];
    state.mirrorRepaint.syncedHideRow1 = proj.hideRow1;
    state.mirrorRepaint.syncedSwapRows = proj.swapRows;
    state.mirrorRepaint.syncedLockBothOpen = lockBothOpen;
    state.mirrorRepaint.syncedCompanionControls = companionControls;

    state.routedSlotLayoutValid = true;
    state.routedSlotLayoutMovie = lobby;
    state.routedHideRow1 = proj.hideRow1;
    state.routedSwapSlotRows = proj.swapRows;
    state.routedLockBothOpen = lockBothOpen;
    state.routedLayoutSelectCount = selectCount;
    state.routedGuestUidLo = 0u;
    state.routedGuestUidHi = 0u;
    return true;
}

bool RestoreHostLobbyFromGuestMirror(unsigned imageBase,
                                     const NativeLastStandLobbyMovie& lobby,
                                     unsigned modeItem,
                                     const unsigned slotItems[2],
                                     const bool slotPopulated[2],
                                     const unsigned slotLevelItems[2],
                                     const bool levelPopulated[2],
                                     LobbySyncState& state) {
    if (!state.guestLobbySuppressed) return false;

    state.mirrorRepaint.active = false;
    state.routedSlotLayoutValid = false;
    const auto emptyText = NativeLastStandMovieValue::Text(L"");
    bool restored = InvokeNativeLastStandLobbyBool(imageBase, lobby, "Receive_SetLssGuestReadOnly", false);
    restored &= InvokeNativeLastStandLobbyBool(imageBase, lobby, "Receive_SetLssAiCompositionBlocked", false);
    restored &= InvokeNativeLastStandLobbyMovie(
        imageBase, lobby, "Receive_SetLssStartTooltipOverride", &emptyText, 1u);
    const bool populated[] = {false, true, slotPopulated[0], slotPopulated[1], levelPopulated[0], levelPopulated[1]};
    for (unsigned idx = 1u; idx <= 5u; ++idx) {
        const bool shown = SetNativeLastStandLobbyDropDownVisible(imageBase, lobby, idx, true);
        const bool enabled = SetNativeLastStandLobbyDropDownEnabled(imageBase, lobby, idx, true);
        // A surviving widget may still be locked before its list has repopulated.
        if (populated[idx]) restored &= shown && enabled;
    }
    restored &= SelectNativeLastStandLobbyDropDown(imageBase, lobby, 1u, modeItem);
    for (unsigned slot = 0u; slot < 2u; ++slot) {
        if (slotPopulated[slot]) {
            restored &= SelectNativeLastStandLobbyDropDown(imageBase, lobby, 2u + slot, slotItems[slot]);
        }
        if (levelPopulated[slot]) {
            restored &= SelectNativeLastStandLobbyDropDown(imageBase, lobby, 4u + slot, slotLevelItems[slot]);
        }
    }
    restored &= InvokeNativeLastStandLobbyMovie(imageBase, lobby, "Receive_SetStartButtonText", &emptyText, 1u);
    if (!restored) return false;
    state.ResetGuestMirrorOnly();
    return true;
}

bool ApplyHostPartySlotLayout(unsigned imageBase,
                              const NativeLastStandLobbyMovie& lobby,
                              unsigned memberCount,
                              unsigned slot0Item,
                              unsigned slot1Item,
                              unsigned guestUidLo,
                              unsigned guestUidHi,
                              unsigned selectCount,
                              LobbySyncState& state) {
    const lss::ui::PartySlotLayoutProjection layout =
        lss::ui::ComputePartySlotLayout(memberCount, true, slot0Item, slot1Item);
    const bool lockBothOpen = layout.hideOpenArrows[0] && layout.hideOpenArrows[1];
    if (state.routedSlotLayoutValid &&
        state.routedSlotLayoutMovie == lobby &&
        state.routedHideRow1 == layout.hideRow1 &&
        state.routedSwapSlotRows == layout.swapRows &&
        state.routedLockBothOpen == lockBothOpen &&
        state.routedLayoutSelectCount == selectCount &&
        (!(layout.hideRow1 || lockBothOpen) ||
         (state.routedGuestUidLo == guestUidLo && state.routedGuestUidHi == guestUidHi))) {
        return false;
    }
    if (!InvokeNativeLastStandLobbyBoolTriple(
            imageBase, lobby, "Receive_SetLssPartySlotLayout", layout.hideRow1, layout.swapRows, lockBothOpen)) {
        return false;
    }
    state.routedSlotLayoutValid = true;
    state.routedSlotLayoutMovie = lobby;
    state.routedHideRow1 = layout.hideRow1;
    state.routedSwapSlotRows = layout.swapRows;
    state.routedLockBothOpen = lockBothOpen;
    state.routedLayoutSelectCount = selectCount;
    state.routedGuestUidLo = guestUidLo;
    state.routedGuestUidHi = guestUidHi;
    return true;
}

} // namespace lss::dow2
