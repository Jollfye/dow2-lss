#include "final_stand_hero_callbacks.h"

#include "../../runtime/final_stand_host.h"
#include "../../lobby/final_stand_local_lobby_view.h"
#include "../roster/final_stand_roster.h"
#include "../../../../ui/controls/level_control_labels.h"
#include "../../../../utils/scoped_bool_flag.h"
#include "../../../../adapters/dow2/ui/hero_selection/callbacks/native_hero_movie_callbacks.h"
#include "../../../../adapters/dow2/ui/hero_selection/roster/native_hero_roster.h"
#include "../../../../adapters/dow2/ui/hero_selection/preview/native_last_stand_preview_paint.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_wargear.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include <limits.h>
#include <stdint.h>

namespace lss::final_stand {
namespace {

struct CallbackTable {
    dow2::NativeHeroMovieView movie;
    unsigned generation;
    bool levelRegistered;
    bool rewardRegistered;
    bool readyRegistered;
};

struct CallbackOwner {
    dow2::NativeHeroMovieView movie;
    unsigned mode;
    unsigned token;
    DWORD thread;
    HeroEditorCallbackPorts ports;
};

CallbackTable callbackTable = {};
CallbackOwner callbackOwner = {};
constexpr char kHostPaintReadyCallback[] = "OnLssHostPaintReady";
dow2::NativeHeroMovieView hostPaintReadyMovie = {};
unsigned hostPaintReadyGeneration = 0u;
DWORD hostPaintReadyThread = 0u;
unsigned lastDisplayOwner = 0u;
bool dispatching = false;

unsigned GameImageBase() {
    return static_cast<unsigned>(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)));
}

bool SameMovie(const dow2::NativeHeroMovieView& first, const dow2::NativeHeroMovieView& second) {
    return first.lobby == second.lobby && first.panel == second.panel && first.movie == second.movie;
}

struct HeroEditorObservation {
    lss::ui::HeroSelectionCopiedRow roster[dow2::kNativeHeroSelectorCapacity];
    HeroProgressRequest request;
};

bool ReadObservedEditor(unsigned image, const dow2::NativeHeroMovieView& before,
                        const HeroEditorCallbackPorts& ports, HeroEditorObservation& editor) {
    unsigned count = 0u;
    if (!dow2::CopyNativeHeroRoster(image, editor.roster, ARRAYSIZE(editor.roster), &count) ||
        before.nativeItem >= count) return false;

    const auto& hero = editor.roster[before.nativeItem];
    HeroEditorDisplayState display = {};
    if (!ports.observe(ports.context, before, hero, &display)) return false;
    dow2::NativeHeroMovieView current;
    if (!dow2::ReadCurrentNativeHeroMovie(image, &current) || !SameMovie(before, current) ||
        before.memberRow != current.memberRow || before.nativeItem != current.nativeItem) return false;

    editor.request = {display.mode, display.owner, before.nativeItem, hero.pbg, display.level,
                      count, editor.roster, display.reward};
    return true;
}

constexpr unsigned kCallbackPayloadCapacity = 6u * 10u + 5u + 1u;

void DispatchHeroEditorCallback(void* panel, const char* callback, const char* nativePayload) {
    if (dispatching || !panel || panel != callbackOwner.movie.panel ||
        GetCurrentThreadId() != callbackOwner.thread || !FinalStandHostActive()) return;

    const unsigned image = GameImageBase();
    dow2::NativeHeroMovieView current;
    if (!dow2::ReadCurrentNativeHeroMovie(image, &current) || !SameMovie(callbackOwner.movie, current) ||
        current.memberRow != callbackOwner.movie.memberRow) return;

    char payload[kCallbackPayloadCapacity];
    if (!dow2::CopyNativeMoviePayload(nativePayload, payload, ARRAYSIZE(payload))) return;

    const CallbackOwner owner = callbackOwner;
    const lss::ScopedBoolFlag scope(dispatching);
    HeroEditorObservation observation;
    if (!ReadObservedEditor(image, current, owner.ports, observation) ||
        callbackOwner.movie.panel != panel || callbackOwner.token != owner.token) return;
    const auto& editor = observation.request;
    if (editor.mode != owner.mode || editor.owner != owner.token) return;

    HeroEditorEvent event = {};
    if (DecodeHeroEditorCallback(editor, callback, payload, &event))
        owner.ports.deliver(owner.ports.context, panel, editor, event);
}

