// Bind native Last Stand screens to the shared session and settings owners.

#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <stddef.h>

#if !defined(LSS_UNIFIED_RUNTIME)
#error Last Stand interface requires the unified runtime.
#endif
#include "../../../../core/session/session_state.h"
#if defined(LSS_UNIFIED_RUNTIME)
#include "../../../../adapters/dow2/runtime/game_image/component_contract.h"
#include "../last_stand_runtime.h"
#include "native_last_stand_installation.h"
#include "native_last_stand_tick.h"
#include "../game_image/native_runtime_access.h"
#include "../native_settings.h"
#include "../game_image/native_game_image.h"
#if !defined(LSS_LOCAL_PLAY_ONLY)
#include "../../../../adapters/dow2/network/open_party_sync.h"
#include "../../../../adapters/dow2/network/online_compatibility_identity.h"
#endif
#include "../../match/native_game_stop.h"
#include "../../../../adapters/dow2/runtime/services/diagnostics_sink.h"
#include "../../../../adapters/dow2/runtime/services/native_last_stand_profile_save.h"
#include "../../../../adapters/dow2/game_state/jsonbuf.h"
#endif
#include "../../../../adapters/dow2/runtime/game_image/product_session_gate.h"
#include "../../../../core/session/profiles/frozen_paint.h"
#include "../../../../core/session/profiles/frozen_random_paint.h"
#include "../../../../adapters/dow2/ui/hero_selection/callbacks/hero_callback_binding.h"
#include "../../../../adapters/dow2/ui/lobby/start/lobby_local_start_countdown.h"
#include "../../../../ui/lobby/lobby_mode_selection.h"
#include "../../../../adapters/dow2/ui/lobby/controls/companion_slot_controls.h"
#include "../../../../ui/lobby/companion_lobby_loadout_presentation.h"
#include "../../../../adapters/dow2/ui/hero_selection/roster/hero_selection_roster_identity.h"
#include "../../../../adapters/dow2/ui/hero_selection/roster/native_hero_roster.h"
#include "../../../../adapters/dow2/ui/loading/native_host_profile_identity.h"
#include "../../../../adapters/dow2/ui/lobby/start/local_match_map_selection.h"
#include "../../lobby/start/native_local_match_map.h"
#include "../../../../adapters/dow2/runtime/game_image/native_memory_guard.h"
#include "../../../../adapters/dow2/runtime/game_image/native_last_stand_manager.h"
#include "../../../../adapters/dow2/match/native_last_stand_progression.h"
#include "../../results/native_local_debrief.h"
#include "../../../../adapters/dow2/ui/hero_selection/callbacks/native_hero_movie_callbacks.h"
#include "../../../../adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_inventory.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include "../../../../adapters/dow2/ui/lobby/party/host_lobby_profile_presentation.h"
#include "../../../../adapters/dow2/ui/localization/native_localizer.h"
#include "../../../../adapters/dow2/ui/hero_selection/preview/native_last_stand_preview_paint.h"
#include "../../../../adapters/dow2/ui/lobby/lifecycle/lobby_return_lifecycle.h"
#include "../../hero_selection/companion/lss_companion_hero_editor.h"
#include "../../hero_selection/host/host_native_editor.h"
#include "../../hero_selection/host/lss_host_hero_editor.h"
#include "../../hero_selection/roster/lss_hero_roster.h"
#include "../../hero_selection/preview/lss_hero_preview.h"
#include "../../hero_selection/host/native_host_hero_access.h"
#include "../../hero_selection/companion/native_companion_draft.h"
#include "../../hero_selection/host/native_host_stock_snapshot.h"
#include "../../lobby/controls/native_lobby_localization.h"
#include "../../lobby/party/native_companion_defaults.h"
#include "../../lobby/controls/lss_lobby_callbacks.h"
#include "../../lobby/controls/lss_lobby_pump.h"
#include "../../lobby/party/native_lobby_loadout.h"
#include "../../lobby/lifecycle/native_lobby_lifecycle.h"
#include "../../lobby/start/native_local_start_paint.h"
#include "../../lobby/start/native_local_start.h"
#include "../../lobby/start/native_lobby_countdown_chat.h"
#include "../../lobby/party/native_companion_lobby_level.h"
#include "../../lobby/party/native_lobby_preview.h"
#include "../../match/native_match_hud.h"
#include "../../wargear/catalog/native_wargear_catalogue.h"
#include "../../wargear/catalog/native_wargear_record.h"
#include "../../wargear/catalog/native_wargear_level.h"
#include "../../wargear/sessions/native_host_loadout.h"
#include "../../wargear/sessions/native_host_inventory_session.h"
#include "../../wargear/sessions/native_companion_inventory_session.h"
#include "../../../../adapters/dow2/ui/controls/native_fscommand_replay.h"
#include "../../../../adapters/dow2/ui/controls/native_stub_page_allocator.h"
#include "last_stand_hero_editor_windows.h"
#include "../../../../core/session/session_coordinator.h"
#include "../../../../storage/config/config_service.h"
#include "../../../../core/model/heroes/companion_profile.h"
#include "../../../../core/model/heroes/hero_identity.h"
#include "../../../../core/model/rules/settings_values.h"
#include "../../../../utils/windows_sha256.h"
#include "../../../../utils/windows_thread_status_scope.h"
#include "../../../../adapters/dow2/ui/controls/level_control_bridge.h"
#include "../../../../core/editor/editor_draft.h"
#if defined(LSS_UNIFIED_RUNTIME)
#include "../../../../core/editor/companion_ready_settings.h"
#include "../../../../core/session/profiles/companion_settings_projection.h"
#include "../../../../core/session/profiles/companion_level_settings.h"
#endif
#include "../../../../core/model/wargear/gear_catalog.h"
#include "../../../../core/model/rules/session_rules.h"

