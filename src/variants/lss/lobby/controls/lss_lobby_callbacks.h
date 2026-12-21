#ifndef LSS_VARIANTS_LSS_LOBBY_CONTROLS_LSS_LOBBY_CALLBACKS_H
#define LSS_VARIANTS_LSS_LOBBY_CONTROLS_LSS_LOBBY_CALLBACKS_H

#include "../../../../adapters/dow2/ui/lobby/controls/companion_slot_controls.h"
#include "../../../../adapters/dow2/ui/lobby/controls/last_stand_lobby_view.h"
#include "../../../../adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"
#include "../../../../ui/lobby/lobby_mode_selection.h"

namespace lss::ui {

extern CompanionSlotControls g_companionSlotControls;
extern CompanionKindPersistence g_companionKindPersistence;
extern LobbyModeSelection g_lobbyModeSelection;
extern unsigned g_populates;
extern unsigned g_selects;
extern unsigned g_slotPopulates[2];
extern unsigned g_slotSelects[2];
extern unsigned g_slotGets;
extern unsigned g_slotCompositionRejects;
extern unsigned g_missing;
extern unsigned g_lastRead;
extern unsigned g_frozenAiReadbackLoggedGeneration;
extern unsigned g_gets;
extern unsigned g_picks;
extern const char* g_modeSrc;
extern const char* g_stateSource;
extern unsigned g_persistedMode;
extern char g_stateSourceWhy[96];

unsigned SlotControlItemFromSettings(unsigned slot);
unsigned SlotLevelControlItemFromSettings(unsigned slot);
bool CommitGlobalMode(unsigned mode);
bool NativeOpenSafetyAvailable(const char** reason);

void BuildItems();
const char* SlotDiagSelectionToken(unsigned item);
void SlotDiagRememberSelection(unsigned form, unsigned slot, const char* stage,
                               unsigned item, bool force);
void LogState(unsigned turn);
void ReadBackPick(unsigned form, unsigned turn);

int CallPopulate(unsigned form);
int CallSelect(unsigned form);
unsigned CallGetSelection(unsigned form);
unsigned CallGetSelectionAt(unsigned form, unsigned index);
int CallPopulateSlot(unsigned form, unsigned slot);
int CallSelectSlot(unsigned form, unsigned slot, unsigned item);
int CallPopulateSlotLevel(unsigned form, unsigned slot);
int CallSelectSlotLevel(unsigned form, unsigned slot, unsigned level);

CompanionPopulatePorts CompanionPopulateAdapterPorts();
CompanionSelectPorts CompanionSelectAdapterPorts();

bool BindLssLobbyCallbacks(unsigned imageBase, const lss::dow2::NativeLastStandLobbyMovie& lobby);
bool BindLssPartyCallbacks(unsigned imageBase, unsigned partyForm);
void SyncLssLobbyRouting(unsigned imageBase, const lss::dow2::NativeLastStandLobbyMovie& lobby,
                         unsigned partyForm);
void SyncLssHiddenLobbyInvitePause(unsigned imageBase, unsigned form);
void SyncOpenSyncLocalLobbyProfile(unsigned imageBase, bool lobbyVisible);
bool IsNativeLastStandPartyGuest();
bool LobbyShowsGuestControls();
void ResetLssCopyLinkUiState();
void ResetLssLobbyCallbackBindings(const lss::dow2::NativeLastStandLobbyMovie& retainedMovie = {});

} // namespace lss::ui

#endif
