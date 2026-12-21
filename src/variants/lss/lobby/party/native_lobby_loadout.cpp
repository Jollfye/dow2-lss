#include "native_lobby_loadout.h"

#include <windows.h>
#include <string.h>

#include "../../../../adapters/dow2/runtime/services/diagnostics_sink.h"
#include "../../../../adapters/dow2/ui/controls/native_stub_page_allocator.h"
#include "../../../../core/session/profiles/companion_settings_projection.h"
#include "../../../../ui/lobby/companion_lobby_loadout_presentation.h"
#include "../../runtime/game_image/native_runtime_access.h"
#include "../../runtime/native_settings.h"
#include "../../wargear/catalog/native_wargear_record.h"
#include "native_companion_defaults.h"
#include "../controls/lss_lobby_callbacks.h"

#include "../../../../adapters/dow2/ui/lobby/party/host_lobby_profile_presentation.h"
#include "../../../../adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"
#include "../../../../core/session/profiles/host_profile_projection.h"
#include "../../../../core/session/session_coordinator.h"
#include "../../hero_selection/host/host_native_editor.h"
#include "../../hero_selection/host/lss_host_hero_editor.h"
#include "../../runtime/last_stand_runtime.h"
#include "../../wargear/sessions/native_companion_inventory_session.h"
#include "../../wargear/sessions/native_host_inventory_session.h"
#include "native_lobby_preview.h"
#if !defined(LSS_LOCAL_PLAY_ONLY)
#include "../../../../adapters/dow2/network/open_party_sync.h"
#endif

extern "C" int __cdecl LssQueryFrozenGuestProfileBankV1(LssFrozenHostProfileBankV1*, LssU32);
extern "C" int __cdecl LssQueryFrozenGuestProfileBankAtV1(unsigned, LssFrozenHostProfileBankV1*, LssU32);
extern "C" int __cdecl LssReadHostLobbyContext(unsigned, lss::lobby::HostLobbyContext*);
extern "C" int __cdecl LssReadGuestLobbyContextAt(unsigned, unsigned, lss::lobby::HostLobbyContext*);

