#include "native_local_start.h"
#include "../controls/lss_lobby_callbacks.h"
#include "native_local_match_map.h"

#include <string.h>

#include "../../runtime/last_stand_runtime.h"
#include "../../runtime/game_image/native_game_image.h"
#include "../../runtime/game_image/native_runtime_access.h"
#include "../party/native_lobby_loadout.h"
#if !defined(LSS_LOCAL_PLAY_ONLY)
#include "../../../../adapters/dow2/network/open_party_sync.h"
#include "../../../../adapters/dow2/network/online_compatibility_identity.h"
#endif
#include "../../runtime/native_settings.h"
#include "../../../../adapters/dow2/ui/controls/level_control_bridge.h"
#include "../../../../adapters/dow2/ui/hero_selection/preview/native_last_stand_preview_paint.h"
#include "../../../../adapters/dow2/ui/lobby/controls/companion_slot_controls.h"
#include "../../../../adapters/dow2/ui/lobby/start/lobby_local_start_countdown.h"
#include "../../../../adapters/dow2/match/native_last_stand_progression.h"
#include "../../../../adapters/dow2/runtime/services/diagnostics_sink.h"
#include "../../../../adapters/dow2/runtime/game_image/native_memory_guard.h"
#include "../../../../adapters/dow2/ui/hero_selection/roster/hero_selection_roster_identity.h"
#include "../../../../adapters/dow2/ui/hero_selection/roster/native_hero_roster.h"
#include "../../../../adapters/dow2/ui/lobby/start/local_match_map_selection.h"
#include "../../../../adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"
#include "../../../../core/model/rules/session_rules.h"
#include "../../../../core/session/profiles/companion_level_settings.h"
#include "../../../../core/session/session_coordinator.h"
#include "../../../../storage/config/config_service.h"
#include "../../../../ui/lobby/lobby_mode_selection.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include "../../wargear/sessions/native_companion_inventory_session.h"
#include "../../wargear/sessions/native_host_inventory_session.h"

#include "../../hero_selection/companion/lss_companion_hero_editor.h"
#include "../../hero_selection/host/host_native_editor.h"
#include "../../hero_selection/host/lss_host_hero_editor.h"
#include "../../hero_selection/roster/lss_hero_roster.h"

extern "C" int __cdecl LssQueryFrozenAiPaintV1(LssU32, LssFrozenAiPaintV1*, LssU32);
extern "C" int __cdecl LssQueryFrozenRandomPaintV1(LssU32, LssU32, LssFrozenRandomPaintV1*, LssU32);
extern "C" int __cdecl LssQueryFrozenHostProfileBankV1(LssFrozenHostProfileBankV1*, LssU32);