namespace lss::ui {

inline constexpr unsigned kNativeInventoryModelRootPointerVa = kImageBase + lss::dow2::kLastStandManagerRva;
inline constexpr unsigned kBindingPartyPanelVtableVa = 0x01096B6Cu;
inline constexpr LONG kAiInviteGuardDecisionLogCap = 32;
static_assert(kNativeLobbyWargearHoverStubOffset + kNativeLobbyWargearHoverStubLength <=
              kNativeGameStopStubOffset);
static_assert(kNativeGameStopStubOffset + kNativeGameStopStubLength <=
                  kNativeMatchLevelStubOffset &&
              kNativeMatchLevelStubOffset + kNativeMatchLevelStubLength <=
                  kNativeMatchHudPostStubOffset &&
              kNativeMatchHudPostStubOffset + 128u <= kStubPageBytes,
              "Match stubs must not overlap native UI stubs");
const int kMapIndex = 0;

static bool BuildFrozenAiPaint(const LssSessionStateV1* next, LssFrozenAiPaintV1* paints);
static bool BuildFrozenRandomPaint(const LssSessionStateV1* next,
                                   LssFrozenRandomPaintV1 out[2][LSS_FROZEN_RANDOM_HERO_COUNT]);

void SessionRecordPublicationAttempt();

static constexpr SessionStartPorts kSessionStartPorts{
    &BuildFrozenAiPaint, &BuildFrozenRandomPaint, &StartLogInvalidExplicitPaint, &StartLogFrozen
};
static constexpr SessionPublicationPorts kLobbyPublicationPorts{
    &BindAiCustomGearCells, &RetireAiCustomGearCells, &SessionRecordPublicationAttempt
};
SessionCoordinator g_sessionCoordinator(kCompanionDraftPorts, kSessionStartPorts,
                                        kCompanionReadyPorts, kLobbyPublicationPorts);
// Non-owning native borrow. The coordinator owns the lifetime and address.
EditorDraftOwner& g_editorDraft = g_sessionCoordinator.NativeEditorDraft();
static HostNativeEditor g_hostNativeEditor;
bool g_nativeAiGearStockBackDiagnosticHold = false;
// A diagnostic lobby-visibility transition holds editor, Cancel and Start
// ingress until teardown, preventing reentry while the native screen is held.
bool g_nativeLobbyVisibilityDiagnosticHold = false;
static HeroSelectionRosterIdentity g_heroSelectionRoster;
unsigned g_nativeHeroTokenCaptureCalls = 0u;
unsigned g_nativeHeroTokenCaptureRows = 0u;
const char* g_nativeHeroTokenJoinRefusal = "not_captured";
static const wchar_t* g_lssHostPreparedLevelLabels[kSlotLevelItemCount] = {};
static bool g_lssHostPreparedLevelLabelsReady = false;
DWORD g_engineThreadId = 0u;
#if defined(LSS_UNIFIED_RUNTIME)
volatile LONG g_unifiedActive = 0;
volatile LONG g_unifiedCleanupScope = 0;
bool UnifiedUiInputEnabled() {
    return InterlockedCompareExchange(&g_unifiedActive, 0, 0) != 0;
}
bool UnifiedUiCleanupInProgress() {
    return g_engineThreadId && GetCurrentThreadId() == g_engineThreadId &&
           InterlockedCompareExchange(&g_unifiedCleanupScope, 0, 0) != 0;
}
#endif

#define Log(...) do { if (lss::runtime::LastStandDiagnostics().ShouldLog()) LogToRuntime(__VA_ARGS__); } while (0)
#define LSS_UI_LOG(...) do { if (lss::runtime::LastStandDiagnostics().ShouldLog()) lss::ui::LogToRuntime(__VA_ARGS__); } while (0)
#define LSS_UI_PREPARE_LOG() lss::runtime::LastStandDiagnostics().ShouldLog()
#define LSS_UI_DEVELOPER_PROBES() lss::runtime::LastStandDiagnostics().DeveloperProbesEnabled()

bool NativeEditorDeveloperProbesEnabled() {
    return LSS_UI_DEVELOPER_PROBES();
}
void SetDetail(char* detail, unsigned cap, const char* text);
bool CaptureLocalMapSetterInput(unsigned form, unsigned generation);

bool ReadSessionSnapshot(LssSessionStateV1* out) {
#if !defined(LSS_LOCAL_PLAY_ONLY)
    if (lss::open_sync::HasActiveGuestOpenSession()) {
        return lss::open_sync::ReadActiveGuestOpenSession(out);
    }
#endif
    return g_sessionCoordinator.Snapshot(out);
}

void CopySessionHeroForLog(const LssSessionSlotV1* slot, char out[33]) {
    if (!out) return;
    out[0] = '\0';
    unsigned i = 0u;
    if (slot) {
        for (; i < sizeof(slot->hero); ++i) {
            out[i] = slot->hero[i];
            if (out[i] == '\0') break;
        }
    }
    out[sizeof(slot->hero)] = '\0';
}

void LogSessionTuple(const char* event, unsigned debriefSeen, unsigned selfVa,
                     const LssSessionStateV1* state) {
    if (!LSS_UI_PREPARE_LOG()) return;
    if (!state || state->abi_version != LSS_SESSION_STATE_ABI_V1 ||
        state->struct_size < sizeof(*state)) return;
    char hero1[33];
    char hero2[33];
    const LssSessionSlotV1* slot1 = &state->slots[0];
    const LssSessionSlotV1* slot2 = &state->slots[1];
    CopySessionHeroForLog(slot1, hero1);
    CopySessionHeroForLog(slot2, hero2);
    Log("LSS_UI LIFECYCLE tuple=1 event=%s debrief_seen=%u self=0x%08X abi_version=%u "
        "struct_size=%u phase=%u start_kind=%u global_mode=%u legacy_mode=%u generation=%u "
        "freeze_generation=%u validity=0x%X "
        "ai1={kind=%u fields=0x%X level=%u hero=\"%s\" gear_count=%u "
        "gear=[%u,%u,%u,%u,%u,%u,%u]} "
        "ai2={kind=%u fields=0x%X level=%u hero=\"%s\" gear_count=%u "
        "gear=[%u,%u,%u,%u,%u,%u,%u]}",
        event ? event : "unknown", debriefSeen, selfVa, state->abi_version, state->struct_size,
        state->phase, state->start_kind, state->global_mode, state->legacy_mode,
        state->generation, state->freeze_generation, state->validity,
        slot1->kind, slot1->fields, slot1->level, hero1, slot1->gear_count,
        slot1->gear[0], slot1->gear[1], slot1->gear[2], slot1->gear[3], slot1->gear[4],
        slot1->gear[5], slot1->gear[6],
        slot2->kind, slot2->fields, slot2->level, hero2, slot2->gear_count,
        slot2->gear[0], slot2->gear[1], slot2->gear[2], slot2->gear[3], slot2->gear[4],
        slot2->gear[5], slot2->gear[6]);
}

// Runtime diagnostics own the destination and gate optional formatting.
void LogRuntimeRecord(const char* fmt, va_list ap) {
    char line[kLogLineBytes];
    const int length = _vsnprintf(line, sizeof(line), fmt, ap);
    if (length < 0 || (unsigned)length >= sizeof(line)) return;
    lss::runtime::LastStandDiagnostics().TryWriteLine(
        lss::runtime::DiagnosticChannel::Log, lss::runtime::ComponentId::LastStandInterface,
        line, (unsigned)length);
}
void LogToRuntime(const char* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    LogRuntimeRecord(fmt, ap);
    va_end(ap);
}
// Shared module callers use the same runtime diagnostics gate.
#undef Log
void Log(const char* fmt, ...) {
    if (!lss::runtime::LastStandDiagnostics().ShouldLog()) return;
    va_list ap; va_start(ap, fmt);
    LogRuntimeRecord(fmt, ap);
    va_end(ap);
}
#define Log(...) do { if (lss::runtime::LastStandDiagnostics().ShouldLog()) LogToRuntime(__VA_ARGS__); } while (0)

// ---------------------------------------------------------------------------
// 5. state
// ---------------------------------------------------------------------------
unsigned g_reentrancy = 0;
bool     g_inHandler = false;
bool     g_editorEntryRefreshActive = false;
static_assert(kModeDefault == 0u, "lobby mode owner default must match startup");

// ---- THE SECOND TRIGGER'S OWN STATE (the countdown tick, section 1b) --------------------------
// EVERY counter here is separable in a run's log and in the SUMMARY, because "the trigger fired"
// and "the trigger read something" are different facts and a run must be able to tell them apart:
//   g_ticks          every entry of the countdown tick handler (the stub is installed, the engine called the tick)
//   g_tickReads      ... of those, how many entered the SAME read-back path a visibility turn uses
//   g_tickChanged    ... and how many found a value that DIFFERED (each one has its own PICK line)
//   g_tickUnchanged  ... and how many read the very value this module last wrote - nothing written
//   g_tickSkipped    ... and how many were refused before the read (no form / a form that is gone)
//   g_tickIdle       ... and how many were counted while `persist=0` (the read half is not armed)
volatile LONG g_nativeHeroClickEvents = 0;
// ---- the round trip's adapter observations (`persist=1`) -------------------------------------
// The lobby mode owner retains the last written item and populated form identity.
// A form identity is not permission to dereference it: every native caller still
// establishes readability and the expected vtable at its own boundary.

bool PrepareNativeAiHeroEntry(unsigned form, unsigned slot,
                              const LssSessionStateV1* previous, LssSessionStateV1* accepted);

// Self-test-only witnesses at the actual Start side-effect boundaries. The flag is
// never set by product code; fake targets prevent a synthetic test from reaching the engine.
bool g_testStartSpiesEnabled = false;
unsigned g_testNativeSearchAttempts = 0u;
unsigned g_testMapCaptureAttempts = 0u;
unsigned g_testMapSetterAttempts = 0u;
unsigned g_testSessionPublishAttempts = 0u;
// Synthetic host-only witnesses. Product code never enables this seam, and no
// candidate or paint pointer survives either synchronous port invocation.
struct StartFreezePortProbe {
    bool active;
    unsigned failPort;
    unsigned calls;
    unsigned order;
    unsigned publicationAttempts;
    unsigned generation;
    unsigned priorFreezeGeneration;
    bool earlyPublication;
    bool badCandidate;
};
StartFreezePortProbe g_testStartFreezePorts = {};

void ObserveStartFreezePort(unsigned port, const LssSessionStateV1* next) {
    ++g_testStartFreezePorts.calls;
    g_testStartFreezePorts.order = (g_testStartFreezePorts.order << 4) | port;
    if (g_testSessionPublishAttempts != g_testStartFreezePorts.publicationAttempts)
        g_testStartFreezePorts.earlyPublication = true;
    if (!next || next->phase != LSS_SESSION_FROZEN ||
        next->generation != g_testStartFreezePorts.generation ||
        next->freeze_generation != g_testStartFreezePorts.priorFreezeGeneration)
        g_testStartFreezePorts.badCandidate = true;
}
void SessionRecordPublicationAttempt() {
    if (g_testEngine && g_testStartSpiesEnabled) ++g_testSessionPublishAttempts;
}

unsigned __stdcall FakeNativeStartSearchSpy(unsigned form) {
    (void)form;
    ++g_testNativeSearchAttempts;
    return 0xC0FFEE21u;
}

const NativeLocalDebriefPorts& NativeDebriefBindings() {
    static const NativeLocalDebriefPorts ports = {
        g_base,
        kImageBase,
        WindowMatches,
        BytesMatch,
        WriteCode,
        ReadSessionSnapshot,
        IsCompleteFrozenSession,
        []() { return LobbyReturnEngineThread(nullptr); },
        NotifyLobbyOfNativeDebrief,
        []() { g_lobbyReturnLifecycle.DebriefUninstallAttempted(); },
        LogToRuntime,
    };
    return ports;
}

const char* LevelControlLocalizationIneligibleReason(unsigned form, bool vectorBuilt) {
    if (!NativeRuntimeImageVerified()) return "image_identity";

    if (!g_engineThreadId || GetCurrentThreadId() != g_engineThreadId ||
        !vectorBuilt || !form || !ReadableRange(form, 4u) ||
        *(const unsigned*)form != FormVtableExpected())
        return "lobby_engine_thread";
    const bool lobby = g_inHandler && form == g_lobbyModeSelection.PopulatedForm() &&
        g_lobbyModeSelection.PopulateAl() == 1 && g_lobbyModeSelection.SelectAl() == 1;
    return lobby ? 0 : "lobby_engine_thread";
}

const NativeLobbyLifecycleRuntime& NativeLobbyLifecycleBindings() {
    static const NativeLobbyLifecycleRuntime runtime = {
        g_enable,
        g_inHandler,
        g_reentrancy,
        g_engineThreadId,
        []() {
#if defined(LSS_UNIFIED_RUNTIME)
            return InterlockedCompareExchange(&g_unifiedActive, 0, 0) != 0;
#else
            return true;
#endif
        },
    };
    return runtime;
}

const NativeGameStopPorts& NativeGameStopBindings() {
    static const NativeGameStopPorts ports = {
        g_testEngine,
        g_installed,
        g_gameImage,
        g_stubVa,
        []() {
            return g_stubMem && StubPageOurs(g_stubVa, kStubPageBytes) &&
                kNativeGameStopStubOffset + kNativeGameStopStubLength <= kStubPageBytes;
        },
        []() { SetMatchHudGeneration(0u); },
        PrepareLobbyReturnAfterNativeStop,
        CompleteLobbyReturnAfterNativeStop,
        []() { g_lobbyReturnLifecycle.GameStopHookRestored(); },
        LogToRuntime,
    };
    return ports;
}

const NativeCountdownChatPorts& NativeCountdownChatBindings() {
    static const NativeCountdownChatPorts ports = {
        g_installed,
        g_gameImage,
        g_enable,
        kImageBase,
        g_seenSha256,
        kExeSha256,
        g_startInHandler,
        g_inHandler,
        g_stubVa,
        []() { return g_stubMem && StubPageOurs(g_stubVa, kStubPageBytes); },
        []() { return g_lobbyReturnLifecycle.DebriefSeen(); },
    };
    return ports;
}

const NativeLobbyLoadoutRuntime& NativeLobbyLoadoutBindings() {
    static const NativeLobbyLoadoutRuntime runtime = {
        g_nativeAiHeroStage,
        g_stubVa,
        kBindingPartyPanelVtableVa,
        []() { return g_installed && g_gameImage && lstrcmpiA(g_seenSha256, kExeSha256) == 0; },
        []() { return g_stubMem && StubPageOurs(g_stubVa, kStubPageBytes); },
        []() { return g_installed && g_engineThreadId && GetCurrentThreadId() == g_engineThreadId; },
        []() { return g_base >= kImageBase; },
    };
    return runtime;
}

const LssHeroRosterPorts& LssHeroRosterBinding() {
    static const LssHeroRosterPorts ports = {
        g_heroSelectionRoster,
        g_nativeHeroTokenCaptureCalls,
        g_nativeHeroTokenCaptureRows,
        g_nativeHeroTokenJoinRefusal,
    };
    return ports;
}

HostNativeEditor& LssHostEditorInstance() {
    return g_hostNativeEditor;
}

void RecordLssHostPreparedLevelLabels(unsigned form) {
    const wchar_t* labels[kSlotLevelItemCount] = {};
    if (CopySharedLevelControlLabels(form, labels, kSlotLevelItemCount)) {
        memcpy(g_lssHostPreparedLevelLabels, labels, sizeof(labels));
        g_lssHostPreparedLevelLabelsReady = true;
    }
}

const wchar_t* const* LssHostPreparedLevelLabels(bool* readyOut) {
    if (readyOut) *readyOut = g_lssHostPreparedLevelLabelsReady;
    return g_lssHostPreparedLevelLabels;
}

bool NativeHostCopySettings(void*, lss::LastStandSettings* out, unsigned* revision,
                            lss::LastStandSettingsOrigins* origins) {
    return CopyUnifiedSettings(out, revision, origins);
}

bool NativeHostCommitSettings(void*, const lss::LastStandSettings& settings,
                              unsigned revision, const char** why) {
    const lss::SettingsStatus status = CommitUnifiedSettings(settings, revision);
    if (status == lss::CONFIG_OK) return true;
    if (why) *why = UnifiedSettingsReason(status);
    return false;
}

bool NativeHostGearValid(void*, unsigned hero, unsigned level, const lss::HeroGear& gear,
                         const char** why) {
    return NativeHostLoadoutValid(hero, level, gear.ordinal, gear.count, why,
                                    gear.has_cells ? gear.cells : NULL);
}

const NativeHostLoadoutPorts& HostLoadoutPorts() {
    static const NativeHostLoadoutPorts ports = {
        g_hostNativeEditor, g_sessionCoordinator.NativeHostEditorDraft(),
        g_engineThreadId,
        []() {
            return LssCompanionHeroEditorActive() || LssCompanionHeroEditorBusy() ||
                NativeCompanionInventorySessionActive() ||
                g_editorDraft.Current().active;
        },
        &VerifiedStandaloneGameImage,
        &NativeHostCopySettings, &NativeHostCommitSettings, &NativeHostGearValid,
    };
    return ports;
}

const NativeWargearLoadoutAccess& WargearLoadoutAccess() {
    static const NativeWargearLoadoutAccess access = {
        &NativeDefaultPreflight,
        &NativeAiMappedLoadoutValid, &NativeAiRecordCellsValid, &NativeCustomLoadoutValid,
    };
    return access;
}

bool VerifiedStandaloneGameImage() {
    return g_gameImage && !g_testEngine && g_base == kImageBase &&
        lstrcmpiA(g_seenSha256, kExeSha256) == 0;
}

const NativeHostHeroAccessPorts& HostHeroAccessPorts() {
    static const NativeHostHeroAccessPorts ports = {
        g_hostNativeEditor, g_heroSelectionRoster,
        kNativeInventoryModelRootPointerVa,
        []() { return g_installed && VerifiedStandaloneGameImage(); },
        []() -> unsigned { return g_engineThreadId; },
        &NativeHostIdentityMatches,
        []() {
            return LssCompanionHeroEditorActive() || LssCompanionHeroEditorBusy() ||
                NativeCompanionInventorySessionActive() ||
                g_editorDraft.Current().active;
        },
        []() { return g_hostNativeEditor.active(); },
        [](unsigned parent) {
            return parent == g_lobbyModeSelection.PopulatedForm() &&
                g_lobbyModeSelection.PopulateAl() == 1 && g_lobbyModeSelection.SelectAl() == 1;
        },
        [](const HostNativeEditorIdentity& id) {
#if !defined(LSS_LOCAL_PLAY_ONLY)
            if (IsNativeLastStandPartyGuest()) {
                unsigned hostMode = LSS_MODE_VANILLA;
                auto compat = lss::GuestModCompatStatus::None;
                return id.draft.mode == LSS_MODE_AI &&
                    lss::open_sync::QueryGuestHostHelloMode(&hostMode, &compat) &&
                    compat == lss::GuestModCompatStatus::Compatible &&
                    hostMode == LSS_MODE_AI;
            }
#endif
            unsigned legacyMode = 0u;
            return GlobalModeFromLegacy(g_lobbyModeSelection.Mode()) == id.draft.mode &&
                LegacyModeFromGlobalItem(CallGetSelection(id.parent), &legacyMode) &&
                GlobalModeFromLegacy(legacyMode) == id.draft.mode;
        },
        [](const HostNativeEditorIdentity& id) {
            unsigned panel = 0u;
            return FindLssNativeHeroPanel(id.parent, &panel) && panel == id.panel &&
                lss::dow2::IsInitializedNativeHeroMoviePanel(
                    g_base, reinterpret_cast<const void*>(static_cast<ULONG_PTR>(panel)));
        },
        &LssHeroRosterJoined, &LssHeroCanonicalForNativeIndex,
        [](const HostNativeEditorIdentity& id) {
            unsigned pbg = 0u;
            return NativeDefaultCurrentHero(id.draft.hero, &pbg) && pbg == id.heroPbg;
        },
    };
    return ports;
}

bool BeginCoordinatorHostDraft(void*, HostEditorDraft* draft, const HostEditorContext& context,
                               const HostEditorPorts& ports, const char** why) {
    if (draft != &g_sessionCoordinator.NativeHostEditorDraft()) {
        if (why) *why = "host_draft_owner_mismatch";
        return false;
    }
    return g_sessionCoordinator.BeginHostEditor(context, ports, why);
}

const HostNativeEditorPorts& LssHostEditorPorts() {
    static const HostNativeEditorPorts ports = []() {
        HostNativeEditorPorts p = {};
        p.context = &g_nativeHostProfileContext;
        p.draftOwner = &g_sessionCoordinator.NativeHostEditorDraft();
        p.draftPorts = NativeHostDraftPorts(&g_nativeHostProfileContext);
        p.beginDraft = &BeginCoordinatorHostDraft;
        p.prove = &NativeHostPortProve;
        p.prepareGear = [](void*, const HostNativeEditorIdentity&, const char**) { return true; };
        p.cleanup = &LssHostHeroCleanup;
        p.reconcileCommit = nullptr;
        return p;
    }();
    return ports;
}

#if defined(LSS_UNIFIED_RUNTIME)
bool CompanionKindCopySettings(void*, lss::LastStandSettings* value, unsigned* revision) {
    return CopyUnifiedSettings(value, revision);
}

bool CompanionKindCommitSettings(void*, const lss::LastStandSettings& value,
                                 unsigned revision, const char** why) {
    const lss::SettingsStatus status = CommitUnifiedSettings(value, revision);
    if (status == lss::CONFIG_OK) return true;
    if (why) *why = UnifiedSettingsReason(status);
    return false;
}

bool CompanionLevelCopySettings(void*, lss::LastStandSettings* value, unsigned* revision,
                                lss::LastStandSettingsOrigins* origins) {
    return CopyUnifiedSettings(value, revision, origins);
}

bool CompanionLevelGearValid(void*, unsigned hero, unsigned level,
                             const lss::HeroGear& gear, const char** why) {
    return NativeCustomLoadoutValid(hero, level, gear.ordinal, gear.count, why,
                                   gear.has_cells ? gear.cells : NULL);
}

bool ReconcileCustomLobbyLevel(unsigned form, unsigned slot, unsigned selected) {
    static const NativeCompanionLobbyLevelPorts native = {
        g_lobbyModeSelection, g_companionSlotControls, g_heroSelectionRoster,
        g_editorDraft, g_nativeAiHeroEquipment,
        g_engineThreadId, kNativeInventoryModelRootPointerVa,
        []() { return NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive(); },
        []() {
            return g_installed && VerifiedStandaloneGameImage() && g_engineThreadId &&
                GetCurrentThreadId() == g_engineThreadId;
        },
        []() {
            return !g_inHandler && !g_startInHandler && NativeLobbyLevelNormalizationActive();
        },
        []() {
            return !NativeCompanionInventorySessionActive() && !NativeHostInventorySessionActive() &&
                !g_nativeLobbyVisibilityDiagnosticHold && !g_hostRestoreBypass &&
                !g_syncingCompanionPaintDropdown;
        },
        [](unsigned form) {
            unsigned mode = 0u;
            return LegacyModeFromGlobalItem(CallGetSelection(form), &mode) &&
                GlobalModeFromLegacy(mode) == LSS_MODE_AI;
        },
        &CallGetSelectionAt, &CallSelectSlotLevel,
        &NativeDefaultCurrentHero, &NativeDefaultLastStandContext,
        &FindLssNativeHeroPanel,
        []() -> unsigned {
            lss::dow2::NativeLastStandInventoryMovie inv = {};
            return lss::dow2::ReadRegisteredNativeLastStandInventoryMovie(g_base, g_engineThreadId, &inv)
                ? inv.form : 0u;
        },
        [](unsigned form) {
            return form && ReadableRange(form, 0x2B9Cu) &&
                *(const unsigned*)form == NativeRuntimeVa(0x01098DF0u);
        },
        &CompanionLevelCopySettings, &CompanionKindCommitSettings, &CompanionLevelGearValid, &Log,
    };
    return ApplyNativeCustomLobbyLevel(native, form, slot, selected, g_persist == 1u);
}
#endif

bool NativeAiInventoryFormReadable(unsigned form) {
    if (!form || g_base < kImageBase || form > 0xFFFFFFFFu - 0x2B9Cu ||
        !ReadableRange(form, 0x2B9Cu) ||
        *(const unsigned*)form != NativeRuntimeVa(0x01098DF0u))
        return false;
    return true;
}

bool NativeAiInventoryMovie(unsigned form, unsigned* movieOut,
                            unsigned* helperObservedOut,
                            unsigned* movieObservedOut) {
    if (movieOut) *movieOut = 0u;
    if (helperObservedOut) *helperObservedOut = 0u;
    if (movieObservedOut) *movieObservedOut = 0u;
    if (!NativeAiInventoryFormReadable(form) ||
        !ReadableRange(form + 0x18u, sizeof(unsigned))) return false;
    const unsigned helper = *(const unsigned*)(form + 0x18u);
    if (helperObservedOut) *helperObservedOut = helper;
    if (!helper || helper > 0xFFFFFFFFu - 0x28u || !ReadableRange(helper, 0x28u) ||
        *(const unsigned*)helper != NativeRuntimeVa(0x010BAC98u) ||
        !ReadableRange(form + 4u, sizeof(unsigned))) return false;
    const unsigned movie = *(const unsigned*)(form + 4u);
    if (movieObservedOut) *movieObservedOut = movie;
    if (!movie || !ReadableRange(movie, sizeof(unsigned))) return false;
    if (movieOut) *movieOut = movie;
    return true;
}

bool NativeEditorCleanupInProgress() {
#if defined(LSS_UNIFIED_RUNTIME)
    return UnifiedUiCleanupInProgress();
#else
    return false;
#endif
}

bool NativeEditorInputEnabled() {
#if defined(LSS_UNIFIED_RUNTIME)
    return UnifiedUiInputEnabled();
#else
    return true;
#endif
}

const NativeLobbyHeroClickPorts& NativeLobbyHeroClickBindings() {
    static const NativeLobbyHeroClickPorts ports = {
        g_nativeAiHeroStage, g_nativeAiGearStockBackDiagnosticHold, g_nativeHeroClickEvents,
        kImageBase, kBindingPartyPanelVtableVa, kAiInviteGuardDecisionLogCap,
        []() { return g_hostNativeEditor.active(); },
        &NativeEditorInputEnabled,
    };
    return ports;
}

const NativeLobbyPreviewPorts& NativeLobbyPreviewBindings() {
    static const NativeLobbyPreviewPorts ports = {
        g_sessionCoordinator, g_lobbyModeSelection, g_companionSlotControls,
        g_companionKindPersistence, g_editorDraft,
        g_base, g_engineThreadId, g_testEngine, g_inHandler, g_startInHandler,
        g_editorEntryRefreshActive, g_lastEditablePoll, g_turns, g_picks, g_lastRead,
        g_persist, g_slotDiag, g_modeSrc,
        []() { return g_hostNativeEditor.active(); },
        &Log,
    };
    return ports;
}

static const NativeStartPaintSources kStartPaintSources{
    &DetachedAiHeroIndex, &ReadSettingsHeroProfile, &LogToRuntime,
    []() { return lss::runtime::LastStandDiagnostics().ShouldLog(); },
    []() { return static_cast<unsigned long>(g_engineThreadId); }
};

static bool BuildFrozenAiPaint(const LssSessionStateV1* next, LssFrozenAiPaintV1* paints) {
    if (!next || !paints) return false;
    if (g_testEngine && g_testStartFreezePorts.active) {
        ObserveStartFreezePort(1u, next);
        if (g_testStartFreezePorts.failPort == 1u) return false;
        memset(paints, 0, 2u * sizeof(*paints));
        for (unsigned c = 0u; c < 2u; ++c) {
            LssFrozenAiPaintV1& paint = paints[c];
            paint.abi_version = LSS_FROZEN_AI_PAINT_ABI_V1;
            paint.struct_size = sizeof(paint);
            paint.generation = paint.freeze_generation = next->generation;
            paint.world_slot = c + 2u;
            paint.kind = next->slots[c].kind;
            memcpy(paint.hero, next->slots[c].hero, sizeof(paint.hero));
            if (paint.kind == LSS_SLOT_AI_CUSTOM) {
                paint.has_paint = 1u;
                lstrcpynA(paint.chapter_key, "test_custom", sizeof(paint.chapter_key));
            }
        }
        return true;
    }
    return BuildNativeStartCustomPaint(kStartPaintSources, *next, paints, PendingTwoHumanOrigAiSlot());
}

int ReadFrozenAiPaint(unsigned worldSlot, LssFrozenAiPaintV1* out, unsigned outSize) {
#if !defined(LSS_LOCAL_PLAY_ONLY)
    if (lss::open_sync::HasActiveGuestOpenSession()) {
        return (out && outSize == sizeof(*out) &&
                lss::open_sync::ReadActiveGuestOpenAiPaint(worldSlot, out)) ? 1 : 0;
    }
#endif
    return g_sessionCoordinator.ReadCustomPaint(worldSlot, out, outSize);
}


static bool BuildFrozenRandomPaint(const LssSessionStateV1* next,
                            LssFrozenRandomPaintV1 out[2][LSS_FROZEN_RANDOM_HERO_COUNT]) {
    if (g_testEngine && g_testStartFreezePorts.active) {
        ObserveStartFreezePort(2u, next);
        if (g_testStartFreezePorts.failPort == 2u) return false;
        memset(out, 0, 2u * LSS_FROZEN_RANDOM_HERO_COUNT * sizeof(out[0][0]));
        for (unsigned c = 0u; c < 2u; ++c) {
            if (next->slots[c].kind != LSS_SLOT_AI_RANDOM) continue;
            for (unsigned h = 0u; h < LSS_FROZEN_RANDOM_HERO_COUNT; ++h) {
                LssFrozenRandomPaintV1& paint = out[c][h];
                paint.abi_version = LSS_FROZEN_RANDOM_PAINT_ABI_V1;
                paint.struct_size = sizeof(paint);
                paint.generation = paint.freeze_generation = next->generation;
                paint.world_slot = c + 2u;
                paint.hero_index = h;
                paint.valid = 1u;
                lstrcpynA(paint.chapter_key, "test_random", sizeof(paint.chapter_key));
            }
        }
        return true;
    }
    return BuildNativeStartRandomPaint(kStartPaintSources, *next, out);
}

int ReadFrozenRandomPaint(unsigned worldSlot, unsigned hero, LssFrozenRandomPaintV1* out, unsigned size) {
#if !defined(LSS_LOCAL_PLAY_ONLY)
    if (lss::open_sync::HasActiveGuestOpenSession()) {
        return (out && size == sizeof(*out) &&
                lss::open_sync::ReadActiveGuestOpenRandomPaint(worldSlot, hero, out)) ? 1 : 0;
    }
#endif
    return g_sessionCoordinator.ReadRandomPaint(worldSlot, hero, out, size);
}

bool CommitSessionSnapshot(LssSessionStateV1* next) {
    if (!g_sessionCoordinator.CommitStart(next)) return false;
#if !defined(LSS_LOCAL_PLAY_ONLY)
    lvoi::NotifySessionChanged();
#endif
    return true;
}

bool NativeStartEditorsReady() {
    return !NativeCompanionInventorySessionActive() && !NativeHostInventorySessionActive() &&
        !g_hostNativeEditor.active() &&
        CanObserveCompanionLobbyLevels(LssCompanionHeroEditorActive(),
                                      NativeCompanionInventorySessionActive(),
                                      g_editorDraft.Current().active);
}

const NativeLocalStartPorts& NativeLobbyStartBindings() {
    static const NativeLocalStartPorts ports = {
        g_sessionCoordinator,
        g_base,
        g_engineThreadId,
        g_testEngine,
        g_refuseReason,
        g_slotCompositionRejects,
        CopyUnifiedSettings,
        NativeStartEditorsReady,
        FillSessionTuple,
        FillSessionTupleForSettings,
        UnifiedKindFromText,
        DetachedAiHeroIndex,
        NativeCustomSavedLoadoutValid,
    };
    return ports;
}

typedef bool (*PersistPickForStartFn)(unsigned mode);

unsigned g_startPersistTestCalls = 0u;
unsigned g_startPersistTestMode = 0xFFFFFFFFu;
bool CountStartPersistForTest(unsigned mode) {
    ++g_startPersistTestCalls;
    g_startPersistTestMode = mode;
    return true;
}

bool PersistPickAfterCandidateValidation(unsigned mode, const LssSessionStateV1* candidate,
                                         bool persist, PersistPickForStartFn persistPick) {
    if (!LocalCandidateCanFreeze(candidate) || candidate->legacy_mode != mode) return false;
    return !persist || (persistPick && persistPick(mode));
}

const NativeLocalMapEnvironment& NativeLocalMapBindings() {
    static const NativeLocalMapEnvironment environment = {g_base, kImageBase, FormVtableExpected, ReadSessionSnapshot};
    return environment;
}

bool CaptureLocalMapSetterInput(unsigned form, unsigned generation) {
    if (g_testEngine && g_testStartSpiesEnabled) {
        ++g_testMapCaptureAttempts;
        return true; // the paired fake setter below cannot touch the engine
    }
    return CaptureNativeLocalMapSelection(form, generation);
}

void TryLocalMapSetter(const char* trigger) {
    if (g_testEngine && g_testStartSpiesEnabled) {
        ++g_testMapSetterAttempts;
        return;
    }
    ApplyNativeLocalMapSelection(trigger);
}


const NativeLobbyStartDispatchPorts& NativeLobbyStartDispatchBindings() {
    static const NativeLobbyStartDispatchPorts ports = {
        g_lobbyModeSelection,
        g_companionSlotControls,
        g_lobbyLocalStartCountdown,
        g_unifiedConfiguration,
        g_unifiedSettingsBusy,
        g_nativeAiGearStockBackDiagnosticHold,
        g_nativeLobbyVisibilityDiagnosticHold,
        g_testStartSpiesEnabled,
        g_index,
        g_slotGets,
        []() {
            return CanObserveCompanionLobbyLevels(LssCompanionHeroEditorActive(),
                                                  NativeCompanionInventorySessionActive(),
                                                  g_editorDraft.Current().active);
        },
        SetMatchHudGeneration,
        FakeNativeStartSearchSpy,
    };
    return ports;
}

}  // namespace lss::ui

