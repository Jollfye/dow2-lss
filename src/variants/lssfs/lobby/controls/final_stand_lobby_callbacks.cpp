#include "final_stand_lobby_callbacks.h"

#include "../../runtime/final_stand_host.h"
#include "../../../../adapters/dow2/ui/lobby/controls/last_stand_lobby_callbacks.h"
#include "../../../../utils/scoped_bool_flag.h"
#include "../../../../adapters/dow2/ui/hero_selection/callbacks/native_hero_movie_callbacks.h"
#include <stdint.h>

namespace lss::final_stand {
namespace {

struct CallbackTable {
    dow2::NativeLastStandLobbyMovie movie;
    unsigned generation;
    bool registered[3];
};

struct LobbyBinding {
    dow2::NativeLastStandLobbyMovie movie;
    unsigned generation;
    DWORD thread;
    LocalLobbyPorts ports;
};

CallbackTable callbacks = {};
LobbyBinding binding = {};
bool dispatching = false;

unsigned GameImageBase() {
    return static_cast<unsigned>(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)));
}

bool ModeAvailable(const LocalLobbyState& state, unsigned mode) {
    switch (mode) {
        case LSS_MODE_VANILLA: return true;
        case LSS_MODE_SOLO: return state.soloReady;
        case LSS_MODE_AI: return state.aiReady;
        default: return false;
    }
}

enum class LobbyEvent { SelectMode, Start, SelectNativeMap };

void DispatchLobbyCallback(void* lobby, const char* nativePayload, LobbyEvent event) {
    if (dispatching || !lobby || lobby != binding.movie.form ||
        GetCurrentThreadId() != binding.thread || !FinalStandHostActive()) return;

    const unsigned image = GameImageBase();
    dow2::NativeLastStandLobbyMovie current;
    if (!dow2::ReadCurrentNativeLastStandLobbyMovie(image, &current) ||
        current != binding.movie) return;
    char payload[kLocalStartPayloadCapacity];
    if (!dow2::CopyNativeMoviePayload(nativePayload, payload, ARRAYSIZE(payload))) return;

    const LobbyBinding owner = binding;
    const lss::ScopedBoolFlag scope(dispatching);
    if (event == LobbyEvent::SelectNativeMap) {
        if (owner.ports.selectNativeMap) {
            owner.ports.selectNativeMap(owner.ports.context, payload);
        }
        return;
    }

    LocalLobbyState state = {};
    if (!owner.ports.observe(owner.ports.context, &state) ||
        state.confirmedMode > LSS_MODE_AI ||
        binding.generation != owner.generation ||
        !dow2::ReadCurrentNativeLastStandLobbyMovie(image, &current) ||
        current != owner.movie) return;

    if (event == LobbyEvent::SelectMode) {
        unsigned mode = 0u;
        if (dow2::ParseNativeLobbyIndex(payload, &mode) &&
            mode != state.confirmedMode && ModeAvailable(state, mode))
            owner.ports.selectMode(owner.ports.context, static_cast<LssGlobalModeV1>(mode));
    } else if (state.confirmedMode != LSS_MODE_VANILLA && ModeAvailable(state, state.confirmedMode)) {
        if (owner.ports.startOpen &&
            owner.ports.startOpen(owner.ports.context, current, state.confirmedMode, payload)) {
            return;
        }
        StartLocalMatch(image, current, state.confirmedMode, payload, owner.ports.start);
    }
}

void __fastcall SelectMode(void* lobby, void*, const char* payload) {
    DispatchLobbyCallback(lobby, payload, LobbyEvent::SelectMode);
}

void __fastcall StartLocal(void* lobby, void*, const char* payload) {
    DispatchLobbyCallback(lobby, payload, LobbyEvent::Start);
}

void __fastcall SelectNativeMap(void* lobby, void*, const char* payload) {
    DispatchLobbyCallback(lobby, payload, LobbyEvent::SelectNativeMap);
}

bool BindLocalLobby(void* lobby, unsigned generation, const LocalLobbyPorts& ports) {
    if (dispatching || !lobby || binding.movie.form || !generation ||
        generation < callbacks.generation || !ports.observe || !ports.selectMode ||
        !ports.start || !FinalStandHostActive()) return false;

    const unsigned image = GameImageBase();
    dow2::NativeLastStandLobbyMovie current;
    if (!dow2::ReadCurrentNativeLastStandLobbyMovie(image, &current) || current.form != lobby ||
        (generation == callbacks.generation && current != callbacks.movie)) return false;

    HMODULE runtime = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(&StartLocal), &runtime)) return false;

    const lss::ScopedBoolFlag scope(dispatching);
    if (generation != callbacks.generation) callbacks = {current, generation, {false, false, false}};
    const dow2::LobbyCallbackEntry entries[] = {
        {"OnSelectSoloMode", &SelectMode},
        {"OnLssFsStartLocalMatch", &StartLocal},
        {"OnLssFsNativeMapSelected", &SelectNativeMap},
    };
    if (!dow2::RegisterNativeLastStandLobbyCallbacks(image, current, entries, ARRAYSIZE(entries),
                                                     callbacks.registered))
        return false;
    binding = {current, generation, GetCurrentThreadId(), ports};
    return true;
}

bool ClearLocalLobby(void* lobby, unsigned generation) {
    if (!lobby || lobby != binding.movie.form || generation != binding.generation ||
        GetCurrentThreadId() != binding.thread) return false;
    binding = {};
    return true;
}

} // namespace
} // namespace lss::final_stand

extern "C" __declspec(dllexport) BOOL WINAPI LssFsBindLocalLobbyCallbacksV2(
    void* lobby, unsigned registryGeneration, const lss::final_stand::LocalLobbyPorts* ports) {
    return ports && lss::final_stand::BindLocalLobby(lobby, registryGeneration, *ports);
}

extern "C" __declspec(dllexport) BOOL WINAPI LssFsClearLocalLobbyCallbacksV1(void* lobby, unsigned registryGeneration) {
    return lss::final_stand::ClearLocalLobby(lobby, registryGeneration);
}
