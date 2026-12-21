#include "native_local_debrief.h"
#include <mutex>

#include "../../../adapters/dow2/runtime/services/diagnostics_sink.h"
#include "../../../adapters/dow2/runtime/game_image/native_memory_guard.h"
#include "../../../adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"
#include "../../../adapters/dow2/ui/results/native_last_stand_debrief.h"
#include "../../../core/session/session_state.h"
#include "../../../core/model/heroes/hero_identity.h"
#include "../../../ui/lobby/lobby_mode_selection.h"
#include "../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"

namespace lss::ui {

unsigned g_debriefOriginalVa = 0u;
unsigned g_debriefVtableSeam = 0u;

namespace {

using lss::dow2::native_memory::RangeReadable;

// BindingLastStandDebrief::OnActivate is slot 4 in the verified image.
const unsigned kDebriefVtableVa = 0x0110D524u;
const unsigned kDebriefActivateVa = 0x00ADA640u;
bool g_debriefPatchAttempted = false;

struct OpenDebriefMatch {
    lss::dow2::LocalLastStandDebriefParty party;
    lss::dow2::LastStandDebriefResult completed;
};

std::mutex openDebriefLock;
OpenDebriefMatch openMatch = {};

OpenDebriefMatch CopyOpenDebriefMatch() {
    std::lock_guard<std::mutex> lock(openDebriefLock);
    return openMatch;
}

unsigned DebriefSlotRuntimeVa(const NativeLocalDebriefPorts& native) {
    return kDebriefActivateSlotVa + (native.imageBase - native.preferredImageBase);
}

unsigned DebriefVtableRuntimeVa(const NativeLocalDebriefPorts& native) {
    return kDebriefVtableVa + (native.imageBase - native.preferredImageBase);
}

unsigned DebriefVtableExpected(const NativeLocalDebriefPorts& native) {
    return g_debriefVtableSeam ? g_debriefVtableSeam : DebriefVtableRuntimeVa(native);
}

lss::dow2::LastStandDebriefResult ReadDebriefResults(const NativeLocalDebriefPorts& native, void* binding) {
    LssSessionStateV1 session = {};
    const bool frozen = native.readSession(&session) && session.phase == LSS_SESSION_FROZEN;
    if (frozen && (!LssSessionAllowsLocalWritesV1(&session) || !native.isCompleteFrozen(&session))) return {};
    if (frozen && session.slots[0].kind != LSS_SLOT_HUMAN && session.slots[1].kind != LSS_SLOT_HUMAN) {
        lss::dow2::LocalLastStandDebriefParty party = {};
        party.generation = session.freeze_generation;
        party.occupiedSeats = 1u;
        party.useSeatHeroChoices = true;
        for (unsigned i = 0u; i < ARRAYSIZE(session.slots); ++i) {
            const unsigned kind = session.slots[i].kind;
            if (kind == LSS_SLOT_AI_CUSTOM || kind == LSS_SLOT_AI_RANDOM)
                party.occupiedSeats |= 1u << (i + 1u);
        }
        lss::dow2::NativeLastStandHostLoadout host;
        if (lss::dow2::ReadNativeLastStandHostLoadout(native.imageBase, &host))
            party.heroBlueprints[0] = host.heroPbg;
        return lss::dow2::CaptureLocalLastStandDebrief(native.imageBase, binding, party);
    }

    // The OPEN guest can lose its lobby snapshot when the party service closes.
    // A completed mission owns its copied rows until the next visible lobby.
    auto match = CopyOpenDebriefMatch();
    if (!match.party.generation || (frozen && session.freeze_generation != match.party.generation) ||
        (!frozen && !match.completed.observedSeats)) return {};
    const unsigned info = lss::dow2::CurrentLastStandDebriefGameInfo(native.imageBase);
    if (info && info != match.party.gameInfo) return {};
    lss::dow2::LastStandDebriefResult result = {};
    result.generation = match.party.generation;
    if (frozen && info)
        result = lss::dow2::CaptureLocalLastStandDebrief(native.imageBase, binding, match.party);
    lss::dow2::CompleteLastStandDebriefRows(match.completed, &result);
    return result;
}

unsigned MarkDebriefAfterNativeActivate(void* self) {
    const auto& native = NativeDebriefBindings();
    typedef unsigned (__thiscall *DebriefActivateFn)(void*);
    const unsigned selfVa = (unsigned)(ULONG_PTR)self;
    const bool selfPinned = selfVa != 0u && RangeReadable(selfVa, 4u) &&
                            *(const unsigned*)selfVa == DebriefVtableExpected(native);
    const bool engineThread = native.onEngineThread();
    DebriefActivateFn original = (DebriefActivateFn)(ULONG_PTR)g_debriefOriginalVa;
    const auto localResult = original && selfPinned && engineThread
        ? ReadDebriefResults(native, self) : lss::dow2::LastStandDebriefResult{};
    const unsigned nativeResult = original ? original(self) : 0u;
    if (!original && lss::runtime::LastStandDiagnostics().ShouldLog()) {
        native.log("LSS_UI LIFECYCLE refused=missing_native_debrief_target");
    }
    if (localResult.occupiedSeats) {
        const unsigned shown = lss::dow2::ShowLocalLastStandDebrief(native.imageBase, self, localResult);
        if (lss::runtime::LastStandDiagnostics().ShouldLog()) {
            native.log("LSS_UI LOCAL_DEBRIEF occupied=%u observed=%u shown=%u",
                localResult.occupiedSeats, localResult.observedSeats, shown);
        }
    }
    native.afterNative(selfVa, selfPinned, engineThread, original != 0);
    return nativeResult;
}

}  // namespace

bool BeginOpenDebriefParty(const LssSessionStateV1& session, unsigned originalAiSlot) {
    if (!LssSessionAllowsLocalWritesV1(&session) || !LssProductSessionSnapshotShapeValidV1(&session) ||
        (session.slots[0].kind != LSS_SLOT_HUMAN && session.slots[1].kind != LSS_SLOT_HUMAN)) return false;
    OpenDebriefMatch match = {};
    auto& party = match.party;
    party.generation = session.freeze_generation;
    party.gameInfo = lss::dow2::CurrentLastStandDebriefGameInfo(NativeDebriefBindings().imageBase);
    if (!party.gameInfo) return false;
    party.humanSeats = party.occupiedSeats = 1u;
    for (unsigned i = 0u; i < ARRAYSIZE(session.slots); ++i) {
        const unsigned kind = session.slots[i].kind, bit = 1u << (i + 1u);
        if (kind == LSS_SLOT_HUMAN) party.humanSeats |= bit;
        else if (kind == LSS_SLOT_AI_CUSTOM || kind == LSS_SLOT_AI_RANDOM) {
            if (originalAiSlot < ARRAYSIZE(session.slots))
                party.companionNames[i + 1u] = kSlotKindCaptions[originalAiSlot];
        } else continue;
        party.occupiedSeats |= bit;
    }
    std::lock_guard<std::mutex> lock(openDebriefLock);
    openMatch = match;
    return true;
}

void BindOpenDebriefHero(unsigned generation, unsigned worldSlot, unsigned playerId, unsigned hero) {
    if (!worldSlot || worldSlot > lss::dow2::kLastStandDebriefSeats ||
        !playerId || playerId == UINT_MAX || hero >= lss::kHeroCount) return;
    const unsigned index = worldSlot - 1u;
    std::lock_guard<std::mutex> lock(openDebriefLock);
    auto& party = openMatch.party;
    if (party.generation != generation || !(party.occupiedSeats & (1u << index))) return;
    if (party.playerIds[index] && party.playerIds[index] != playerId) return;
    for (unsigned i = 0u; i < ARRAYSIZE(party.playerIds); ++i)
        if (i != index && party.playerIds[i] == playerId) return;
    party.playerIds[index] = playerId;
    party.rosterPortraits[index] = lss::HeroDebriefPortrait(hero);
}

void CaptureOpenDebriefStatistics(unsigned generation) {
    const auto match = CopyOpenDebriefMatch();
    if (!generation || match.party.generation != generation) return;
    const auto completed = lss::dow2::CaptureLocalLastStandMatchRows(NativeDebriefBindings().imageBase, match.party);
    std::lock_guard<std::mutex> lock(openDebriefLock);
    if (openMatch.party.generation == generation && openMatch.party.gameInfo == match.party.gameInfo)
        openMatch.completed = completed;
}

void ClearOpenDebriefParty() {
    std::lock_guard<std::mutex> lock(openDebriefLock);
    if (openMatch.party.generation) openMatch = {};
}

bool NativeDebriefPinsOk() {
    const auto& native = NativeDebriefBindings();
    return native.windowMatches(DebriefSlotRuntimeVa(native), kDebriefActivateBytes,
                                sizeof(kDebriefActivateBytes));
}

bool InstallNativeDebrief() {
    const auto& native = NativeDebriefBindings();
    g_debriefOriginalVa = kDebriefActivateVa + (native.imageBase - native.preferredImageBase);
    const unsigned bridgeVa = (unsigned)(ULONG_PTR)&::LssDebriefActivateBridge;
    unsigned char bridgeBytes[4];
    for (unsigned i = 0; i < sizeof(bridgeBytes); ++i)
        bridgeBytes[i] = (unsigned char)((bridgeVa >> (8u * i)) & 0xFFu);
    g_debriefPatchAttempted = true;
    const bool debriefWrite = native.writeCode((void*)DebriefSlotRuntimeVa(native), bridgeBytes,
                                        sizeof(bridgeBytes));
    const bool debriefReadback = native.bytesMatch(DebriefSlotRuntimeVa(native), bridgeBytes,
                                            sizeof(bridgeBytes));
    if (!debriefWrite || !debriefReadback) {
        if (lss::runtime::LastStandDiagnostics().ShouldLog()) {
            native.log("LSS_UI LIFECYCLE hook_install_failed write=%u readback=%u slot=0x%08X "
                "native=0x%08X bridge=0x%08X",
                debriefWrite ? 1u : 0u, debriefReadback ? 1u : 0u, DebriefSlotRuntimeVa(native),
                g_debriefOriginalVa, bridgeVa);
        }
        return false;
    }
    if (lss::runtime::LastStandDiagnostics().ShouldLog()) {
        native.log("LSS_UI LIFECYCLE hook_installed=1 slot=0x%08X native=0x%08X bridge=0x%08X "
            "vtable=0x%08X callback=BindingLastStandDebrief::OnActivate",
            DebriefSlotRuntimeVa(native), g_debriefOriginalVa, bridgeVa, DebriefVtableRuntimeVa(native));
    }
    return true;
}

void RestoreNativeDebrief() {
    if (!g_debriefPatchAttempted) return;
    const auto& native = NativeDebriefBindings();
    const unsigned bridgeVa = (unsigned)(ULONG_PTR)&::LssDebriefActivateBridge;
    const unsigned slotVa = DebriefSlotRuntimeVa(native);
    bool debriefExact = false;
    if (RangeReadable(slotVa, 4u)) {
        const unsigned current = *(const unsigned*)slotVa;
        if (current == bridgeVa) {
            const unsigned original = g_debriefOriginalVa;
            debriefExact = native.writeCode((void*)slotVa, &original, sizeof(original)) &&
                           *(const unsigned*)slotVa == original;
        } else if (current == g_debriefOriginalVa) {
            debriefExact = true;
        }
    }
    if (lss::runtime::LastStandDiagnostics().ShouldLog()) {
        native.log("LSS_UI LIFECYCLE hook_restored slot=0x%08X exact=%u current=0x%08X native=0x%08X",
            slotVa, debriefExact ? 1u : 0u,
            RangeReadable(slotVa, 4u) ? *(const unsigned*)slotVa : 0u, g_debriefOriginalVa);
    }
    g_debriefPatchAttempted = false;
    native.onUninstall();
}

}  // namespace lss::ui

extern "C" unsigned __fastcall LssDebriefActivateBridge(void* self, void* edx) {
    (void)edx;
    return lss::ui::MarkDebriefAfterNativeActivate(self);
}
