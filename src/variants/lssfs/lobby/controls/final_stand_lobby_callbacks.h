#ifndef LSS_FINAL_STAND_LOBBY_CALLBACKS_H
#define LSS_FINAL_STAND_LOBBY_CALLBACKS_H

#include "../start/final_stand_local_start.h"

namespace lss::final_stand {

struct LocalLobbyState {
    LssGlobalModeV1 confirmedMode;
    bool soloReady;
    bool aiReady;
};

struct LocalLobbyPorts {
    void* context;
    // Read the current mode and the available local launch routes.
    bool (*observe)(void*, LocalLobbyState*);
    // The game adapter confirms an accepted selection in the current movie.
    void (*selectMode)(void*, LssGlobalModeV1);
    LocalStartPorts start;
    bool (*startOpen)(void*, const dow2::NativeLastStandLobbyMovie&, unsigned confirmedMode,
                      const char* payload) = nullptr;
    void (*selectNativeMap)(void*, const char* payload) = nullptr;
};

} // namespace lss::final_stand

// Bind on the lobby thread. registryGeneration identifies one native callback
// table lifetime. The port owners stay alive until the binding is cleared and
// any current dispatch has returned.
extern "C" BOOL WINAPI LssFsBindLocalLobbyCallbacksV2(
    void* lobby, unsigned registryGeneration, const lss::final_stand::LocalLobbyPorts* ports);
extern "C" BOOL WINAPI LssFsClearLocalLobbyCallbacksV1(void* lobby, unsigned registryGeneration);

#endif
