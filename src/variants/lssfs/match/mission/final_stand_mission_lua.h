#ifndef LSS_FINAL_STAND_MISSION_LUA_H
#define LSS_FINAL_STAND_MISSION_LUA_H

namespace lss::final_stand {

// A zero host ID defers the one-time take until SCAR supplies the world IDs.
bool BindLocalCompanionMissionLua(void* mission, unsigned freezeGeneration, unsigned hostId);
bool BindLocalCompanionMissionScar(void* scar, unsigned freezeGeneration, unsigned hostId);

} // namespace lss::final_stand

#endif
