#ifndef LSS_FINAL_STAND_MATCH_HUD_H
#define LSS_FINAL_STAND_MATCH_HUD_H

#include <windows.h>

namespace lss::final_stand {

// Arm after the local or OPEN mission accepts the frozen hero and assigns its world ID.
bool ArmLocalHostCombatLevel(unsigned image, DWORD displayThread, unsigned freezeGeneration,
                             unsigned playerId, const char* squad, unsigned level,
                             bool isOpenMatch = false);
void ClearLocalHostCombatLevel();

} // namespace lss::final_stand

#endif
