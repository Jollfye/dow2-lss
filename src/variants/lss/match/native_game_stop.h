#pragma once

#include "../../../adapters/dow2/ui/lobby/lifecycle/lobby_return_lifecycle.h"

namespace lss::ui {

inline constexpr unsigned kNativeGameStopCallVa = 0x00407A5Bu;
inline constexpr unsigned kNativeGameStopStubOffset = 0x1100u;
inline constexpr unsigned kNativeGameStopStubLength = 116u;

struct NativeGameStopPorts {
    const bool& testEngine;
    const bool& installed;
    const bool& gameImage;
    const unsigned& stubPage;
    bool (*stubPageReady)();
    void (*retireHud)();
    LobbyReturnStopWitness (*prepareLobbyReturn)(bool nativePreconditions);
    LobbyReturnStopCompletion (*completeLobbyReturn)(bool nativePreconditions, unsigned generation);
    void (*onRestored)();
    void (*log)(const char* format, ...);
};

const NativeGameStopPorts& NativeGameStopBindings();
bool NativeGameStopPinsOk();
bool InstallNativeGameStop();
bool RestoreNativeGameStop();

unsigned BuildNativeGameStopStub(unsigned char* out, unsigned stubVa, unsigned prepareVa,
                                 unsigned nativeTargetVa, unsigned completeVa);
unsigned PrepareNativeGameStopWitness(unsigned* saved);
void MarkNativeGameStopCompleted(unsigned* saved);

}  // namespace lss::ui
