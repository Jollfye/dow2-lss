#include "native_game_stop.h"

#include <string.h>
#include <windows.h>

#include "../runtime/game_image/native_runtime_access.h"
#include "../../../adapters/dow2/runtime/services/diagnostics_sink.h"
#include "../../../adapters/dow2/ui/controls/native_stub_page_allocator.h"

extern "C" unsigned __cdecl LssNativeGameStopPrepare(unsigned* saved);
extern "C" void __cdecl LssNativeGameStopCompleted(unsigned* saved);

namespace lss::ui {
namespace {

// The active-game Stop path also serves Exit Game and Abort.
const unsigned kNativeGameStopDispatchVa = 0x0040E182u;
const unsigned char kNativeGameStopDispatchBytes[19] = {
    0x68, 0x4C, 0x74, 0x08, 0x01, 0xFF, 0x15, 0x74, 0x70, 0xF8,
    0x00, 0x59, 0x8B, 0xCE, 0xE8, 0x95, 0x98, 0xFF, 0xFF
};
const unsigned kNativeGameStopContextVa = 0x00407A4Au;
const unsigned kNativeGameStopEntryVa = 0x00407A2Au;
const unsigned char kNativeGameStopEntryBytes[19] = {
    0xB8, 0xE6, 0xEB, 0xF0, 0x00, 0xE8, 0xA0, 0x34, 0x9A, 0x00,
    0x81, 0xEC, 0xD8, 0x07, 0x00, 0x00, 0x53, 0x56, 0x57
};
const unsigned char kNativeGameStopContextBytes[17] = {
    0x8B, 0x46, 0x04, 0x83, 0xB8, 0x14, 0x01, 0x00, 0x00,
    0x01, 0x59, 0x0F, 0x85, 0x06, 0x01, 0x00, 0x00
};
const unsigned char kNativeGameStopCallBytes[5] = { 0xE8, 0x81, 0x05, 0x00, 0x00 };
const unsigned char kNativeGameStopResumeBytes[11] = {
    0x8B, 0x46, 0x04, 0x33, 0xDB, 0x89, 0x98, 0x14, 0x01, 0x00, 0x00
};
const unsigned kNativeGameStopTargetVa = 0x00407FE1u;
const unsigned char kNativeGameStopTargetBytes[62] = {
    0x57, 0x68, 0xC0, 0x67, 0x08, 0x01, 0xFF, 0x15,
    0x74, 0x70, 0xF8, 0x00, 0x8B, 0x46, 0x04, 0x83,
    0xB8, 0x14, 0x01, 0x00, 0x00, 0x01, 0x59, 0x75,
    0x23, 0x6A, 0x00, 0xE8, 0x8A, 0xDF, 0x03, 0x00,
    0x8B, 0x7E, 0x04, 0x81, 0xC7, 0x0C, 0x11, 0x00,
    0x00, 0xE8, 0xAF, 0x5B, 0x03, 0x00, 0x8B, 0x46,
    0x04, 0xFF, 0xB0, 0x10, 0x01, 0x00, 0x00, 0xE8,
    0x29, 0x9F, 0x01, 0x00, 0x5F, 0xC3
};
bool g_gameStopPatchAttempted = false;
unsigned char g_gameStopPatchBytes[5] = {};

}  // namespace

unsigned BuildNativeGameStopStub(unsigned char* out, unsigned stubVa, unsigned prepareVa,
                                 unsigned nativeTargetVa, unsigned completeVa) {
    // Capture the generation and live app state before native teardown. Keep that
    // one dword in this invocation's own stack, replay native with ESI intact, then
    // publish a witness only after it returns. Both helpers preserve all machine
    // state. Native takes no stack arguments; LEA discards our dword without changing
    // its returned flags before RET reaches the original caller.
    static const unsigned char code[kNativeGameStopStubLength] = {
        0x9C, 0x60, 0x8B, 0xC4,                         // 0: save original frame
        0x81, 0xEC, 0x10, 0x02, 0x00, 0x00,             // 4: reserve FXSAVE area
        0x83, 0xE4, 0xF0,                               // 10: align
        0x89, 0x84, 0x24, 0x00, 0x02, 0x00, 0x00,     // 13: save frame pointer
        0x0F, 0xAE, 0x04, 0x24,                         // 20: fxsave
        0x50, 0xE8, 0x00, 0x00, 0x00, 0x00,             // 24: call prepare(frame)
        0x83, 0xC4, 0x04,                               // 30: discard argument
        0x8B, 0x94, 0x24, 0x00, 0x02, 0x00, 0x00,     // 33: edx=frame
        0x89, 0x42, 0xFC,                               // 40: [frame-4]=generation
        0x0F, 0xAE, 0x0C, 0x24,                         // 43: fxrstor
        0x8B, 0xA4, 0x24, 0x00, 0x02, 0x00, 0x00,     // 47: restore original frame
        0x61, 0x9D,                                     // 54: popad; popfd
        0xFF, 0x74, 0x24, 0xD8,                         // 56: push [esp-40] generation
        0xE8, 0x00, 0x00, 0x00, 0x00,                   // 60: call native QuitCommon
        0x9C, 0x60, 0x8B, 0xC4,                         // 65: save native result
        0x81, 0xEC, 0x10, 0x02, 0x00, 0x00,
        0x83, 0xE4, 0xF0,
        0x89, 0x84, 0x24, 0x00, 0x02, 0x00, 0x00,
        0x0F, 0xAE, 0x04, 0x24,
        0x50, 0xE8, 0x00, 0x00, 0x00, 0x00,             // 89: call complete(frame)
        0x83, 0xC4, 0x04,
        0x0F, 0xAE, 0x0C, 0x24,
        0x8B, 0xA4, 0x24, 0x00, 0x02, 0x00, 0x00,
        0x61, 0x9D,                                     // 109: restore native result
        0x8D, 0x64, 0x24, 0x04, 0xC3                    // 111: drop generation; ret
    };
    const unsigned prepareDispAt = 26u, nativeDispAt = 61u, completeDispAt = 91u;
    if (!out || !stubVa || !prepareVa || !nativeTargetVa || !completeVa ||
        stubVa > 0xFFFFFFFFu - kNativeGameStopStubLength ||
        !FitsRel32(stubVa + prepareDispAt, prepareVa) ||
        !FitsRel32(stubVa + nativeDispAt, nativeTargetVa) ||
        !FitsRel32(stubVa + completeDispAt, completeVa)) return 0u;
    memcpy(out, code, sizeof(code));
    const unsigned prepareRel = (unsigned)(int)((long long)prepareVa -
                                                (long long)(stubVa + prepareDispAt + 4u));
    const unsigned nativeRel = (unsigned)(int)((long long)nativeTargetVa -
                                               (long long)(stubVa + nativeDispAt + 4u));
    const unsigned completeRel = (unsigned)(int)((long long)completeVa -
                                                (long long)(stubVa + completeDispAt + 4u));
    memcpy(out + prepareDispAt, &prepareRel, sizeof(prepareRel));
    memcpy(out + nativeDispAt, &nativeRel, sizeof(nativeRel));
    memcpy(out + completeDispAt, &completeRel, sizeof(completeRel));
    return sizeof(code);
}

unsigned PrepareNativeGameStopWitness(unsigned* saved) {
    const auto& native = NativeGameStopBindings();
    // Refuse any nested or later HUD callback from the moment stop begins,
    // including when the separate lifecycle witness subsequently refuses.
    native.retireHud();
    // The caller return and pre-native app-state flag bind this frame to the
    // ordinary Game Stop arm before the world is torn down.
    const unsigned frame = (unsigned)(ULONG_PTR)saved;
    unsigned appdata = 0u, gameActive = 0u;
    const bool nativePreconditions = native.installed && native.gameImage && frame &&
        frame <= 0xFFFFFFFFu - 40u && ReadableRange(frame, 40u) &&
        saved[9] == NativeRuntimeVa(kNativeGameStopCallVa) + 5u &&
        saved[1] && saved[1] <= 0xFFFFFFFFu - 8u &&
        ReadNativeU32(saved[1] + 4u, &appdata) && appdata &&
        appdata <= 0xFFFFFFFFu - 0x118u &&
        ReadNativeU32(appdata + 0x114u, &gameActive) && gameActive == 1u;
    const LobbyReturnStopWitness witness = native.prepareLobbyReturn(nativePreconditions);
    if (witness.result == LobbyReturnStopPreparation::NativeRefused) {
        if (lss::runtime::LastStandDiagnostics().ShouldLog()) {
            native.log("LSS_UI LIFECYCLE game_stop_prepared=0 reason=frame_or_active_game");
        }
        return 0u;
    }
    if (witness.result == LobbyReturnStopPreparation::SnapshotRefused) {
        if (lss::runtime::LastStandDiagnostics().ShouldLog()) {
            native.log("LSS_UI LIFECYCLE game_stop_prepared=0 reason=not_complete_frozen");
        }
        return 0u;
    }
    return witness.generation;
}

void MarkNativeGameStopCompleted(unsigned* saved) {
    const auto& native = NativeGameStopBindings();
    // The invocation-local witness is above this post-native frame. Do not
    // dereference app/GameObj here: the native call just tore the world down.
    const unsigned frame = (unsigned)(ULONG_PTR)saved;
    const bool nativePreconditions = native.installed && native.gameImage && frame &&
        frame <= 0xFFFFFFFFu - 44u && ReadableRange(frame, 44u) && saved[9] &&
        saved[10] == NativeRuntimeVa(kNativeGameStopCallVa) + 5u;
    const unsigned witness = nativePreconditions ? saved[9] : 0u;
    const LobbyReturnStopCompletion result = native.completeLobbyReturn(nativePreconditions, witness);
    if (result == LobbyReturnStopCompletion::NativeRefused) {
        if (lss::runtime::LastStandDiagnostics().ShouldLog()) {
            native.log("LSS_UI LIFECYCLE game_stop_seen=0 reason=post_frame_or_witness");
        }
        return;
    }
    if (result == LobbyReturnStopCompletion::SnapshotRefused) {
        if (lss::runtime::LastStandDiagnostics().ShouldLog()) {
            native.log("LSS_UI LIFECYCLE game_stop_seen=0 reason=stale_frozen_generation");
        }
        return;
    }
    if (lss::runtime::LastStandDiagnostics().ShouldLog()) {
        native.log("LSS_UI LIFECYCLE game_stop_seen=1 generation=%u thread=%lu "
            "native_quit_returned=1 rearm_requires_visible_lobby=1",
            witness, (unsigned long)GetCurrentThreadId());
    }
}

bool NativeGameStopPinsOk() {
    return WindowMatches(NativeRuntimeVa(kNativeGameStopDispatchVa),
                         kNativeGameStopDispatchBytes, sizeof(kNativeGameStopDispatchBytes)) &&
        WindowMatches(NativeRuntimeVa(kNativeGameStopEntryVa),
                      kNativeGameStopEntryBytes, sizeof(kNativeGameStopEntryBytes)) &&
        WindowMatches(NativeRuntimeVa(kNativeGameStopContextVa),
                      kNativeGameStopContextBytes, sizeof(kNativeGameStopContextBytes)) &&
        WindowMatches(NativeRuntimeVa(kNativeGameStopCallVa),
                      kNativeGameStopCallBytes, sizeof(kNativeGameStopCallBytes)) &&
        WindowMatches(NativeRuntimeVa(kNativeGameStopCallVa) + 5u,
                      kNativeGameStopResumeBytes, sizeof(kNativeGameStopResumeBytes)) &&
        WindowMatches(NativeRuntimeVa(kNativeGameStopTargetVa),
                      kNativeGameStopTargetBytes, sizeof(kNativeGameStopTargetBytes));
}

bool InstallNativeGameStop() {
    const auto& native = NativeGameStopBindings();
    if (native.testEngine) return true;
    if (!native.installed || !native.gameImage || !NativeGameStopPinsOk() ||
        !native.stubPageReady()) {
        Refuse(kGuardSiteBytes, "native game-stop boundary pins/page");
        return false;
    }
    const unsigned siteVa = NativeRuntimeVa(kNativeGameStopCallVa);
    const unsigned stubVa = native.stubPage + kNativeGameStopStubOffset;
    unsigned char stub[kNativeGameStopStubLength];
    if (!FitsRel32(siteVa + 1u, stubVa) ||
        BuildNativeGameStopStub(stub, stubVa,
            (unsigned)(ULONG_PTR)&::LssNativeGameStopPrepare,
            NativeRuntimeVa(kNativeGameStopTargetVa),
            (unsigned)(ULONG_PTR)&::LssNativeGameStopCompleted) != sizeof(stub)) {
        Refuse(kGuardStubBuild, "native game-stop wrapper rel32");
        return false;
    }
    memcpy((void*)stubVa, stub, sizeof(stub));
    FlushInstructionCache(GetCurrentProcess(), (void*)stubVa, sizeof(stub));
    if (!BytesMatch(stubVa, stub, sizeof(stub))) {
        Refuse(kGuardStubBuild, "native game-stop wrapper readback");
        return false;
    }
    g_gameStopPatchBytes[0] = 0xE8;
    const unsigned rel = (unsigned)(int)((long long)stubVa - (long long)(siteVa + 5u));
    memcpy(g_gameStopPatchBytes + 1u, &rel, sizeof(rel));
    g_gameStopPatchAttempted = true;
    if (!WriteCode((void*)siteVa, g_gameStopPatchBytes, sizeof(g_gameStopPatchBytes)) ||
        !BytesMatch(siteVa, g_gameStopPatchBytes, sizeof(g_gameStopPatchBytes))) {
        Refuse(kGuardPatchTook, "native game-stop callsite");
        return false;
    }
    if (lss::runtime::LastStandDiagnostics().ShouldLog()) {
        native.log("LSS_UI LIFECYCLE game_stop_hook_installed=1 site=0x%08X native=0x%08X "
            "stub=0x%08X capture=pre_native native_return_before_witness=1", siteVa,
            NativeRuntimeVa(kNativeGameStopTargetVa), stubVa);
    }
    return true;
}

bool RestoreNativeGameStop() {
    const auto& native = NativeGameStopBindings();
    if (!g_gameStopPatchAttempted) return true;
    const unsigned siteVa = NativeRuntimeVa(kNativeGameStopCallVa);
    bool exact = BytesMatch(siteVa, kNativeGameStopCallBytes, sizeof(kNativeGameStopCallBytes));
    if (!exact && BytesMatch(siteVa, g_gameStopPatchBytes, sizeof(g_gameStopPatchBytes)))
        exact = WriteCode((void*)siteVa, kNativeGameStopCallBytes,
                          sizeof(kNativeGameStopCallBytes)) &&
            BytesMatch(siteVa, kNativeGameStopCallBytes, sizeof(kNativeGameStopCallBytes));
    if (lss::runtime::LastStandDiagnostics().ShouldLog()) {
        native.log("LSS_UI LIFECYCLE game_stop_hook_restored=1 site=0x%08X exact=%u",
            siteVa, exact ? 1u : 0u);
    }
    if (exact) {
        g_gameStopPatchAttempted = false;
        native.onRestored();
    }
    return exact;
}

}  // namespace lss::ui

extern "C" unsigned __cdecl LssNativeGameStopPrepare(unsigned* saved) {
    return lss::ui::PrepareNativeGameStopWitness(saved);
}

extern "C" void __cdecl LssNativeGameStopCompleted(unsigned* saved) {
    lss::ui::MarkNativeGameStopCompleted(saved);
}
