#include "native_match_hud.h"

#include <cstring>

#include "../../../adapters/dow2/runtime/game_image/native_memory_guard.h"
#include "../../../adapters/dow2/runtime/services/diagnostics_sink.h"
#include "../../../adapters/dow2/ui/controls/native_stub_page_allocator.h"
#include "../../../adapters/dow2/ui/hero_selection/roster/hero_selection_roster_identity.h"
#include "../../../adapters/dow2/ui/loading/native_host_profile_identity.h"
#include "../../../adapters/dow2/ui/lobby/lifecycle/lobby_return_lifecycle.h"
#include "../../../adapters/dow2/ui/lobby/start/local_match_map_selection.h"
#include "../../../utils/windows_thread_status_scope.h"
#include "../../../bootstrap/verification/supported_game.h"
#include "../lobby/lifecycle/native_lobby_lifecycle.h"
#include "../runtime/game_image/native_runtime_access.h"
#include "../../../core/model/rules/last_stand_settings.h"
#include "../../../core/session/profiles/frozen_host_profile.h"
#include "../wargear/catalog/native_wargear_catalogue.h"

namespace lss::ui {
namespace {

// The native CALL and RET 4 remain untouched. A paired pre/post observation
// binds the getter's actual argument before it can overwrite its old stack slot.
// Only this engine thread may hold these frames; overflow and mismatches refuse.
struct MatchHudContext {
    unsigned frameEsp, callback, player, squad, owner, local;
    unsigned manager, provider, record, key;
    unsigned app, slots, slotCount, playerId, playerType, playerRow;
};
struct MatchHudFrame {
    MatchHudContext context;
    LssSessionStateV1 session;
    unsigned frameEdi, frameEbp, frameEsi;
    bool valid;
    NativeReadFailure failure;
};

MatchHudFrame g_matchHudFrames[8] = {};
unsigned g_matchHudDepth = 0u;
bool g_matchHudPoisoned = false;
unsigned g_matchHudSim = 0u;
volatile LONG g_matchHudReady = 0;

NativeMatchHudBindings g_matchHudBindings = {};

bool MatchHudCanProject() {
    if (!InterlockedCompareExchange(&g_matchHudReady, 0, 0)) return false;
    const unsigned thread = g_matchHudBindings.engineThread();
    return thread && GetCurrentThreadId() == thread && !g_matchHudPoisoned;
}

void MatchHudDiagnostic(const char* reason, unsigned generation, unsigned hero,
                        unsigned nativeLevel, unsigned selectedLevel,
                        const char* phase = "post", unsigned detail = 0u,
                        unsigned nativeKnown = 1u) {
    g_matchHudBindings.logProjection(reason, generation, hero, nativeLevel, selectedLevel,
                                     phase, detail, nativeKnown);
}

bool MatchHudRead(unsigned base, unsigned offset, unsigned* out) {
    if (!out || !base || base > 0xFFFFFFFFu - offset || base + offset > 0xFFFFFFFCu)
        return false;
    SIZE_T got = 0u;
    return ReadProcessMemory(GetCurrentProcess(), (const void*)(ULONG_PTR)(base + offset),
                             out, sizeof(*out), &got) && got == sizeof(*out);
}

bool MatchHudStackRange(unsigned low, unsigned high, unsigned address, unsigned bytes) {
    return low && high > low && address >= low && address <= high && bytes <= high - address;
}

bool MatchHudCopyFrame(const unsigned* saved, unsigned out[9],
                              unsigned* stackLow, unsigned* stackHigh) {
    unsigned low = 0u, high = 0u;
    __asm__ __volatile__("movl %%fs:0x04, %0\n\tmovl %%fs:0x08, %1"
                         : "=r"(high), "=r"(low));
    const unsigned address = (unsigned)(ULONG_PTR)saved;
    SIZE_T got = 0u;
    if (!MatchHudStackRange(low, high, address, 9u * sizeof(unsigned)) ||
        !ReadProcessMemory(GetCurrentProcess(), saved, out, 9u * sizeof(unsigned), &got) ||
        got != 9u * sizeof(unsigned) || out[3] != address + 32u) return false;
    *stackLow = low; *stackHigh = high;
    return true;
}

// The existing type-7 mapper calls this supported image's GetGroup accessor.
// Its lazy initializer is never entered here: all imports and the initialized
// manager are checked before and after the mapping.
bool MatchHudSimReady() {
    const unsigned sim = (unsigned)(ULONG_PTR)GetModuleHandleA("SimEngine.dll");
    if (!sim || sim != g_matchHudSim || sim > 0xFFFFFFFFu - 0x897ACu) return false;
    const unsigned slots[3] = { 0x00F88130u, 0x00F88134u, 0x00F88150u };
    const unsigned rvas[3] = { 0x6A90u, 0x4EA0u, 0x6AF0u };
    for (unsigned i = 0u; i < 3u; ++i) {
        unsigned target = 0u;
        if (!MatchHudRead(g_matchHudBindings.resolveAddress(slots[i]), 0u, &target) || target != sim + rvas[i])
            return false;
    }
    static const unsigned char instanceBytes[] = { 0x64u, 0xA1u, 0u, 0u, 0u, 0u };
    static const unsigned char groupBytes[] = { 0x8Bu, 0x54u, 0x24u, 0x08u, 0x81u, 0xFAu, 0xFFu, 0xFFu, 0xFFu, 0x7Fu };
    static const unsigned char emptyBytes[] = { 0xB8u, 0xFFu, 0xFFu, 0xFFu, 0x7Fu, 0xC3u };
    static const unsigned char idBytes[] = { 0x8Bu, 0x41u, 0x08u, 0xC3u };
    unsigned manager = 0u, flags = 0u, tuning = 0u, catalogue = 0u;
    if (!g_matchHudBindings.bytesMatch(sim + 0x6A90u, instanceBytes, sizeof(instanceBytes)) ||
        !g_matchHudBindings.bytesMatch(sim + 0x4EA0u, groupBytes, sizeof(groupBytes)) ||
        !g_matchHudBindings.bytesMatch(sim + 0x6AF0u, emptyBytes, sizeof(emptyBytes)) ||
        !g_matchHudBindings.bytesMatch(sim + 0xEF40u, idBytes, sizeof(idBytes)) ||
        !MatchHudRead(sim, 0x897A4u, &manager) || !manager ||
        !MatchHudRead(sim, 0x897A8u, &flags) || !(flags & 1u) ||
        !g_matchHudBindings.catalogue->FindOwnedGroup(manager, 7u, 0u, &tuning)) return false;
    if (!tuning && !g_matchHudBindings.catalogue->FindOwnedGroup(manager, 7u, 0x7FFFFFFFu, &tuning)) return false;
    return tuning && g_matchHudBindings.catalogue->ReadProperty(tuning, 7u, 0x01301ACCu, &catalogue);
}

// The supported Player vtable may name the SimEngine getter directly or the
// one pinned DOW2 import thunk for that very getter. Never follow other thunks.
bool MatchHudPlayerIdMethodSupported(unsigned method, NativeReadFailure* failure = 0) {
    const unsigned getter = g_matchHudSim + 0xEF40u;
    if (method == getter) return true; // MatchHudSimReady pins these bytes.
    const unsigned thunk = g_matchHudBindings.resolveAddress(0x00EA4F66u);
    if (method != thunk)
        return RefuseNativeRead(failure, "human_player_id_method_mismatch", method);
    static const unsigned char thunkBytes[] = {0xFFu, 0x25u, 0xB0u, 0x84u, 0xF8u, 0x00u};
    static const unsigned char getterBytes[] = {0x8Bu, 0x41u, 0x08u, 0xC3u};
    if (!g_matchHudBindings.bytesMatch(thunk, thunkBytes, sizeof(thunkBytes)))
        return RefuseNativeRead(failure, "human_player_id_thunk_bytes_changed");
    unsigned target = 0u;
    if (!MatchHudRead(g_matchHudBindings.resolveAddress(0x00F884B0u), 0u, &target))
        return RefuseNativeRead(failure, "human_player_id_iat_unreadable");
    if (target != getter) return RefuseNativeRead(failure, "human_player_id_iat_mismatch", target);
    if (!g_matchHudBindings.bytesMatch(getter, getterBytes, sizeof(getterBytes)))
        return RefuseNativeRead(failure, "human_player_id_getter_bytes_changed");
    return true;
}

// Same native facts as Misc_IsHumanPlayer: Player::GetID, then the unique
// GameInfo +0x9C row whose type is 0 or 3. No native accessor is called.
bool MatchHudHuman(MatchHudContext* c, NativeReadFailure* failure = 0) {
    unsigned globalVtable = 0u, app = 0u, gameActive = 0u;
    unsigned playerVtable = 0u, idMethod = 0u, playerId = 0u;
    if (!c) return RefuseNativeRead(failure, "human_context_null");
    if (!MatchHudRead(g_matchHudBindings.resolveAddress(0x01335A74u), 0u, &globalVtable))
        return RefuseNativeRead(failure, "human_app_vtable_unreadable");
    if (globalVtable != g_matchHudBindings.resolveAddress(0x01087990u))
        return RefuseNativeRead(failure, "human_app_vtable_mismatch", globalVtable);
    if (!MatchHudRead(g_matchHudBindings.resolveAddress(0x01335A78u), 0u, &app) || !app)
        return RefuseNativeRead(failure, "human_appdata_unavailable");
    if (!MatchHudRead(app, 0x114u, &gameActive))
        return RefuseNativeRead(failure, "human_game_active_unreadable");
    if (gameActive != 1u) return RefuseNativeRead(failure, "human_game_inactive", gameActive);
    if (!MatchHudRead(c->player, 0u, &playerVtable) || !playerVtable)
        return RefuseNativeRead(failure, "human_player_vtable_unavailable");
    if (!MatchHudRead(playerVtable, 8u, &idMethod))
        return RefuseNativeRead(failure, "human_player_id_method_unreadable");
    if (!MatchHudPlayerIdMethodSupported(idMethod, failure)) return false;
    if (!MatchHudRead(c->player, 8u, &playerId))
        return RefuseNativeRead(failure, "human_player_id_unreadable");
    if (!playerId || playerId == 0xFFFFFFFFu)
        return RefuseNativeRead(failure, "human_player_id_invalid", playerId);
    if (!MatchHudRead(app, 0x928u, &c->slots) || !c->slots)
        return RefuseNativeRead(failure, "human_slots_unavailable");
    if (!MatchHudRead(app, 0x92Cu, &c->slotCount))
        return RefuseNativeRead(failure, "human_slot_count_unreadable");
    if (!c->slotCount || c->slotCount > 8u)
        return RefuseNativeRead(failure, "human_slot_count_out_of_range", c->slotCount);
    if (c->slots > 0xFFFFFFFFu - c->slotCount * 0xA8u)
        return RefuseNativeRead(failure, "human_slot_range_overflow");
    unsigned hits = 0u, row = 0u, type = 0u;
    for (unsigned i = 0u; i < c->slotCount; ++i) {
        const unsigned at = c->slots + i * 0xA8u;
        unsigned id = 0u, kind = 0u;
        if (!MatchHudRead(at, 0x9Cu, &id))
            return RefuseNativeRead(failure, "human_slot_id_unreadable", i);
        if (!MatchHudRead(at, 0u, &kind))
            return RefuseNativeRead(failure, "human_slot_type_unreadable", i);
        if (id == playerId) { ++hits; row = at; type = kind; }
    }
    if (hits != 1u) return RefuseNativeRead(failure, "human_player_row_not_unique", hits);
    if (type != 0u && type != 3u) return RefuseNativeRead(failure, "human_player_type_not_human", type);
    unsigned rootAgain = 0u, slotsAgain = 0u, countAgain = 0u, idAgain = 0u, typeAgain = 0u;
    if (!MatchHudRead(g_matchHudBindings.resolveAddress(0x01335A78u), 0u, &rootAgain) || rootAgain != app ||
        !MatchHudRead(app, 0x928u, &slotsAgain) || slotsAgain != c->slots ||
        !MatchHudRead(app, 0x92Cu, &countAgain) || countAgain != c->slotCount ||
        !MatchHudRead(row, 0x9Cu, &idAgain) || idAgain != playerId ||
        !MatchHudRead(row, 0u, &typeAgain) || typeAgain != type)
        return RefuseNativeRead(failure, "human_row_changed_or_unreadable");
    c->app = app; c->playerId = playerId; c->playerType = type; c->playerRow = row;
    return true;
}

bool MatchHudReadContext(const unsigned frame[9], unsigned low, unsigned high,
                                MatchHudContext* out, NativeReadFailure* failure = 0) {
    if (!frame || !out || frame[3] > 0xFFFFFFFFu - 0x74u ||
        !MatchHudStackRange(low, high, frame[3] + 0x74u, 4u))
        return RefuseNativeRead(failure, "context_callback_stack_unavailable");
    MatchHudContext c = {};
    c.frameEsp = frame[3]; c.squad = frame[4];
    unsigned localRoot = 0u, localNode = 0u, squadKey = 0u;
    if (!c.squad) return RefuseNativeRead(failure, "context_squad_null");
    if (!MatchHudRead(frame[3], 0x74u, &c.callback) || !c.callback)
        return RefuseNativeRead(failure, "context_callback_unavailable");
    if (!MatchHudRead(c.callback, 0u, &c.player) || !c.player)
        return RefuseNativeRead(failure, "context_callback_player_unavailable");
    if (!MatchHudRead(c.squad, 0x4Cu, &c.owner) || !c.owner)
        return RefuseNativeRead(failure, "context_squad_owner_unavailable");
    if (!MatchHudRead(c.squad, 0x44u, &squadKey) || !squadKey)
        return RefuseNativeRead(failure, "context_squad_key_unavailable");
    if (!MatchHudRead(g_matchHudBindings.resolveAddress(g_matchHudBindings.localPlayerRootVa), 0u, &localRoot) || !localRoot)
        return RefuseNativeRead(failure, "context_local_root_unavailable");
    if (!MatchHudRead(localRoot, 8u, &localNode) || !localNode)
        return RefuseNativeRead(failure, "context_local_node_unavailable");
    if (!MatchHudRead(localNode, 4u, &c.local) || !c.local)
        return RefuseNativeRead(failure, "context_local_player_unavailable");
    if (c.player != c.owner) return RefuseNativeRead(failure, "context_owner_mismatch", c.owner);
    if (c.player != c.local) return RefuseNativeRead(failure, "context_local_player_mismatch", c.local);
    if (!MatchHudRead(g_matchHudBindings.resolveAddress(g_matchHudBindings.inventoryManagerVa), 0u, &c.manager) || !c.manager)
        return RefuseNativeRead(failure, "context_manager_unavailable");
    if (!MatchHudRead(c.manager, 0x10u, &c.provider) || !c.provider)
        return RefuseNativeRead(failure, "context_provider_unavailable");
    if (!MatchHudRead(c.provider, 0x0Cu, &c.record) || !c.record)
        return RefuseNativeRead(failure, "context_current_record_unavailable");
    if (!MatchHudRead(c.record, 0u, &c.key) || !c.key)
        return RefuseNativeRead(failure, "context_record_key_unavailable");
    if (c.key != squadKey) return RefuseNativeRead(failure, "context_squad_record_key_mismatch", squadKey);
    if (!MatchHudHuman(&c, failure)) return false;
    *out = c;
    return true;
}

bool MatchHudKeyToken(unsigned key, unsigned hero) {
    unsigned filename = 0u;
    if (!MatchHudRead(key, 0u, &filename) || !filename) return false;
    char token[kHeroSelectionFilenameCapacity] = {};
    return lss::dow2::native_memory::CopyCString(filename, token, sizeof(token), false) &&
        HeroSelectionRosterIdentity::CanonicalFromToken(token) == (int)hero;
}

// Attach at the selection-panel call site and leave the shared level getter intact.
const unsigned kNativeMatchHudPreVa = 0x00B5D163u;
const unsigned char kNativeMatchHudPreBytes[6] = { 0x8Bu, 0x42u, 0x10u, 0x8Bu, 0x40u, 0x0Cu };
const unsigned kNativeMatchLevelCallVa = 0x00B5D16Au;
const unsigned kNativeMatchLocalPlayerRootVa = 0x01335720u;
const unsigned kNativeMatchLocalPlayerGetterVa = 0x00AFD690u;
const unsigned kNativeMatchSquadOwnerGetterVa = 0x008D9660u;
const unsigned kNativeMatchHeroLookupVa = 0x00AE7260u;
const unsigned kNativeMatchHeroLookupKeyVa = 0x00AE72CEu;
const unsigned char kNativeMatchLevelPrefix[] = {
    0xA1u, 0x7Cu, 0x56u, 0x33u, 0x01u, 0x83u, 0xECu, 0x60u, 0x80u, 0x78u, 0x0Cu, 0x00u,
    0x57u, 0x8Bu, 0xF9u, 0x0Fu, 0x84u, 0x3Fu, 0x01u, 0x00u, 0x00u, 0x8Bu, 0x44u, 0x24u,
    0x68u, 0x53u, 0xE8u, 0x91u, 0xA1u, 0xF8u, 0xFFu, 0x8Bu, 0xD8u, 0x85u, 0xDBu, 0x0Fu,
    0x84u, 0x0Au, 0x01u, 0x00u, 0x00u, 0x83u, 0x7Bu, 0x4Cu, 0x00u, 0x0Fu, 0x84u, 0x00u,
    0x01u, 0x00u, 0x00u, 0x56u, 0x53u, 0xFFu, 0x15u, 0x48u, 0x83u, 0xF8u, 0x00u, 0x85u,
    0xC0u, 0x74u, 0x09u, 0x8Bu, 0xF0u, 0xE8u, 0x74u, 0x5Bu, 0x8Bu, 0xFFu, 0xEBu, 0x02u,
    0x33u, 0xC0u, 0x85u, 0xC0u, 0x74u, 0x35u, 0x83u, 0x7Fu, 0x28u, 0x00u, 0x8Bu, 0x35u,
    0xC8u, 0x74u, 0xF8u, 0x00u, 0x74u, 0x14u, 0x8Du, 0x88u, 0x68u, 0x02u, 0x00u, 0x00u,
    0xFFu, 0xD6u, 0x8Bu, 0x4Fu, 0x28u, 0x50u, 0x51u, 0x32u, 0xC0u, 0xE8u, 0x42u, 0xB8u,
    0xB2u, 0xFFu, 0x83u, 0x7Fu, 0x2Cu, 0x00u, 0x74u, 0x2Fu, 0x8Bu, 0x43u, 0x4Cu, 0x8Du,
    0x48u, 0x0Cu, 0xFFu, 0xD6u, 0x8Bu, 0x57u, 0x2Cu, 0x50u, 0x52u, 0xEBu, 0x19u, 0x8Bu,
    0x47u, 0x28u, 0x68u, 0x58u, 0x5Du, 0x08u, 0x01u, 0x50u, 0x32u, 0xC0u, 0xE8u, 0x1Du,
    0xB8u, 0xB2u, 0xFFu, 0x8Bu, 0x4Fu, 0x2Cu, 0x68u, 0x58u, 0x5Du, 0x08u, 0x01u, 0x51u,
    0x32u, 0xC0u, 0xE8u, 0x0Du, 0xB8u, 0xB2u, 0xFFu, 0x83u, 0x7Fu, 0x34u, 0x00u, 0x0Fu,
    0x84u, 0x85u, 0x00u, 0x00u, 0x00u, 0x8Bu, 0x15u, 0x7Cu, 0x56u, 0x33u, 0x01u, 0x8Bu,
    0x42u, 0x10u, 0x8Bu, 0x40u, 0x0Cu, 0x50u
};
static_assert(sizeof(kNativeMatchLevelPrefix) == 0x00B5D16Au - 0x00B5D0B0u,
              "Updater entry through the argument push must be pinned");
const unsigned char kNativeMatchLevelCall[] = { 0xE8u, 0xC1u, 0x47u, 0xC8u, 0xFFu };
const unsigned char kNativeMatchLevelResume[] = { 0x8Bu, 0x35u, 0xE0u, 0x74u, 0xF8u, 0x00u };
const unsigned char kNativeMatchLevelTargetEntry[] = {
    0x51u, 0x53u, 0x55u, 0x8Bu, 0x6Cu, 0x24u, 0x10u, 0x56u, 0x8Bu, 0x75u, 0x00u
};
const unsigned char kNativeMatchLevelTargetReturn[] = {
    0x5Eu, 0x5Du, 0x5Bu, 0x59u, 0xC2u, 0x04u, 0x00u
};
const unsigned char kNativeMatchLocalGetter[] = {
    0xA1u, 0x20u, 0x57u, 0x33u, 0x01u, 0x8Bu, 0x48u, 0x08u,
    0x8Bu, 0x41u, 0x04u, 0xC3u
};
const unsigned char kNativeMatchOwnerGetterPrefix[] = {
    0x8Bu, 0x4Cu, 0x24u, 0x04u, 0x8Bu, 0x41u, 0x4Cu
};
const unsigned char kNativeMatchHeroLookupEntry[] = {
    0x56u, 0x8Bu, 0xF0u, 0xA1u, 0x7Cu, 0x56u, 0x33u, 0x01u, 0x80u, 0x78u,
    0x0Cu, 0x00u, 0x75u, 0x04u, 0x33u, 0xC0u, 0x5Eu, 0xC3u, 0x8Bu, 0x0Eu
};
const unsigned char kNativeMatchHeroLookupKey[] = {
    0x8Bu, 0x0Du, 0x7Cu, 0x56u, 0x33u, 0x01u, 0x8Bu, 0x51u, 0x10u, 0x8Bu, 0x42u,
    0x0Cu, 0x8Bu, 0x4Fu, 0x38u, 0x8Bu, 0x10u, 0x3Bu, 0x51u, 0x44u, 0x74u, 0x0Eu
};

// Armed only for a committed local Start; Game Stop disarms before native teardown.
static volatile LONG g_matchHudGeneration = 0;

static bool g_matchHudPreAttempted = false, g_matchHudPostAttempted = false;
static unsigned char g_matchHudPrePatch[6] = {}, g_matchHudPostPatch[6] = {};
static bool MatchHudCurrentSession(LssSessionStateV1* state, NativeReadFailure* failure) {
    if (!state) return RefuseNativeRead(failure, "session_output_null");
    if (!NativeEditorInputEnabled()) return RefuseNativeRead(failure, "session_input_disabled");
    if (!ReadSessionSnapshot(state)) return RefuseNativeRead(failure, "session_snapshot_unavailable");
    if (!IsCompleteFrozenSession(state)) return RefuseNativeRead(failure, "session_not_complete_frozen");
    if (!LssSessionAllowsLocalWritesV1(state)) return RefuseNativeRead(failure, "session_not_local");
    if (!state->generation || state->generation != state->freeze_generation)
        return RefuseNativeRead(failure, "session_generation_invalid", state->generation);
    const unsigned armed = (unsigned)InterlockedCompareExchange(&g_matchHudGeneration, 0, 0);
    if (state->generation != armed) return RefuseNativeRead(failure, "session_latch_mismatch", armed);
    if (g_lobbyReturnLifecycle.DebriefSeen()) return RefuseNativeRead(failure, "session_debrief_seen");
    if (g_lobbyReturnLifecycle.CompletedGameStopIs(state->freeze_generation))
        return RefuseNativeRead(failure, "session_stop_completed");
    return true;
}

static bool MatchHudDiagnosticsEnabled() {
    const auto& diagnostics = lss::runtime::LastStandDiagnostics();
    return diagnostics.DeveloperProbesEnabled() && diagnostics.ShouldLog();
}

static void LogMatchHudProjection(const char* reason, unsigned generation, unsigned hero,
                                  unsigned nativeLevel, unsigned selectedLevel,
                                  const char* phase, unsigned detail, unsigned nativeKnown) {
    if (!MatchHudDiagnosticsEnabled() || !reason || !phase) return;
    // Fixed source-owned reason/phase strings only. One first event per tuple
    // prevents repeated early refusals from hiding a later distinct result.
    struct Seen { const char* reason; const char* phase; unsigned generation; };
    static Seen seen[64] = {};
    static unsigned events = 0u;
    for (unsigned i = 0u; i < events; ++i)
        if (seen[i].generation == generation && !strcmp(seen[i].reason, reason) &&
            !strcmp(seen[i].phase, phase)) return;
    if (events >= sizeof(seen) / sizeof(seen[0])) return;
    seen[events].reason = reason; seen[events].phase = phase; seen[events].generation = generation;
    ++events;
    if (lss::runtime::LastStandDiagnostics().ShouldLog())
        LogToRuntime("LSS_UI MATCH_HUD_LEVEL event=%u reason=%s phase=%s detail=0x%08X "
            "generation=%u hero=%u native_known=%u native=%u selected=%u",
            events, reason, phase, detail, generation, hero, nativeKnown, nativeLevel, selectedLevel);
}

}  // namespace

void PrepareNativeMatchHud(unsigned sim, const NativeMatchHudBindings& bindings) {
    g_matchHudSim = sim;
    g_matchHudBindings = bindings;
}

void SetNativeMatchHudReady(bool ready) {
    InterlockedExchange(&g_matchHudReady, ready ? 1 : 0);
}

void __attribute__((force_align_arg_pointer)) __cdecl MatchHudBeforeGetter(unsigned* saved) {
    WindowsThreadStatusScope error;
    if (!MatchHudCanProject()) return;
    if (g_matchHudDepth == 0xFFFFFFFFu) { g_matchHudPoisoned = true; return; }
    const unsigned depth = g_matchHudDepth++;
    if (depth >= sizeof(g_matchHudFrames) / sizeof(g_matchHudFrames[0])) return;
    MatchHudFrame f = {};
    NativeReadFailure* const capture = g_matchHudBindings.diagnosticsEnabled() ? &f.failure : nullptr;
    unsigned frame[9] = {}, low = 0u, high = 0u;
    if (!MatchHudCopyFrame(saved, frame, &low, &high))
        RefuseNativeRead(capture, "frame_copy_unavailable");
    else if (!MatchHudSimReady())
        RefuseNativeRead(capture, "sim_or_type7_root_unavailable");
    else if (!g_matchHudBindings.readSession(&f.session, capture)) {}
    else if (!MatchHudReadContext(frame, low, high, &f.context, capture)) {}
    else if (frame[5] != f.context.manager)
        RefuseNativeRead(capture, "native_manager_register_mismatch", frame[5]);
    else if (frame[7] != f.context.record)
        RefuseNativeRead(capture, "native_record_register_mismatch", frame[7]);
    else {
        f.valid = true; f.frameEdi = frame[0]; f.frameEsi = frame[1]; f.frameEbp = frame[2];
    }
    g_matchHudFrames[depth] = f;
}

void __attribute__((force_align_arg_pointer)) __cdecl MatchHudAfterGetter(unsigned* saved) {
    WindowsThreadStatusScope error;
    if (!MatchHudCanProject() || !g_matchHudDepth) return;
    const unsigned depth = --g_matchHudDepth;
    if (depth >= sizeof(g_matchHudFrames) / sizeof(g_matchHudFrames[0])) return;
    const MatchHudFrame before = g_matchHudFrames[depth];
    g_matchHudFrames[depth] = MatchHudFrame();
    unsigned frame[9] = {}, low = 0u, high = 0u;
    if (!before.valid) {
        // Sample the post-frame only for diagnostics when pre-frame capture failed.
        if (g_matchHudBindings.diagnosticsEnabled()) {
            const bool known = MatchHudCopyFrame(saved, frame, &low, &high);
            MatchHudDiagnostic(before.failure.reason ? before.failure.reason : "pre_reason_unavailable",
                before.session.freeze_generation, 0u, known ? frame[7] : 0u, 0u,
                "pre", before.failure.observed, known ? 1u : 0u);
        }
        return;
    }
    MatchHudContext context = {};
    LssSessionStateV1 current = {}, last = {};
    NativeReadFailure failure = {};
    NativeReadFailure* const capture = g_matchHudBindings.diagnosticsEnabled() ? &failure : nullptr;
    unsigned hero = 0u, count = 0u, selectedLevel = 0u;
    bool valid = false;
    const bool frameKnown = MatchHudCopyFrame(saved, frame, &low, &high);
    if (!frameKnown)
        RefuseNativeRead(capture, "frame_copy_unavailable");
    else if (frame[0] != before.frameEdi || frame[1] != before.frameEsi || frame[2] != before.frameEbp)
        RefuseNativeRead(capture, "callee_saved_register_changed");
    else if (!MatchHudSimReady())
        RefuseNativeRead(capture, "sim_or_type7_root_unavailable");
    else if (!g_matchHudBindings.readSession(&current, capture)) {}
    else if (std::memcmp(&current, &before.session, sizeof(current)) != 0)
        RefuseNativeRead(capture, "session_changed");
    else if (!MatchHudReadContext(frame, low, high, &context, capture)) {}
    else if (std::memcmp(&context, &before.context, sizeof(context)) != 0)
        RefuseNativeRead(capture, "context_changed");
    else valid = true;
    if (!valid) {
        MatchHudDiagnostic(failure.reason ? failure.reason : "post_reason_unavailable",
            before.session.freeze_generation, 0u, frame[7], 0u, "post", failure.observed,
            frameKnown ? 1u : 0u);
        return;
    }
    const char* why = "type7_or_hero_unavailable";
    if (!g_matchHudBindings.mapHero(context.key, &hero, &count) ||
        count != lss::kHeroCount || hero >= lss::kHeroCount || !MatchHudKeyToken(context.key, hero)) {
        MatchHudDiagnostic(why, current.freeze_generation, hero, frame[7], 0u);
        return;
    }
    LssFrozenHostProfileBankV1 bank = {};
    const int modeIndex = LssFrozenHostBankModeIndexV1(current.global_mode);
    if (modeIndex < 0 || !g_matchHudBindings.readHostBank(&bank) || bank.generation != current.generation ||
        bank.freeze_generation != current.freeze_generation || bank.global_mode != current.global_mode) {
        MatchHudDiagnostic("bank_unavailable", current.freeze_generation, hero, frame[7], 0u);
        return;
    }
    const LssFrozenHostProfileEntryV1 entry = bank.profiles[modeIndex][hero];
    const LssFrozenHostProfileV1& profile = entry.profile;
    if (entry.state != LSS_FROZEN_HOST_ENTRY_VALID || entry.origin != lss::CONFIG_ORIGIN_VALID ||
        profile.target != LSS_HOST_TARGET_LOCAL_HOST_HUMAN_V1 || profile.hero_id != hero ||
        profile.global_mode != current.global_mode || profile.generation != current.generation ||
        profile.freeze_generation != current.freeze_generation || profile.profile_present != 1u ||
        profile.level < 1u || profile.level > 20u) {
        MatchHudDiagnostic("profile_unavailable", current.freeze_generation, hero, frame[7], 0u);
        return;
    }
    selectedLevel = profile.level;
    if (!g_matchHudBindings.readHostBank(&bank) ||
        bank.generation != current.generation || bank.freeze_generation != current.freeze_generation ||
        bank.global_mode != current.global_mode ||
        std::memcmp(&bank.profiles[modeIndex][hero], &entry, sizeof(entry)) != 0 ||
        !g_matchHudBindings.readSession(&last, nullptr) || std::memcmp(&last, &current, sizeof(last)) != 0) {
        MatchHudDiagnostic("join_changed", current.freeze_generation, hero, frame[7], 0u);
        return;
    }
    const unsigned nativeLevel = frame[7];
    saved[7] = selectedLevel; // one transient formatter input; no native record/stat write
    MatchHudDiagnostic("projected", current.freeze_generation, hero, nativeLevel, selectedLevel);
}

void SetMatchHudGeneration(unsigned generation) {
    InterlockedExchange(&g_matchHudGeneration, static_cast<LONG>(generation));
}

bool RestoreMatchHudProjection() {
    SetNativeMatchHudReady(false);
    const unsigned sites[2] = { NativeRuntimeVa(kNativeMatchHudPreVa), NativeRuntimeVa(kNativeMatchLevelCallVa + 5u) };
    const unsigned char* const original[2] = { kNativeMatchHudPreBytes, kNativeMatchLevelResume };
    unsigned char* const patches[2] = { g_matchHudPrePatch, g_matchHudPostPatch };
    bool* const attempted[2] = { &g_matchHudPreAttempted, &g_matchHudPostAttempted };
    for (unsigned i = 0u; i < 2u; ++i) {
        if (!*attempted[i]) continue;
        if (BytesMatch(sites[i], patches[i], 6u) &&
            !WriteCode((void*)(ULONG_PTR)sites[i], original[i], 6u)) return false;
        if (!BytesMatch(sites[i], original[i], 6u)) return false;
        *attempted[i] = false;
    }
    return true;
}

// 0 = unavailable; 1 = installed; 2 = attempted patch cannot be proved restored.
unsigned InstallMatchHudProjection(const NativeMatchHudInstallInputs& inputs) {
    NativeHookArena arena = {};
    if (!ReadNativeHookArena(arena)) return 0u;
    const unsigned pre = NativeRuntimeVa(kNativeMatchHudPreVa);
    const unsigned post = NativeRuntimeVa(kNativeMatchLevelCallVa + 5u);
    const unsigned preStub = arena.address + kNativeMatchLevelStubOffset;
    const unsigned postStub = arena.address + kNativeMatchHudPostStubOffset;
    const unsigned target = NativeRuntimeVa(inputs.levelGetterVa);
    HMODULE sim = GetModuleHandleA("SimEngine.dll");
    char sha[65] = {};
    static const unsigned char idBytes[] = {0x8Bu, 0x41u, 0x08u, 0xC3u};
    static const unsigned char ctorBytes[] = {0xC7u, 0x05u, 0x74u, 0x5Au, 0x33u, 0x01u, 0x90u, 0x79u, 0x08u, 0x01u};
    static const unsigned char humanBytes[] = {
        0x8Bu,0x4Cu,0x24u,0x08u,0x8Bu,0x01u,0x56u,0xFFu,0x50u,0x08u,0x50u,0x8Bu,
        0xD7u,0xE8u,0xE0u,0x9Bu,0xFDu,0xFFu,0x8Bu,0xF0u,0xE8u,0x9Cu,0x9Bu,0xFDu,
        0xFFu,0x8Bu,0x00u,0x85u,0xC0u,0x5Eu,0x74u,0x09u,0x83u,0xF8u,0x03u,0x74u,
        0x04u,0x33u,0xC0u,0xEBu,0x03u,0x33u,0xC0u,0x40u,0x5Fu,0xC2u,0x04u,0x00u
    };
    static const unsigned char slotLookupBytes[] = {
        0x8Bu,0x8Au,0x14u,0x08u,0x00u,0x00u,0x81u,0xC2u,0x10u,0x08u,0x00u,0x00u,
        0x69u,0xC9u,0xA8u,0x00u,0x00u,0x00u,0x56u,0x8Bu,0x32u,0x8Bu,0xC6u,0x03u,
        0xCEu,0x3Bu,0xC1u,0x57u,0x74u,0x1Bu,0xBFu,0xA8u,0x00u,0x00u,0x00u,0x8Bu,
        0x90u,0x9Cu,0x00u,0x00u,0x00u,0x3Bu,0x54u,0x24u,0x0Cu,0x74u,0x06u,0x03u,
        0xC7u,0x3Bu,0xC1u,0x75u,0xEEu,0x3Bu,0xC1u,0x75u,0x05u,0x83u,0xC8u,0xFFu,
        0xEBu,0x05u,0x2Bu,0xC6u,0x99u,0xF7u,0xFFu,0x5Fu,0x5Eu,0xC2u,0x04u,0x00u
    };
    static const unsigned char slotRowBytes[] = {
        0x8Bu,0xC6u,0x69u,0xC0u,0xA8u,0x00u,0x00u,0x00u,0x03u,0x87u,0x10u,0x08u,0x00u,0x00u,0xC3u
    };
    static const unsigned char type7Bytes[] = {
        0x53u,0x56u,0x57u,0x8Bu,0x3Du,0x30u,0x81u,0xF8u,0x00u,0x6Au,0x00u,0x6Au,
        0x07u,0xFFu,0xD7u,0x8Bu,0x1Du,0x34u,0x81u,0xF8u,0x00u,0x8Bu,0xC8u,0xFFu,
        0xD3u,0x85u,0xC0u,0x75u,0x13u,0xFFu,0x15u,0x50u,0x81u,0xF8u,0x00u,0x50u,
        0x6Au,0x07u,0xFFu,0xD7u,0x8Bu,0xC8u,0xFFu,0xD3u,0x85u,0xC0u,0x74u,0x07u,
        0x8Bu,0xF0u,0xE8u,0x2Au,0x5Fu,0x00u,0x00u,0x5Fu,0x5Eu,0x5Bu,0xC3u
    };
    bool simHashOk = false;
    if (sim) {
#if defined(LSS_UNIFIED_RUNTIME)
        simHashOk = Sha256LoadedModule(sim, sha, sizeof(sha));
#else
        char path[MAX_PATH] = {};
        const DWORD length = GetModuleFileNameA(sim, path, sizeof(path));
        simHashOk = length && length < sizeof(path) && Sha256FileHex(path, sha, sizeof(sha));
#endif
    }
    if (!sim || (unsigned)(ULONG_PTR)sim > 0xFFFFFFFFu - 0x897ACu ||
        !simHashOk ||
        lstrcmpiA(sha, LSS_SUPPORTED_SIM_ENGINE_SHA256) ||
        !BytesMatch((unsigned)(ULONG_PTR)sim + 0xEF40u, idBytes, sizeof(idBytes)) ||
        !BytesMatch(NativeRuntimeVa(0x0040654Cu), ctorBytes, sizeof(ctorBytes)) ||
        !BytesMatch(NativeRuntimeVa(0x00440419u), humanBytes, sizeof(humanBytes)) ||
        !BytesMatch(NativeRuntimeVa(0x0041A00Bu), slotLookupBytes, sizeof(slotLookupBytes)) ||
        !BytesMatch(NativeRuntimeVa(0x00419FFCu), slotRowBytes, sizeof(slotRowBytes)) ||
        !BytesMatch(NativeRuntimeVa(0x004458A4u), type7Bytes, sizeof(type7Bytes)) ||
        !ExecutableRange(pre, 6u) || !ExecutableRange(post, 6u) ||
        !BytesMatch(NativeRuntimeVa(kNativeMatchLevelCallVa) - sizeof(kNativeMatchLevelPrefix),
                    kNativeMatchLevelPrefix, sizeof(kNativeMatchLevelPrefix)) ||
        !BytesMatch(NativeRuntimeVa(kNativeMatchLevelCallVa), kNativeMatchLevelCall, sizeof(kNativeMatchLevelCall)) ||
        !BytesMatch(post, kNativeMatchLevelResume, sizeof(kNativeMatchLevelResume)) ||
        !BytesMatch(target, kNativeMatchLevelTargetEntry, sizeof(kNativeMatchLevelTargetEntry)) ||
        !BytesMatch(target + 0x7Au, kNativeMatchLevelTargetReturn, sizeof(kNativeMatchLevelTargetReturn)) ||
        !BytesMatch(NativeRuntimeVa(kNativeMatchLocalPlayerGetterVa), kNativeMatchLocalGetter, sizeof(kNativeMatchLocalGetter)) ||
        !BytesMatch(NativeRuntimeVa(kNativeMatchSquadOwnerGetterVa), kNativeMatchOwnerGetterPrefix, sizeof(kNativeMatchOwnerGetterPrefix)) ||
        !BytesMatch(NativeRuntimeVa(kNativeMatchHeroLookupVa), kNativeMatchHeroLookupEntry, sizeof(kNativeMatchHeroLookupEntry)) ||
        !BytesMatch(NativeRuntimeVa(kNativeMatchHeroLookupKeyVa), kNativeMatchHeroLookupKey, sizeof(kNativeMatchHeroLookupKey)) ||
        !FitsRel32(pre + 1u, preStub) || !FitsRel32(post + 1u, postStub)) return 0u;
    unsigned char before[128], after[128];
    if (!BuildNativeAiStageDetour(before, preStub, (unsigned)(ULONG_PTR)&MatchHudBeforeGetter,
            kNativeMatchHudPreBytes, sizeof(kNativeMatchHudPreBytes), pre + 6u, false, true) ||
        !BuildNativeAiStageDetour(after, postStub, (unsigned)(ULONG_PTR)&MatchHudAfterGetter,
            kNativeMatchLevelResume, sizeof(kNativeMatchLevelResume), post + 6u, false, false)) return 0u;
    unsigned char* page = arena.page;
    for (unsigned i = 0u; i < 128u; ++i)
        if (page[kNativeMatchLevelStubOffset + i] || page[kNativeMatchHudPostStubOffset + i]) return 0u;
    memcpy(page + kNativeMatchLevelStubOffset, before, sizeof(before));
    memcpy(page + kNativeMatchHudPostStubOffset, after, sizeof(after));
    FlushInstructionCache(GetCurrentProcess(), page + kNativeMatchLevelStubOffset, sizeof(before));
    FlushInstructionCache(GetCurrentProcess(), page + kNativeMatchHudPostStubOffset, sizeof(after));
    if (!BytesMatch(preStub, before, sizeof(before)) || !BytesMatch(postStub, after, sizeof(after))) return 0u;
    BuildNativeSitePatch(g_matchHudPrePatch, sizeof(g_matchHudPrePatch), pre, preStub);
    BuildNativeSitePatch(g_matchHudPostPatch, sizeof(g_matchHudPostPatch), post, postStub);
    if (!BytesMatch(pre, kNativeMatchHudPreBytes, 6u) || !BytesMatch(post, kNativeMatchLevelResume, 6u) ||
        !BytesMatch(NativeRuntimeVa(kNativeMatchLevelCallVa), kNativeMatchLevelCall, sizeof(kNativeMatchLevelCall))) return 0u;
    PrepareNativeMatchHud((unsigned)(ULONG_PTR)sim, {
        &inputs.catalogue, &NativeRuntimeVa, &BytesMatch,
        kNativeMatchLocalPlayerRootVa, inputs.inventoryManagerVa, inputs.engineThread,
        &MatchHudCurrentSession, inputs.readHostBank, &lp::ResolveNativeType7HeroId,
        &MatchHudDiagnosticsEnabled, &LogMatchHudProjection
    });
    // Post first: an unpaired post is native pass-through. Restore pre first.
    g_matchHudPostAttempted = true;
    if (!WriteCode((void*)(ULONG_PTR)post, g_matchHudPostPatch, 6u) ||
        !BytesMatch(post, g_matchHudPostPatch, 6u)) return RestoreMatchHudProjection() ? 0u : 2u;
    g_matchHudPreAttempted = true;
    if (!WriteCode((void*)(ULONG_PTR)pre, g_matchHudPrePatch, 6u) ||
        !BytesMatch(pre, g_matchHudPrePatch, 6u)) return RestoreMatchHudProjection() ? 0u : 2u;
    SetNativeMatchHudReady(true);
    return 1u;
}

}  // namespace lss::ui