extern "C" __declspec(dllexport) int __cdecl LssQuerySessionStateV1(LssSessionStateV1* out,
                                                                        LssU32 out_size) {
    if (!out || out_size < sizeof(LssSessionStateV1)) return 0;
    return lss::ui::ReadSessionSnapshot(out) ? 1 : 0;
}

extern "C" __declspec(dllexport) int __cdecl LssQueryFrozenAiPaintV1(
    LssU32 world_slot, LssFrozenAiPaintV1* out, LssU32 out_size) {
    if (out && out_size == offsetof(LssFrozenAiPaintV1, palette)) {
        LssFrozenAiPaintV1 current = {};
        if (!lss::ui::ReadFrozenAiPaint(world_slot, &current, sizeof(current)) || current.palette.present)
            return 0;
        current.struct_size = out_size;
        memcpy(out, &current, out_size);
        return 1;
    }
    return lss::ui::ReadFrozenAiPaint(world_slot, out, out_size);
}

extern "C" __declspec(dllexport) int __cdecl LssQueryFrozenRandomPaintV1(
    LssU32 world_slot, LssU32 hero_index, LssFrozenRandomPaintV1* out, LssU32 out_size) {
    return lss::ui::ReadFrozenRandomPaint(world_slot, hero_index, out, out_size);
}

