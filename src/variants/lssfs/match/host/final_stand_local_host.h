#ifndef LSS_FINAL_STAND_LOCAL_HOST_H
#define LSS_FINAL_STAND_LOCAL_HOST_H

namespace lss::dow2 { struct NativeLastStandHostLoadout; }

namespace lss::final_stand {

struct LocalLastStandHostRace {
    unsigned id;
    char alias[64];
};

// Resolve the current, frozen lobby selection on the verified game UI thread.
// The alias is owned by the result and can be passed to LocalGameInfoDraft.
// Final Stand's selected squad and wargear travel in the mission handoff.
bool ReadLocalLastStandHostRace(unsigned imageBase, const dow2::NativeLastStandHostLoadout& host,
                                LocalLastStandHostRace* race);

} // namespace lss::final_stand

#endif
