#ifndef LSS_ADAPTERS_DOW2_UI_LOBBY_LAST_STAND_LOBBY_VIEW_H
#define LSS_ADAPTERS_DOW2_UI_LOBBY_LAST_STAND_LOBBY_VIEW_H

#include "native_last_stand_lobby.h"

namespace lss::dow2 {

inline constexpr unsigned kMaxLobbyDropdownOptions = 24u;

struct LobbyDropdownOption {
    const wchar_t* label;
    bool enabled;
};

// Shared AS2 lobby view helpers wrapping Receive_PopulateDropDownListEx,
// Receive_SetDropDownSelection, Receive_SetDropDownVisible, and boolean setters.
bool PopulateNativeLastStandLobbyDropDown(unsigned imageBase, const NativeLastStandLobbyMovie& lobby,
                                          unsigned controlIndex, const wchar_t* caption,
                                          const LobbyDropdownOption* options, unsigned optionCount);
bool SelectNativeLastStandLobbyDropDown(unsigned imageBase, const NativeLastStandLobbyMovie& lobby,
                                        unsigned controlIndex, unsigned itemIndex);
bool SetNativeLastStandLobbyDropDownVisible(unsigned imageBase, const NativeLastStandLobbyMovie& lobby,
                                            unsigned controlIndex, bool visible);
bool SetNativeLastStandLobbyDropDownEnabled(unsigned imageBase, const NativeLastStandLobbyMovie& lobby,
                                            unsigned controlIndex, bool enabled);
bool InvokeNativeLastStandLobbyBool(unsigned imageBase, const NativeLastStandLobbyMovie& lobby,
                                    const char* receiver, bool value);
bool InvokeNativeLastStandLobbyBoolPair(unsigned imageBase, const NativeLastStandLobbyMovie& lobby,
                                        const char* receiver, bool first, bool second);
bool InvokeNativeLastStandLobbyBoolTriple(unsigned imageBase, const NativeLastStandLobbyMovie& lobby,
                                          const char* receiver, bool first, bool second, bool third);

} // namespace lss::dow2

#endif
