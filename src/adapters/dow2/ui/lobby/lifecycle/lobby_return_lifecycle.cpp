#include "lobby_return_lifecycle.h"

namespace lss::ui {

LobbyReturnDebrief LobbyReturnLifecycle::DebriefAfterNative(
    bool originalPresent, bool receiverPinned, bool engineThread, const LobbyReturnPorts& ports) {
    if (!originalPresent || !receiverPinned || !engineThread) {
        if (ports.debriefNotification)
            ports.debriefNotification(ports.context, LobbyReturnDebrief::NativeRefused, 0);
        return LobbyReturnDebrief::NativeRefused;
    }

    LssSessionStateV1 current;
    if (!ports.readSession(ports.context, &current) ||
        !ports.isCompleteFrozenSession(ports.context, &current)) {
        if (ports.debriefNotification)
            ports.debriefNotification(ports.context, LobbyReturnDebrief::SnapshotRefused, 0);
        return LobbyReturnDebrief::SnapshotRefused;
    }
    InterlockedExchange(&debriefSeen_, 1);
    ports.closeCountdown(ports.context, "debrief");
    if (ports.debriefNotification)
        ports.debriefNotification(ports.context, LobbyReturnDebrief::Recorded, &current);
    return LobbyReturnDebrief::Recorded;
}

LobbyReturnStopWitness LobbyReturnLifecycle::PrepareGameStop(
    bool nativePreconditions, const LobbyReturnPorts& ports) {
    LobbyReturnStopWitness result = { LobbyReturnStopPreparation::NativeRefused, 0u };
    if (!nativePreconditions) return result;

    LssSessionStateV1 current;
    if (!ports.readSession(ports.context, &current) ||
        !ports.isCompleteFrozenSession(ports.context, &current)) {
        result.result = LobbyReturnStopPreparation::SnapshotRefused;
        return result;
    }
    result.result = LobbyReturnStopPreparation::Prepared;
    result.generation = current.freeze_generation;
    return result;
}

LobbyReturnStopCompletion LobbyReturnLifecycle::CompleteGameStop(
    bool nativePreconditions, unsigned witness, const LobbyReturnPorts& ports) {
    if (!nativePreconditions || !witness) return LobbyReturnStopCompletion::NativeRefused;

    LssSessionStateV1 current;
    if (!ports.readSession(ports.context, &current) ||
        !ports.isCompleteFrozenSession(ports.context, &current) ||
        current.freeze_generation != witness) return LobbyReturnStopCompletion::SnapshotRefused;
    InterlockedExchange(&gameStopGeneration_, (LONG)current.freeze_generation);
    return LobbyReturnStopCompletion::Recorded;
}

bool LobbyReturnLifecycle::PrepareEditableLobby(const LssSessionStateV1* current,
                                                 bool hasWitness, bool lobbyVisible,
                                                 LssSessionStateV1* next,
                                                 const LobbyReturnPorts& ports) {
    if (!next || !hasWitness || !lobbyVisible ||
        !ports.isCompleteFrozenSession(ports.context, current) ||
        current->generation == 0xFFFFFFFFu) return false;
    *next = *current;
    next->phase = LSS_SESSION_EDITABLE;
    next->start_kind = LSS_START_NONE;
    next->generation = current->generation + 1u;
    next->freeze_generation = 0u;
    return true;
}

LobbyReturnRearmResult LobbyReturnLifecycle::VisibleLobby(const LobbyReturnPorts& ports) {
    LobbyReturnRearmResult result = {};
    result.result = LobbyReturnRearm::NoWitness;
    result.debriefSeen = InterlockedCompareExchange(&debriefSeen_, 0, 0) != 0;
    result.stopGeneration = (unsigned)InterlockedCompareExchange(&gameStopGeneration_, 0, 0);
    if (!result.debriefSeen && !result.stopGeneration) return result;
    if (!ports.isEngineThread(ports.context)) {
        result.result = LobbyReturnRearm::ForeignEngineThread;
        return result;
    }

    LssSessionStateV1 current;
    LssSessionStateV1 next;
    result.snapshotRead = ports.readSession(ports.context, &current);
    if (result.snapshotRead) {
        result.phase = current.phase;
        result.generation = current.generation;
        result.freezeGeneration = current.freeze_generation;
        result.validity = current.validity;
    }
    result.stoppedCurrent = result.snapshotRead && result.stopGeneration != 0u &&
                            result.stopGeneration == current.freeze_generation;
    if (result.snapshotRead && !result.debriefSeen && !result.stoppedCurrent) {
        result.result = LobbyReturnRearm::StaleGameStop;
        return result;
    }
    if (!result.snapshotRead ||
        !PrepareEditableLobby(&current, result.debriefSeen || result.stoppedCurrent,
                              true, &next, ports)) {
        result.result = LobbyReturnRearm::SnapshotRefused;
        return result;
    }
    if (!ports.publishFreshLobby(ports.context, &next)) {
        result.result = LobbyReturnRearm::PublishRefused;
        return result;
    }
    ports.closeCountdown(ports.context, "fresh_lobby");
    InterlockedExchange(&debriefSeen_, 0);
    InterlockedExchange(&gameStopGeneration_, 0);
    ports.resetLobbyObservations(ports.context);
    result.result = LobbyReturnRearm::Published;
    return result;
}

bool LobbyReturnLifecycle::DebriefSeen() const {
    return InterlockedCompareExchange(&debriefSeen_, 0, 0) != 0;
}

bool LobbyReturnLifecycle::CompletedGameStopIs(unsigned generation) const {
    return generation != 0u &&
        (unsigned)InterlockedCompareExchange(&gameStopGeneration_, 0, 0) == generation;
}

void LobbyReturnLifecycle::DebriefUninstallAttempted() {
    debriefSeen_ = 0;
}

void LobbyReturnLifecycle::GameStopHookRestored() {
    InterlockedExchange(&gameStopGeneration_, 0);
}

}  // namespace lss::ui