extern "C" __declspec(dllexport) int __cdecl LssQueryFrozenHostProfileBankV1(
    LssFrozenHostProfileBankV1* out, LssU32 out_size) {
#if !defined(LSS_LOCAL_PLAY_ONLY)
    if (lss::open_sync::HasActiveGuestOpenSession()) {
        if (!out || out_size != sizeof(*out)) return 0;
        memset(out, 0, sizeof(*out));
        return lss::open_sync::ReadActiveGuestOpenHostBank(out);
    }
#endif
    return lss::ui::g_sessionCoordinator.ReadHostProfileBank(out, out_size);
}

extern "C" __declspec(dllexport) int __cdecl LssQueryFrozenGuestProfileBankV1(
    LssFrozenHostProfileBankV1* out, LssU32 out_size) {
#if !defined(LSS_LOCAL_PLAY_ONLY)
    if (!out || out_size != sizeof(*out)) return 0;
    memset(out, 0, sizeof(*out));
    return lss::open_sync::ReadActiveOpenGuestBank(out);
#else
    (void)out;
    (void)out_size;
    return LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
#endif
}

extern "C" __declspec(dllexport) int __cdecl LssQueryFrozenGuestProfileBankAtV1(
    unsigned guest_index, LssFrozenHostProfileBankV1* out, LssU32 out_size) {
#if !defined(LSS_LOCAL_PLAY_ONLY)
    if (!out || out_size != sizeof(*out)) return 0;
    memset(out, 0, sizeof(*out));
    return lss::open_sync::ReadActiveOpenGuestBankAt(guest_index, out);
#else
    (void)guest_index;
    (void)out;
    (void)out_size;
    return LSS_FROZEN_HOST_QUERY_UNAVAILABLE;
#endif
}

