#include "native_lobby_countdown_chat.h"

#include <string.h>
#include <windows.h>

#include "native_local_start.h"
#include "native_local_match_map.h"
#include "../../runtime/game_image/native_runtime_access.h"
#include "../../../../adapters/dow2/runtime/services/diagnostics_sink.h"
#include "../../../../adapters/dow2/ui/controls/native_stub_page_allocator.h"
#include "../../../../adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"
#include "../../../../adapters/dow2/ui/lobby/start/lobby_local_start_countdown.h"
#include "../../../../adapters/dow2/ui/lobby/start/local_match_map_selection.h"
#include "../../../../ui/lobby/lobby_mode_selection.h"

extern "C" unsigned __cdecl LssNativeLocalStartChat(unsigned* saved);
extern "C" unsigned __cdecl LssNativeLocalStartSkipCountdown(unsigned arbiter);
namespace lss::ui {
namespace {

// The native countdown passes a borrowed chat message and reclaims it on return.
const unsigned kNativeCountdownChatCallVa = 0x00475FD4u;
const unsigned kNativeCountdownChatTargetVa = 0x0049B26Fu;
const unsigned kNativeCountdownChatEntryVa = 0x00475F4Bu;
const unsigned kNativeCountdownChatContextVa = 0x00475FB0u;
const unsigned char kNativeCountdownChatCallBytes[5] = { 0xE8, 0x96, 0x52, 0x02, 0x00 };
const unsigned char kNativeCountdownChatEntryBytes[48] = {
    0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8, 0x64, 0xA1, 0x00, 0x00, 0x00, 0x00,
    0x6A, 0xFF, 0x68, 0x01, 0xD3, 0xED, 0x00, 0x50, 0x64, 0x89, 0x25, 0x00,
    0x00, 0x00, 0x00, 0xA1, 0x7C, 0x56, 0x33, 0x01, 0x8A, 0x40, 0x0C, 0x83,
    0xEC, 0x10, 0x84, 0xC0, 0x53, 0x56, 0x8B, 0x75, 0x08, 0x57, 0x8B, 0xD9
};
const unsigned char kNativeCountdownChatContextBytes[41] = {
    0x8D, 0x44, 0x24, 0x10, 0x50, 0x56, 0xE8, 0xD6, 0x13, 0xFD, 0xFF, 0xE8,
    0xC9, 0x84, 0xFE, 0xFF, 0x8B, 0xF8, 0x85, 0xFF, 0x74, 0x13, 0x6A, 0x01,
    0x8D, 0x4C, 0x24, 0x14, 0xFF, 0x15, 0xC8, 0x74, 0xF8, 0x00, 0x50, 0x57,
    0xE8, 0x96, 0x52, 0x02, 0x00
};
const unsigned char kNativeCountdownChatResumeBytes[15] = {
    0x83, 0x4C, 0x24, 0x24, 0xFF, 0x8D, 0x4C, 0x24, 0x10,
    0xFF, 0x15, 0x10, 0x75, 0xF8, 0x00
};
const unsigned char kNativeCountdownChatTargetBytes[59] = {
    0x55, 0x8B, 0xEC, 0x51, 0x80, 0x7D, 0x10, 0x00, 0x51, 0x51, 0x8B, 0xCC,
    0x89, 0x65, 0x10, 0xFF, 0x75, 0x0C, 0x74, 0x0D, 0xFF, 0x15, 0xA0, 0x74,
    0xF8, 0x00, 0x68, 0x02, 0x00, 0x00, 0x10, 0xEB, 0x0B, 0xFF, 0x15, 0xA0,
    0x74, 0xF8, 0x00, 0x68, 0x01, 0x00, 0x00, 0x10, 0x6A, 0x00, 0xFF, 0x75,
    0x08, 0xE8, 0x92, 0x24, 0x00, 0x00, 0x59, 0x5D, 0xC2, 0x0C, 0x00
};
const unsigned kNativeCountdownChatStubOffset = 0x380u;
const unsigned kNativeCountdownChatStubLength = 71u;
bool g_nativeCountdownChatPatchAttempted = false;
unsigned char g_nativeCountdownChatPatchBytes[5] = {};
const unsigned kNativeCountdownArbiterVtableVa = 0x0108F878u;
const unsigned kNativeCountdownSkipContextVa = 0x004491BEu;
const unsigned kNativeCountdownSkipSiteVa = 0x004491C9u;
const unsigned kNativeCountdownSkipNormalResumeVa = 0x004491D0u;
const unsigned kNativeCountdownSkipFastResumeVa = 0x004491E0u;
const unsigned kNativeCountdownSkipStartFnVa = 0x004491FAu;
const unsigned char kNativeCountdownSkipContextBytes[54] = {
    0x83, 0x7E, 0x54, 0x03, 0x59, 0x75, 0x0B, 0x83, 0x66, 0x4C, 0x00, 0xC7,
    0x46, 0x48, 0x1E, 0x00, 0x00, 0x00, 0xE8, 0x25, 0x00, 0x00, 0x00, 0x83,
    0x7E, 0x2C, 0xFF, 0x74, 0x19, 0xE8, 0x3D, 0x05, 0x00, 0x00, 0x83, 0x7E,
    0x2C, 0x00, 0x75, 0x0E, 0x56, 0xE8, 0x9A, 0x01, 0x00, 0x00, 0x83, 0x4E,
    0x2C, 0xFF, 0xC6, 0x46, 0x30, 0x00
};
const unsigned char kNativeCountdownSkipSiteBytes[7] = {
    0xC7, 0x46, 0x48, 0x1E, 0x00, 0x00, 0x00
};
const unsigned char kNativeCountdownSkipStartFnBytes[16] = {
    0x8B, 0x0D, 0x14, 0x50, 0x33, 0x01, 0x8B, 0x01,
    0xFF, 0x50, 0x24, 0x8B, 0x08, 0x50, 0xFF, 0x51
};
const unsigned kNativeCountdownSkipStubOffset = 0x400u;
const unsigned kNativeCountdownSkipStubLength = 92u;
bool g_nativeCountdownSkipPatchAttempted = false;
unsigned char g_nativeCountdownSkipPatchBytes[7] = {};

void WriteRel32(unsigned char* dst, unsigned fromNextVa, unsigned targetVa) {
    const unsigned rel = (unsigned)(int)((long long)targetVa - (long long)fromNextVa);
    for (unsigned i = 0u; i < 4u; ++i)
        dst[i] = (unsigned char)((rel >> (8u * i)) & 0xFFu);
}

unsigned BuildNativeCountdownSkipStub(unsigned char* out, unsigned stubVa, unsigned helperVa,
                                      unsigned normalResumeVa, unsigned startFnVa,
                                      unsigned fastResumeVa) {
    static const unsigned char code[kNativeCountdownSkipStubLength] = {
        0x9C, 0x60,                                     // 0: pushfd; pushad
        0x8B, 0xC4,                                     // 2: mov eax,esp
        0x81, 0xEC, 0x10, 0x02, 0x00, 0x00,           // 4: sub esp,528
        0x83, 0xE4, 0xF0,                               // 10: and esp,-16
        0x89, 0x84, 0x24, 0x00, 0x02, 0x00, 0x00,     // 13: mov [esp+512],eax
        0x0F, 0xAE, 0x04, 0x24,                         // 20: fxsave [esp]
        0x56,                                           // 24: push esi (arbiter)
        0xE8, 0x00, 0x00, 0x00, 0x00,                   // 25: call LssNativeLocalStartSkipCountdown
        0x83, 0xC4, 0x04,                               // 30: add esp,4
        0x85, 0xC0,                                     // 33: test eax,eax
        0x75, 0x19,                                     // 35: jnz skip (62)
        0x0F, 0xAE, 0x0C, 0x24,                         // 37: fxrstor [esp]
        0x8B, 0xA4, 0x24, 0x00, 0x02, 0x00, 0x00,     // 41: mov esp,[esp+512]
        0x61, 0x9D,                                     // 48: popad; popfd
        0xC7, 0x46, 0x48, 0x1E, 0x00, 0x00, 0x00,     // 50: mov dword ptr [esi+48h],1Eh
        0xE9, 0x00, 0x00, 0x00, 0x00,                   // 57: jmp 0x004491D0
        0x0F, 0xAE, 0x0C, 0x24,                         // 62: skip: fxrstor [esp]
        0x8B, 0xA4, 0x24, 0x00, 0x02, 0x00, 0x00,     // 66: mov esp,[esp+512]
        0x61, 0x9D,                                     // 73: popad; popfd
        0xC7, 0x46, 0x48, 0x00, 0x00, 0x00, 0x00,     // 75: mov dword ptr [esi+48h],0
        0xE8, 0x00, 0x00, 0x00, 0x00,                   // 82: call 0x004491FA
        0xE9, 0x00, 0x00, 0x00, 0x00                    // 87: jmp 0x004491E0
    };
    const unsigned helperDispAt = 26u;
    const unsigned normalResumeDispAt = 58u;
    const unsigned startFnDispAt = 83u;
    const unsigned fastResumeDispAt = 88u;
    if (!out || !stubVa || !helperVa || !normalResumeVa || !startFnVa || !fastResumeVa ||
        stubVa > 0xFFFFFFFFu - kNativeCountdownSkipStubLength ||
        !FitsRel32(stubVa + helperDispAt, helperVa) ||
        !FitsRel32(stubVa + normalResumeDispAt, normalResumeVa) ||
        !FitsRel32(stubVa + startFnDispAt, startFnVa) ||
        !FitsRel32(stubVa + fastResumeDispAt, fastResumeVa)) {
        return 0u;
    }
    memcpy(out, code, sizeof(code));
    WriteRel32(out + helperDispAt, stubVa + helperDispAt + 4u, helperVa);
    WriteRel32(out + normalResumeDispAt, stubVa + normalResumeDispAt + 4u, normalResumeVa);
    WriteRel32(out + startFnDispAt, stubVa + startFnDispAt + 4u, startFnVa);
    WriteRel32(out + fastResumeDispAt, stubVa + fastResumeDispAt + 4u, fastResumeVa);
    return sizeof(code);
}

unsigned BuildNativeCountdownChatStub(unsigned char* out, unsigned stubVa, unsigned helperVa,
                                      unsigned nativeTargetVa) {
    // Same preserved-frame call-site pattern as the existing click wrapper. Fallback restores
    // all registers/flags/SIMD and tail-jumps with the original three stack arguments intact.
    // Suppression restores the same state and supplies native49B26F's exact RET0C cleanup.
    static const unsigned char code[kNativeCountdownChatStubLength] = {
        0x9C, 0x60,                                     // 0: pushfd; pushad
        0x8B, 0xC4,                                     // 2: mov eax,esp (saved frame)
        0x81, 0xEC, 0x10, 0x02, 0x00, 0x00,           // 4: sub esp,528
        0x83, 0xE4, 0xF0,                               // 10: and esp,-16
        0x89, 0x84, 0x24, 0x00, 0x02, 0x00, 0x00,     // 13: mov [esp+512],eax
        0x0F, 0xAE, 0x04, 0x24,                         // 20: fxsave [esp]
        0x50,                                           // 24: push saved frame
        0xE8, 0x00, 0x00, 0x00, 0x00,                   // 25: call LssNativeLocalStartChat
        0x83, 0xC4, 0x04,                               // 30: add esp,4
        0x85, 0xC0,                                     // 33: test eax,eax
        0x75, 0x12,                                     // 35: jnz suppressed (55)
        0x0F, 0xAE, 0x0C, 0x24,                         // 37: fxrstor [esp]
        0x8B, 0xA4, 0x24, 0x00, 0x02, 0x00, 0x00,     // 41: mov esp,[esp+512]
        0x61, 0x9D,                                     // 48: popad; popfd
        0xE9, 0x00, 0x00, 0x00, 0x00,                   // 50: jmp native49B26F
        0x0F, 0xAE, 0x0C, 0x24,                         // 55: suppressed: fxrstor [esp]
        0x8B, 0xA4, 0x24, 0x00, 0x02, 0x00, 0x00,     // 59: mov esp,[esp+512]
        0x61, 0x9D,                                     // 66: popad; popfd
        0xC2, 0x0C, 0x00                                // 68: ret12
    };
    const unsigned helperDispAt = 26u;
    const unsigned nativeDispAt = 51u;
    if (!out || !stubVa || !helperVa || !nativeTargetVa ||
        stubVa > 0xFFFFFFFFu - kNativeCountdownChatStubLength ||
        !FitsRel32(stubVa + helperDispAt, helperVa) ||
        !FitsRel32(stubVa + nativeDispAt, nativeTargetVa)) return 0u;
    memcpy(out, code, sizeof(code));
    const unsigned helperRel = (unsigned)(int)((long long)helperVa -
                                                (long long)(stubVa + helperDispAt + 4u));
    const unsigned nativeRel = (unsigned)(int)((long long)nativeTargetVa -
                                                (long long)(stubVa + nativeDispAt + 4u));
    for (unsigned i = 0u; i < 4u; ++i) {
        out[helperDispAt + i] = (unsigned char)((helperRel >> (8u * i)) & 0xFFu);
        out[nativeDispAt + i] = (unsigned char)((nativeRel >> (8u * i)) & 0xFFu);
    }
    return sizeof(code);
}

}  // namespace

#define Log(...) do { if (lss::runtime::LastStandDiagnostics().ShouldLog()) LogToRuntime(__VA_ARGS__); } while (0)

namespace countdown_native {

bool IsSyntheticEngine() { return NativeLobbyStartBindings().testEngine; }

bool ArmBuildIdentity(unsigned* loadedBase) {
    const auto& chat = NativeCountdownChatBindings();
    const auto& start = NativeLobbyStartBindings();
    *loadedBase = (unsigned)(ULONG_PTR)GetModuleHandleA(0);
    return chat.installed && chat.enabled == 1u && chat.gameImage && start.imageBase == chat.preferredImageBase &&
        *loadedBase == start.imageBase && lstrcmpiA(chat.seenExecutableSha, chat.expectedExecutableSha) == 0;
}

bool ArmContext(unsigned form, unsigned generation) {
    const auto& chat = NativeCountdownChatBindings();
    const auto& start = NativeLobbyStartBindings();
    const auto& ui = NativeLobbyStartDispatchBindings();
    LssSessionStateV1 state;
    return chat.startInHandler && !chat.inHandler && start.engineThread &&
        GetCurrentThreadId() == start.engineThread && generation &&
        ReadSessionSnapshot(&state) && IsCompleteFrozenSession(&state) &&
        LssSessionAllowsLocalWritesV1(&state) && state.freeze_generation == generation &&
        form && form == ui.modeSelection.PopulatedForm() && ui.modeSelection.PopulateAl() == 1 &&
        ReadableRange(form, 4u) && *(const unsigned*)form == FormVtableExpected();
}

bool ChatHookCurrent() {
    return g_nativeCountdownChatPatchAttempted &&
        BytesMatch(NativeRuntimeVa(kNativeCountdownChatCallVa),
                   g_nativeCountdownChatPatchBytes, sizeof(g_nativeCountdownChatPatchBytes)) &&
        g_nativeCountdownSkipPatchAttempted &&
        BytesMatch(NativeRuntimeVa(kNativeCountdownSkipSiteVa),
                   g_nativeCountdownSkipPatchBytes, sizeof(g_nativeCountdownSkipPatchBytes));
}

bool ChatIngressAllowed() {
    const auto& chat = NativeCountdownChatBindings();
    const auto& start = NativeLobbyStartBindings();
    return !start.testEngine && chat.installed && chat.enabled == 1u && chat.gameImage &&
        start.imageBase == chat.preferredImageBase && g_nativeCountdownChatPatchAttempted &&
        start.engineThread && GetCurrentThreadId() == start.engineThread && !chat.inHandler;
}

bool CurrentFrozenLocalSession(const unsigned& expectedGeneration, unsigned* frozenGeneration) {
    const auto& chat = NativeCountdownChatBindings();
    LssSessionStateV1 state;
    if (!ReadSessionSnapshot(&state) || !IsCompleteFrozenSession(&state) ||
        !LssSessionAllowsLocalWritesV1(&state) || state.freeze_generation != expectedGeneration ||
        chat.debriefSeen()) return false;
    *frozenGeneration = state.freeze_generation;
    return true;
}

bool ReadChatValue(unsigned* saved, const unsigned& expectedForm,
                   unsigned* observedForm, unsigned* observedValue) {
    const auto& ui = NativeLobbyStartDispatchBindings();
    // PUSHFD/PUSHAD: GP0..7, flags8, original return9, chat10/text11/system12.
    const unsigned f = (unsigned)(ULONG_PTR)saved;
    if (!f || f > 0xFFFFFFFFu - 52u || !ReadableRange(f, 52u) ||
        saved[9] != NativeRuntimeVa(kNativeCountdownChatCallVa) + 5u ||
        !saved[10] || saved[10] != saved[0] || saved[11] != saved[7] || saved[12] != 1u)
        return false;
    const unsigned form = saved[4];  // 475F79: EBX=the original ECX form.
    const unsigned pair = saved[1];  // 475F75: ESI=the original [EBP+8] status pair.
    if (!form || form != expectedForm || form != ui.modeSelection.PopulatedForm() ||
        ui.modeSelection.PopulateAl() != 1 || form > 0xFFFFFFFFu - 0xA4u ||
        !ReadableRange(form, 0xA4u) || *(const unsigned*)form != FormVtableExpected() ||
        !pair || pair > 0xFFFFFFFFu - 8u || !ReadableRange(pair, 8u)) return false;
    const unsigned value = *(const unsigned*)pair;
    if (*(const unsigned char*)(pair + 4u) != 0u) return false;
    *observedForm = form;
    *observedValue = value;
    return true;
}

bool ReadChatArbiter(unsigned form, unsigned* observedArbiter) {
    const auto& chat = NativeCountdownChatBindings();
    const auto& start = NativeLobbyStartBindings();
    const unsigned arbiter = *(const unsigned*)(form + 0xA0u);
    *observedArbiter = arbiter;
    unsigned vtable = 0u;
    return arbiter && arbiter <= 0xFFFFFFFFu - 0x58u && ReadableRange(arbiter, 0x58u) &&
        ReadNativeU32(arbiter, &vtable) &&
        vtable == start.imageBase + (kNativeCountdownArbiterVtableVa - chat.preferredImageBase);
}

bool ReadChatArbiterMode(unsigned arbiter, unsigned* mode) {
    return ReadNativeU32(arbiter + 0x54u, mode) && *mode == 3u;
}

unsigned ChatSiteRuntimeVa() { return NativeRuntimeVa(kNativeCountdownChatCallVa); }

}  // namespace countdown_native

bool NativeCountdownChatPinsOk() {
    return WindowMatches(NativeRuntimeVa(kNativeCountdownChatEntryVa),
                         kNativeCountdownChatEntryBytes, sizeof(kNativeCountdownChatEntryBytes)) &&
        WindowMatches(NativeRuntimeVa(kNativeCountdownChatContextVa),
                      kNativeCountdownChatContextBytes, sizeof(kNativeCountdownChatContextBytes)) &&
        WindowMatches(NativeRuntimeVa(kNativeCountdownChatCallVa),
                      kNativeCountdownChatCallBytes, sizeof(kNativeCountdownChatCallBytes)) &&
        WindowMatches(NativeRuntimeVa(kNativeCountdownChatCallVa) + 5u,
                      kNativeCountdownChatResumeBytes, sizeof(kNativeCountdownChatResumeBytes)) &&
        WindowMatches(NativeRuntimeVa(kNativeCountdownChatTargetVa),
                      kNativeCountdownChatTargetBytes, sizeof(kNativeCountdownChatTargetBytes)) &&
        WindowMatches(NativeRuntimeVa(kNativeCountdownSkipContextVa),
                      kNativeCountdownSkipContextBytes, sizeof(kNativeCountdownSkipContextBytes)) &&
        WindowMatches(NativeRuntimeVa(kNativeCountdownSkipSiteVa),
                      kNativeCountdownSkipSiteBytes, sizeof(kNativeCountdownSkipSiteBytes)) &&
        WindowMatches(NativeRuntimeVa(kNativeCountdownSkipStartFnVa),
                      kNativeCountdownSkipStartFnBytes, sizeof(kNativeCountdownSkipStartFnBytes));
}

bool InstallNativeCountdownChat() {
    const auto& chat = NativeCountdownChatBindings();
    const auto& start = NativeLobbyStartBindings();
    if (start.testEngine) return true;
    if (!chat.installed || !chat.gameImage || !NativeCountdownChatPinsOk() ||
        !chat.stubPageReady() ||
        kNativeCountdownChatStubOffset + kNativeCountdownChatStubLength > kStubPageBytes ||
        kNativeCountdownSkipStubOffset + kNativeCountdownSkipStubLength > kStubPageBytes) {
        Refuse(kGuardSiteBytes, "native local-start chat boundary pins/page");
        return false;
    }
    const unsigned siteVa = NativeRuntimeVa(kNativeCountdownChatCallVa);
    const unsigned stubVa = chat.stubPage + kNativeCountdownChatStubOffset;
    unsigned char stub[kNativeCountdownChatStubLength];
    if (!FitsRel32(siteVa + 1u, stubVa) ||
        BuildNativeCountdownChatStub(stub, stubVa,
            (unsigned)(ULONG_PTR)&::LssNativeLocalStartChat,
            NativeRuntimeVa(kNativeCountdownChatTargetVa)) != sizeof(stub)) {
        Refuse(kGuardStubBuild, "native local-start chat wrapper rel32");
        return false;
    }
    memcpy((void*)stubVa, stub, sizeof(stub));
    FlushInstructionCache(GetCurrentProcess(), (void*)stubVa, sizeof(stub));
    if (!BytesMatch(stubVa, stub, sizeof(stub))) {
        Refuse(kGuardStubBuild, "native local-start chat wrapper readback");
        return false;
    }
    g_nativeCountdownChatPatchBytes[0] = 0xE8;
    const unsigned rel = (unsigned)(int)((long long)stubVa - (long long)(siteVa + 5u));
    for (unsigned i = 0u; i < 4u; ++i)
        g_nativeCountdownChatPatchBytes[i + 1u] = (unsigned char)((rel >> (8u * i)) & 0xFFu);
    g_nativeCountdownChatPatchAttempted = true;
    if (!WriteCode((void*)siteVa, g_nativeCountdownChatPatchBytes,
                    sizeof(g_nativeCountdownChatPatchBytes)) ||
        !BytesMatch(siteVa, g_nativeCountdownChatPatchBytes, sizeof(g_nativeCountdownChatPatchBytes))) {
        Refuse(kGuardPatchTook, "native local-start chat callsite");
        return false;
    }

    const unsigned skipSiteVa = NativeRuntimeVa(kNativeCountdownSkipSiteVa);
    const unsigned skipStubVa = chat.stubPage + kNativeCountdownSkipStubOffset;
    unsigned char skipStub[kNativeCountdownSkipStubLength];
    if (!FitsRel32(skipSiteVa + 1u, skipStubVa) ||
        BuildNativeCountdownSkipStub(
            skipStub, skipStubVa,
            (unsigned)(ULONG_PTR)&::LssNativeLocalStartSkipCountdown,
            NativeRuntimeVa(kNativeCountdownSkipNormalResumeVa),
            NativeRuntimeVa(kNativeCountdownSkipStartFnVa),
            NativeRuntimeVa(kNativeCountdownSkipFastResumeVa)) != sizeof(skipStub)) {
        RestoreNativeCountdownChat();
        Refuse(kGuardStubBuild, "native local-start countdown skip wrapper rel32");
        return false;
    }
    memcpy((void*)skipStubVa, skipStub, sizeof(skipStub));
    FlushInstructionCache(GetCurrentProcess(), (void*)skipStubVa, sizeof(skipStub));
    if (!BytesMatch(skipStubVa, skipStub, sizeof(skipStub))) {
        RestoreNativeCountdownChat();
        Refuse(kGuardStubBuild, "native local-start countdown skip wrapper readback");
        return false;
    }
    g_nativeCountdownSkipPatchBytes[0] = 0xE9;
    WriteRel32(g_nativeCountdownSkipPatchBytes + 1u, skipSiteVa + 5u, skipStubVa);
    g_nativeCountdownSkipPatchBytes[5] = 0x90;
    g_nativeCountdownSkipPatchBytes[6] = 0x90;
    g_nativeCountdownSkipPatchAttempted = true;
    if (!WriteCode((void*)skipSiteVa, g_nativeCountdownSkipPatchBytes,
                   sizeof(g_nativeCountdownSkipPatchBytes)) ||
        !BytesMatch(skipSiteVa, g_nativeCountdownSkipPatchBytes,
                    sizeof(g_nativeCountdownSkipPatchBytes))) {
        RestoreNativeCountdownChat();
        Refuse(kGuardPatchTook, "native local-start countdown skip site");
        return false;
    }

    Log("LSS_UI LOCAL_START_CHAT hook_installed=1 site=0x%08X original_target=0x%08X "
        "stub=0x%08X skip_site=0x%08X skip_stub=0x%08X native_tail=preserved "
        "unknown_and_vanilla=original",
        siteVa, NativeRuntimeVa(kNativeCountdownChatTargetVa), stubVa, skipSiteVa, skipStubVa);
    return true;
}

bool RestoreNativeCountdownChat() {
    bool exact = true;
    if (g_nativeCountdownSkipPatchAttempted) {
        const unsigned skipSiteVa = NativeRuntimeVa(kNativeCountdownSkipSiteVa);
        bool skipExact = BytesMatch(skipSiteVa, kNativeCountdownSkipSiteBytes,
                                    sizeof(kNativeCountdownSkipSiteBytes));
        if (!skipExact && BytesMatch(skipSiteVa, g_nativeCountdownSkipPatchBytes,
                                     sizeof(g_nativeCountdownSkipPatchBytes))) {
            skipExact = WriteCode((void*)skipSiteVa, kNativeCountdownSkipSiteBytes,
                                  sizeof(kNativeCountdownSkipSiteBytes)) &&
                BytesMatch(skipSiteVa, kNativeCountdownSkipSiteBytes,
                           sizeof(kNativeCountdownSkipSiteBytes));
        }
        Log("LSS_UI LOCAL_START_COUNTDOWN_SKIP hook_restored site=0x%08X exact=%u",
            skipSiteVa, skipExact ? 1u : 0u);
        if (skipExact) g_nativeCountdownSkipPatchAttempted = false;
        exact = exact && skipExact;
    }
    if (g_nativeCountdownChatPatchAttempted) {
        const unsigned siteVa = NativeRuntimeVa(kNativeCountdownChatCallVa);
        bool chatExact = BytesMatch(siteVa, kNativeCountdownChatCallBytes,
                                    sizeof(kNativeCountdownChatCallBytes));
        if (!chatExact && BytesMatch(siteVa, g_nativeCountdownChatPatchBytes,
                                     sizeof(g_nativeCountdownChatPatchBytes))) {
            chatExact = WriteCode((void*)siteVa, kNativeCountdownChatCallBytes,
                                  sizeof(kNativeCountdownChatCallBytes)) &&
                BytesMatch(siteVa, kNativeCountdownChatCallBytes,
                           sizeof(kNativeCountdownChatCallBytes));
        }
        Log("LSS_UI LOCAL_START_CHAT hook_restored site=0x%08X exact=%u",
            siteVa, chatExact ? 1u : 0u);
        if (chatExact) g_nativeCountdownChatPatchAttempted = false;
        exact = exact && chatExact;
    }
    return exact;
}

bool ShouldSkipLocalCountdown(unsigned arbiter) {
    const auto& chat = NativeCountdownChatBindings();
    const auto& start = NativeLobbyStartBindings();
    const auto& ui = NativeLobbyStartDispatchBindings();
    if (start.testEngine || !chat.installed || chat.enabled != 1u || !chat.gameImage ||
        start.imageBase != chat.preferredImageBase || !start.engineThread ||
        GetCurrentThreadId() != start.engineThread || chat.inHandler || chat.debriefSeen()) {
        return false;
    }
    const unsigned form = ui.modeSelection.PopulatedForm();
    if (!form || ui.modeSelection.PopulateAl() != 1 ||
        form > 0xFFFFFFFFu - 0xA4u || !ReadableRange(form, 0xA4u) ||
        *(const unsigned*)form != FormVtableExpected()) {
        return false;
    }
    unsigned formArbiter = 0u;
    unsigned vtable = 0u;
    unsigned mode = 0u;
    if (!arbiter || arbiter > 0xFFFFFFFFu - 0x58u || !ReadableRange(arbiter, 0x58u) ||
        !ReadNativeU32(form + 0xA0u, &formArbiter) || formArbiter != arbiter ||
        !ReadNativeU32(arbiter, &vtable) ||
        vtable != start.imageBase + (kNativeCountdownArbiterVtableVa - chat.preferredImageBase) ||
        !ReadNativeU32(arbiter + 0x54u, &mode) || mode != 3u) {
        return false;
    }
    LssSessionStateV1 state;
    if (!ReadSessionSnapshot(&state) || !IsCompleteFrozenSession(&state) ||
        !LssSessionAllowsLocalWritesV1(&state) || state.start_kind != LSS_START_LOCAL) {
        return false;
    }
    if (state.global_mode != LSS_MODE_SOLO &&
        (state.global_mode != LSS_MODE_AI ||
         state.slots[0].kind == LSS_SLOT_HUMAN ||
         state.slots[1].kind == LSS_SLOT_HUMAN)) {
        return false;
    }
    if (LocalMatchMapSetterPending()) return false;
    unsigned partySize = 0u;
    if (!lss::dow2::ReadNativeLastStandPartySize(start.imageBase, &partySize) ||
        partySize > 1u) {
        return false;
    }
    Log("LSS_UI LOCAL_START_COUNTDOWN_SKIPPED=1 arbiter=0x%08X mode=%u party=%u",
        arbiter, (unsigned)state.global_mode, partySize);
    return true;
}

#undef Log

}  // namespace lss::ui

extern "C" unsigned __cdecl LssNativeLocalStartChat(unsigned* saved) {
    return lss::ui::NativeLobbyStartDispatchBindings().countdown.OnNativeChat(saved);
}

extern "C" unsigned __cdecl LssNativeLocalStartSkipCountdown(unsigned arbiter) {
    return lss::ui::ShouldSkipLocalCountdown(arbiter) ? 1u : 0u;
}
