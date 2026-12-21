#include "last_stand_lobby_view.h"

namespace lss::dow2 {
namespace {

bool AcceptedLobbyResult(bool invoked, const NativeLastStandMovieValue& result) {
    return invoked &&
        (result.type != NativeLastStandMovieValue::Type::Boolean || result.value.bits != 0u);
}

} // namespace

bool PopulateNativeLastStandLobbyDropDown(unsigned imageBase, const NativeLastStandLobbyMovie& lobby,
                                          unsigned controlIndex, const wchar_t* caption,
                                          const LobbyDropdownOption* options, unsigned optionCount) {
    if (!options || optionCount == 0u || optionCount > kMaxLobbyDropdownOptions) return false;
    NativeLastStandMovieValue args[2u + kMaxLobbyDropdownOptions * 2u] = {};
    args[0] = NativeLastStandMovieValue::Number(controlIndex);
    args[1] = NativeLastStandMovieValue::Text(caption ? caption : L"");
    for (unsigned i = 0u; i < optionCount; ++i) {
        if (!options[i].label) return false;
        args[2u + i * 2u] = NativeLastStandMovieValue::Text(options[i].label);
        args[3u + i * 2u] = NativeLastStandMovieValue::Boolean(options[i].enabled);
    }
    NativeLastStandMovieValue result = {};
    return AcceptedLobbyResult(
        InvokeNativeLastStandLobbyMovieResult(imageBase, lobby, "Receive_PopulateDropDownListEx",
                                              args, 2u + optionCount * 2u, &result),
        result);
}

bool SelectNativeLastStandLobbyDropDown(unsigned imageBase, const NativeLastStandLobbyMovie& lobby,
                                        unsigned controlIndex, unsigned itemIndex) {
    const NativeLastStandMovieValue args[] = {
        NativeLastStandMovieValue::Number(controlIndex),
        NativeLastStandMovieValue::Number(itemIndex),
    };
    NativeLastStandMovieValue result = {};
    return AcceptedLobbyResult(
        InvokeNativeLastStandLobbyMovieResult(imageBase, lobby, "Receive_SetDropDownSelection",
                                              args, 2u, &result),
        result);
}

bool SetNativeLastStandLobbyDropDownVisible(unsigned imageBase, const NativeLastStandLobbyMovie& lobby,
                                            unsigned controlIndex, bool visible) {
    const NativeLastStandMovieValue args[] = {
        NativeLastStandMovieValue::Number(controlIndex),
        NativeLastStandMovieValue::Boolean(visible),
    };
    return InvokeNativeLastStandLobbyMovie(imageBase, lobby, "Receive_SetDropDownVisible", args, 2u);
}

bool SetNativeLastStandLobbyDropDownEnabled(unsigned imageBase, const NativeLastStandLobbyMovie& lobby,
                                            unsigned controlIndex, bool enabled) {
    const NativeLastStandMovieValue args[] = {
        NativeLastStandMovieValue::Number(controlIndex),
        NativeLastStandMovieValue::Boolean(enabled),
    };
    return InvokeNativeLastStandLobbyMovie(imageBase, lobby, "Receive_SetDropDownEnabled", args, 2u);
}

bool InvokeNativeLastStandLobbyBool(unsigned imageBase, const NativeLastStandLobbyMovie& lobby,
                                    const char* receiver, bool value) {
    if (!receiver) return false;
    const NativeLastStandMovieValue args[] = {NativeLastStandMovieValue::Boolean(value)};
    return InvokeNativeLastStandLobbyMovie(imageBase, lobby, receiver, args, 1u);
}

bool InvokeNativeLastStandLobbyBoolPair(unsigned imageBase, const NativeLastStandLobbyMovie& lobby,
                                        const char* receiver, bool first, bool second) {
    if (!receiver) return false;
    const NativeLastStandMovieValue args[] = {
        NativeLastStandMovieValue::Boolean(first),
        NativeLastStandMovieValue::Boolean(second),
    };
    return InvokeNativeLastStandLobbyMovie(imageBase, lobby, receiver, args, 2u);
}

bool InvokeNativeLastStandLobbyBoolTriple(unsigned imageBase, const NativeLastStandLobbyMovie& lobby,
                                          const char* receiver, bool first, bool second, bool third) {
    if (!receiver) return false;
    const NativeLastStandMovieValue args[] = {
        NativeLastStandMovieValue::Boolean(first),
        NativeLastStandMovieValue::Boolean(second),
        NativeLastStandMovieValue::Boolean(third),
    };
    return InvokeNativeLastStandLobbyMovie(imageBase, lobby, receiver, args, 3u);
}

} // namespace lss::dow2