namespace lss::ui {
unsigned PendingTwoHumanOrigAiSlot();
}  // namespace lss::ui

extern "C" __declspec(dllexport) int __cdecl LssQueryOpenOrigAiSlotV1(unsigned* out_slot) {
    if (!out_slot) return 0;
#if !defined(LSS_LOCAL_PLAY_ONLY)
    if (lss::open_sync::ReadActiveOpenOrigAiSlot(out_slot)) return 1;
#endif
    const unsigned pending = lss::ui::PendingTwoHumanOrigAiSlot();
    if (pending < 2u) {
        *out_slot = pending;
        return 1;
    }
    return 0;
}

extern "C" __declspec(dllexport) int __cdecl LssQueryOpenAckedGuestUidV1(
    unsigned* out_lo, unsigned* out_hi) {
    if (!out_lo || !out_hi) return 0;
    *out_lo = 0u;
    *out_hi = 0u;
#if !defined(LSS_LOCAL_PLAY_ONLY)
    return lss::open_sync::ReadAckedGuestOpenUid(out_lo, out_hi) ? 1 : 0;
#else
    return 0;
#endif
}

extern "C" __declspec(dllexport) int __cdecl LssQueryOpenAckedGuestUidsV1(
    unsigned out_lo[2], unsigned out_hi[2], unsigned* out_count) {
    if (!out_lo || !out_hi || !out_count) return 0;
    out_lo[0] = out_lo[1] = 0u;
    out_hi[0] = out_hi[1] = 0u;
    *out_count = 0u;
#if !defined(LSS_LOCAL_PLAY_ONLY)
    return lss::open_sync::ReadAckedGuestOpenUids(out_lo, out_hi, out_count) ? 1 : 0;
#else
    return 0;
#endif
}

