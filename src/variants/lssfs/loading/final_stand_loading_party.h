#ifndef LSS_FINAL_STAND_LOADING_PARTY_H
#define LSS_FINAL_STAND_LOADING_PARTY_H

#include "../../../adapters/dow2/ui/results/native_last_stand_debrief.h"

namespace lss::final_stand {

class LocalGameInfoDraft;
struct NativeLocalScenarioInfo;
struct OpenMissionPlan;

void PrepareLocalLoadingParty(unsigned imageBase, const NativeLocalScenarioInfo& scenario,
                             unsigned freezeGeneration, LocalGameInfoDraft& draft);
void PrepareOpenLoadingParty(unsigned imageBase, const char* scenarioKey,
                             unsigned freezeGeneration, const OpenMissionPlan& plan);
void ClearLocalLoadingParty();
void CopyLocalDebriefHeroBlueprints(unsigned gameInfo, unsigned generation,
                                   unsigned (&blueprints)[dow2::kLastStandDebriefSeats]);
void CopyOpenDebriefHeroBlueprints(const char* scenarioKey, unsigned generation,
                                  unsigned (&blueprints)[dow2::kLastStandDebriefSeats]);

} // namespace lss::final_stand

#endif
