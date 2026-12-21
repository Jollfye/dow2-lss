#ifndef LSS_ADAPTERS_DOW2_UI_LOBBY_SYNC_CONTROLLER_H
#define LSS_ADAPTERS_DOW2_UI_LOBBY_SYNC_CONTROLLER_H

#include "../../../../core/session/profiles/frozen_host_profile.h"
#include "../../../../ui/lobby/guest_lobby_projection.h"
#include "controls/native_last_stand_lobby.h"

namespace lss::dow2 {

struct LobbySyncState {
    bool guestLobbySuppressed;
    NativeLastStandLobbyMovie guestSuppressedLobby;
    unsigned guestSuppressedSelectCount;
    lss::ui::GuestMirrorRepaintState mirrorRepaint;
    bool lastMirroredInit;
    bool lastMirroredHasCells[2];
    bool lastMirroredCustomReady[2];
    unsigned lastMirroredCells[2][LSS_FROZEN_HOST_GEAR_MAX];

    bool routedSlotLayoutValid;
    NativeLastStandLobbyMovie routedSlotLayoutMovie;
    bool routedHideRow1;
    bool routedSwapSlotRows;
    bool routedLockBothOpen;
    unsigned routedLayoutSelectCount;
    unsigned routedGuestUidLo;
    unsigned routedGuestUidHi;

    void Reset();
    void ResetGuestMirrorOnly();
};

bool ApplyGuestLobbyMirror(unsigned imageBase,
                           const NativeLastStandLobbyMovie& lobby,
                           const lss::ui::GuestLobbyViewProjection& proj,
                           bool slotKindsReady,
                           bool modePopulated,
                           unsigned selectCount,
                           const wchar_t* startTooltipText,
                           const bool levelPopulated[2],
                           bool (*slotLevelItemLookup)(unsigned level, unsigned* itemOut),
                           LobbySyncState& state);

bool RestoreHostLobbyFromGuestMirror(unsigned imageBase,
                                     const NativeLastStandLobbyMovie& lobby,
                                     unsigned modeItem,
                                     const unsigned slotItems[2],
                                     const bool slotPopulated[2],
                                     const unsigned slotLevelItems[2],
                                     const bool levelPopulated[2],
                                     LobbySyncState& state);

bool ApplyHostPartySlotLayout(unsigned imageBase,
                              const NativeLastStandLobbyMovie& lobby,
                              unsigned memberCount,
                              unsigned slot0Item,
                              unsigned slot1Item,
                              unsigned guestUidLo,
                              unsigned guestUidHi,
                              unsigned selectCount,
                              LobbySyncState& state);

} // namespace lss::dow2

#endif // LSS_ADAPTERS_DOW2_UI_LOBBY_SYNC_CONTROLLER_H