namespace lss::ui {

bool ReadFrozenLocalHostPaint(const LssSessionStateV1&, lss::LocalHostPaint*);

bool g_startInHandler = false;

struct PendingHostOpenSync {
    bool active;
    bool arming;
    bool acked;
    bool matchLoadingStarted;
    unsigned expectedMembers;
    unsigned form;
    unsigned mode;
    unsigned generation;
    unsigned freezeGeneration;
    unsigned origAiSlot;
};

PendingHostOpenSync g_pendingOpenSync = { false, false, false, false, 0u, 0u, 0u, 0u, 0u, 0xFFFFFFFFu };

// The runtime owns native form access, configuration transactions and hook observations.
lss::SettingsStatus CommitUnifiedSettings(const lss::LastStandSettings& value, unsigned revision);
void LogSessionTuple(const char* event, unsigned debriefSeen, unsigned selfVa, const LssSessionStateV1* state);
bool CaptureLocalMapSetterInput(unsigned form, unsigned generation);
bool ReadSessionSnapshot(LssSessionStateV1* out);

#define Log(...) do { if (lss::runtime::LastStandDiagnostics().ShouldLog()) LogToRuntime(__VA_ARGS__); } while (0)

namespace {

bool OwnsOfflineMatchProgression(unsigned image) {
    const auto& native = NativeLobbyStartBindings();
    // Keep the same immutable Start through loading, debrief and native stop.
    // Publishing the next editable lobby ends this match's ownership.
    LssSessionStateV1 session = {};
    return image == native.imageBase && ReadSessionSnapshot(&session) && IsCompleteFrozenSession(&session) &&
        lss::HasOfflineLastStandParty(session) && LssProductSessionSnapshotShapeValidV1(&session);
}

bool ReadLocalHostHeroAndLoadout(unsigned imageBase, unsigned* heroOut,
                                 lss::dow2::NativeLastStandHostLoadout* hostOut) {
    if (!imageBase || !heroOut) return false;
    lss::dow2::NativeLastStandHostLoadout host = {};
    if (!lss::dow2::ReadNativeLastStandHostLoadout(imageBase, &host)) return false;
    const auto filename = lss::dow2::ResolveNativeBlueprintFilename(imageBase);
    if (!filename || !ReadableRange(host.heroPbg, sizeof(unsigned))) return false;
    char blueprint[kHeroSelectionFilenameCapacity];
    if (!lss::dow2::CopyNativeHeroFilename(reinterpret_cast<unsigned>(filename(
            reinterpret_cast<void*>(host.heroPbg))), blueprint, sizeof(blueprint))) {
        return false;
    }
    const int hero = HeroSelectionRosterIdentity::CanonicalFromToken(blueprint);
    if (hero < 0 || hero >= static_cast<int>(lss::kHeroCount)) return false;
    *heroOut = static_cast<unsigned>(hero);
    if (hostOut) *hostOut = host;
    return true;
}

bool CaptureLocalHostPaint(void* form, lss::LocalHostPaint* out) {
    const auto& native = NativeLobbyStartBindings();
    if (native.testEngine || !native.engineThread || GetCurrentThreadId() != native.engineThread) return false;
    lss::dow2::NativeLastStandLobbyMovie lobby = {};
    lss::dow2::NativeLastStandHostLoadout host = {};
    unsigned hero = 0u;
    if (!lss::dow2::ReadCurrentNativeLastStandLobbyMovie(native.imageBase, &lobby) || lobby.form != form ||
        !ReadLocalHostHeroAndLoadout(native.imageBase, &hero, &host)) {
        return false;
    }

    lss::LocalHostPaint paint = {};
    if (!lss::dow2::ReadNativeLastStandHostPaintChapter(native.imageBase, native.engineThread, lobby,
                                                        host, paint.chapter_key, &paint.palette)) {
        return false;
    }
    paint.hero_id = hero;
    *out = paint;
    return true;
}

const char* SessionKindToken(unsigned kind) {
    if (kind == LSS_SLOT_AI_RANDOM) return "AI_RANDOM";
    if (kind == LSS_SLOT_AI_CUSTOM) return "AI_CUSTOM";
    if (kind == LSS_SLOT_EMPTY) return "EMPTY";
    if (kind == LSS_SLOT_OPEN) return "OPEN";
    return "UNKNOWN";
}

}  // namespace

bool ReadNativeLocalHostHeroIndex(unsigned imageBase, unsigned* heroOut) {
    const auto& native = NativeLobbyStartBindings();
    if (!heroOut || native.testEngine || !native.engineThread ||
        GetCurrentThreadId() != native.engineThread) {
        return false;
    }
    return ReadLocalHostHeroAndLoadout(imageBase, heroOut, nullptr);
}

bool CaptureLocalHostLobbyPaint(unsigned form, lss::LocalHostPaint* out) {
    return out && form && CaptureLocalHostPaint(reinterpret_cast<void*>(form), out);
}

bool LocalStartPartyHasOnlyHost(unsigned form) {
    const auto& native = NativeLobbyStartBindings();
    lss::dow2::NativeLastStandLobbyMovie lobby = {};
    unsigned partySize = 0u;
    return !native.testEngine && native.engineThread && GetCurrentThreadId() == native.engineThread &&
        lss::dow2::ReadCurrentNativeLastStandLobbyMovie(native.imageBase, &lobby) &&
        lobby.form == reinterpret_cast<void*>(form) &&
        lss::dow2::ReadNativeLastStandPartySize(native.imageBase, &partySize) && partySize == 1u;
}

bool LocalStartPartyHasHostAndHumans(unsigned form, unsigned expectedMembers) {
    const auto& native = NativeLobbyStartBindings();
    if (expectedMembers < 2u || expectedMembers > 3u) return false;
    lss::dow2::NativeLastStandLobbyMovie lobby = {};
    lss::dow2::NativeLastStandPartySnapshot party = {};
    return !native.testEngine && native.engineThread && GetCurrentThreadId() == native.engineThread &&
        lss::dow2::ReadCurrentNativeLastStandLobbyMovie(native.imageBase, &lobby) &&
        lobby.form == reinterpret_cast<void*>(form) &&
        lss::dow2::ReadNativeLastStandPartySnapshot(native.imageBase, &party) &&
        party.serviceValid && party.hasParty && party.localIsHost &&
        party.memberCount == expectedMembers;
}

bool LocalStartPartyHasTwoHumans(unsigned form) {
    return LocalStartPartyHasHostAndHumans(form, 2u);
}

static bool ValidateStartSettings(void* form, const HostProfileFreezeInput& expected) {
    const auto& native = NativeLobbyStartBindings();
    lss::LastStandSettings current = {};
    lss::LastStandSettingsOrigins origins = {};
    unsigned revision = 0u;
    if (!expected.settings || !expected.origins ||
        !native.copySettings(&current, &revision, &origins) ||
        revision != expected.configuration_revision ||
        !SameFreezeSettings(current, *expected.settings) ||
        !SameFreezeOrigins(origins, *expected.origins) ||
        !native.editorsReady()) {
        return false;
    }
    if (current.game_mode == LSS_MODE_AI) {
        const unsigned openCount =
            (current.companions[0].kind == LSS_SLOT_OPEN ? 1u : 0u) +
            (current.companions[1].kind == LSS_SLOT_OPEN ? 1u : 0u);
        if (g_pendingOpenSync.arming) {
            if (g_pendingOpenSync.expectedMembers == 3u) {
                return openCount == 2u &&
                    LocalStartPartyHasHostAndHumans(reinterpret_cast<unsigned>(form), 3u);
            }
            return openCount == 1u &&
                LocalStartPartyHasHostAndHumans(reinterpret_cast<unsigned>(form), 2u);
        }
        return openCount == 0u;
    }
    return true;
}

bool CommitLocalSessionSnapshot(unsigned form, LssSessionStateV1* next,
                                const lss::LastStandSettings& settings,
                                const lss::LastStandSettingsOrigins& origins,
                                unsigned revision) {
    const auto& native = NativeLobbyStartBindings();
    if (!next || !next->generation) return false;
    if (next->global_mode == LSS_MODE_AI && (next->slots[0].kind == LSS_SLOT_AI_RANDOM ||
                                             next->slots[1].kind == LSS_SLOT_AI_RANDOM)) {
        unsigned allowed = 0u;
        if (!ReadLssPlayableRandomHeroes(form, &allowed)) {
            native.refusal = "random_hero_access_unavailable";
            return false;
        }
        if (!allowed) {
            native.refusal = "no_playable_random_heroes";
            return false;
        }
        next->validity = (next->validity & ~(LSS_RANDOM_HERO_ACCESS_MASK << LSS_RANDOM_HERO_ACCESS_SHIFT)) |
                         LSS_SNAPSHOT_RANDOM_HERO_ACCESS_KNOWN | (allowed << LSS_RANDOM_HERO_ACCESS_SHIFT);
    }
    if (!native.testEngine && lss::HasOfflineLastStandParty(*next) &&
        (!native.engineThread || GetCurrentThreadId() != native.engineThread ||
         !lss::dow2::PrepareNativeLocalLastStandProgression(native.imageBase, &OwnsOfflineMatchProgression,
             lss::dow2::NativeLastStandProgressionScope::EntireLocalMatch))) {
        native.refusal = "local_progression_isolation_unavailable";
        return false;
    }
    const HostProfileFreezeInput input = {
        static_cast<LssGlobalModeV1>(next->global_mode), next->generation - 1u,
        revision, &settings, &origins
    };
    const StartSettingsValidation validation = {
        reinterpret_cast<void*>(form), &ValidateStartSettings, &CaptureLocalHostPaint
    };
    const char* why = 0;
    if (native.session.CommitStart(next, input, validation, &why)) {
#if !defined(LSS_LOCAL_PLAY_ONLY)
        lvoi::NotifySessionChanged();
#endif
        return true;
    }
    native.refusal = why ? why : "host_bank_freeze_refused";
    return false;
}

void StartLogInvalidExplicitPaint(unsigned generation) {
    Log("START_STATE refused=invalid_explicit_paint generation=%u", generation);
}

void StartLogFrozen(const LssSessionStateV1& session) {
    Log("START_STATE frozen=1 phase=%u start_kind=%u global_mode=%u legacy_mode=%u generation=%u "
        "freeze_generation=%u validity=0x%X public_dispatch_suppressed=%u",
        session.phase, session.start_kind, session.global_mode, session.legacy_mode,
        session.generation, session.freeze_generation, session.validity,
        session.start_kind == LSS_START_LOCAL ? 1u : 0u);
}

bool BuildSessionCandidate(unsigned mode, LssGlobalModeV1 globalMode, LssStartKindV1 startKind,
                           LssSessionStateV1* next) {
    const auto& native = NativeLobbyStartBindings();
    if (mode >= kModeCount ||
        !native.session.PrepareStartCandidate(mode, globalMode, startKind, next)) return false;
    if (startKind == LSS_START_LOCAL && !native.fillSessionTuple(mode, next)) return false;
    if (startKind == LSS_START_VANILLA_SEARCH) next->validity |= LSS_SNAPSHOT_TUPLE_VALID;
    return true;
}

bool AiCompositionValid(const char* const kinds[2], const char** reason) {
    const auto& native = NativeLobbyStartBindings();
    if (reason) *reason = "slot_kind_invalid";
    if (!kinds || !kinds[0] || !kinds[1]) return false;
    unsigned values[2];
    for (unsigned i = 0u; i < 2u; ++i) {
        const LssSlotKindV1 kind = native.kindFromText(kinds[i]);
        if (kind == LSS_SLOT_UNKNOWN) return false;
        values[i] = kind;
    }
    return lss::AiCompositionValid(values[0], values[1], reason);
}

bool BuildAiSessionCandidate(unsigned mode, const char* const kinds[2],
                             LssSessionStateV1* next, const lss::LastStandSettings* settings,
                             const lss::LastStandSettingsOrigins* origins) {
    const auto& native = NativeLobbyStartBindings();
    if ((mode != 2u && mode != 3u) ||
        !native.session.PrepareStartCandidate(mode, LSS_MODE_AI, LSS_START_LOCAL, next)) return false;

    const char* reason = "slot_kind_invalid";
    if (!AiCompositionValid(kinds, &reason)) {
        native.compositionRejects++;
        native.refusal = reason;
        Log("LSS_UI COMPOSITION accepted=0 rejected=%s mode=%u generation=%u ai1_kind=%s "
            "ai2_kind=%s", reason, mode, next->generation,
            kinds && kinds[0] ? kinds[0] : "(invalid)", kinds && kinds[1] ? kinds[1] : "(invalid)");
        return false;
    }
    if (native.kindFromText(kinds[0]) == LSS_SLOT_OPEN ||
        native.kindFromText(kinds[1]) == LSS_SLOT_OPEN) {
        native.compositionRejects++;
        native.refusal = "open_slot_unjoined";
        Log("LSS_UI COMPOSITION accepted=0 rejected=open_slot_unjoined mode=%u generation=%u "
            "ai1_kind=%s ai2_kind=%s", mode, next->generation,
            kinds && kinds[0] ? kinds[0] : "(invalid)", kinds && kinds[1] ? kinds[1] : "(invalid)");
        return false;
    }
    const char* localKinds[2] = {kinds[0], kinds[1]};
    const bool tupleReady = settings && origins &&
        native.fillAiTuple(localKinds, next, *settings, *origins, true);
    if (!tupleReady) {
        native.compositionRejects++;
        native.refusal = "incomplete_or_invalid_tuple";
        Log("LSS_UI COMPOSITION accepted=0 rejected=incomplete_or_invalid_tuple mode=%u "
            "generation=%u ai1_kind=%s ai1_fields=0x%X ai2_kind=%s ai2_fields=0x%X "
            "tuple_valid=%u custom_complete=%u",
            mode, next->generation, SessionKindToken(next->slots[0].kind), next->slots[0].fields,
            SessionKindToken(next->slots[1].kind), next->slots[1].fields,
            (next->validity & LSS_SNAPSHOT_TUPLE_VALID) ? 1u : 0u,
            (next->validity & LSS_SNAPSHOT_CUSTOM_COMPLETE) ? 1u : 0u);
        return false;
    }
    Log("LSS_UI COMPOSITION accepted=1 mode=%u generation=%u ai1_kind=%s ai1_fields=0x%X "
        "ai2_kind=%s ai2_fields=0x%X tuple_valid=%u custom_complete=%u",
        mode, next->generation, SessionKindToken(next->slots[0].kind), next->slots[0].fields,
        SessionKindToken(next->slots[1].kind), next->slots[1].fields,
        (next->validity & LSS_SNAPSHOT_TUPLE_VALID) ? 1u : 0u,
        (next->validity & LSS_SNAPSHOT_CUSTOM_COMPLETE) ? 1u : 0u);
    return true;
}

bool LocalCandidateCanFreeze(const LssSessionStateV1* candidate,
                             unsigned customOriginSlotOverride) {
    const auto& native = NativeLobbyStartBindings();
    if (!candidate || candidate->phase != LSS_SESSION_EDITABLE ||
        candidate->start_kind != LSS_START_LOCAL ||
        (candidate->global_mode != LSS_MODE_SOLO && candidate->global_mode != LSS_MODE_AI)) return false;
    if (candidate->global_mode == LSS_MODE_AI) {
        const unsigned required = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL |
                                  LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR;
        for (unsigned i = 0u; i < 2u; ++i) {
            const LssSessionSlotV1* slot = &candidate->slots[i];
            if (slot->kind != LSS_SLOT_AI_CUSTOM) continue;
            if ((slot->fields & required) != required || slot->gear_count > 7u) return false;
            const unsigned settingsSlot =
                (i == 1u && candidate->slots[0].kind == LSS_SLOT_HUMAN &&
                 customOriginSlotOverride < 2u)
                    ? customOriginSlotOverride
                    : i;
            const int heroIndex = native.heroIndex(slot->hero);
            if (heroIndex < 0 ||
                !native.savedCustomLoadoutValid(settingsSlot, (unsigned)heroIndex, slot->level,
                                                slot->gear, slot->gear_count, 0)) return false;
        }
    }
    LssSessionStateV1 frozen = *candidate;
    frozen.phase = LSS_SESSION_FROZEN;
    return LssSessionAllowsLocalWritesV1(&frozen) != 0;
}

unsigned PendingTwoHumanOrigAiSlot() {
    return (g_pendingOpenSync.arming || g_pendingOpenSync.active)
        ? g_pendingOpenSync.origAiSlot
        : 0xFFFFFFFFu;
}

void ClearPendingHostOpenSync() {
    g_pendingOpenSync = { false, false, false, false, 0u, 0u, 0u, 0u, 0u, 0xFFFFFFFFu };
}

#if !defined(LSS_LOCAL_PLAY_ONLY)
static void RollbackAbortedOpenSyncStart(unsigned mode, unsigned frozenGeneration, const char* reason) {
    const auto& native = NativeLobbyStartBindings();
    const auto& ui = NativeLobbyStartDispatchBindings();
    LssSessionStateV1 fresh = {};
    fresh.abi_version = LSS_SESSION_STATE_ABI_V1;
    fresh.struct_size = sizeof(fresh);
    fresh.phase = LSS_SESSION_EDITABLE;
    fresh.start_kind = LSS_START_NONE;
    fresh.global_mode = LSS_MODE_AI;
    fresh.legacy_mode = mode;
    fresh.generation = frozenGeneration + 1u;
    fresh.freeze_generation = 0u;
    fresh.validity = LSS_SNAPSHOT_SELECTION_VALID;
    (void)native.session.PublishFreshLobby(&fresh);
    lvoi::NotifySessionChanged();
    ui.countdown.Close(reason);
    ui.setMatchHudGeneration(0u);
    ClearPendingHostOpenSync();
    Log("START_STATE open_sync_rollback=1 reason=%s generation=%u",
        reason ? reason : "unknown", fresh.generation);
}
#endif

void PollPendingHostOpenSync() {
#if !defined(LSS_LOCAL_PLAY_ONLY)
    if (!g_pendingOpenSync.active) return;
    const auto& native = NativeLobbyStartBindings();
    const auto status = lss::open_sync::HostOpenSyncStatus();
    if (!g_pendingOpenSync.acked) {
        if (status == lss::open_sync::HostSyncStatus::Acked) {
            const auto& ui = NativeLobbyStartDispatchBindings();
            g_pendingOpenSync.acked = true;
            ui.setMatchHudGeneration(g_pendingOpenSync.freezeGeneration);
            ui.countdown.Arm(g_pendingOpenSync.form, g_pendingOpenSync.freezeGeneration);
            if (CaptureLocalMapSetterInput(g_pendingOpenSync.form, g_pendingOpenSync.generation))
                TryLocalMapSetter("start");
            Log("START_STATE open_sync_acked=1 generation=%u freeze_generation=%u orig_ai_slot=%u",
                g_pendingOpenSync.generation, g_pendingOpenSync.freezeGeneration, g_pendingOpenSync.origAiSlot);
        } else if (status == lss::open_sync::HostSyncStatus::TimedOut ||
                   status == lss::open_sync::HostSyncStatus::Cancelled ||
                   status == lss::open_sync::HostSyncStatus::Idle) {
            RollbackAbortedOpenSyncStart(
                g_pendingOpenSync.mode, g_pendingOpenSync.generation,
                status == lss::open_sync::HostSyncStatus::TimedOut ? "open_sync_timeout" : "open_sync_cancelled");
        }
        return;
    }
    if (g_pendingOpenSync.matchLoadingStarted || native.testEngine || !native.imageBase) return;
    lss::dow2::NativeLastStandLobbyMovie lobby = {};
    unsigned char vis = 0u;
    const bool lobbyVisible =
        lss::dow2::ReadCurrentNativeLastStandLobbyMovie(native.imageBase, &lobby) &&
        reinterpret_cast<unsigned>(lobby.form) == g_pendingOpenSync.form &&
        lss::dow2::native_memory::ReadU8(lobby.movie + 0x1Cu, &vis) && vis == 1u;
    if (!lobbyVisible) {
        g_pendingOpenSync.matchLoadingStarted = true;
        return;
    }
    const unsigned wantMembers = (g_pendingOpenSync.expectedMembers >= 2u && g_pendingOpenSync.expectedMembers <= 3u)
        ? g_pendingOpenSync.expectedMembers
        : 2u;
    if (status != lss::open_sync::HostSyncStatus::Acked ||
        !LocalStartPartyHasHostAndHumans(g_pendingOpenSync.form, wantMembers)) {
        lss::open_sync::CancelHostOpenSync(native.imageBase);
        RollbackAbortedOpenSyncStart(
            g_pendingOpenSync.mode, g_pendingOpenSync.generation,
            "open_sync_guest_left_during_countdown");
    }
#endif
}

void EnsureGuestOpenMatchProgressionPrepared() {
#if !defined(LSS_LOCAL_PLAY_ONLY)
    const auto& native = NativeLobbyStartBindings();
    if (native.testEngine || !native.engineThread || GetCurrentThreadId() != native.engineThread ||
        !lss::open_sync::HasActiveGuestOpenSession()) {
        return;
    }
    if (lss::dow2::NativeLocalLastStandProgressionReady(
            native.imageBase, &OwnsOfflineMatchProgression,
            lss::dow2::NativeLastStandProgressionScope::EntireLocalMatch)) {
        return;
    }
    if (!lss::dow2::PrepareNativeLocalLastStandProgression(
            native.imageBase, &OwnsOfflineMatchProgression,
            lss::dow2::NativeLastStandProgressionScope::EntireLocalMatch)) {
        Log("OPEN_PARTY_SYNC guest_progression_isolation_unavailable=1");
    }
#endif
}

void SyncGuestOpenMatchArming(unsigned imageBase) {
#if defined(LSS_LOCAL_PLAY_ONLY)
    (void)imageBase;
#else
    (void)imageBase;
    static unsigned s_lastGuestMatchHudFreezeGen = 0u;
    const auto& native = NativeLobbyStartBindings();
    const auto& ui = NativeLobbyStartDispatchBindings();
    LssSessionStateV1 guestSession = {};
    if (lss::open_sync::HasActiveGuestOpenSession() &&
        lss::open_sync::ReadActiveGuestOpenSession(&guestSession) &&
        guestSession.phase == LSS_SESSION_FROZEN &&
        guestSession.freeze_generation != 0u) {
        EnsureGuestOpenMatchProgressionPrepared();
        if (s_lastGuestMatchHudFreezeGen != guestSession.freeze_generation) {
            ui.setMatchHudGeneration(guestSession.freeze_generation);
            s_lastGuestMatchHudFreezeGen = guestSession.freeze_generation;
        }
        return;
    }
    if (s_lastGuestMatchHudFreezeGen != 0u) {
        s_lastGuestMatchHudFreezeGen = 0u;
        if (!g_pendingOpenSync.active &&
            native.session.Current().phase != LSS_SESSION_FROZEN) {
            ui.setMatchHudGeneration(0u);
        }
    }
#endif
}

static bool CommitAndArmLocalStart(unsigned form, unsigned mode, LssSessionStateV1& candidate,
                                   const lss::LastStandSettings& settings,
                                   const lss::LastStandSettingsOrigins& origins, unsigned revision) {
    const auto& native = NativeLobbyStartBindings();
    const auto& ui = NativeLobbyStartDispatchBindings();
    ui.modeSelection.AdoptMode(mode);
    if (!CommitLocalSessionSnapshot(form, &candidate, settings, origins, revision)) return false;
#if !defined(LSS_LOCAL_PLAY_ONLY)
    if (!native.testEngine && native.imageBase) {
        lss::dow2::NativeLastStandPartySnapshot party = {};
        const int members =
            (lss::dow2::ReadNativeLastStandPartySnapshot(native.imageBase, &party) &&
             party.serviceValid && party.hasParty && party.memberCount >= 1u)
                ? static_cast<int>(party.memberCount)
                : 1;
        const bool isAi = (mode == 2u || mode == 3u);
        const bool isSolo = (mode == 4u);
        const bool isVanilla = (mode <= 1u);
        const int openSlots =
            isAi ? ((candidate.slots[0].kind == LSS_SLOT_OPEN ? 1 : 0) +
                    (candidate.slots[1].kind == LSS_SLOT_OPEN ? 1 : 0))
                 : 0;
        (void)lss::open_sync::EvaluateAndRotateSharedInviteLobby(
            isAi, isSolo, isVanilla, members, openSlots, true, native.imageBase);
    }
#else
    (void)native;
#endif

    ui.setMatchHudGeneration(candidate.freeze_generation);
    if (candidate.slots[0].kind == LSS_SLOT_HUMAN || candidate.slots[1].kind == LSS_SLOT_HUMAN) {
        ui.countdown.Arm(form, candidate.freeze_generation);
    }
    Log("START_STATE local=1 public_dispatch_suppressed=1 mode=%u", mode);
    LogSessionTuple("start", 0u, 0u, &candidate);
    // Capture the selection while the lobby and its map vector still belong to this Start.
    // The tick retries pending native readiness using the same frozen generation.
    if (CaptureLocalMapSetterInput(form, candidate.generation)) TryLocalMapSetter("start");
    return true;
}

static bool BuildTwoHumanAiCandidate(unsigned mode, const char* const kinds[2], unsigned origAiSlot,
                                     LssSessionStateV1* candidate,
                                     const lss::LastStandSettings& settings,
                                     const lss::LastStandSettingsOrigins& origins) {
    const auto& native = NativeLobbyStartBindings();
    if (!candidate || origAiSlot >= 2u || (mode != 2u && mode != 3u)) return false;
    LssSessionStateV1 temp = {};
    if (!native.session.PrepareStartCandidate(mode, LSS_MODE_AI, LSS_START_LOCAL, &temp)) return false;

    const LssSlotKindV1 kind0 = kinds ? native.kindFromText(kinds[0]) : LSS_SLOT_UNKNOWN;
    const LssSlotKindV1 kind1 = kinds ? native.kindFromText(kinds[1]) : LSS_SLOT_UNKNOWN;
    const char* reason = "slot_kind_invalid";
    if (!lss::AiStartCompositionValid(kind0, kind1, 2u, &reason)) {
        native.compositionRejects++;
        native.refusal = reason;
        Log("LSS_UI COMPOSITION accepted=0 rejected=%s mode=%u generation=%u ai1_kind=%s "
            "ai2_kind=%s", reason, mode, temp.generation,
            kinds && kinds[0] ? kinds[0] : "(invalid)", kinds && kinds[1] ? kinds[1] : "(invalid)");
        return false;
    }

    const char* localKinds[2] = {kinds[0], kinds[1]};
    for (auto& kind : localKinds)
        if (native.kindFromText(kind) == LSS_SLOT_OPEN) kind = "EMPTY";
    const bool tupleReady = native.fillAiTuple(localKinds, &temp, settings, origins, true);
    if (!tupleReady) {
        native.compositionRejects++;
        native.refusal = "incomplete_or_invalid_tuple";
        Log("LSS_UI COMPOSITION accepted=0 rejected=incomplete_or_invalid_tuple mode=%u "
            "generation=%u ai1_kind=%s ai1_fields=0x%X ai2_kind=%s ai2_fields=0x%X "
            "tuple_valid=%u custom_complete=%u",
            mode, temp.generation, SessionKindToken(temp.slots[0].kind), temp.slots[0].fields,
            SessionKindToken(temp.slots[1].kind), temp.slots[1].fields,
            (temp.validity & LSS_SNAPSHOT_TUPLE_VALID) ? 1u : 0u,
            (temp.validity & LSS_SNAPSHOT_CUSTOM_COMPLETE) ? 1u : 0u);
        return false;
    }

    *candidate = temp;
    memset(&candidate->slots[0], 0, sizeof(candidate->slots[0]));
    candidate->slots[0].kind = LSS_SLOT_HUMAN;
    candidate->slots[0].fields = LSS_SLOT_HAS_KIND;
    candidate->slots[1] = temp.slots[origAiSlot];
    candidate->validity &= ~LSS_SNAPSHOT_CUSTOM_COMPLETE;
    if (candidate->slots[1].kind == LSS_SLOT_AI_CUSTOM &&
        (temp.validity & LSS_SNAPSHOT_CUSTOM_COMPLETE) != 0u) {
        candidate->validity |= LSS_SNAPSHOT_CUSTOM_COMPLETE;
    }
    Log("LSS_UI COMPOSITION accepted=1 mode=%u generation=%u ai1_kind=%s ai1_fields=0x%X "
        "ai2_kind=%s ai2_fields=0x%X tuple_valid=%u custom_complete=%u",
        mode, candidate->generation, SessionKindToken(candidate->slots[0].kind),
        candidate->slots[0].fields, SessionKindToken(candidate->slots[1].kind),
        candidate->slots[1].fields,
        (candidate->validity & LSS_SNAPSHOT_TUPLE_VALID) ? 1u : 0u,
        (candidate->validity & LSS_SNAPSHOT_CUSTOM_COMPLETE) ? 1u : 0u);
    return true;
}

static bool BuildThreeHumanAiCandidate(unsigned mode, LssSessionStateV1* candidate) {
    const auto& native = NativeLobbyStartBindings();
    if (!candidate || (mode != 2u && mode != 3u)) return false;
    LssSessionStateV1 temp = {};
    if (!native.session.PrepareStartCandidate(mode, LSS_MODE_AI, LSS_START_LOCAL, &temp)) return false;

    *candidate = temp;
    memset(candidate->slots, 0, sizeof(candidate->slots));
    for (unsigned s = 0u; s < 2u; ++s) {
        candidate->slots[s].kind = LSS_SLOT_HUMAN;
        candidate->slots[s].fields = LSS_SLOT_HAS_KIND;
    }
    candidate->validity &= ~LSS_SNAPSHOT_CUSTOM_COMPLETE;
    candidate->validity |= LSS_SNAPSHOT_TUPLE_VALID;
    Log("LSS_UI COMPOSITION accepted=1 mode=%u generation=%u ai1_kind=HUMAN ai2_kind=HUMAN "
        "tuple_valid=1 custom_complete=0",
        mode, candidate->generation);
    return true;
}

static bool StoredStartSlotMatches(const lss::CompanionSettings& saved, LssSlotKindV1 kind,
                                   unsigned selectedLevel) {
    return saved.kind == kind &&
        (lss::IsVacantCompanionKind(kind) || lss::CompanionLobbyLevel(saved, kind) == selectedLevel);
}

static unsigned DispatchThreeHumanOpenAiStart(unsigned form, unsigned mode, const char* const slotKinds[2],
                                              const unsigned slotLevels[2],
                                              const lss::LastStandSettings& startSettings,
                                              unsigned settingsRevision) {
    const auto& native = NativeLobbyStartBindings();
#if defined(LSS_LOCAL_PLAY_ONLY)
    (void)form;
    (void)slotKinds;
    (void)slotLevels;
    (void)startSettings;
    (void)settingsRevision;
    native.refusal = "open_party_sync_unavailable";
    Log("START_STATE refused=%s mode=%u generation=%u", native.refusal, mode,
        native.session.Current().generation + 1u);
    return 0u;
#else
    const auto& ui = NativeLobbyStartDispatchBindings();
    LssSessionStateV1 candidate;
    if (!BuildThreeHumanAiCandidate(mode, &candidate)) {
        Log("START_STATE refused=invalid_ai_composition mode=%u generation=%u reason=%s",
            mode, native.session.Current().generation + 1u, native.refusal);
        return 0u;
    }
    if (!LocalCandidateCanFreeze(&candidate, 0xFFFFFFFFu)) {
        native.compositionRejects++;
        Log("START_STATE refused=invalid_snapshot mode=%u generation=%u", mode,
            candidate.generation);
        return 0u;
    }
    if (NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive()) return 0u;
    const lss::SettingsStatus settingsStatus = CommitUnifiedSettings(startSettings, settingsRevision);
    if (settingsStatus != lss::CONFIG_OK) {
        native.refusal = UnifiedSettingsReason(settingsStatus);
        Log("START_STATE refused=configuration_commit reason=%s", native.refusal);
        return 0u;
    }
    if (NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive()) return 0u;
    lss::LastStandSettings committedSettings = {};
    lss::LastStandSettingsOrigins committedOrigins = {};
    unsigned committedRevision = 0u;
    if (!native.copySettings(&committedSettings, &committedRevision, &committedOrigins) ||
        committedSettings.game_mode != LSS_MODE_AI) {
        native.refusal = "configuration_owner_or_mode_unavailable";
        return 0u;
    }
    for (unsigned slot = 0u; slot < 2u; ++slot) {
        if (!StoredStartSlotMatches(committedSettings.companions[slot],
                                   native.kindFromText(slotKinds[slot]), slotLevels[slot])) {
            native.refusal = "committed_companion_tuple_changed";
            return 0u;
        }
    }
    g_pendingOpenSync = { true, true, false, false, 3u, form, mode, candidate.generation, candidate.generation, 0u };
    ui.modeSelection.AdoptMode(mode);
    const bool committed = CommitLocalSessionSnapshot(
        form, &candidate, committedSettings, committedOrigins, committedRevision);
    g_pendingOpenSync.arming = false;
    if (!committed) {
        ClearPendingHostOpenSync();
        Log("START_STATE refused=commit_after_validated_three_human_candidate mode=%u generation=%u",
            mode, candidate.generation);
        return 0u;
    }
    g_pendingOpenSync.freezeGeneration = candidate.freeze_generation;

    lss::dow2::NativeLastStandPartySnapshot party = {};
    if (!lss::dow2::ReadNativeLastStandPartySnapshot(native.imageBase, &party) ||
        !party.serviceValid || !party.hasParty || !party.localIsHost ||
        party.memberCount != 3u) {
        RollbackAbortedOpenSyncStart(mode, candidate.generation, "open_sync_three_human_party_missing");
        return 0u;
    }

    unsigned hostHeroIndex = 0u;
    if (!ReadNativeLocalHostHeroIndex(native.imageBase, &hostHeroIndex) ||
        hostHeroIndex >= lss::kHeroCount) {
        RollbackAbortedOpenSyncStart(mode, candidate.generation, "open_sync_host_hero_unavailable");
        return 0u;
    }

    LssFrozenHostProfileBankV1 hostBank = {};
    const bool hasHostBank =
        (LssQueryFrozenHostProfileBankV1(&hostBank, sizeof(hostBank)) ==
         LSS_FROZEN_HOST_QUERY_AVAILABLE);
    lss::LocalHostPaint hostPaint = {};
    const bool hasHostPaint = ReadFrozenLocalHostPaint(candidate, &hostPaint);

    lss::open_sync::SyncSnapshotV3Payload v3Payload = {};
    v3Payload.session = candidate;
    v3Payload.origAiSlot = 0u;
    v3Payload.guestCount = 2u;

    v3Payload.hostSlot.occupied = 1u;
    v3Payload.hostSlot.worldSlot = 1u;
    v3Payload.hostSlot.heroIndex = static_cast<uint8_t>(hostHeroIndex);
    v3Payload.hostSlot.uidLo = party.members[0].uidLo;
    v3Payload.hostSlot.uidHi = party.members[0].uidHi;
    if (hasHostBank &&
        hostBank.profiles[1][hostHeroIndex].state == LSS_FROZEN_HOST_ENTRY_VALID) {
        const LssFrozenHostProfileV1& hp = hostBank.profiles[1][hostHeroIndex].profile;
        v3Payload.hostSlot.revision = hostBank.configuration_revision;
        v3Payload.hostSlot.level = (hp.level >= 1u && hp.level <= 20u)
            ? static_cast<uint8_t>(hp.level) : 1u;
        v3Payload.hostSlot.gearCount = (hp.gear_count <= LSS_FROZEN_HOST_GEAR_MAX)
            ? static_cast<uint8_t>(hp.gear_count) : 0u;
        v3Payload.hostSlot.hasCells = hp.has_cells ? 1u : 0u;
        for (unsigned i = 0u; i < v3Payload.hostSlot.gearCount; ++i) {
            v3Payload.hostSlot.items[i].itemId = hp.gear[i];
            v3Payload.hostSlot.items[i].cellIndex =
                static_cast<uint8_t>(hp.has_cells ? hp.cells[i] : 0u);
        }
    } else {
        v3Payload.hostSlot.level = 1u;
        v3Payload.hostSlot.gearCount = 0u;
        v3Payload.hostSlot.hasCells = 0u;
    }
    if (hasHostPaint && lss::open_sync::ValidateFrozenHostPaintPayload(hostPaint)) {
        v3Payload.hostSlot.hasPaint = 1u;
        lstrcpynA(v3Payload.hostSlot.chapterKey, hostPaint.chapter_key,
                  sizeof(v3Payload.hostSlot.chapterKey));
        v3Payload.hostSlot.palette = hostPaint.palette;
    }

    for (unsigned g = 0u; g < 2u; ++g) {
        lss::open_sync::PeerAiProfileSnapshot gp = {};
        bool gpEditing = false;
        if (!lss::open_sync::ReadOpenSyncRemoteGuestLobbyProfileAt(g, &gp, &gpEditing) ||
            gpEditing || !gp.valid) {
            RollbackAbortedOpenSyncStart(
                mode, candidate.generation,
                gpEditing ? "open_sync_guest_editing"
                          : "open_sync_guest_profile_unavailable");
            return 0u;
        }
        if (!gp.hasSelectedHero || gp.selectedHeroIndex >= lss::kHeroCount) {
            RollbackAbortedOpenSyncStart(mode, candidate.generation,
                                         "open_sync_human_heroes_unavailable");
            return 0u;
        }
        lss::open_sync::CompactPeerSlot& dst = v3Payload.guestSlots[g];
        const lss::open_sync::PeerAiProfileEntry& ge = gp.heroes[gp.selectedHeroIndex];
        if (ge.valid &&
            lss::open_sync::FillCompactPeerSlotFromLobbyProfile(
                static_cast<uint8_t>(2u + g),
                party.members[1u + g].uidLo, party.members[1u + g].uidHi,
                gp, &dst)) {
            // Populated via shared builder.
        } else {
            dst.occupied = 1u;
            dst.worldSlot = static_cast<uint8_t>(2u + g);
            dst.heroIndex = gp.selectedHeroIndex;
            dst.level = 1u;
            dst.gearCount = 0u;
            dst.hasCells = 0u;
            dst.uidLo = party.members[1u + g].uidLo;
            dst.uidHi = party.members[1u + g].uidHi;
            dst.revision = gp.revision;
            if (gp.hasPaint && lss::open_sync::ValidateFrozenHostPaintPayload(gp.paint)) {
                dst.hasPaint = 1u;
                lstrcpynA(dst.chapterKey, gp.paint.chapter_key,
                          sizeof(dst.chapterKey));
                dst.palette = gp.paint.palette;
            }
        }
    }
    if (!lss::open_sync::BeginHostOpenSyncV3(native.imageBase, v3Payload)) {
        RollbackAbortedOpenSyncStart(mode, candidate.generation, "open_sync_begin_v3_failed");
        return 0u;
    }
    (void)lss::open_sync::EvaluateAndRotateSharedInviteLobby(
        true, false, false, 3, 0, true, native.imageBase);
    Log("START_STATE local=1 three_human_open=1 waiting_ack=1 mode=%u generation=%u",
        mode, candidate.generation);
    return 0u;
#endif
}

unsigned DispatchLobbyStart(unsigned form) {
    const auto& native = NativeLobbyStartBindings();
    const auto& ui = NativeLobbyStartDispatchBindings();
    if (NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive()) return 0u;
    if (!ui.companionControlsIdle()) {
        Log("START_STATE refused=companion_editor_active form=0x%08X", form);
        return 0u;
    }
    if (ui.inventoryBackDiagnosticHold) {
        Log("START_STATE refused=stock_back_diagnostic_hold form=0x%08X save_and_start=held",
            form);
        return 0u;
    }
    if (ui.lobbyVisibilityDiagnosticHold) {
        Log("START_STATE refused=diagnostic_lobby_visibility_hold form=0x%08X "
            "save_and_start=held",
            form);
        return 0u;
    }
    if (!form || !ReadableRange(form, 4u) || *(const unsigned*)form != FormVtableExpected()) {
        Log("START_STATE refused=invalid_start_form form=0x%08X", form);
        return 0u;
    }
    if (ui.modeControlIndex != 1u) {
        Log("START_STATE refused=global_index_not_reserved dd_index=%u expected=1", ui.modeControlIndex);
        return 0u;
    }
    if (native.session.Current().phase == LSS_SESSION_FROZEN) {
        Log("START_STATE refused=repeated phase=FROZEN generation=%u", native.session.Current().generation);
        return 0u;
    }
    // A refused repeated Start must not disarm its already committed session.
    if (native.session.Current().phase == LSS_SESSION_EDITABLE)
        ui.setMatchHudGeneration(0u);
    unsigned mode = ui.modeSelection.Mode();
    if (ui.modeSelection.PopulatedForm() == form && ui.modeSelection.PopulateAl() == 1) {
        if (ui.modeSelection.WrittenItem() < 0) {
            Log("START_STATE refused=mode_control_not_mirrored form=0x%08X", form);
            return 0u;
        }
        const unsigned item = CallGetSelection(form);
        if (NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive()) return 0u;
        if (!LegacyModeFromGlobalItem(item, &mode)) {
            Log("START_STATE refused=invalid_selection item=%u", item);
            return 0u;
        }
    } else if (mode >= 2u) {
        Log("START_STATE refused=mode_control_not_populated form=0x%08X populated=0x%08X al=%d",
            form, ui.modeSelection.PopulatedForm(), ui.modeSelection.PopulateAl());
        return 0u;
    }
    if (mode >= kModeCount) {
        Log("START_STATE refused=invalid_mode mode=%u", mode);
        return 0u;
    }
    // The control can change before its 200 ms editable snapshot catches up. Never
    // reinterpret a known AI session as VANILLA/SOLO while either owner witness says AI.
    // An unreadable snapshot is likewise insufficient authority for a non-AI Start.
    if (mode <= 1u || mode == 4u) {
        LssSessionStateV1 startState = {};
        if (!ReadSessionSnapshot(&startState) ||
            startState.abi_version != LSS_SESSION_STATE_ABI_V1 ||
            startState.struct_size < sizeof(startState) ||
            startState.phase != LSS_SESSION_EDITABLE || startState.start_kind != LSS_START_NONE) {
            Log("START_STATE refused=non_ai_snapshot_unavailable form=0x%08X", form);
            return 0u;
        }
        if (ui.modeSelection.Mode() == 2u || ui.modeSelection.Mode() == 3u || startState.global_mode == LSS_MODE_AI) {
            Log("START_STATE refused=non_ai_known_ai_mismatch form=0x%08X mode=%u "
                "legacy_mode=%u snapshot_mode=%u", form, mode, ui.modeSelection.Mode(), startState.global_mode);
            return 0u;
        }
        if (mode <= 1u) {
            // The native search must start with every presentation owner in VANILLA.
            lss::LastStandSettings settings = {};
            unsigned revision = 0u;
            lss::ConfigurationService* const owner = ui.configuration;
            LssSessionStateV1 confirmed = {};
            const unsigned item = GlobalItemFromLegacyMode(mode);
            if (!owner || ui.modeSelection.Mode() > 1u || !startState.generation ||
                startState.freeze_generation != 0u || !(startState.validity & LSS_SNAPSHOT_SELECTION_VALID) ||
                startState.global_mode != LSS_MODE_VANILLA || startState.legacy_mode > 1u ||
                !native.copySettings(&settings, &revision, nullptr) || settings.game_mode != LSS_MODE_VANILLA ||
                !form || !ReadableRange(form, 4u) || *(const unsigned*)form != FormVtableExpected() ||
                ui.modeSelection.PopulatedForm() != form || ui.modeSelection.PopulateAl() != 1 ||
                ui.modeSelection.WrittenItem() != (int)item || CallGetSelection(form) != item ||
                NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive() ||
                !ReadSessionSnapshot(&confirmed) ||
                memcmp(&confirmed, &startState, sizeof(confirmed)) != 0 ||
                ui.modeSelection.Mode() > 1u || ui.modeSelection.PopulatedForm() != form ||
                ui.modeSelection.PopulateAl() != 1 || ui.modeSelection.WrittenItem() != (int)item ||
                ui.configuration != owner || ui.configurationBusy ||
                owner->revision() != revision || owner->snapshot().game_mode != LSS_MODE_VANILLA) {
                Log("START_STATE refused=vanilla_owners_not_synchronized form=0x%08X", form);
                return 0u;
            }
        }
    }
    if (mode <= 1u) {
        if (NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive()) return 0u;
        if (native.testEngine && ui.testStartSpiesEnabled) return ui.testNativeStart(form);
#if defined(LSS_LOCAL_PLAY_ONLY)
        return 0u;
#else
        typedef unsigned (__stdcall *NativeStartSearchFn)(unsigned);
        lvoi::NotifySearchDispatch(mode);
        if (!native.testEngine && native.imageBase) {
            lss::dow2::NativeLastStandPartySnapshot party = {};
            const int members =
                (lss::dow2::ReadNativeLastStandPartySnapshot(native.imageBase, &party) &&
                 party.serviceValid && party.hasParty && party.memberCount >= 1u)
                    ? static_cast<int>(party.memberCount)
                    : 1;
            (void)lss::open_sync::EvaluateAndRotateSharedInviteLobby(
                false, false, true, members, 0, true, native.imageBase);
        }
        NativeStartSearchFn nativeStart = (NativeStartSearchFn)(ULONG_PTR)(0x0047934Au + (native.imageBase - kImageBase));
        return nativeStart ? nativeStart(form) : 0u;
#endif
    }
    if (!lss::runtime::LastStandGameplayAdmissionOpen()) {
        native.refusal = "runtime_not_ready";
        return 0u;
    }
    if (mode == 2u || mode == 3u) {
        const char* slotKinds[2] = { 0, 0 };
        for (unsigned slot = 0u; slot < 2u; ++slot) {
            const unsigned index = 2u + slot;
            if (!ui.companionSlots.PopulatedFor(form, slot)) {
                Log("LSS_UI SLOT_READ refused=control_not_populated slot=%u dd_index=%u "
                    "form=0x%08X populated_form=0x%08X populate_al=%d generation=%u",
                    slot + 1u, index, form, ui.companionSlots.Status(slot).populatedForm,
                    ui.companionSlots.Status(slot).populateAl,
                    native.session.Current().generation + 1u);
                return 0u;
            }
            const unsigned item = CallGetSelectionAt(form, index);
            if (NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive()) return 0u;
            ui.slotReads++;
            SlotDiagRememberSelection(form, slot, "explicit_start", item, true);
            if (item == 0xFFFFFFFFu || item == 0u || item > kSlotItemMaxIndex) {
                Log("LSS_UI SLOT_READ refused=invalid_selection slot=%u dd_index=%u item=%u "
                    "generation=%u", slot + 1u, index, item, native.session.Current().generation + 1u);
                return 0u;
            }
            slotKinds[slot] = item == 1u ? "AI_RANDOM" : (item == 2u ? "AI_CUSTOM" : (item == 3u ? "EMPTY" : "OPEN"));
            Log("LSS_UI SLOT_READ slot=%u dd_index=%u item=%u kind=%s form=0x%08X "
                "generation=%u source=explicit_start",
                slot + 1u, index, item, slotKinds[slot], form, native.session.Current().generation + 1u);
        }
        unsigned joinedHumans = 1u;
        if (!native.testEngine) {
            lss::dow2::NativeLastStandPartySnapshot party = {};
            if (lss::dow2::ReadNativeLastStandPartySnapshot(native.imageBase, &party) &&
                party.serviceValid && party.hasParty) {
                if (!party.localIsHost) {
                    native.refusal = "non_host_cannot_start";
                    Log("START_STATE refused=%s mode=%u generation=%u",
                        native.refusal, mode, native.session.Current().generation + 1u);
                    return 0u;
                }
                joinedHumans = party.memberCount;
            }
        }
        const LssSlotKindV1 kind0 = native.kindFromText(slotKinds[0]);
        const LssSlotKindV1 kind1 = native.kindFromText(slotKinds[1]);
        const char* compositionWhy = "slot_kind_invalid";
        if (!lss::AiStartCompositionValid(kind0, kind1, joinedHumans, &compositionWhy)) {
            native.compositionRejects++;
            native.refusal = compositionWhy;
            Log("START_STATE refused=invalid_ai_composition mode=%u generation=%u humans=%u reason=%s",
                mode, native.session.Current().generation + 1u, joinedHumans, compositionWhy);
            return 0u;
        }
        const bool openSlot = (kind0 == LSS_SLOT_OPEN || kind1 == LSS_SLOT_OPEN);
        if (joinedHumans == 1u && openSlot && !LocalStartPartyHasOnlyHost(form)) {
            native.refusal = "open_slot_host_only_required";
            Log("START_STATE refused=%s generation=%u", native.refusal, native.session.Current().generation + 1u);
            return 0u;
        }
        if (joinedHumans >= 2u && joinedHumans <= 3u) {
#if defined(LSS_LOCAL_PLAY_ONLY)
            native.refusal = "open_party_sync_unavailable";
            Log("START_STATE refused=%s generation=%u", native.refusal, native.session.Current().generation + 1u);
            return 0u;
#else
            if (!lss::open_sync::IsOpenPartySyncInstalled()) {
                native.refusal = "open_party_sync_unavailable";
                Log("START_STATE refused=%s generation=%u", native.refusal, native.session.Current().generation + 1u);
                return 0u;
            }
            if (!LocalStartPartyHasHostAndHumans(form, joinedHumans)) {
                native.refusal = joinedHumans == 3u
                    ? "open_slot_three_human_host_required"
                    : "open_slot_two_human_host_required";
                Log("START_STATE refused=%s generation=%u", native.refusal, native.session.Current().generation + 1u);
                return 0u;
            }
            lss::GuestModCompatStatus guestCompats[lss::open_sync::kMaxSyncedGuests] = {};
            bool guestEditing[lss::open_sync::kMaxSyncedGuests] = {};
            unsigned compatCount = 0u;
            lss::open_sync::QueryHostGuestModCompatList(guestCompats, guestEditing, &compatCount);
            const char* compatWhy = "guest_mod_checking";
            if (lss::ClassifyAiStartBlock(kind0, kind1, joinedHumans,
                                          guestCompats, guestEditing, compatCount, &compatWhy) !=
                lss::AiStartBlockReason::None) {
                native.compositionRejects++;
                native.refusal = compatWhy;
                Log("START_STATE refused=guest_compat_blocked mode=%u humans=%u generation=%u reason=%s",
                    mode, joinedHumans, native.session.Current().generation + 1u, compatWhy);
                return 0u;
            }
#endif
        }
        unsigned slotLevels[2] = { 0u, 0u };
        for (unsigned slot = 0u; slot < 2u; ++slot) {
            const unsigned index = 4u + slot;
            if (!LevelControlPopulatedFor(form, slot)) {
                const LevelControlStatus status = ReadLevelControlStatus(slot);
                Log("LSS_UI SLOT_LEVEL_READ refused=control_not_populated slot=%u dd_index=%u "
                    "form=0x%08X populated_form=0x%08X populate_al=%d generation=%u",
                    slot + 1u, index, form, status.populatedForm,
                    status.populateAl, native.session.Current().generation + 1u);
                return 0u;
            }
            const unsigned item = CallGetSelectionAt(form, index);
            if (NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive()) return 0u;
            if (!SlotLevelFromItem(item, &slotLevels[slot])) {
                Log("LSS_UI SLOT_LEVEL_READ refused=invalid_selection slot=%u dd_index=%u item=%u "
                    "generation=%u", slot + 1u, index, item,
                    native.session.Current().generation + 1u);
                return 0u;
            }
            Log("LSS_UI SLOT_LEVEL_READ slot=%u dd_index=%u level=%u form=0x%08X "
                "generation=%u source=explicit_start",
                slot + 1u, index, slotLevels[slot], form, native.session.Current().generation + 1u);
        }
        if (NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive()) return 0u;
        lss::LastStandSettings startSettings;
        lss::LastStandSettingsOrigins startOrigins;
        unsigned settingsRevision = 0u;
        if (!native.copySettings(&startSettings, &settingsRevision, &startOrigins)) {
            native.refusal = "configuration_owner_unavailable";
            return 0u;
        }
        startSettings.game_mode = LSS_MODE_AI;
        for (unsigned slot = 0u; slot < 2u; ++slot) {
            const LssSlotKindV1 kind = native.kindFromText(slotKinds[slot]);
            if (kind == LSS_SLOT_UNKNOWN) return 0u;
            if (kind == LSS_SLOT_AI_CUSTOM &&
                !CustomCompanionLevelAccepted(startSettings, startOrigins, slot, slotLevels[slot])) {
                native.refusal = "custom_level_not_accepted";
                Log("START_STATE refused=custom_level_not_accepted slot=%u selected=%u stored=%u",
                    slot + 1u, slotLevels[slot], startSettings.companions[slot].level);
                return 0u;
            }
            startSettings.companions[slot].kind = kind;
            if (kind == LSS_SLOT_AI_RANDOM)
                startSettings.companions[slot].random_level = slotLevels[slot];
        }
        if (joinedHumans == 2u) {
            const unsigned origAiSlot = (kind0 == LSS_SLOT_OPEN) ? 1u : 0u;
            LssSessionStateV1 candidate;
            if (!BuildTwoHumanAiCandidate(mode, slotKinds, origAiSlot, &candidate, startSettings, startOrigins)) {
                Log("START_STATE refused=invalid_ai_composition mode=%u generation=%u reason=%s",
                    mode, native.session.Current().generation + 1u, native.refusal);
                return 0u;
            }
            if (!LocalCandidateCanFreeze(&candidate, origAiSlot)) {
                native.compositionRejects++;
                Log("LSS_UI COMPOSITION accepted=0 rejected=local_freeze_gate mode=%u generation=%u "
                    "ai1_kind=%s ai2_kind=%s validity=0x%X",
                    mode, candidate.generation, slotKinds[0], slotKinds[1], candidate.validity);
                Log("START_STATE refused=invalid_snapshot mode=%u generation=%u", mode,
                    candidate.generation);
                return 0u;
            }
            if (NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive()) return 0u;
            const lss::SettingsStatus settingsStatus = CommitUnifiedSettings(startSettings, settingsRevision);
            if (settingsStatus != lss::CONFIG_OK) {
                native.refusal = UnifiedSettingsReason(settingsStatus);
                Log("START_STATE refused=configuration_commit reason=%s", native.refusal);
                return 0u;
            }
            if (NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive()) return 0u;
            lss::LastStandSettings committedSettings = {};
            lss::LastStandSettingsOrigins committedOrigins = {};
            unsigned committedRevision = 0u;
            if (!native.copySettings(&committedSettings, &committedRevision, &committedOrigins) ||
                committedSettings.game_mode != LSS_MODE_AI) {
                native.refusal = "configuration_owner_or_mode_unavailable";
                return 0u;
            }
            for (unsigned slot = 0u; slot < 2u; ++slot) {
                if (!StoredStartSlotMatches(committedSettings.companions[slot],
                                           native.kindFromText(slotKinds[slot]), slotLevels[slot])) {
                    native.refusal = "committed_companion_tuple_changed";
                    return 0u;
                }
            }
            LssSessionStateV1 committedCandidate = {};
            if (!BuildTwoHumanAiCandidate(mode, slotKinds, origAiSlot, &committedCandidate,
                                          committedSettings, committedOrigins) ||
                memcmp(&candidate, &committedCandidate, sizeof(candidate)) != 0) {
                native.refusal = "committed_session_tuple_changed";
                return 0u;
            }
#if !defined(LSS_LOCAL_PLAY_ONLY)
            const bool promotedCells = (origAiSlot == 0u && candidate.slots[1].kind == LSS_SLOT_AI_CUSTOM);
            if (promotedCells) PromoteAiCustomGearCells(0u, 1u);
            g_pendingOpenSync = { true, true, false, false, 2u, form, mode, candidate.generation, candidate.generation, origAiSlot };
            ui.modeSelection.AdoptMode(mode);
            const bool committed = CommitLocalSessionSnapshot(
                form, &candidate, committedSettings, committedOrigins, committedRevision);
            g_pendingOpenSync.arming = false;
            if (!committed) {
                if (promotedCells) PromoteAiCustomGearCells(1u, 0u);
                ClearPendingHostOpenSync();
                Log("START_STATE refused=commit_after_validated_two_human_candidate mode=%u generation=%u",
                    mode, candidate.generation);
                return 0u;
            }
            g_pendingOpenSync.freezeGeneration = candidate.freeze_generation;
            lss::open_sync::SyncSnapshotPayload payload = {};
            payload.session = candidate;
            payload.origAiSlot = origAiSlot;
            if (candidate.slots[1].kind == LSS_SLOT_AI_CUSTOM) {
                if (LssQueryFrozenAiPaintV1(3u, &payload.customPaint, sizeof(payload.customPaint)) != 1) {
                    RollbackAbortedOpenSyncStart(mode, candidate.generation, "open_sync_custom_paint_unavailable");
                    return 0u;
                }
                payload.hasCustomPaint = true;
            }
            if (candidate.slots[1].kind == LSS_SLOT_AI_RANDOM) {
                bool allRandomOk = true;
                for (unsigned h = 0u; h < LSS_FROZEN_RANDOM_HERO_COUNT; ++h) {
                    if (LssQueryFrozenRandomPaintV1(3u, h, &payload.randomPaints[h], sizeof(payload.randomPaints[h])) != 1) {
                        Log("START_STATE open_sync_random_paint_unavailable=1 world_slot=3 hero=%u generation=%u",
                            h, candidate.generation);
                        allRandomOk = false;
                        break;
                    }
                }
                payload.hasRandomPaint = allRandomOk;
            }
            payload.hasHostBank =
                (LssQueryFrozenHostProfileBankV1(&payload.hostBank, sizeof(payload.hostBank)) ==
                 LSS_FROZEN_HOST_QUERY_AVAILABLE);
            payload.hasHostPaint = ReadFrozenLocalHostPaint(candidate, &payload.hostPaint);
            unsigned hostHeroIndex = 0u;
            lss::open_sync::PeerAiProfileSnapshot guestProfile = {};
            bool guestEditing = false;
            if (!lss::open_sync::ReadOpenSyncRemoteGuestLobbyProfile(&guestProfile, &guestEditing) ||
                guestEditing || !guestProfile.valid) {
                RollbackAbortedOpenSyncStart(
                    mode, candidate.generation,
                    guestEditing ? "open_sync_guest_editing"
                                 : "open_sync_guest_profile_unavailable");
                return 0u;
            }
            if (!ReadNativeLocalHostHeroIndex(native.imageBase, &hostHeroIndex) ||
                !guestProfile.hasSelectedHero ||
                guestProfile.selectedHeroIndex >= lss::kHeroCount) {
                RollbackAbortedOpenSyncStart(mode, candidate.generation,
                                             "open_sync_human_heroes_unavailable");
                return 0u;
            }
            payload.hasHumanHeroes = true;
            payload.hostHeroIndex = static_cast<uint8_t>(hostHeroIndex);
            payload.guestHeroIndex = guestProfile.selectedHeroIndex;
            payload.hasGuestBank = lss::open_sync::BuildFrozenGuestBankFromLobbyProfile(
                candidate, guestProfile, &payload.guestBank);
            if (!payload.hasGuestBank) {
                RollbackAbortedOpenSyncStart(mode, candidate.generation,
                                             "open_sync_guest_bank_invalid");
                return 0u;
            }
            if (guestProfile.hasPaint) {
                payload.hasGuestPaint = true;
                payload.guestPaint = guestProfile.paint;
            }
            if (!lss::open_sync::BeginHostOpenSync(native.imageBase, payload)) {
                RollbackAbortedOpenSyncStart(mode, candidate.generation, "open_sync_begin_failed");
                return 0u;
            }
            (void)lss::open_sync::EvaluateAndRotateSharedInviteLobby(
                true, false, false, 2, 0, true, native.imageBase);
            Log("START_STATE local=1 two_human_open=1 waiting_ack=1 mode=%u generation=%u orig_ai_slot=%u",
                mode, candidate.generation, origAiSlot);
#endif
            return 0u;
        }
        if (joinedHumans == 3u) {
            return DispatchThreeHumanOpenAiStart(form, mode, slotKinds, slotLevels, startSettings, settingsRevision);
        }
        LssSessionStateV1 candidate;
        if (!BuildAiSessionCandidate(mode, slotKinds, &candidate, &startSettings, &startOrigins)) {
            Log("START_STATE refused=invalid_ai_composition mode=%u generation=%u reason=%s",
                mode, native.session.Current().generation + 1u, native.refusal);
            return 0u;
        }
        if (!LocalCandidateCanFreeze(&candidate)) {
            native.compositionRejects++;
            Log("LSS_UI COMPOSITION accepted=0 rejected=local_freeze_gate mode=%u generation=%u "
                "ai1_kind=%s ai2_kind=%s validity=0x%X",
                mode, candidate.generation, slotKinds[0], slotKinds[1], candidate.validity);
            Log("START_STATE refused=invalid_snapshot mode=%u generation=%u", mode,
                candidate.generation);
            return 0u;
        }
        if (NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive()) return 0u;
        const lss::SettingsStatus settingsStatus = CommitUnifiedSettings(startSettings, settingsRevision);
        if (settingsStatus != lss::CONFIG_OK) {
            native.refusal = UnifiedSettingsReason(settingsStatus);
            Log("START_STATE refused=configuration_commit reason=%s", native.refusal);
            return 0u;
        }
        if (NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive()) return 0u;
        lss::LastStandSettings committedSettings = {};
        lss::LastStandSettingsOrigins committedOrigins = {};
        unsigned committedRevision = 0u;
        if (!native.copySettings(&committedSettings, &committedRevision, &committedOrigins) ||
            committedSettings.game_mode != LSS_MODE_AI) {
            native.refusal = "configuration_owner_or_mode_unavailable";
            return 0u;
        }
        for (unsigned slot = 0u; slot < 2u; ++slot) {
            if (!StoredStartSlotMatches(committedSettings.companions[slot],
                                       native.kindFromText(slotKinds[slot]), slotLevels[slot])) {
                native.refusal = "committed_companion_tuple_changed";
                return 0u;
            }
        }
        LssSessionStateV1 committedCandidate = {};
        if (!BuildAiSessionCandidate(mode, slotKinds, &committedCandidate,
                                     &committedSettings, &committedOrigins) ||
            memcmp(&candidate, &committedCandidate, sizeof(candidate)) != 0) {
            native.refusal = "committed_session_tuple_changed";
            return 0u;
        }
        if (!CommitAndArmLocalStart(form, mode, candidate, committedSettings, committedOrigins, committedRevision)) {
            Log("START_STATE refused=commit_after_validated_ai_candidate mode=%u generation=%u",
                mode, candidate.generation);
            return 0u;
        }
        return 0u;
    }
    LssSessionStateV1 candidate;
    const LssGlobalModeV1 globalMode = (mode == 4u) ? LSS_MODE_SOLO : LSS_MODE_AI;
    if (!BuildSessionCandidate(mode, globalMode, LSS_START_LOCAL, &candidate)) {
        Log("START_STATE refused=invalid_snapshot mode=%u generation=%u (store tuple missing or invalid)",
            mode, native.session.Current().generation + 1u);
        return 0u;
    }
    // SOLO freezes the host-only composition. Its OPEN slots are a session shape, not a request to
    // replace the user's independent saved AI slot kinds or custom tuples.
    if (NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive()) return 0u;
    lss::LastStandSettings soloSettings = {};
    lss::LastStandSettingsOrigins soloOrigins = {};
    unsigned soloRevision = 0u;
    if (!native.copySettings(&soloSettings, &soloRevision, &soloOrigins) ||
        soloSettings.game_mode != LSS_MODE_SOLO) {
        native.refusal = "configuration_owner_or_mode_unavailable";
        return 0u;
    }
    if (!CommitAndArmLocalStart(form, mode, candidate, soloSettings, soloOrigins, soloRevision)) {
        Log("START_STATE refused=commit_after_validated_candidate mode=%u generation=%u", mode,
            candidate.generation);
        return 0u;
    }
    return 0u;
}

unsigned StartDispatch(unsigned form) {
#if defined(LSS_UNIFIED_RUNTIME)
    if (!UnifiedUiInputEnabled()) return 0u;
#endif
    if (LssHostHeroEditorActive() || LssCompanionHeroEditorActive()) return 0u;
    if (NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive()) return 0u;
    if (g_startInHandler) {
        Log("START_STATE refused=reentrant");
        return 0u;
    }
    g_startInHandler = true;
    const unsigned result = DispatchLobbyStart(form);
    g_startInHandler = false;
    return result;
}

#undef Log

}  // namespace lss::ui

extern "C" int __cdecl LssPollHostOpenSyncReadyV1(void) {
    LssSessionStateV1 state = {};
    if (!lss::ui::ReadSessionSnapshot(&state) || state.phase != LSS_SESSION_FROZEN) return 0;
    if (state.global_mode != LSS_MODE_AI || state.slots[0].kind != LSS_SLOT_HUMAN) return 1;
#if defined(LSS_LOCAL_PLAY_ONLY)
    return 0;
#else
    if (lss::open_sync::HasActiveGuestOpenSession()) return 0;
    return (lss::ui::g_pendingOpenSync.active && lss::ui::g_pendingOpenSync.acked &&
            lss::open_sync::HostOpenSyncStatus() == lss::open_sync::HostSyncStatus::Acked &&
            lss::ui::g_pendingOpenSync.generation == state.generation)
        ? 1
        : 0;
#endif
}

extern "C" int __cdecl LssLocalStartMapPendingV1(void) {
    return lss::ui::LocalMatchMapSetterPending() ? 1 : 0;
}
