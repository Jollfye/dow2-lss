#ifndef LSS_FINAL_STAND_SCENARIO_START_H
#define LSS_FINAL_STAND_SCENARIO_START_H

namespace lss::final_stand {

class LocalGameInfoDraft;
struct LocalStartRoute;

// Publish the frozen local party before calling on the game UI thread.
// A true result transfers the prepared GameInfo to the native frontend.
bool StartPreparedLocalLastStand(LocalGameInfoDraft& draft, const char* scenarioKey,
                                 unsigned freezeGeneration);
bool StartPreparedLocalLastStand(unsigned imageBase, const LocalStartRoute& route,
                                 unsigned freezeGeneration);
bool ArmOpenScenarioStart(unsigned imageBase, const char* scenarioKey, unsigned freezeGeneration);
void DisarmOpenScenarioStart(unsigned freezeGeneration);

} // namespace lss::final_stand

#endif
