#ifndef LSS_LOBBY_RETURN_LIFECYCLE_H
#define LSS_LOBBY_RETURN_LIFECYCLE_H

#include <windows.h>
#include "../../../../../core/session/session_state.h"

namespace lss::ui {

enum class LobbyReturnDebrief { NativeRefused, SnapshotRefused, Recorded };
enum class LobbyReturnStopPreparation { NativeRefused, SnapshotRefused, Prepared };
enum class LobbyReturnStopCompletion { NativeRefused, SnapshotRefused, Recorded };
enum class LobbyReturnRearm {
    NoWitness, ForeignEngineThread, StaleGameStop, SnapshotRefused, PublishRefused, Published
};

struct LobbyReturnStopWitness {
    LobbyReturnStopPreparation result;
    unsigned generation;
};

// These copied values let the native adapter describe the outcome without
// retaining the snapshot or making diagnostics part of the decision.
struct LobbyReturnRearmResult {
    LobbyReturnRearm result;
    bool snapshotRead, debriefSeen, stoppedCurrent;
    unsigned stopGeneration, phase, generation, freezeGeneration, validity;
};

// Operations and context are borrowed only for the synchronous call. The
// production completion operation binds the shared IsCompleteFrozenSession
// predicate; publication binds the existing SessionCoordinator. The diagnostic
// debrief notification may be null and cannot affect the protocol. Every other
// operation used by an event is required.
struct LobbyReturnPorts {
    void* context;
    bool (*readSession)(void*, LssSessionStateV1*);
    bool (*isCompleteFrozenSession)(void*, const LssSessionStateV1*);
    bool (*isEngineThread)(void*);
    void (*closeCountdown)(void*, const char* reason);
    void (*debriefNotification)(void*, LobbyReturnDebrief, const LssSessionStateV1*);
    bool (*publishFreshLobby)(void*, const LssSessionStateV1*);
    void (*resetLobbyObservations)(void*);
};

// One DLL-lifetime owner of the actual interlocked witnesses and return
// protocol. Native facts, frames, original calls and hooks remain in adapters.
class LobbyReturnLifecycle {
public:
    constexpr LobbyReturnLifecycle() : debriefSeen_(0), gameStopGeneration_(0) {}
    LobbyReturnLifecycle(const LobbyReturnLifecycle&) = delete;
    LobbyReturnLifecycle& operator=(const LobbyReturnLifecycle&) = delete;
    LobbyReturnLifecycle(LobbyReturnLifecycle&&) = delete;
    LobbyReturnLifecycle& operator=(LobbyReturnLifecycle&&) = delete;

    LobbyReturnDebrief DebriefAfterNative(bool originalPresent, bool receiverPinned,
                                         bool engineThread, const LobbyReturnPorts& ports);
    LobbyReturnStopWitness PrepareGameStop(bool nativePreconditions, const LobbyReturnPorts& ports);
    LobbyReturnStopCompletion CompleteGameStop(bool nativePreconditions, unsigned witness,
                                                const LobbyReturnPorts& ports);
    LobbyReturnRearmResult VisibleLobby(const LobbyReturnPorts& ports);

    bool DebriefSeen() const;
    bool CompletedGameStopIs(unsigned generation) const;
    void DebriefUninstallAttempted();
    void GameStopHookRestored();

private:
    friend struct LobbyReturnLifecycleTestAccess;
    static bool PrepareEditableLobby(const LssSessionStateV1* current, bool hasWitness,
                                     bool lobbyVisible, LssSessionStateV1* next,
                                     const LobbyReturnPorts& ports);
    mutable volatile LONG debriefSeen_;
    mutable volatile LONG gameStopGeneration_;
};

}  // namespace lss::ui
#endif
