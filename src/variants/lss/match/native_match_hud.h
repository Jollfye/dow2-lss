#pragma once

#include <windows.h>

#include "../runtime/game_image/native_read_failure.h"

struct LssFrozenHostProfileBankV1;
struct LssSessionStateV1;

namespace lss::ui {

class NativeWargearCatalogue;

// No other writer owns [0x1480,0x1500); retain the page until process exit.
inline constexpr unsigned kNativeMatchLevelStubOffset = 0x1480u;
inline constexpr unsigned kNativeMatchLevelStubLength = 128u;
// The three functional teardown stubs occupy [0x1500,0x1680).
inline constexpr unsigned kNativeMatchHudPostStubOffset = 0x1680u;
struct NativeMatchHudInstallInputs {
    const NativeWargearCatalogue& catalogue;
    unsigned inventoryManagerVa, levelGetterVa;
    unsigned (*engineThread)();
    bool (*readHostBank)(LssFrozenHostProfileBankV1*);
};

unsigned InstallMatchHudProjection(const NativeMatchHudInstallInputs& inputs);
bool RestoreMatchHudProjection();
void SetMatchHudGeneration(unsigned generation);

struct NativeMatchHudBindings {
    const NativeWargearCatalogue* catalogue;
    unsigned (*resolveAddress)(unsigned);
    bool (*bytesMatch)(unsigned, const unsigned char*, unsigned);
    unsigned localPlayerRootVa;
    unsigned inventoryManagerVa;

    unsigned (*engineThread)();
    bool (*readSession)(LssSessionStateV1*, NativeReadFailure*);
    bool (*readHostBank)(LssFrozenHostProfileBankV1*);
    bool (*mapHero)(unsigned, unsigned*, unsigned*);

    bool (*diagnosticsEnabled)();
    void (*logProjection)(const char* reason, unsigned generation, unsigned hero,
                          unsigned nativeLevel, unsigned selectedLevel, const char* phase,
                          unsigned detail, unsigned nativeKnown);
};

// The runtime binds these dependencies before registering the paired callbacks.
// Readiness is published only after both native attachment points are in place.
void PrepareNativeMatchHud(unsigned sim, const NativeMatchHudBindings& bindings);
void SetNativeMatchHudReady(bool ready);

void __attribute__((force_align_arg_pointer)) __cdecl MatchHudBeforeGetter(unsigned* saved);
void __attribute__((force_align_arg_pointer)) __cdecl MatchHudAfterGetter(unsigned* saved);

}  // namespace lss::ui
