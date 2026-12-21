#pragma once

#include <windows.h>

#include "../../../../adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"
#include "../../runtime/game_image/native_game_image.h"

namespace lss::ui {

void OnLobbyFormVisible(unsigned form);
void OnLobbyFormHidden(unsigned form);

class LobbyLocalStartCountdown;
class LobbyReturnLifecycle;
struct LobbyReturnPorts;
struct LobbyReturnStopWitness;
enum class LobbyReturnStopCompletion;
struct NativeLobbyReturnContext;

struct NativeLobbyLifecycleRuntime {
    const unsigned& enabled;
    bool& inHandler;
    unsigned& reentrancy;
    DWORD& engineThread;
    bool (*active)();
};

const NativeLobbyLifecycleRuntime& NativeLobbyLifecycleBindings();

// The visibility detour passes a pushad frame and the native callback argument.
inline constexpr unsigned kFrameEcxOff = 0x18u;
inline constexpr unsigned kFrameEaxOff = 0x1Cu;
inline constexpr unsigned kFrameArgOff = 0x28u;
inline constexpr unsigned kFrameSpan   = 0x2Cu;

inline constexpr unsigned kFormVtableVa = kImageBase + lss::dow2::kLastStandLobbyVtableRva;
extern unsigned g_formVtableSeam;
bool NativeLobbyHandlerOnEngineThread();

extern LobbyReturnLifecycle g_lobbyReturnLifecycle;
extern LobbyLocalStartCountdown g_lobbyLocalStartCountdown;
extern DWORD g_lastEditablePoll;
extern unsigned g_hits, g_turns, g_visibleTurns, g_turnCapLogged;

LobbyReturnPorts NativeLobbyReturnPorts(NativeLobbyReturnContext* context);
bool LobbyReturnEngineThread(void* context);
void NotifyLobbyOfNativeDebrief(unsigned selfVa, bool selfPinned, bool engineThread,
                               bool originalPresent);
bool TryRearmFreshLobby(unsigned form);
LobbyReturnStopWitness PrepareLobbyReturnAfterNativeStop(bool nativePreconditions);
LobbyReturnStopCompletion CompleteLobbyReturnAfterNativeStop(bool nativePreconditions, unsigned witness);

}  // namespace lss::ui
