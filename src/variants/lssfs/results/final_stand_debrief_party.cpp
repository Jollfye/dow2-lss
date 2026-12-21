#include "final_stand_debrief_party.h"

#include "../loading/final_stand_loading_party.h"
#include "../hero_selection/roster/final_stand_roster.h"
#include "../lobby/start/final_stand_local_start.h"
#include "../../../ui/lobby/lobby_mode_selection.h"

namespace lss::final_stand {
namespace {

#include "final_stand_debrief_portraits.generated.h"

const char* PortraitForSquad(const char* squad) {
    if (!squad || !*squad) return nullptr;
    const int hero = FindAuthoredHero(squad);
    return hero >= 0 && static_cast<unsigned>(hero) < ARRAYSIZE(kDebriefPortraits) ?
        kDebriefPortraits[hero] : nullptr;
}

} // namespace

void FinalStandDebriefParty::Bind(unsigned gameInfo, const LocalCompanionPlan& plan, const char* hostSquad) {
    dow2::LocalLastStandDebriefParty party = {};
    party.gameInfo = gameInfo;
    party.occupiedSeats = 1u;
    party.generation = plan.freezeGeneration;
    party.playerIds[0] = plan.hostId;
    party.rosterPortraits[0] = PortraitForSquad(hostSquad);
    for (unsigned i = 0u; i < kCompanionPartySlots; ++i) {
        const auto& companion = plan.companions[i];
        if (companion.kind != LSS_SLOT_AI_CUSTOM && companion.kind != LSS_SLOT_AI_RANDOM) continue;
        party.occupiedSeats |= 1u << (i + 1u);
        party.playerIds[i + 1u] = companion.playerId;
        party.companionNames[i + 1u] = lss::ui::kSlotKindCaptions[i];
        party.rosterPortraits[i + 1u] = PortraitForSquad(companion.loadout.squadBlueprint);
    }
    party_ = party;
}

void FinalStandDebriefParty::BindOpen(unsigned gameInfo, const OpenMissionPlan& plan,
                                    const LocalCompanionPlayerIds& playerIds) {
    dow2::LocalLastStandDebriefParty party = {};
    party.gameInfo = gameInfo;
    party.humanSeats = (1u << plan.humanCount) - 1u;
    party.generation = plan.freezeGeneration;
    party.occupiedSeats = party.humanSeats;
    party.playerIds[0] = playerIds.hostId;
    for (unsigned i = 0u; i < kCompanionPartySlots; ++i) {
        party.playerIds[i + 1u] = playerIds.companions[i];
        const auto kind = plan.companions[i].kind;
        if (kind != LSS_SLOT_AI_CUSTOM && kind != LSS_SLOT_AI_RANDOM) continue;
        party.occupiedSeats |= 1u << (i + 1u);
        if (plan.origAiSlot < kCompanionPartySlots)
            party.companionNames[i + 1u] = lss::ui::kSlotKindCaptions[plan.origAiSlot];
    }
    for (unsigned i = 0u; i < dow2::kLastStandDebriefSeats; ++i) {
        if (!(party.occupiedSeats & (1u << i))) continue;
        const char* squad = i < plan.humanCount ? plan.humans[i].squad
                                                : plan.companions[i - 1u].loadout.squadBlueprint;
        party.rosterPortraits[i] = PortraitForSquad(squad);
    }
    CopyOpenDebriefHeroBlueprints(plan.scenarioKey, plan.freezeGeneration, party.heroBlueprints);
    party_ = party;
}

void FinalStandDebriefParty::CopyForDisplay(const char* openScenario, dow2::LocalLastStandDebriefParty* out) const {
    *out = party_;
    if (openScenario) CopyOpenDebriefHeroBlueprints(openScenario, out->generation, out->heroBlueprints);
    else CopyLocalDebriefHeroBlueprints(out->gameInfo, out->generation, out->heroBlueprints);
}

} // namespace lss::final_stand