extern "C" __declspec(dllexport) int __cdecl LssQueryTwoHumanOpenAiHeroesV1(
    unsigned* out_host_hero, unsigned* out_guest_hero,
    unsigned* out_host_uid_lo, unsigned* out_host_uid_hi,
    unsigned* out_guest_uid_lo, unsigned* out_guest_uid_hi) {
    if (!out_host_hero || !out_guest_hero || !out_host_uid_lo || !out_host_uid_hi ||
        !out_guest_uid_lo || !out_guest_uid_hi) {
        return 0;
    }
    *out_host_hero = 0u;
    *out_guest_hero = 0u;
    *out_host_uid_lo = 0u;
    *out_host_uid_hi = 0u;
    *out_guest_uid_lo = 0u;
    *out_guest_uid_hi = 0u;
#if !defined(LSS_LOCAL_PLAY_ONLY)
    lss::open_sync::ActiveTwoHumanHeroes info = {};
    if (!lss::open_sync::ReadActiveOpenTwoHumanHeroes(&info)) return 0;
    *out_host_hero = info.hostHeroIndex;
    *out_guest_hero = info.guestHeroIndex;
    *out_host_uid_lo = info.hostUidLo;
    *out_host_uid_hi = info.hostUidHi;
    *out_guest_uid_lo = info.guestUidLo;
    *out_guest_uid_hi = info.guestUidHi;
    return 1;
#else
    return 0;
#endif
}

