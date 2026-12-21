#ifndef LSS_ADAPTERS_DOW2_UI_LOBBY_LAST_STAND_LOBBY_CALLBACKS_H
#define LSS_ADAPTERS_DOW2_UI_LOBBY_LAST_STAND_LOBBY_CALLBACKS_H

#include "native_last_stand_lobby.h"

namespace lss::dow2 {

struct LobbyCallbackEntry {
    const char* name;
    NativeLastStandMovieCallback callback;
};

// Shared FEMovieLoader delegate registration and decimal index parsing helpers.
bool RegisterNativeLastStandLobbyCallbacks(unsigned imageBase, const NativeLastStandLobbyMovie& lobby,
                                           const LobbyCallbackEntry* entries, unsigned count,
                                           bool* registeredStates = nullptr);
bool RegisterNativeLastStandPartyCallbacks(unsigned imageBase, unsigned partyForm,
                                           const LobbyCallbackEntry* entries, unsigned count,
                                           bool* registeredStates = nullptr);
bool ParseNativeLobbyIndex(const char* payload, unsigned* index);

} // namespace lss::dow2

#endif
