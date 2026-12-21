#ifndef LSS_UI_LOBBY_GUEST_LOBBY_PROJECTION_H
#define LSS_UI_LOBBY_GUEST_LOBBY_PROJECTION_H

#include "../../core/model/heroes/hero_identity.h"
#include "../../core/session/profiles/frozen_host_profile.h"
#include "../../core/session/session_state.h"

namespace lss::ui {

unsigned SlotItemFromKind(unsigned kind);
LssSlotKindV1 SlotKindFromItem(unsigned item);

struct GuestLobbyHostSlotInput {
    unsigned kind;       // LssSlotKindV1
    unsigned level;      // 1..20 or 0
    unsigned heroIndex;  // 0..lss::kHeroCount-1 or 0xFF if unset
    bool customReady;
    unsigned gearCount;
    bool hasCells;
    unsigned gear[LSS_FROZEN_HOST_GEAR_MAX];
    unsigned cells[LSS_FROZEN_HOST_GEAR_MAX];
};

struct PartySlotLayoutProjection {
    bool hideRow1;
    bool swapRows;
    bool hideOpenArrows[2];
};

PartySlotLayoutProjection ComputePartySlotLayout(unsigned memberCount,
                                                 bool localIsHost,
                                                 unsigned slot0Item,
                                                 unsigned slot1Item);

struct GuestLobbyViewInput {
    bool isGuest;
    unsigned memberCount;
    unsigned hostGlobalMode;
    bool hostCompat;
    bool hostSlotsValid;
    GuestLobbyHostSlotInput hostSlots[2];
};

struct GuestLobbyViewProjection {
    bool guestReadOnly;
    bool aiCompositionBlocked;
    bool hideRow1;
    bool swapRows;
    bool hideOpenArrows[2];
    bool hideCustomEditHint;
    bool showLevelDropdowns;
    bool partyInviteAllowed;
    unsigned desiredMode;
    unsigned modeItem;
    unsigned slotItems[2];
    unsigned slotLevels[2];
    LssSessionStateV1 mirroredSession;
    bool mirroredHasCells[2];
    bool mirroredCustomReady[2];
    unsigned mirroredHeroIdx[2];
    unsigned mirroredCells[2][LSS_FROZEN_HOST_GEAR_MAX];
};

GuestLobbyViewProjection ProjectGuestLobbyView(const GuestLobbyViewInput& input);

struct GuestMirrorRepaintState {
    bool active;
    unsigned form;
    unsigned movie;
    unsigned selectCount;
    unsigned syncedMode;
    unsigned syncedSlotItems[2];
    unsigned syncedSlotLevels[2];
    bool syncedHideRow1;
    bool syncedSwapRows;
    bool syncedLockBothOpen;
    unsigned syncedCompanionControls;
};

bool ShouldRepaintGuestMirror(const GuestMirrorRepaintState& state,
                              unsigned form,
                              unsigned movie,
                              unsigned selectCount,
                              const GuestLobbyViewProjection& proj,
                              unsigned companionControls);

bool MirroredCellsChanged(bool initialized,
                          const bool prevHasCells[2],
                          const bool prevCustomReady[2],
                          const unsigned prevCells[2][LSS_FROZEN_HOST_GEAR_MAX],
                          const GuestLobbyViewProjection& proj);

} // namespace lss::ui

#endif // LSS_UI_LOBBY_GUEST_LOBBY_PROJECTION_H
