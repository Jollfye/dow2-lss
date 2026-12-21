#include "final_stand_local_progression.h"

#include "../host/final_stand_local_game_info.h"
#include "../../lobby/start/final_stand_local_start.h"
#include "../../results/final_stand_debrief_party.h"
#include "../../../../adapters/dow2/match/native_last_stand_progression.h"
#include <cstring>
#include <windows.h>

namespace lss::final_stand {
namespace {

struct LocalProgressionMatch {
    NativeLocalScenarioInfo scenario;
    unsigned generation;
    DWORD thread;
    bool isOpen;
    FinalStandDebriefParty debrief;
    dow2::LastStandDebriefResult completed;
};

constexpr auto kProgressionScope = dow2::NativeLastStandProgressionScope::EntireLocalMatch;
SRWLOCK progressionLock = SRWLOCK_INIT;
unsigned latestGeneration = 0u;
LocalProgressionMatch active = {};

bool MatchesCurrentScenario(unsigned image, const LocalProgressionMatch& match) {
    NativeLocalScenarioInfo current;
    if (!match.generation) return false;
    if (match.isOpen) {
        return ReadCurrentAnyScenarioInfo(image, &current) &&
            std::strcmp(current.key, match.scenario.key) == 0 &&
            (!match.scenario.gameInfo || current.gameInfo == match.scenario.gameInfo);
    }
    return ReadCurrentLocalScenarioInfo(image, &current) &&
        current.gameInfo == match.scenario.gameInfo && std::strcmp(current.key, match.scenario.key) == 0;
}

bool OwnsLocalMatch(unsigned image) {
    AcquireSRWLockShared(&progressionLock);
    const bool ownsMatch = MatchesCurrentScenario(image, active);
    ReleaseSRWLockShared(&progressionLock);
    return ownsMatch;
}

bool OwnsLocalProfileSave(unsigned image) {
    AcquireSRWLockShared(&progressionLock);
    const bool ownsSave = MatchesCurrentScenario(image, active) ||
        (!active.isOpen && active.generation && GetCurrentThreadId() == active.thread &&
         IsRetainedLocalDebriefGameInfo(image, active.scenario));
    ReleaseSRWLockShared(&progressionLock);
    return ownsSave;
}

void CopyMatchParty(const LocalProgressionMatch& match, dow2::LocalLastStandDebriefParty* party) {
    match.debrief.CopyForDisplay(match.isOpen ? match.scenario.key : nullptr, party);
}

bool ReadLocalDebriefParty(unsigned image, dow2::LocalLastStandDebriefParty* party,
                          dow2::LastStandDebriefResult* completed) {
    AcquireSRWLockShared(&progressionLock);
    const LocalProgressionMatch match = active;
    ReleaseSRWLockShared(&progressionLock);
    if (!match.debrief.HasParticipants()) return false;
    if (MatchesCurrentScenario(image, match)) {
        if (!match.isOpen) RememberLocalDebriefGameInfo(image, match.scenario);
        CopyMatchParty(match, party);
    } else {
        NativeLocalScenarioInfo other = {};
        if (!match.completed.observedSeats || ReadCurrentAnyScenarioInfo(image, &other)) return false;
        // The world has ended. Only match-owned copies belong to this debrief.
        *party = {};
        party->generation = match.generation;
    }
    *completed = match.completed;
    return true;
}

} // namespace

bool PrepareLocalProgressionIsolation(unsigned image, const NativeLocalScenarioInfo& scenario, unsigned generation) {
    AcquireSRWLockExclusive(&progressionLock);
    const LocalProgressionMatch requested = {scenario, generation, GetCurrentThreadId(), false, {}, {}};
    const bool ready = !active.generation && generation > latestGeneration &&
        MatchesCurrentScenario(image, requested) &&
        dow2::PrepareNativeLocalLastStandProgression(image, &OwnsLocalMatch, kProgressionScope, &OwnsLocalProfileSave) &&
        dow2::InstallLocalLastStandDebrief(image, &ReadLocalDebriefParty);
    if (ready) {
        active = requested;
        latestGeneration = generation;
    }
    ReleaseSRWLockExclusive(&progressionLock);
    return ready;
}

bool BindLocalProgressionParty(unsigned image, const LocalCompanionPlan& plan, const char* hostSquad) {
    AcquireSRWLockExclusive(&progressionLock);
    const bool bound = active.generation == plan.freezeGeneration && !active.isOpen && plan.hostId &&
        !active.debrief.HasParticipants() && MatchesCurrentScenario(image, active) &&
        dow2::NativeLocalLastStandProgressionReady(image, &OwnsLocalMatch, kProgressionScope, &OwnsLocalProfileSave);
    if (bound) active.debrief.Bind(active.scenario.gameInfo, plan, hostSquad);
    ReleaseSRWLockExclusive(&progressionLock);
    return bound;
}

bool PrepareOpenProgressionIsolation(unsigned image, const char* scenarioKey, unsigned generation) {
    if (!scenarioKey || !scenarioKey[0] || !generation) return false;
    const size_t keyLen = strnlen(scenarioKey, sizeof(active.scenario.key));
    if (!keyLen || keyLen >= sizeof(active.scenario.key)) return false;
    AcquireSRWLockExclusive(&progressionLock);
    LocalProgressionMatch requested = {};
    std::memcpy(requested.scenario.key, scenarioKey, keyLen + 1u);
    requested.generation = generation;
    requested.thread = GetCurrentThreadId();
    requested.isOpen = true;
    const bool ready = generation > latestGeneration &&
        dow2::PrepareNativeLocalLastStandProgression(image, &OwnsLocalMatch, kProgressionScope, &OwnsLocalProfileSave) &&
        dow2::InstallLocalLastStandDebrief(image, &ReadLocalDebriefParty);
    if (ready) {
        active = requested;
        latestGeneration = generation;
    }
    ReleaseSRWLockExclusive(&progressionLock);
    return ready;
}

bool BindOpenProgressionParty(unsigned image, const OpenMissionPlan& plan, const LocalCompanionPlayerIds& playerIds) {
    NativeLocalScenarioInfo current = {};
    if (!ReadCurrentAnyScenarioInfo(image, &current)) return false;
    AcquireSRWLockExclusive(&progressionLock);
    const bool bound = active.isOpen && active.generation == plan.freezeGeneration &&
        std::strcmp(current.key, active.scenario.key) == 0 &&
        dow2::NativeLocalLastStandProgressionReady(image, &OwnsLocalMatch, kProgressionScope, &OwnsLocalProfileSave);
    if (bound) {
        active.scenario.gameInfo = current.gameInfo;
        active.debrief.BindOpen(current.gameInfo, plan, playerIds);
    }
    ReleaseSRWLockExclusive(&progressionLock);
    return bound;
}

void ClearLocalProgressionIsolation(unsigned generation) {
    AcquireSRWLockExclusive(&progressionLock);
    if (!generation || active.generation == generation) active = {};
    ReleaseSRWLockExclusive(&progressionLock);
}

void CaptureCompletedMatchStatistics(unsigned image, unsigned generation) {
    AcquireSRWLockShared(&progressionLock);
    const LocalProgressionMatch match = active;
    ReleaseSRWLockShared(&progressionLock);
    if (!generation || match.generation != generation || !match.debrief.HasParticipants() ||
        !MatchesCurrentScenario(image, match)) return;
    dow2::LocalLastStandDebriefParty party = {};
    CopyMatchParty(match, &party);
    const auto completed = dow2::CaptureLocalLastStandMatchRows(image, party);
    AcquireSRWLockExclusive(&progressionLock);
    if (active.generation == generation && active.scenario.gameInfo == match.scenario.gameInfo)
        active.completed = completed;
    ReleaseSRWLockExclusive(&progressionLock);
}

} // namespace lss::final_stand