namespace lss::ui {

// Presentation-only copied cells; the coordinator remains the sole session owner.
CompanionLobbyLoadoutPresentation g_companionLobbyLoadout;

namespace {

#define LSS_UI_PREPARE_LOG() lss::runtime::LastStandDiagnostics().ShouldLog()
#define Log(...) do { if (LSS_UI_PREPARE_LOG()) LogToRuntime(__VA_ARGS__); } while (0)

// The native hover's item-pointer selection only. Its renderer and rollout stay native.
const unsigned kNativeLobbyWargearHoverEntryVa = 0x00490472u;
const unsigned kNativeLobbyWargearHoverSiteVa = 0x0049049Au;
const unsigned kNativeLobbyWargearHoverResumeVa = 0x004904A0u;
const unsigned kNativeLobbyWargearHoverShowVa = 0x004904A2u;
const unsigned char kNativeLobbyWargearHoverEntryBytes[40] = {
    0x55, 0x8B, 0xEC, 0x51, 0x83, 0x65, 0xFC, 0x00, 0x56, 0xFF, 0x75, 0x08,
    0x8D, 0x45, 0xFC, 0x8B, 0xF1, 0xE8, 0xC5, 0x2F, 0xFD, 0xFF, 0x84, 0xC0,
    0x74, 0x32, 0x8B, 0x45, 0xFC, 0x99, 0x6A, 0x0A, 0x59, 0xF7, 0xF9, 0x6B,
    0xC0, 0x07, 0x03, 0xC2
};
const unsigned char kNativeLobbyWargearHoverSiteBytes[6] =
    { 0x8B, 0x44, 0x86, 0x68, 0x85, 0xC0 };
const unsigned char kNativeLobbyWargearHoverResumeBytes[2] = { 0x74, 0x1C };
const unsigned char kNativeLobbyWargearHoverShowBytes[28] = {
    0x8B, 0x0D, 0xA4, 0x74, 0xF8, 0x00, 0x6A, 0x00, 0xFF, 0x31, 0x6A, 0x00,
    0x50, 0xA1, 0x88, 0x50, 0x33, 0x01, 0x6A, 0x00, 0xFF, 0x70, 0x28, 0xE8,
    0x22, 0x1E, 0x65, 0x00
};
const LONG kNativeLobbyWargearHoverEventCap = 64;

bool g_nativeLobbyWargearHoverPatchAttempted = false;
unsigned char g_nativeLobbyWargearHoverPatchBytes[6] = {};
volatile LONG g_nativeLobbyWargearHoverEvents = 0;

}  // namespace

unsigned BuildNativeLobbyWargearHoverStub(unsigned char* out, unsigned stubVa,
                                         unsigned helperVa, unsigned resumeVa) {
    static const unsigned char code[kNativeLobbyWargearHoverStubLength] = {
        0x9C, 0x60,                                     // 0: pushfd; pushad
        0x8B, 0xC4,                                     // 2: mov eax,esp (saved GP frame)
        0x81, 0xEC, 0x10, 0x02, 0x00, 0x00,           // 4: sub esp,528
        0x83, 0xE4, 0xF0,                               // 10: and esp,-16
        0x89, 0x84, 0x24, 0x00, 0x02, 0x00, 0x00,     // 13: mov [esp+512],eax
        0x0F, 0xAE, 0x04, 0x24,                         // 20: fxsave [esp]
        0x8B, 0x48, 0x04,                               // 24: ecx=saved ESI (party panel)
        0x8B, 0x50, 0x1C,                               // 27: edx=saved EAX (row*7+cell)
        0xE8, 0x00, 0x00, 0x00, 0x00,                   // 30: call fastcall item selector
        0x8B, 0x94, 0x24, 0x00, 0x02, 0x00, 0x00,     // 35: edx=saved GP frame
        0x89, 0x42, 0x1C,                               // 42: replace only saved EAX
        0x0F, 0xAE, 0x0C, 0x24,                         // 45: fxrstor [esp]
        0x8B, 0xA4, 0x24, 0x00, 0x02, 0x00, 0x00,     // 49: restore saved GP stack
        0x61, 0x9D,                                     // 56: popad; popfd
        0x85, 0xC0,                                     // 58: replay native test eax,eax
        0xE9, 0x00, 0x00, 0x00, 0x00                    // 60: native jz/show boundary
    };
    if (!out || !stubVa || !helperVa || !resumeVa ||
        stubVa > 0xFFFFFFFFu - kNativeLobbyWargearHoverStubLength ||
        !FitsRel32(stubVa + 31u, helperVa) ||
        !FitsRel32(stubVa + 61u, resumeVa)) return 0u;
    memcpy(out, code, sizeof(code));
    const unsigned helperRel = (unsigned)(int)((long long)helperVa -
        (long long)(stubVa + 35u));
    const unsigned resumeRel = (unsigned)(int)((long long)resumeVa -
        (long long)(stubVa + 65u));
    memcpy(out + 31u, &helperRel, sizeof(helperRel));
    memcpy(out + 61u, &resumeRel, sizeof(resumeRel));
    return sizeof(code);
}

namespace {

int AiCustomGearCellsRefuse(const char* reason, unsigned slot1, unsigned generation,
                           unsigned hero, unsigned count) {
    static unsigned traces = 0u;
    if (LSS_UI_PREPARE_LOG() && traces < 24u) {
        ++traces;
        Log("LSS_UI AI_CUSTOM_CELLS accepted=0 slot=%u generation=%u hero=%u count=%u reason=%s",
            slot1, generation, hero, count, reason);
    }
    return 0;
}

bool LobbyLoadoutInstalledOnEngineThread(void*) {
    return NativeLobbyLoadoutBindings().installedOnEngineThread();
}

bool LobbyLoadoutOrdinalsReadable(void*, const unsigned* ordinals, unsigned bytes) {
    const unsigned input = (unsigned)(ULONG_PTR)ordinals;
    return input <= 0xFFFFFFFFu - bytes && (!bytes || ReadableRange(input, bytes));
}

bool LobbyLoadoutCellsWritable(void*, unsigned* cells, unsigned bytes) {
    return NativeUiOutputWritable((unsigned)(ULONG_PTR)cells, bytes);
}

bool LobbyLoadoutSessionSnapshot(void*, LssSessionStateV1* out) {
    return ReadSessionSnapshot(out);
}

bool LobbyLoadoutReadNativeCell(void*, unsigned panel, unsigned flatCell, unsigned* original) {
    if (flatCell >= 21u || !panel || panel > 0xFFFFFFFFu - 0xBCu ||
        !ReadableRange(panel, 0xBCu)) return false;
    *original = *(const unsigned*)(panel + 0x68u + flatCell * sizeof(unsigned));
    return true;
}

bool LobbyLoadoutAdmitNativeOwner(void*, unsigned panel, const char** refusal) {
    const auto& runtime = NativeLobbyLoadoutBindings();
    if (!g_nativeLobbyWargearHoverPatchAttempted || NativeRuntimeUsesSyntheticEngine() ||
        !runtime.imageVerified() || !runtime.imageBaseSupported() ||
        !runtime.installedOnEngineThread()) return false;
    *refusal = "panel_or_parent_identity";
    const unsigned parent = *(const unsigned*)(panel + 0x2Cu);
    return *(const unsigned*)panel == NativeRuntimeVa(runtime.partyPanelVtableVa) &&
        parent && parent == g_lobbyModeSelection.PopulatedForm() && g_lobbyModeSelection.PopulateAl() == 1 &&
        ReadableRange(parent, sizeof(unsigned)) && *(const unsigned*)parent == FormVtableExpected();
}

int LobbyLoadoutReadCells(void*, unsigned slot1, unsigned generation, unsigned hero,
                         const unsigned* ordinals, unsigned count, unsigned* cells) {
    return ReadAiCustomGearCells(slot1, generation, hero, ordinals, count, cells);
}

bool LobbyLoadoutLookupNativeItem(void*, unsigned ordinal, unsigned* itemOut,
                                 const char** refusal) {
    const unsigned getterVa = NativeRuntimeVa(kNativeAiGearCatalogueGetterVa);
    const unsigned lookupVa = NativeRuntimeVa(kNativeAiGearOrdinalLookupVa);
    if (!ExecutableRange(getterVa, 1u) || !ExecutableRange(lookupVa, 1u)) return false;
    typedef unsigned (__cdecl *CatalogueFn)(void);
    typedef unsigned (__stdcall *OrdinalFn)(unsigned, short);
    const unsigned catalogue = ((CatalogueFn)(ULONG_PTR)getterVa)();
    *refusal = "native_catalogue_unreadable";
    if (!catalogue || !ReadableRange(catalogue, sizeof(unsigned))) return false;
    const unsigned item = ((OrdinalFn)(ULONG_PTR)lookupVa)(catalogue, (short)ordinal);
    unsigned nativeType = 0u, rawSlot = 0u;
    if (!ReadNativeAiGearItemIdentity(item, ordinal, &nativeType, &rawSlot, refusal)) return false;
    *itemOut = item;
    return true;
}

unsigned __fastcall NativeLobbyWargearHoverItem(unsigned panel, unsigned flatCell) {
    const unsigned row = flatCell / 7u;
    const unsigned cell = flatCell % 7u;
    const LONG eventNumber = LSS_UI_PREPARE_LOG() ?
        InterlockedIncrement(&g_nativeLobbyWargearHoverEvents) : 0;
    const CompanionLobbyLoadoutHoverPorts ports = { 0, &LobbyLoadoutReadNativeCell,
        &LobbyLoadoutSessionSnapshot, &LobbyLoadoutAdmitNativeOwner, &LobbyLoadoutReadCells,
        &LobbyLoadoutLookupNativeItem };
    unsigned row2SlotOverride = 0xFFFFFFFFu;
    if (row <= 2u) {
        lss::dow2::NativeLastStandPartySnapshot party = {};
        LssSessionStateV1 state = {};
        if (!NativeRuntimeUsesSyntheticEngine() &&
            lss::dow2::ReadNativeLastStandPartySnapshot(NativeRuntimeVa(0x00400000u), &party) &&
            party.hasParty && party.memberCount >= 2u &&
            ReadSessionSnapshot(&state) &&
            state.abi_version == LSS_SESSION_STATE_ABI_V1 &&
            state.struct_size >= sizeof(state) &&
            state.global_mode == LSS_MODE_AI) {
            if (row == 0u || row == 1u || (party.memberCount == 3u && row == 2u)) {
                if (party.memberCount == 2u || party.memberCount == 3u) {
                    unsigned rowHero = 0u;
                    lss::lobby::HostLobbyContext ctx = {};
                    const char* ownerRefusal = nullptr;
                    const bool hasCtx = LssQueryProjectedPartyRowHeroV1(row, &rowHero) == 1 &&
                        (row == 0u ? LssReadHostLobbyContext(rowHero, &ctx)
                                     : LssReadGuestLobbyContextAt(row - 1u, rowHero, &ctx)) == 1;
                    if (hasCtx && ctx.profile_valid == 1u &&
                        LobbyLoadoutAdmitNativeOwner(nullptr, panel, &ownerRefusal)) {
                        for (unsigned i = 0u; i < ctx.count && i < LSS_FROZEN_HOST_GEAR_MAX; ++i) {
                            if (ctx.cells[i] == cell) {
                                unsigned item = 0u;
                                const char* itemRefusal = nullptr;
                                if (LobbyLoadoutLookupNativeItem(nullptr, ctx.ordinals[i], &item,
                                                                 &itemRefusal)) {
                                    return item;
                                }
                                return 0u;
                            }
                        }
                        return 0u;
                    }
                }
                unsigned original = 0u;
                (void)LobbyLoadoutReadNativeCell(nullptr, panel, flatCell, &original);
                return original;
            }
            if (state.phase == LSS_SESSION_EDITABLE) {
                if (state.slots[0].kind == LSS_SLOT_OPEN &&
                    state.slots[1].kind != LSS_SLOT_OPEN) {
                    row2SlotOverride = 1u;
                } else if (state.slots[1].kind == LSS_SLOT_OPEN &&
                           state.slots[0].kind != LSS_SLOT_OPEN) {
                    row2SlotOverride = 0u;
                }
            }
        }
    }
    const CompanionLobbyHoverResult result = g_companionLobbyLoadout.ResolveHover(
        panel, flatCell, ports, row2SlotOverride);
    if (eventNumber > 0 && eventNumber <= kNativeLobbyWargearHoverEventCap)
        Log("LSS_UI AI_ITEM_HOVER event=%ld row=%u cell=%u generation=%u "
            "original=0x%08X resolved=0x%08X ordinal=%u refusal=%s",
            eventNumber, row, cell, result.generation, result.original, result.resolved,
            result.ordinal, result.refusal);
    return result.resolved;
}

}  // namespace

int ReadAiCustomGearCells(unsigned slot1, unsigned generation, unsigned hero,
                          const unsigned* ordinals, unsigned count, unsigned* outCells) {
    const CompanionLobbyLoadoutReadPorts ports = { 0, &LobbyLoadoutInstalledOnEngineThread,
        &LobbyLoadoutOrdinalsReadable, &LobbyLoadoutCellsWritable, &LobbyLoadoutSessionSnapshot };
    const char* reason = "arguments";
    if (g_companionLobbyLoadout.Read(slot1, generation, hero, ordinals, count, outCells,
                                    ports, &reason)) return 1;
    return AiCustomGearCellsRefuse(reason, slot1, generation, hero, count);
}

void RetireAiCustomGearCells() {
    g_companionLobbyLoadout.Retire();
}

void CaptureAiCustomGearCells(unsigned slot, unsigned hero, const LssSessionSlotV1* tuple,
                              const unsigned* cells) {
    g_companionLobbyLoadout.Capture(slot, hero, tuple, cells);
}

void PromoteAiCustomGearCells(unsigned fromSlot, unsigned toSlot) {
    g_companionLobbyLoadout.PromoteSlot(fromSlot, toSlot);
}

void BindAiCustomGearCells(const LssSessionStateV1* next) {
    g_companionLobbyLoadout.Bind(next);
}

bool NativeLobbyWargearHoverPinsOk() {
    return WindowMatches(NativeRuntimeVa(kNativeLobbyWargearHoverEntryVa),
                         kNativeLobbyWargearHoverEntryBytes,
                         sizeof(kNativeLobbyWargearHoverEntryBytes)) &&
        WindowMatches(NativeRuntimeVa(kNativeLobbyWargearHoverSiteVa),
                      kNativeLobbyWargearHoverSiteBytes,
                      sizeof(kNativeLobbyWargearHoverSiteBytes)) &&
        WindowMatches(NativeRuntimeVa(kNativeLobbyWargearHoverResumeVa),
                      kNativeLobbyWargearHoverResumeBytes,
                      sizeof(kNativeLobbyWargearHoverResumeBytes)) &&
        WindowMatches(NativeRuntimeVa(kNativeLobbyWargearHoverShowVa),
                      kNativeLobbyWargearHoverShowBytes,
                      sizeof(kNativeLobbyWargearHoverShowBytes));
}

bool InstallNativeLobbyWargearHover() {
    const auto& runtime = NativeLobbyLoadoutBindings();
    if (NativeRuntimeUsesSyntheticEngine() || runtime.companionHeroStage != 1u) return true;
    const unsigned siteVa = NativeRuntimeVa(kNativeLobbyWargearHoverSiteVa);
    if (g_nativeLobbyWargearHoverPatchAttempted)
        return BytesMatch(siteVa, g_nativeLobbyWargearHoverPatchBytes,
                          sizeof(g_nativeLobbyWargearHoverPatchBytes));
    if (!runtime.imageVerified() || !NativeLobbyWargearHoverPinsOk() || !runtime.stubPageReady()) {
        Refuse(kGuardSiteBytes, "native lobby item-hover pins/page");
        return false;
    }
    const unsigned stubVa = runtime.stubPage + kNativeLobbyWargearHoverStubOffset;
    unsigned char stub[kNativeLobbyWargearHoverStubLength];
    if (!FitsRel32(siteVa + 1u, stubVa) ||
        BuildNativeLobbyWargearHoverStub(stub, stubVa,
            (unsigned)(ULONG_PTR)&NativeLobbyWargearHoverItem,
            NativeRuntimeVa(kNativeLobbyWargearHoverResumeVa)) != sizeof(stub)) {
        Refuse(kGuardStubBuild, "native lobby item-hover rel32");
        return false;
    }
    memcpy((void*)stubVa, stub, sizeof(stub));
    FlushInstructionCache(GetCurrentProcess(), (void*)stubVa, sizeof(stub));
    if (!BytesMatch(stubVa, stub, sizeof(stub))) {
        Refuse(kGuardStubBuild, "native lobby item-hover stub readback");
        return false;
    }
    BuildNativeSitePatch(g_nativeLobbyWargearHoverPatchBytes,
        sizeof(g_nativeLobbyWargearHoverPatchBytes), siteVa, stubVa);
    g_nativeLobbyWargearHoverPatchAttempted = true;
    if (!WriteCode((void*)siteVa, g_nativeLobbyWargearHoverPatchBytes,
                    sizeof(g_nativeLobbyWargearHoverPatchBytes)) ||
        !BytesMatch(siteVa, g_nativeLobbyWargearHoverPatchBytes,
                    sizeof(g_nativeLobbyWargearHoverPatchBytes))) {
        Refuse(kGuardPatchTook, "native lobby item-hover pointer selection");
        return false;
    }
    Log("LSS_UI AI_ITEM_HOVER hook_installed=1 site=0x%08X stub=0x%08X "
        "resume=0x%08X native_show=unchanged native_rollout=unchanged "
        "preserve=gp/x87-mmx-sse native_test=replayed", siteVa, stubVa,
        NativeRuntimeVa(kNativeLobbyWargearHoverResumeVa));
    return true;
}

bool RestoreNativeLobbyWargearHover() {
    if (!g_nativeLobbyWargearHoverPatchAttempted) return true;
    const unsigned siteVa = NativeRuntimeVa(kNativeLobbyWargearHoverSiteVa);
    bool exact = BytesMatch(siteVa, kNativeLobbyWargearHoverSiteBytes,
                           sizeof(kNativeLobbyWargearHoverSiteBytes));
    if (!exact && BytesMatch(siteVa, g_nativeLobbyWargearHoverPatchBytes,
                            sizeof(g_nativeLobbyWargearHoverPatchBytes)))
        exact = WriteCode((void*)siteVa, kNativeLobbyWargearHoverSiteBytes,
                          sizeof(kNativeLobbyWargearHoverSiteBytes)) &&
            BytesMatch(siteVa, kNativeLobbyWargearHoverSiteBytes,
                       sizeof(kNativeLobbyWargearHoverSiteBytes));
    Log("LSS_UI AI_ITEM_HOVER hook_restored site=0x%08X exact=%u", siteVa, exact ? 1u : 0u);
    if (exact) g_nativeLobbyWargearHoverPatchAttempted = false;
    return exact;
}

#if defined(LSS_UNIFIED_RUNTIME)
LssSlotKindV1 UnifiedKindFromText(const char* kind) {
    if (!kind) return LSS_SLOT_UNKNOWN;
    if (lstrcmpiA(kind, "AI_RANDOM") == 0) return LSS_SLOT_AI_RANDOM;
    if (lstrcmpiA(kind, "AI_CUSTOM") == 0) return LSS_SLOT_AI_CUSTOM;
    if (lstrcmpiA(kind, "EMPTY") == 0) return LSS_SLOT_EMPTY;
    if (lstrcmpiA(kind, "OPEN") == 0) return LSS_SLOT_OPEN;
    return LSS_SLOT_UNKNOWN;
}
const char* UnifiedKindText(LssSlotKindV1 kind) {
    switch (kind) {
    case LSS_SLOT_AI_RANDOM: return "AI_RANDOM";
    case LSS_SLOT_AI_CUSTOM: return "AI_CUSTOM";
    case LSS_SLOT_EMPTY: return "EMPTY";
    case LSS_SLOT_OPEN: return "OPEN";
    default: return 0;
    }
}
static void CompanionProjectionRetireCells(void*) { RetireAiCustomGearCells(); }
static LssSlotKindV1 CompanionProjectionKind(void*, const char* text) { return UnifiedKindFromText(text); }
static bool CompanionProjectionEffectiveDefault(void* raw, unsigned slot, bool firstIdentity,
                                         LssSessionSlotV1* tuple) {
    (void)raw; (void)firstIdentity;
    return FillEffectiveNativeCustomDefault(slot, tuple);
}
static bool CompanionProjectionFreshIdentity(void* raw, unsigned slot, LssSessionSlotV1* tuple) {
    (void)raw;
    return FillFreshCustomIdentityOnly(slot, tuple);
}
static void CompanionProjectionCopyHero(void*, char* target, const char* hero, unsigned capacity) {
    lstrcpynA(target, hero, capacity);
}
static void CompanionProjectionCaptureCells(void*, unsigned slot, unsigned hero,
                                     LssSessionSlotV1* tuple, const unsigned* cells) {
    CaptureAiCustomGearCells(slot, hero, tuple, cells);
}
bool FillSessionTupleForSettings(const char* const kinds[2], LssSessionStateV1* session,
                                 const lss::LastStandSettings& settings,
                                 const lss::LastStandSettingsOrigins& origins,
                                 bool explicitLevels) {
    const CompanionSettingsProjectionPorts ports = {
        0, CompanionProjectionRetireCells, CompanionProjectionKind,
        CompanionProjectionEffectiveDefault, CompanionProjectionFreshIdentity,
        CompanionProjectionCopyHero, CompanionProjectionCaptureCells
    };
    return ProjectCompanionSettingsToSession(kinds, session, settings, origins, ports, explicitLevels);
}
#endif

StoredAiHeroProfileResult ReadSettingsHeroProfile(unsigned slot, unsigned hero,
                                                   StoredAiHeroProfile* out) {
    lss::LastStandSettings settings;
    lss::LastStandSettingsOrigins origins;
    return CopyUnifiedSettings(&settings, 0, &origins) ? ProjectStoredCompanionHeroProfile(settings, origins, slot, hero, out)
                                                        : AI_HERO_PROFILE_INVALID;
}

bool FillSessionTupleForSelectedKinds(const char* const kinds[2], LssSessionStateV1* s) {
    lss::LastStandSettings settings;
    lss::LastStandSettingsOrigins origins;
    return CopyUnifiedSettings(&settings, 0, &origins) && FillSessionTupleForSettings(kinds, s, settings, origins);
}

bool FillSessionTuple(unsigned mode, LssSessionStateV1* s) {
    if (mode == 4u) {
        RetireAiCustomGearCells();
        if (!s) return false;
        s->validity &= ~(LSS_SNAPSHOT_TUPLE_VALID | LSS_SNAPSHOT_CUSTOM_COMPLETE);
        memset(s->slots, 0, sizeof(s->slots));
        for (unsigned i = 0u; i < 2u; ++i) {
            s->slots[i].kind = LSS_SLOT_EMPTY;
            s->slots[i].fields = LSS_SLOT_HAS_KIND;
        }
        s->validity |= LSS_SNAPSHOT_TUPLE_VALID;
        return true;
    }
    if (mode != 2u && mode != 3u) return false;
    lss::LastStandSettings settings;
    lss::LastStandSettingsOrigins origins;
    if (!CopyUnifiedSettings(&settings, 0, &origins)) return false;
    const char* kinds[2] = { UnifiedKindText(settings.companions[0].kind),
                             UnifiedKindText(settings.companions[1].kind) };
    return FillSessionTupleForSettings(kinds, s, settings, origins);
}

}  // namespace lss::ui

