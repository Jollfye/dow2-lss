#ifndef LSS_FINAL_STAND_PARTY_WARGEAR_H
#define LSS_FINAL_STAND_PARTY_WARGEAR_H

namespace lss::final_stand {

struct LocalHostMissionLoadout;

inline constexpr unsigned kPartyGearIconCapacity = 262u;
bool ReadPartyGearIcon(unsigned hero, const char* blueprint, char (&uri)[kPartyGearIconCapacity]);

void StartHostWargearPresentation();

// A detached local loadout supplies all cells. Null restores the stock party.
// The owner identifies the detached presentation for its hover callbacks.
bool ShowLocalHostWargear(unsigned imageBase, unsigned partyForm, const LocalHostMissionLoadout* loadout,
                         unsigned owner, unsigned replacedCells);

} // namespace lss::final_stand

#endif