extern "C" __declspec(dllexport) int __cdecl LssQueryMultiHumanOpenAiHeroesV1(
    unsigned* out_guest_count,
    unsigned* out_host_hero, unsigned out_guest_hero[2],
    unsigned* out_host_uid_lo, unsigned* out_host_uid_hi,
    unsigned out_guest_uid_lo[2], unsigned out_guest_uid_hi[2]) {
    if (!out_guest_count || !out_host_hero || !out_guest_hero ||
        !out_host_uid_lo || !out_host_uid_hi || !out_guest_uid_lo || !out_guest_uid_hi) {
        return 0;
    }
    *out_guest_count = 0u;
    *out_host_hero = 0u;
    *out_host_uid_lo = 0u;
    *out_host_uid_hi = 0u;
    out_guest_hero[0] = out_guest_hero[1] = 0u;
    out_guest_uid_lo[0] = out_guest_uid_lo[1] = 0u;
    out_guest_uid_hi[0] = out_guest_uid_hi[1] = 0u;
#if !defined(LSS_LOCAL_PLAY_ONLY)
    lss::open_sync::ActiveMultiHumanHeroes info = {};
    if (!lss::open_sync::ReadActiveOpenMultiHumanHeroes(&info) ||
        info.guestCount == 0u || info.guestCount > 2u) {
        return 0;
    }
    *out_guest_count = info.guestCount;
    *out_host_hero = info.hostHeroIndex;
    *out_host_uid_lo = info.hostUidLo;
    *out_host_uid_hi = info.hostUidHi;
    for (unsigned i = 0u; i < info.guestCount; ++i) {
        out_guest_hero[i] = info.guestHeroIndex[i];
        out_guest_uid_lo[i] = info.guestUidLo[i];
        out_guest_uid_hi[i] = info.guestUidHi[i];
    }
    return 1;
#else
    return 0;
#endif
}