// A synchronous display-only copy from the existing single configuration owner.
// The open serial invalidates a prior DATA portrait across host-editor entry;
// it conveys no selected hero and is not used by Start or match ownership.
extern "C" int __cdecl LssQueryFrozenHostProfileBankV1(LssFrozenHostProfileBankV1* out,
                                                        LssU32 out_size);

extern "C" int __cdecl LssReadHostLobbyContext(unsigned hero, lss::lobby::HostLobbyContext* out) {
    const auto& native = lss::ui::NativeLobbyPreviewBindings();
    if (!out || (hero != lss::lobby::kHostLobbyNoHero && hero >= lss::kHeroCount) ||
        !lss::ui::UnifiedUiInputEnabled() || !native.engineThread ||
        GetCurrentThreadId() != native.engineThread ||
        lss::ui::LssHostHeroEditorActive() ||
        lss::ui::NativeHostInventorySessionActive() || lss::ui::NativeCompanionInventorySessionActive() ||
        native.inHandler || native.startInHandler) return 0;
    LssSessionStateV1 before = {}, after = {};
    lss::LastStandSettings settings = {}, confirmed = {};
    lss::LastStandSettingsOrigins origins = {}, confirmedOrigins = {};
    unsigned revision = 0u, confirmedRevision = 0u;
    const unsigned serial = lss::ui::LssHostOpenSerial();
    if (!lss::ui::ReadSessionSnapshot(&before)) return 0;
    if (LssSessionAllowsLocalWritesV1(&before)) {
        // The Start publisher froze these profiles with this local session.
        // They are display data only; the DATA portrait still selects the row.
        LssFrozenHostProfileBankV1 bank = {}, confirmedBank = {};
        if (!before.generation || before.freeze_generation != before.generation ||
            LssQueryFrozenHostProfileBankV1(&bank, sizeof(bank)) !=
                LSS_FROZEN_HOST_QUERY_AVAILABLE ||
            bank.generation != before.generation || bank.freeze_generation != before.freeze_generation ||
            bank.global_mode != before.global_mode) return 0;
        lss::lobby::HostLobbyContext result = {};
        result.mode = before.global_mode; result.generation = before.generation;
        result.open_serial = serial; result.revision = bank.configuration_revision; result.hero = hero;
        if (hero < lss::kHeroCount) {
            const int mode = LssFrozenHostBankModeIndexV1(before.global_mode);
            if (mode < 0) return 0;
            const LssFrozenHostProfileEntryV1& entry = bank.profiles[mode][hero];
            const LssFrozenHostProfileV1& profile = entry.profile;
            // The publisher validates the bank and Start used the shared stored-profile rule.
            if (entry.state == LSS_FROZEN_HOST_ENTRY_VALID && profile.has_cells == 1u) {
                result.profile_valid = 1u; result.level = profile.level;
                result.count = profile.gear_count;
                for (unsigned i = 0u; i < result.count; ++i) {
                    result.ordinals[i] = profile.gear[i];
                    result.cells[i] = profile.cells[i];
                }
            }
        }
        if (LssQueryFrozenHostProfileBankV1(&confirmedBank, sizeof(confirmedBank)) !=
                LSS_FROZEN_HOST_QUERY_AVAILABLE || memcmp(&bank, &confirmedBank, sizeof(bank)) != 0 ||
            !lss::ui::ReadSessionSnapshot(&after) || memcmp(&before, &after, sizeof(before)) != 0 ||
            serial != lss::ui::LssHostOpenSerial() ||
            lss::ui::LssHostHeroEditorActive() ||
            lss::ui::NativeHostInventorySessionActive() || lss::ui::NativeCompanionInventorySessionActive() ||
            native.inHandler || native.startInHandler) return 0;
        *out = result;
        return 1;
    }
    if (before.phase != LSS_SESSION_EDITABLE ||
        before.start_kind != LSS_START_NONE || !before.generation ||
        !(before.validity & LSS_SNAPSHOT_SELECTION_VALID) ||
        (before.global_mode != LSS_MODE_SOLO && before.global_mode != LSS_MODE_AI)) return 0;
    if (!lss::ui::NativeRuntimeUsesSyntheticEngine()) {
        lss::dow2::NativeLastStandPartySnapshot party = {};
        if (lss::dow2::ReadNativeLastStandPartySnapshot(lss::ui::NativeRuntimeVa(0x00400000u), &party) &&
            party.serviceValid && party.hasParty && !party.localIsHost) {
            if (before.global_mode != LSS_MODE_AI || (party.memberCount != 2u && party.memberCount != 3u)) return 0;
#if defined(LSS_LOCAL_PLAY_ONLY)
            return 0;
#else
            lss::open_sync::PeerAiProfileSnapshot remoteHost = {}, confirmedHost = {};
            if (!lss::open_sync::ReadOpenSyncRemoteHostLobbyProfile(&remoteHost) ||
                !remoteHost.valid) {
                return 0;
            }
            lss::lobby::HostLobbyContext result = {};
            result.mode = before.global_mode;
            result.generation = before.generation;
            result.open_serial = serial;
            result.revision = remoteHost.revision;
            result.hero = hero;
            if (hero < lss::kHeroCount) {
                const lss::open_sync::PeerAiProfileEntry& entry = remoteHost.heroes[hero];
                if (entry.valid && entry.hasCells && entry.gearCount <= LSS_FROZEN_HOST_GEAR_MAX) {
                    result.profile_valid = 1u;
                    result.level = entry.level;
                    result.count = entry.gearCount;
                    for (unsigned i = 0u; i < result.count; ++i) {
                        result.ordinals[i] = entry.gear[i];
                        result.cells[i] = entry.cells[i];
                    }
                }
            }
            if (!lss::open_sync::ReadOpenSyncRemoteHostLobbyProfile(&confirmedHost) ||
                !(remoteHost == confirmedHost) ||
                !lss::ui::ReadSessionSnapshot(&after) || memcmp(&before, &after, sizeof(before)) != 0 ||
                serial != lss::ui::LssHostOpenSerial() ||
                lss::ui::LssHostHeroEditorActive() ||
                lss::ui::NativeHostInventorySessionActive() || lss::ui::NativeCompanionInventorySessionActive() ||
                native.inHandler || native.startInHandler) {
                return 0;
            }
            *out = result;
            return 1;
#endif
        }
    }
    if (!lss::ui::CopyUnifiedSettings(&settings, &revision, &origins) ||
        settings.game_mode != before.global_mode) return 0;
    lss::lobby::HostLobbyContext result = {};
    result.mode = before.global_mode; result.generation = before.generation;
    result.open_serial = serial; result.revision = revision; result.hero = hero;
    if (hero < lss::kHeroCount) {
        const LssGlobalModeV1 mode = static_cast<LssGlobalModeV1>(before.global_mode);
        const lss::HostHeroProfile* profile = lss::HostProfileForMode(settings, mode, hero);
        const lss::SettingsOrigin* origin = lss::HostProfileOriginForMode(origins, mode, hero);
        // Without proven physical cells the row must remain wholly native.
        if (lss::ui::HostStoredProfileValid(hero, profile, origin) && profile->gear.has_cells) {
            result.profile_valid = 1u; result.level = profile->level;
            result.count = profile->gear.count;
            for (unsigned i = 0u; i < result.count; ++i) {
                result.ordinals[i] = profile->gear.ordinal[i];
                result.cells[i] = profile->gear.cells[i];
            }
        }
    }
    if (!lss::ui::CopyUnifiedSettings(&confirmed, &confirmedRevision, &confirmedOrigins) ||
        revision != confirmedRevision || !lss::ui::SameFreezeSettings(settings, confirmed) ||
        !lss::ui::SameFreezeOrigins(origins, confirmedOrigins) ||
        !lss::ui::ReadSessionSnapshot(&after) || memcmp(&before, &after, sizeof(before)) != 0 ||
        serial != lss::ui::LssHostOpenSerial() ||
        lss::ui::LssHostHeroEditorActive() ||
        lss::ui::NativeHostInventorySessionActive() || lss::ui::NativeCompanionInventorySessionActive() ||
        native.inHandler || native.startInHandler) return 0;
    *out = result;
    return 1;
}