void __fastcall OnHeroLevelSelected(void* panel, void*, const char* payload) {
    DispatchHeroEditorCallback(panel, kHeroEditorLevelCallback, payload);
}

void __fastcall OnNextWargearHover(void* panel, void*, const char* payload) {
    DispatchHeroEditorCallback(panel, kHeroEditorRewardCallback, payload);
}

void __fastcall OnHeroReady(void* panel, void*, const char* payload) {
    DispatchHeroEditorCallback(panel, kHeroEditorReadyCallback, payload);
}

void __fastcall OnHostPaintReady(void* panel, void*, const char*) {
    if (panel == hostPaintReadyMovie.panel && FinalStandHostActive())
        dow2::CaptureNativeLastStandHostPaint(GameImageBase(), hostPaintReadyThread, panel);
}

bool BindHeroEditor(void* panel, unsigned registryGeneration, const HeroEditorCallbackPorts& ports) {
    if (dispatching || !panel || callbackOwner.movie.panel || !registryGeneration ||
        registryGeneration < callbackTable.generation ||
        !ports.observe || !ports.deliver || !FinalStandHostActive()) return false;

    const unsigned image = GameImageBase();
    dow2::NativeHeroMovieView current;
    if (!dow2::ReadCurrentNativeHeroMovie(image, &current) || current.panel != panel ||
        (registryGeneration == callbackTable.generation && !SameMovie(callbackTable.movie, current))) return false;
    const lss::ScopedBoolFlag scope(dispatching);
    HeroEditorObservation observation;
    HeroProgress progress = {};
    if (!ReadObservedEditor(image, current, ports, observation) ||
        !ResolveHeroProgress(observation.request, &progress))
        return false;

    HMODULE containingModule = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&OnHeroLevelSelected), &containingModule)) return false;

    if (callbackTable.generation != registryGeneration)
        callbackTable = {current, registryGeneration, false, false, false};
    if (!callbackTable.levelRegistered) {
        callbackTable.levelRegistered = dow2::RegisterNativeHeroMovieCallback(
            image, panel, kHeroEditorLevelCallback, &OnHeroLevelSelected);
        if (!callbackTable.levelRegistered) return false;
    }
    if (!callbackTable.rewardRegistered) {
        callbackTable.rewardRegistered = dow2::RegisterNativeHeroMovieCallback(
            image, panel, kHeroEditorRewardCallback, &OnNextWargearHover);
        if (!callbackTable.rewardRegistered) return false;
    }
    if (!callbackTable.readyRegistered) {
        callbackTable.readyRegistered = dow2::RegisterNativeHeroMovieCallback(
            image, panel, kHeroEditorReadyCallback, &OnHeroReady);
        if (!callbackTable.readyRegistered) return false;
    }

    callbackOwner = {current, observation.request.mode, observation.request.owner, GetCurrentThreadId(), ports};
    return true;
}

bool ClearHeroEditor(void* panel, unsigned owner) {
    if (!panel || panel != callbackOwner.movie.panel || owner != callbackOwner.token ||
        GetCurrentThreadId() != callbackOwner.thread) return false;
    callbackOwner = {};
    return true;
}

} // namespace

void ObserveFinalStandHostPaintReady(unsigned image, const dow2::NativeLastStandLobbyMovie& lobby,
                                    unsigned generation) {
    dow2::NativeHeroMovieView current = {};
    if (!generation || !dow2::ReadCurrentNativeHeroSelection(image, &current) ||
        current.lobby != lobby.form || current.memberRow > 2u ||
        (generation == hostPaintReadyGeneration && SameMovie(current, hostPaintReadyMovie)) ||
        !FinalStandHostActive()) return;
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(&OnHostPaintReady), &module) ||
        !dow2::RegisterNativeHeroMovieCallback(image, current.panel, kHostPaintReadyCallback, &OnHostPaintReady))
        return;
    hostPaintReadyMovie = current;
    hostPaintReadyGeneration = generation;
    hostPaintReadyThread = GetCurrentThreadId();
}

