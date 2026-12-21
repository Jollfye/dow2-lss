#pragma once

#include <windows.h>
#include "../../../../core/session/session_state.h"

namespace lss {
struct LastStandSettings;
struct LastStandSettingsOrigins;
struct LocalHostPaint;
class ConfigurationService;
}

namespace lss::ui {

class SessionCoordinator;
class LobbyModeSelection;
class CompanionSlotControls;
class LobbyLocalStartCountdown;

struct NativeLocalStartPorts {
    SessionCoordinator& session;
    const unsigned& imageBase;
    const DWORD& engineThread;
    const bool& testEngine;
    const char*& refusal;
    unsigned& compositionRejects;

    bool (*copySettings)(lss::LastStandSettings*, unsigned*, lss::LastStandSettingsOrigins*);
    bool (*editorsReady)();
    bool (*fillSessionTuple)(unsigned legacyMode, LssSessionStateV1*);
    bool (*fillAiTuple)(const char* const kinds[2], LssSessionStateV1*,
                        const lss::LastStandSettings&, const lss::LastStandSettingsOrigins&,
                        bool explicitLevels);
    LssSlotKindV1 (*kindFromText)(const char*);
    int (*heroIndex)(const char*);
    bool (*savedCustomLoadoutValid)(unsigned slot, unsigned hero, unsigned level,
                                    const unsigned* gear, unsigned gearCount, const char** refusal);
};

const NativeLocalStartPorts& NativeLobbyStartBindings();

struct NativeLobbyStartDispatchPorts {
    LobbyModeSelection& modeSelection;
    CompanionSlotControls& companionSlots;
    LobbyLocalStartCountdown& countdown;
    lss::ConfigurationService* const& configuration;
    const bool& configurationBusy;
    const bool& inventoryBackDiagnosticHold;
    const bool& lobbyVisibilityDiagnosticHold;
    const bool& testStartSpiesEnabled;
    const unsigned& modeControlIndex;
    unsigned& slotReads;

    bool (*companionControlsIdle)();
    void (*setMatchHudGeneration)(unsigned generation);
    unsigned (__stdcall *testNativeStart)(unsigned form);
};

const NativeLobbyStartDispatchPorts& NativeLobbyStartDispatchBindings();
extern bool g_startInHandler;
unsigned StartDispatch(unsigned form);
unsigned DispatchLobbyStart(unsigned form);

bool LocalStartPartyHasOnlyHost(unsigned form);
bool LocalStartPartyHasTwoHumans(unsigned form);
bool BuildSessionCandidate(unsigned legacyMode, LssGlobalModeV1 mode, LssStartKindV1 startKind,
                           LssSessionStateV1* candidate);
bool AiCompositionValid(const char* const kinds[2], const char** reason);
bool BuildAiSessionCandidate(unsigned legacyMode, const char* const kinds[2], LssSessionStateV1* candidate,
                             const lss::LastStandSettings* settings,
                             const lss::LastStandSettingsOrigins* origins);
bool LocalCandidateCanFreeze(const LssSessionStateV1* candidate,
                             unsigned customOriginSlotOverride = 0xFFFFFFFFu);
bool CommitLocalSessionSnapshot(unsigned form, LssSessionStateV1* candidate,
                                const lss::LastStandSettings& settings,
                                const lss::LastStandSettingsOrigins& origins, unsigned revision);
unsigned PendingTwoHumanOrigAiSlot();
void PollPendingHostOpenSync();
void ClearPendingHostOpenSync();
void EnsureGuestOpenMatchProgressionPrepared();
void SyncGuestOpenMatchArming(unsigned imageBase);
bool ReadNativeLocalHostHeroIndex(unsigned imageBase, unsigned* heroOut);
bool CaptureLocalHostLobbyPaint(unsigned form, lss::LocalHostPaint* out);

void StartLogInvalidExplicitPaint(unsigned generation);
void StartLogFrozen(const LssSessionStateV1& session);

}  // namespace lss::ui

extern "C" int __cdecl LssPollHostOpenSyncReadyV1(void);
extern "C" int __cdecl LssLocalStartMapPendingV1(void);