static volatile LONG g_projectedPartyRowHero[3] = { -1L, -1L, -1L };

extern "C" void __cdecl LssRecordProjectedPartyRowHeroV1(unsigned row, unsigned hero) {
    if (row >= 3u) return;
    const LONG value = (hero < lss::kHeroCount) ? static_cast<LONG>(hero) : -1L;
    InterlockedExchange(&g_projectedPartyRowHero[row], value);
}

extern "C" int __cdecl LssQueryProjectedPartyRowHeroV1(unsigned row, unsigned* out_hero) {
    if (!out_hero || row >= 3u) return 0;
    const LONG value = InterlockedCompareExchange(&g_projectedPartyRowHero[row], -1L, -1L);
    if (value < 0L || value >= static_cast<LONG>(lss::kHeroCount)) return 0;
    *out_hero = static_cast<unsigned>(value);
    return 1;
}

namespace lss::ui {

bool ReadFrozenLocalHostPaint(const LssSessionStateV1& session, lss::LocalHostPaint* out) {
#if !defined(LSS_LOCAL_PLAY_ONLY)
    if (lss::open_sync::HasActiveGuestOpenSession()) {
        return lss::open_sync::ReadActiveGuestOpenHostPaint(session, out);
    }
#endif
    return g_sessionCoordinator.ReadHostPaint(session, out);
}

bool ReadFrozenOpenGuestPaint(const LssSessionStateV1& session, lss::LocalHostPaint* out) {
    if (!out) return false;
    *out = {};
#if !defined(LSS_LOCAL_PLAY_ONLY)
    return lss::open_sync::ReadActiveOpenGuestPaint(session, out);
#else
    (void)session;
    return false;
#endif
}

bool ReadFrozenOpenGuestPaintAt(unsigned guestIndex,
                                const LssSessionStateV1& session,
                                lss::LocalHostPaint* out) {
    if (!out) return false;
    *out = {};
#if !defined(LSS_LOCAL_PLAY_ONLY)
    return lss::open_sync::ReadActiveOpenGuestPaintAt(guestIndex, session, out);
#else
    (void)guestIndex;
    (void)session;
    return false;
#endif
}

} // namespace lss::ui

// ===========================================================================
//  Lifecycle
// ===========================================================================
#if defined(LSS_UNIFIED_RUNTIME)
namespace lss { namespace runtime {
ComponentStatus StartLastStandInterface(const RuntimeContext& context) {
    if (!context.runtime_module || !context.startup_settings || !context.configuration)
        return {ComponentState::Failed, "interface_context_missing"};
    HMODULE self = 0;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&StartLastStandInterface), &self) ||
        self != context.runtime_module)
        return {ComponentState::Failed, "interface_module_mismatch"};
    if (lss::ui::g_unifiedPatchAttempted)
        return {ComponentState::Failed, "interface_already_attempted"};
    lss::ui::g_unifiedStartupSettings = *context.startup_settings;
    lss::ui::g_unifiedConfiguration = context.configuration;
    lss::ui::g_unifiedContextValid = true;
    InterlockedExchange(&lss::ui::g_unifiedActive, 0);
    if (!lss::ui::Install()) {
        return {ComponentState::Failed, lss::ui::g_refuseReason && lss::ui::g_refuseReason[0] &&
            lstrcmpA(lss::ui::g_refuseReason, "none") != 0 ? lss::ui::g_refuseReason : "interface_install_refused"};
    }
    InterlockedExchange(&lss::ui::g_unifiedActive, 1);
    return {ComponentState::Ready, "interface_ready"};
}
ComponentStatus StopLastStandInterface() {
    InterlockedExchange(&lss::ui::g_unifiedActive, 0);
    // Native callbacks, including editor cleanup, have no common in-flight
    // drain. Keep the pages and host-owned context alive rather than freeing.
    if (lss::ui::g_unifiedPatchAttempted || lss::ui::g_stubMem)
        return {ComponentState::Failed, "interface_quiescence_unproven"};
    return {ComponentState::Stopped, "interface_stopped"};
}
} } // namespace lss::runtime
#else
BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        lss::ui::Install();
    } else if (reason == DLL_PROCESS_DETACH) {
        lss::ui::Uninstall();
    }
    return TRUE;
}
#endif