unsigned NextFinalStandHeroEditorOwner() {
    return lastDisplayOwner == UINT_MAX ? 0u : ++lastDisplayOwner;
}

unsigned FinalStandHeroRegistryGeneration(const dow2::NativeHeroMovieView& movie) {
    if (SameMovie(callbackTable.movie, movie)) return callbackTable.generation;
    return callbackTable.generation == UINT_MAX ? 0u : callbackTable.generation + 1u;
}

bool ShowFinalStandHeroLevel(unsigned image, const dow2::NativeHeroMovieView& movie,
                             unsigned mode, unsigned owner, unsigned level,
                             const char* heroBlueprint, unsigned actualLevel) {
    using MovieValue = dow2::NativeLastStandMovieValue;
    constexpr unsigned levelArgCount = 4u + lss::ui::kSlotLevelItemCount;
    wchar_t levelTexts[lss::ui::kSlotLevelItemCount][64] = {};
    MovieValue args[levelArgCount + 2u] = {
        MovieValue::Number(mode), MovieValue::Number(owner), MovieValue::Number(movie.nativeItem),
        MovieValue::Number(level)
    };
    for (unsigned index = 0u; index < lss::ui::kSlotLevelItemCount; ++index) {
        (void)FormatFinalStandLevelLabel(image, index + 1u, levelTexts[index], ARRAYSIZE(levelTexts[index]));
        args[4u + index] = MovieValue::Text(levelTexts[index]);
    }
    unsigned argCount = levelArgCount;
    if (heroBlueprint && heroBlueprint[0]) {
        args[argCount++] = MovieValue::Text(heroBlueprint);
        if (actualLevel >= 1u && actualLevel <= lss::ui::kSlotLevelMax)
            args[argCount++] = MovieValue::Number(actualLevel);
    }
    return dow2::InvokeNativeHeroMovie(image, movie, "Receive_SetLssHeroLevel", args, argCount);
}

bool ShowFinalStandHeroNextWargear(unsigned image, const dow2::NativeHeroMovieView& movie,
                                   const lss::ui::HeroSelectionCopiedRow& hero, unsigned mode, unsigned owner,
                                   unsigned level, dow2::NativeLastStandReward* reward) {
    *reward = {};
    const char* authored = FindAuthoredNextWargear(hero.filename, level);
    if (!authored) return true;

    dow2::NativeLastStandReward native = {};
    if (!dow2::ReadNativeLastStandReward(image, movie, hero.pbg, level + 1u, authored, &native)) return false;
    constexpr unsigned prefix = sizeof("img://") - 1u;
    char icon[256u + prefix] = "img://";
    if (!dow2::ReadNativeLastStandWargearIcon(image, native.nativeItem, icon + prefix, ARRAYSIZE(icon) - prefix))
        return false;

    using Value = dow2::NativeLastStandMovieValue;
    const Value args[] = {Value::Number(mode), Value::Number(owner), Value::Number(movie.nativeItem),
        Value::Number(level), Value::Text(hero.filename), Value::Text(authored), Value::Number(native.itemId),
        Value::Text(icon)};
    if (!dow2::InvokeNativeHeroMovie(image, movie, "Receive_SetLssHeroNextWargear", args, ARRAYSIZE(args))) return false;
    *reward = native;
    return true;
}

} // namespace lss::final_stand

extern "C" __declspec(dllexport) BOOL WINAPI LssFsBindHeroEditorCallbacksV1(
    void* panel, unsigned registryGeneration, const lss::final_stand::HeroEditorCallbackPorts* ports) {
    return ports && lss::final_stand::BindHeroEditor(panel, registryGeneration, *ports);
}

extern "C" __declspec(dllexport) BOOL WINAPI LssFsClearHeroEditorCallbacksV1(void* panel, unsigned owner) {
    return lss::final_stand::ClearHeroEditor(panel, owner);
}
