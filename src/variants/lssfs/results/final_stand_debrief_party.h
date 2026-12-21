#pragma once

#include "../../../adapters/dow2/ui/results/native_last_stand_debrief.h"

namespace lss::final_stand {

struct LocalCompanionPlan;
struct LocalCompanionPlayerIds;
struct OpenMissionPlan;

class FinalStandDebriefParty {
public:
    bool HasParticipants() const { return party_.occupiedSeats != 0u; }
    void Bind(unsigned gameInfo, const LocalCompanionPlan& plan, const char* hostSquad);
    void BindOpen(unsigned gameInfo, const OpenMissionPlan& plan, const LocalCompanionPlayerIds& playerIds);
    void CopyForDisplay(const char* openScenario, dow2::LocalLastStandDebriefParty* out) const;

private:
    dow2::LocalLastStandDebriefParty party_ = {};
};

} // namespace lss::final_stand
