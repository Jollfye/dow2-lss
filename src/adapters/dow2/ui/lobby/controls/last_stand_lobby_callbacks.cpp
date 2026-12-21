#include "last_stand_lobby_callbacks.h"

#include "../../hero_selection/callbacks/native_hero_movie_callbacks.h"

namespace lss::dow2 {

bool RegisterNativeLastStandLobbyCallbacks(unsigned imageBase, const NativeLastStandLobbyMovie& lobby,
                                           const LobbyCallbackEntry* entries, unsigned count,
                                           bool* registeredStates) {
    if (!entries || !count) return false;
    for (unsigned i = 0u; i < count; ++i) {
        if (registeredStates && registeredStates[i]) continue;
        if (!entries[i].name || !entries[i].callback ||
            !RegisterNativeLastStandLobbyCallback(imageBase, lobby, entries[i].name, entries[i].callback))
            return false;
        if (registeredStates) registeredStates[i] = true;
    }
    return true;
}

bool RegisterNativeLastStandPartyCallbacks(unsigned imageBase, unsigned partyForm,
                                           const LobbyCallbackEntry* entries, unsigned count,
                                           bool* registeredStates) {
    if (!entries || !count) return false;
    for (unsigned i = 0u; i < count; ++i) {
        if (registeredStates && registeredStates[i]) continue;
        if (!entries[i].name || !entries[i].callback ||
            !RegisterNativeLastStandPartyCallback(imageBase, partyForm, entries[i].name, entries[i].callback))
            return false;
        if (registeredStates) registeredStates[i] = true;
    }
    return true;
}

bool ParseNativeLobbyIndex(const char* payload, unsigned* index) {
    if (!index) return false;
    *index = 0u;
    char text[32] = {};
    if (!CopyNativeMoviePayload(payload, text, sizeof(text)) || !text[0]) return false;
    unsigned value = 0u;
    for (unsigned i = 0u; text[i]; ++i) {
        if (text[i] < '0' || text[i] > '9') return false;
        const unsigned digit = static_cast<unsigned>(text[i] - '0');
        if (value > (0xFFFFFFFFu - digit) / 10u) return false;
        value = value * 10u + digit;
    }
    *index = value;
    return true;
}

} // namespace lss::dow2
