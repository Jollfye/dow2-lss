#ifndef LSS_FINAL_STAND_LOCAL_LOBBY_VIEW_H
#define LSS_FINAL_STAND_LOCAL_LOBBY_VIEW_H

#include "../../../core/model/rules/session_rules.h"
#include "../../../core/session/session_state.h"
#include "../../../ui/controls/level_control_labels.h"
#include "../../../adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"
#include "../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include "../wargear/final_stand_party_wargear.h"

namespace lss::open_sync { struct HostLobbySlotEntry; }

namespace lss::final_stand {

struct FinalStandCompanionLoadout;

// The installed lobby keeps native map index 0. The mode list is index 1
// (FINAL STAND, SOLO, AI). Companion kind lists are indices 2 and 3 and
// companion level lists are 4 and 5, each in slot order.
// OnSelectSoloMode, OnSelectAi{1,2}Kind and OnSelectAi{1,2}Level each send the
// decimal string of the zero-based item. Level item 0 is level 1.
// Kind items use the LSS order: caption, RANDOM, CUSTOM, EMPTY, OPEN.
// EMPTY uses LSS_SLOT_EMPTY. OPEN declares a vacancy for the native peer route.

// All movie calls run on the game's UI thread with an admitted Final Stand
// image. The caller holds the current form and movie identity, verified again
// before each invocation.
// Configure on admission or when route availability changes. Population resets
// selections, so the caller then reapplies the confirmed mode and slot state.
bool ConfigureLocalLobbyView(unsigned imageBase, const dow2::NativeLastStandLobbyMovie& lobby,
                             bool soloReady, bool aiReady, bool populateForGuest = false);
bool ShowLocalLobbyMode(unsigned imageBase, const dow2::NativeLastStandLobbyMovie& lobby,
                       LssGlobalModeV1 mode);
bool HideLocalLobbySlots(unsigned imageBase, const dow2::NativeLastStandLobbyMovie& lobby);
// Call in confirmed AI mode. Slots are zero-based. Level zero hides the
// dropdown on an unconfigured CUSTOM slot. RANDOM uses levels 1 to 20.
bool ShowLocalLobbySlot(unsigned imageBase, const dow2::NativeLastStandLobbyMovie& lobby,
                        unsigned slot, LssSlotKindV1 kind, unsigned level);
bool ShowLocalLobbyParty(unsigned imageBase, unsigned partyForm, LssGlobalModeV1 mode,
                        LssSlotKindV1 first, LssSlotKindV1 second, bool swapCaptions = false);
bool ShowLocalCustomCompanion(unsigned imageBase, unsigned partyForm, unsigned slot,
                              const FinalStandCompanionLoadout* loadout);
bool ShowGuestCustomCompanion(unsigned imageBase, unsigned partyForm, unsigned slot,
                             const lss::open_sync::HostLobbySlotEntry& card);
// Call after projecting the party in SOLO or AI with the confirmed host's
// selected level. Level zero restores the latest native label.
bool ShowLocalHostLevel(unsigned imageBase, unsigned partyForm, unsigned level);
bool IsLocalHostCardCurrent(unsigned imageBase, unsigned partyForm, unsigned gearOwner);

// The movie applies this receiver in SOLO and AI. The Start handler requires
// a visible button and a selected map, then sends "mode;mapItem" to
// OnLssFsStartLocalMatch. Both numbers are zero-based.
bool SetLocalLobbyStartEnabled(unsigned imageBase, const dow2::NativeLastStandLobbyMovie& lobby,
                              bool enabled);
bool ShowPartyRowLevel(unsigned imageBase, unsigned partyForm, unsigned rowIndex, unsigned level);
bool ShowPartyRowRank(unsigned imageBase, unsigned partyForm, unsigned rowIndex, unsigned heroIndex,
                      unsigned level);
bool ShowPeerWargear(unsigned imageBase, unsigned partyForm, unsigned rowIndex, bool enabled,
                     const char (&icons)[dow2::kNativeLastStandGearCells][kPartyGearIconCapacity]);
bool SetLocalLobbyAiBlocked(unsigned imageBase, const dow2::NativeLastStandLobbyMovie& lobby,
                            bool blocked, lss::AiStartBlockReason blockReason);
bool CopyGuestStartTooltip(unsigned imageBase, wchar_t* out, unsigned capacity);
bool FormatFinalStandLevelLabel(unsigned imageBase, unsigned level, wchar_t* out, unsigned capacity);
void EnsureFinalStandInviteLinkText(unsigned imageBase);
const wchar_t* FinalStandStaleLobbyTitle();
const wchar_t* FinalStandStaleLobbyBody();
bool SetLocalLobbyCopyLinkText(unsigned imageBase, const dow2::NativeLastStandLobbyMovie& lobby);
bool SetLocalLobbyCopyLinkState(unsigned imageBase, const dow2::NativeLastStandLobbyMovie& lobby,
                                bool show1, bool show2, bool copied1, bool copied2);

} // namespace lss::final_stand

#endif
