#ifndef LSS_FINAL_STAND_LOCAL_LOBBY_H
#define LSS_FINAL_STAND_LOCAL_LOBBY_H

#include "../../../core/session/session_state.h"

namespace lss::final_stand {

struct FinalStandHostProfile;

void RefreshLocalLobby();

// Borrow the confirmed local profile for the current Start on the lobby thread.
const FinalStandHostProfile* FindLocalHostProfile(LssGlobalModeV1 mode, const char* hero);

// Resolve the native wargear item PBG hovered in row 0..2, cell 0..6 of the party panel.
unsigned ResolveLocalLobbyWargearHover(unsigned image, unsigned panel, unsigned row, unsigned cell,
                                       unsigned original);

} // namespace lss::final_stand

#endif
