#ifndef LSS_FINAL_STAND_LOCAL_PROGRESSION_H
#define LSS_FINAL_STAND_LOCAL_PROGRESSION_H

namespace lss::final_stand {

struct LocalCompanionPlan;
struct LocalCompanionPlayerIds;
struct NativeLocalScenarioInfo;
struct OpenMissionPlan;

// Take ownership at the validated local Start, before the engine begins loading.
bool PrepareLocalProgressionIsolation(unsigned image, const NativeLocalScenarioInfo& scenario, unsigned generation);
// Attach the party after the mission has bound its frozen plan to the world.
bool BindLocalProgressionParty(unsigned image, const LocalCompanionPlan& plan, const char* hostSquad);
// Take ownership for an OPEN 2-3 human Last Stand match (ScenarioKey known before GameInfo build).
bool PrepareOpenProgressionIsolation(unsigned image, const char* scenarioKey, unsigned generation);
bool BindOpenProgressionParty(unsigned image, const OpenMissionPlan& plan, const LocalCompanionPlayerIds& playerIds);
void CaptureCompletedMatchStatistics(unsigned image, unsigned generation);
void ClearLocalProgressionIsolation(unsigned generation = 0u);

} // namespace lss::final_stand

#endif
