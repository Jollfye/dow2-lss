#ifndef LSS_RUNTIME_COMPONENT_CONTRACT_H
#define LSS_RUNTIME_COMPONENT_CONTRACT_H

// Same-image, x86-only internal contract. The existing versioned session,
// paint and GameState diagnostic records remain the authority for their data.
#include <windows.h>
#include "../../../../core/session/session_state.h"
#include "../../../../core/session/profiles/frozen_paint.h"
#include "../../../../core/session/profiles/frozen_random_paint.h"
#include "../../../../core/session/profiles/frozen_host_profile.h"
#include "../../../../storage/config/config_service.h"
#include "../../game_state/validate_gate/game_state_validate_context.h"

namespace lss::lobby { struct HostLobbyContext; }

namespace lss {
namespace runtime {

// The host owns the context, strings, and configuration service for the entire
// component lifetime. Paths are absolute and resolved once by the host; a
// component never owns or modifies the strings. install_root is the game root;
// the true image is <install_root>\LSS\LSS.dll and the one configuration file
// is <install_root>\LSS\LSS.ini. The module is the HMODULE received by the one
// real DLL_PROCESS_ATTACH, not the game executable.
// startup_settings is a host-owned immutable copy. configuration has exactly
// one serialized owner after handoff; asynchronous components must use the
// copied settings or session providers, never read the service concurrently.
struct RuntimeContext {
    HMODULE runtime_module;
    const char* install_root;
    const char* configuration_file;
    const char* diagnostics_directory; // null unless diagnostics are requested
    DiagnosticsSettings diagnostics;  // independent logs/tracing/developer_probes
    const LastStandSettings* startup_settings;
    ConfigurationService* configuration;
};

enum class ComponentId : unsigned {
    LobbyValidateCallerContext = 0,
    GameState = LobbyValidateCallerContext, // existing diagnostics component identity
    LobbyPlayerValidation,
    LobbyStartEligibility,
    LobbyHostRegistration,
    VanillaOnlineIdentity,
    LoadingCompanionRows,
    LobbyHeroRaceLookup,
    MatchParticipantIdentity,
    LobbyStartSlots,
    LobbyPartyPresentation,
    LoadingCompanionProgress,
    LoadingPromptAcknowledger,
    CompanionLoadoutDisplay,
    MatchMissionBridge,
    LastStandInterface,
    Count
};

enum class ComponentState : unsigned {
    NotStarted = 0, Starting, Pending, Ready, Disabled, SelfTestOnly, Failed,
    Stopping, Stopped
};

// reason is a stable, nonempty component-owned static string of at most 127
// bytes, not a pointer to stack or mutable log storage. The host snapshots it
// before publishing status.
struct ComponentStatus {
    ComponentState state;
    const char* reason;
};

// Called exactly once per start attempt on the host worker, outside loader
// lock. Start may have partially changed state even when it reports failure;
// Stop must therefore accept every attempted start. A disabled product-required
// component or self-test-only result is never Ready; named refusal is Failed.
// MatchMissionBridge can additionally return Pending; its Poll returns Pending,
// Ready or Failed without starting work.
// Stop prevents subsequent installation/callback admission, safely quiesces
// owned work and returns Stopped or Failed. It may wait only outside loader
// lock. Failed means cleanup was not proven and the host remains failed/pinned.
// LobbyValidateCallerContext is the explicit exception: its existing hooks have no live
// unhook operation. If any are installed, its Stop reports Failed and retains
// their process-lifetime image; it must not close their live logger as if the
// process were detaching. Runtime failure remains visible to the caller.
ComponentStatus StartLobbyValidateCallerContext(const RuntimeContext& context);
ComponentStatus StopLobbyValidateCallerContext();
ComponentStatus StartLobbyPlayerValidation(const RuntimeContext& context);
ComponentStatus StopLobbyPlayerValidation();
ComponentStatus StartLobbyStartEligibility(const RuntimeContext& context);
ComponentStatus StopLobbyStartEligibility();
ComponentStatus StartLobbyHostRegistration(const RuntimeContext& context);
ComponentStatus StopLobbyHostRegistration();
ComponentStatus StartVanillaOnlineIdentity(const RuntimeContext& context);
ComponentStatus StopVanillaOnlineIdentity();
ComponentStatus StartLoadingCompanionRows(const RuntimeContext& context);
ComponentStatus StopLoadingCompanionRows();
ComponentStatus StartLobbyHeroRaceLookup(const RuntimeContext& context);
ComponentStatus StopLobbyHeroRaceLookup();
ComponentStatus StartMatchParticipantIdentity(const RuntimeContext& context);
ComponentStatus StopMatchParticipantIdentity();
ComponentStatus StartLobbyStartSlots(const RuntimeContext& context);
ComponentStatus StopLobbyStartSlots();
ComponentStatus StartLobbyPartyPresentation(const RuntimeContext& context);
ComponentStatus StopLobbyPartyPresentation();
ComponentStatus StartLoadingCompanionProgress(const RuntimeContext& context);
ComponentStatus StopLoadingCompanionProgress();
ComponentStatus StartLoadingPromptAcknowledger(const RuntimeContext& context);
ComponentStatus StopLoadingPromptAcknowledger();
ComponentStatus StartCompanionLoadoutDisplay(const RuntimeContext& context);
ComponentStatus StopCompanionLoadoutDisplay();
ComponentStatus StartMatchMissionBridge(const RuntimeContext& context);
ComponentStatus PollMatchMissionBridge();
// Nonblocking cancellation request; StopMatchMissionBridge must wait for any
// in-flight attempt outside loader lock before restoring its hook. No later
// retry may start after this request.
void RequestMatchMissionBridgeStop();
ComponentStatus StopMatchMissionBridge();
ComponentStatus StartLastStandInterface(const RuntimeContext& context);
ComponentStatus StopLastStandInterface();

// Same signatures and calling conventions as the existing providers. This is
// not a generic symbol registry: each field names its one owning API.
typedef int (__cdecl *ReadCompanionLoadoutCellsFn)(unsigned slot1,
    unsigned generation, unsigned hero, const unsigned* ordinals,
    unsigned count, unsigned* out_cells);

struct LastStandInterfaceProviders {
    LssQuerySessionStateV1Fn query_session;
    LssPollEditableSessionV1Fn poll_editable;
    LssQueryFrozenAiPaintV1Fn query_frozen_ai_paint;
    LssQueryFrozenRandomPaintV1Fn query_frozen_random_paint;
    LssQueryFrozenHostProfileBankV1Fn query_frozen_host_profile_bank;
    ReadFrozenHostPaintFn read_frozen_host_paint;
    ReadCompanionLoadoutCellsFn read_custom_gear_cells;
    int (__cdecl *read_host_lobby_context)(unsigned hero, lobby::HostLobbyContext* out);
    int (__cdecl *read_guest_lobby_context)(unsigned hero, lobby::HostLobbyContext* out);
    int (__cdecl *read_guest_lobby_context_at)(unsigned guest_index, unsigned hero,
                                               lobby::HostLobbyContext* out);
    LssQueryFrozenHostProfileBankV1Fn query_frozen_guest_profile_bank;
    int (__cdecl *query_frozen_guest_profile_bank_at)(unsigned guest_index,
                                                      LssFrozenHostProfileBankV1* out,
                                                      LssU32 out_size);
    ReadFrozenHostPaintFn read_frozen_guest_paint;
    bool (*read_frozen_guest_paint_at)(unsigned guest_index,
                                       const LssSessionStateV1& expected,
                                       LocalHostPaint* out);
    void (__cdecl *record_projected_party_row_hero)(unsigned row, unsigned hero);
    int (__cdecl *query_projected_party_row_hero)(unsigned row, unsigned* out_hero);
    int (__cdecl *query_open_orig_ai_slot)(unsigned* out_slot);
    int (__cdecl *poll_host_open_sync_ready)(void);
    int (__cdecl *poll_local_map_pending)(void);
    int (__cdecl *query_open_acked_guest_uid)(unsigned* out_lo, unsigned* out_hi);
    int (__cdecl *query_open_acked_guest_uids)(unsigned out_lo[2], unsigned out_hi[2],
                                               unsigned* out_count);
    int (__cdecl *query_two_human_open_ai_heroes)(
        unsigned* out_host_hero, unsigned* out_guest_hero,
        unsigned* out_host_uid_lo, unsigned* out_host_uid_hi,
        unsigned* out_guest_uid_lo, unsigned* out_guest_uid_hi);
    int (__cdecl *query_multi_human_open_ai_heroes)(
        unsigned* out_guest_count,
        unsigned* out_host_hero, unsigned out_guest_hero[2],
        unsigned* out_host_uid_lo, unsigned* out_host_uid_hi,
        unsigned out_guest_uid_lo[2], unsigned out_guest_uid_hi[2]);
};

struct GameStateProviders {
    LssQueryValidateCallerContextV1Fn query_validate;
    LssQueryValidateCallerContextDiagV1Fn query_validate_diag_v1;
    LssQueryValidateCallerContextDiagV2Fn query_validate_diag_v2;
};

// Each successful lease owns one in-flight admission until destruction. The
// host closes admission and drains all such leases outside loader lock before
// stopping a provider. Pointers must never escape the lifetime of their lease.
// Each provider becomes available after its own owner reaches Ready, even if
// another component is Pending. Both are revoked when the host fails or stops.
// Existing version/size, thread and generation rules still apply to each call.
class LastStandInterfaceProviderLease {
public:
    LastStandInterfaceProviderLease();
    ~LastStandInterfaceProviderLease();
    bool available() const { return acquired_; }
    const LastStandInterfaceProviders& providers() const { return providers_; }
private:
    LastStandInterfaceProviderLease(const LastStandInterfaceProviderLease&);
    LastStandInterfaceProviderLease& operator=(const LastStandInterfaceProviderLease&);
    LastStandInterfaceProviders providers_;
    bool acquired_;
};

class GameStateProviderLease {
public:
    GameStateProviderLease();
    ~GameStateProviderLease();
    bool available() const { return acquired_; }
    const GameStateProviders& providers() const { return providers_; }
private:
    GameStateProviderLease(const GameStateProviderLease&);
    GameStateProviderLease& operator=(const GameStateProviderLease&);
    GameStateProviders providers_;
    bool acquired_;
};

} // namespace runtime
} // namespace lss

#endif // LSS_RUNTIME_COMPONENT_CONTRACT_H
