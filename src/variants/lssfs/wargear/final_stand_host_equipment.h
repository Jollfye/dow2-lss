#ifndef LSS_FINAL_STAND_HOST_EQUIPMENT_H
#define LSS_FINAL_STAND_HOST_EQUIPMENT_H

#include "../runtime/final_stand_settings.h"

namespace lss::dow2 { struct NativeLastStandHostLoadout; struct NativeLastStandInventoryRecord; class InventoryWargearImage; }

namespace lss::final_stand {

struct LocalHostMissionLoadout;
struct CompanionMissionLoadout;
struct FinalStandCompanionLoadout;

struct LocalCompanionEquipment {
    char cells[kFinalStandHostGearCells][kBlueprintPathCapacity];
};

// Copy the selected hero and all seven equipment cells on the game's UI thread.
bool CopyNativeHostEquipment(unsigned imageBase, const dow2::NativeLastStandHostLoadout& native,
                             LocalHostMissionLoadout* out);
unsigned FindLocalHostPrestigeItem(unsigned imageBase, unsigned heroPbg, const LocalHostMissionLoadout& native,
                                  const char* blueprint, const dow2::InventoryWargearImage* inventory = nullptr);

// Shape and eligibility checks operate on detached paths from this Start.
// On success the selected native hero is copied and the equipment is projected
// for the saved local level. An absent saved loadout starts from native gear.
bool ProjectLocalHostEquipment(const FinalStandHostProfile& profile, const LocalHostMissionLoadout& native,
                               LocalHostMissionLoadout* out);
bool NormalizeLocalHostEquipment(FinalStandHostProfile& profile, const LocalHostMissionLoadout& native);

// Raising a level unlocks choices. It carries forward the gear worn at the old level.
// Lowering a level carries only what can still be worn at the new one.
template<class NormalizeEquipment>
bool ChangeHostLevel(FinalStandHostProfile& profile, unsigned targetLevel, NormalizeEquipment normalize) {
    auto next = profile;
    if (targetLevel < next.level) next.level = targetLevel;
    if (!normalize(next)) return false;
    next.level = targetLevel;
    profile = next;
    return true;
}

bool IsLocalHostFallbackGear(unsigned hero, const LocalHostMissionLoadout& native, unsigned blueprintIndex);
bool HasUnearnedLocalHostPrestige(const LocalHostMissionLoadout& native);
bool IsFinalStandTwoHandedWeapon(unsigned blueprintIndex);

// The independent companion uses the native catalogue's starter equipment as its baseline.
bool ProjectLocalCompanionEquipment(const FinalStandCompanionLoadout& profile, LocalCompanionEquipment* out);
bool NormalizeLocalCompanionEquipment(FinalStandCompanionLoadout& profile);
bool RollRandomCompanionEquipment(const char* squad, unsigned level, unsigned seed, CompanionMissionLoadout* out);

unsigned FindNativeCompanionWargear(unsigned image, unsigned heroPbg, unsigned hero, unsigned level,
                                    const char* blueprint, unsigned* itemId = nullptr);

// Copy a detached row for the selected companion's native preview renderers.
bool BuildCompanionPreviewRecord(unsigned image, unsigned heroPbg, const FinalStandCompanionLoadout& profile,
                                 dow2::NativeLastStandInventoryRecord* out);

struct LocalHostGearOption {
    unsigned blueprintIndex; // Unique key in the authored roster.
    const char* blueprint; // Authored path owned by the runtime.
    unsigned minimumLevel; // Zero denotes a proven native unlock.
    unsigned cellMask; // Bit 1u << cell.
};

// The mask and edit indices use native order: three accessories, armor,
// commander accessory, primary weapon, offhand weapon. The mask describes
// placement and level eligibility; the edit also validates the combination.
// Returns the total option count and writes up to capacity. Pass nullptr to
// query the count. A malformed profile or mismatched hero returns zero.
unsigned ListLocalHostGearOptions(const FinalStandHostProfile& profile, const LocalHostMissionLoadout& native,
                                  LocalHostGearOption* out, unsigned capacity);

// Produce a detached draft. A clear can leave the target empty or restore its fallback.
// The output may alias the input profile and stays untouched on failure.
bool EquipLocalHostGear(const FinalStandHostProfile& profile, const LocalHostMissionLoadout& native,
                       unsigned cell, unsigned blueprintIndex, FinalStandHostProfile* out);
bool ClearLocalHostGear(const FinalStandHostProfile& profile, const LocalHostMissionLoadout& native,
                        unsigned cell, FinalStandHostProfile* out);

} // namespace lss::final_stand

#endif