extern "C" int __cdecl LssReadGuestLobbyContextAt(unsigned guestIndex,
                                                  unsigned hero,
                                                  lss::lobby::HostLobbyContext* out) {
    const auto& native = lss::ui::NativeLobbyPreviewBindings();
    if (!out || guestIndex >= 2u ||
        (hero != lss::lobby::kHostLobbyNoHero && hero >= lss::kHeroCount) ||
        !lss::ui::UnifiedUiInputEnabled() || !native.engineThread ||
        GetCurrentThreadId() != native.engineThread ||
        lss::ui::LssHostHeroEditorActive() ||
        lss::ui::NativeHostInventorySessionActive() || lss::ui::NativeCompanionInventorySessionActive() ||
        native.inHandler || native.startInHandler) {
        return 0;
    }
    LssSessionStateV1 before = {}, after = {};
    const unsigned serial = lss::ui::LssHostOpenSerial();
    if (!lss::ui::ReadSessionSnapshot(&before)) return 0;
    if (LssSessionAllowsLocalWritesV1(&before)) {
        if (before.global_mode != LSS_MODE_AI || !before.generation ||
            before.freeze_generation != before.generation) {
            return 0;
        }
        LssFrozenHostProfileBankV1 bank = {}, confirmedBank = {};
        if (LssQueryFrozenGuestProfileBankAtV1(guestIndex, &bank, sizeof(bank)) !=
                LSS_FROZEN_HOST_QUERY_AVAILABLE ||
            bank.generation != before.generation ||
            bank.freeze_generation != before.freeze_generation ||
            bank.global_mode != LSS_MODE_AI) {
            return 0;
        }
        lss::lobby::HostLobbyContext result = {};
        result.mode = before.global_mode;
        result.generation = before.generation;
        result.open_serial = serial;
        result.revision = bank.configuration_revision;
        result.hero = hero;
        if (hero < lss::kHeroCount) {
            const LssFrozenHostProfileEntryV1& entry = bank.profiles[1][hero];
            const LssFrozenHostProfileV1& profile = entry.profile;
            if (entry.state == LSS_FROZEN_HOST_ENTRY_VALID && profile.has_cells == 1u) {
                result.profile_valid = 1u;
                result.level = profile.level;
                result.count = profile.gear_count;
                for (unsigned i = 0u; i < result.count; ++i) {
                    result.ordinals[i] = profile.gear[i];
                    result.cells[i] = profile.cells[i];
                }
            }
        }
        if (LssQueryFrozenGuestProfileBankAtV1(guestIndex, &confirmedBank, sizeof(confirmedBank)) !=
                LSS_FROZEN_HOST_QUERY_AVAILABLE ||
            memcmp(&bank, &confirmedBank, sizeof(bank)) != 0 ||
            !lss::ui::ReadSessionSnapshot(&after) || memcmp(&before, &after, sizeof(before)) != 0 ||
            serial != lss::ui::LssHostOpenSerial() ||
            lss::ui::LssHostHeroEditorActive() ||
            lss::ui::NativeHostInventorySessionActive() || lss::ui::NativeCompanionInventorySessionActive() ||
            native.inHandler || native.startInHandler) {
            return 0;
        }
        *out = result;
        return 1;
    }
    if (before.phase != LSS_SESSION_EDITABLE || before.start_kind != LSS_START_NONE ||
        !before.generation || !(before.validity & LSS_SNAPSHOT_SELECTION_VALID) ||
        before.global_mode != LSS_MODE_AI || lss::ui::NativeRuntimeUsesSyntheticEngine()) {
        return 0;
    }
    lss::dow2::NativeLastStandPartySnapshot party = {};
    if (!lss::dow2::ReadNativeLastStandPartySnapshot(lss::ui::NativeRuntimeVa(0x00400000u), &party) ||
        !party.serviceValid || !party.hasParty ||
        (party.memberCount != 2u && party.memberCount != 3u) ||
        guestIndex >= (party.memberCount - 1u)) {
        return 0;
    }
    const auto& member = party.members[1u + guestIndex];
    if (party.memberCount == 3u && (!(member.uidLo || member.uidHi) ||
        (!party.localIsHost && !(party.localUidLo || party.localUidHi))))
        return 0;
    const bool localGuest = !party.localIsHost && (party.memberCount == 2u ||
        (member.uidLo == party.localUidLo && member.uidHi == party.localUidHi));
    const auto sameGuestSeat = [&]() {
        lss::dow2::NativeLastStandPartySnapshot current = {};
        return lss::dow2::ReadNativeLastStandPartySnapshot(lss::ui::NativeRuntimeVa(0x00400000u), &current) &&
            current.serviceValid && current.hasParty && current.memberCount == party.memberCount &&
            current.localIsHost == party.localIsHost &&
            current.localUidLo == party.localUidLo && current.localUidHi == party.localUidHi &&
            current.partyUidLo == party.partyUidLo && current.partyUidHi == party.partyUidHi &&
            current.members[1u + guestIndex].uidLo == member.uidLo &&
            current.members[1u + guestIndex].uidHi == member.uidHi;
    };
    if (!localGuest) {
#if defined(LSS_LOCAL_PLAY_ONLY)
        return 0;
#else
        const auto readGuest = [&](lss::open_sync::PeerAiProfileSnapshot* snapshot) {
            if (!member.uidLo && !member.uidHi)
                return lss::open_sync::ReadOpenSyncRemoteGuestLobbyProfileAt(0u, snapshot);
            return lss::open_sync::ReadOpenSyncRemoteLobbyProfileByUid(member.uidLo, member.uidHi, snapshot);
        };
        lss::open_sync::PeerAiProfileSnapshot remoteGuest = {}, confirmedGuest = {};
        if (!readGuest(&remoteGuest) || !remoteGuest.valid) {
            return 0;
        }
        lss::lobby::HostLobbyContext result = {};
        result.mode = before.global_mode;
        result.generation = before.generation;
        result.open_serial = serial;
        result.revision = remoteGuest.revision;
        result.hero = hero;
        if (hero < lss::kHeroCount) {
            const lss::open_sync::PeerAiProfileEntry& entry = remoteGuest.heroes[hero];
            if (entry.valid && entry.hasCells && entry.gearCount <= LSS_FROZEN_HOST_GEAR_MAX) {
                result.profile_valid = 1u;
                result.level = entry.level;
                result.count = entry.gearCount;
                for (unsigned i = 0u; i < result.count; ++i) {
                    result.ordinals[i] = entry.gear[i];
                    result.cells[i] = entry.cells[i];
                }
            }
        }
        if (!sameGuestSeat() || !readGuest(&confirmedGuest) ||
            !(remoteGuest == confirmedGuest) ||
            !lss::ui::ReadSessionSnapshot(&after) || memcmp(&before, &after, sizeof(before)) != 0 ||
            serial != lss::ui::LssHostOpenSerial() ||
            lss::ui::LssHostHeroEditorActive() ||
            lss::ui::NativeHostInventorySessionActive() || lss::ui::NativeCompanionInventorySessionActive() ||
            native.inHandler || native.startInHandler) {
            return 0;
        }
        *out = result;
        return 1;
#endif
    }
    lss::LastStandSettings settings = {}, confirmed = {};
    lss::LastStandSettingsOrigins origins = {}, confirmedOrigins = {};
    unsigned revision = 0u, confirmedRevision = 0u;
    if (!lss::ui::CopyUnifiedSettings(&settings, &revision, &origins)) return 0;
    lss::lobby::HostLobbyContext result = {};
    result.mode = before.global_mode;
    result.generation = before.generation;
    result.open_serial = serial;
    result.revision = revision;
    result.hero = hero;
    if (hero < lss::kHeroCount) {
        const lss::HostHeroProfile* profile = lss::HostProfileForMode(settings, LSS_MODE_AI, hero);
        const lss::SettingsOrigin* origin = lss::HostProfileOriginForMode(origins, LSS_MODE_AI, hero);
        if (lss::ui::HostStoredProfileValid(hero, profile, origin) && profile->gear.has_cells) {
            result.profile_valid = 1u;
            result.level = profile->level;
            result.count = profile->gear.count;
            for (unsigned i = 0u; i < result.count; ++i) {
                result.ordinals[i] = profile->gear.ordinal[i];
                result.cells[i] = profile->gear.cells[i];
            }
        }
    }
    if (!sameGuestSeat() || !lss::ui::CopyUnifiedSettings(&confirmed, &confirmedRevision, &confirmedOrigins) ||
        revision != confirmedRevision || !lss::ui::SameFreezeSettings(settings, confirmed) ||
        !lss::ui::SameFreezeOrigins(origins, confirmedOrigins) ||
        !lss::ui::ReadSessionSnapshot(&after) || memcmp(&before, &after, sizeof(before)) != 0 ||
        serial != lss::ui::LssHostOpenSerial() ||
        lss::ui::LssHostHeroEditorActive() ||
        lss::ui::NativeHostInventorySessionActive() || lss::ui::NativeCompanionInventorySessionActive() ||
        native.inHandler || native.startInHandler) {
        return 0;
    }
    *out = result;
    return 1;
}

extern "C" int __cdecl LssReadGuestLobbyContext(unsigned hero, lss::lobby::HostLobbyContext* out) {
    return LssReadGuestLobbyContextAt(0u, hero, out);
}

extern "C" __declspec(dllexport) int __cdecl LssReadAiCustomGearCells(
    unsigned slot1, unsigned generation, unsigned hero, const unsigned* ordinals,
    unsigned count, unsigned* outCells) {
    return lss::ui::ReadAiCustomGearCells(slot1, generation, hero, ordinals, count, outCells);
}
