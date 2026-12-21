#ifndef LSS_FINAL_STAND_HOST_INVENTORY_EDITOR_H
#define LSS_FINAL_STAND_HOST_INVENTORY_EDITOR_H

#include "../../../adapters/dow2/ui/wargear/detached_inventory_movie.h"
#include "../../../adapters/dow2/ui/wargear/native_last_stand_wargear.h"

namespace lss::final_stand {

struct FinalStandHostProfile;
struct LocalHostMissionLoadout;

using HostInventoryPresentation = dow2::DetachedInventoryPresentation;

// A movie owner handles only the detached local draft. The native inventory
// record supplies the starting equipment and is never edited by this owner.
struct HostInventoryEditor {
    unsigned image = 0u;
    DWORD thread = 0u;
    dow2::NativeLastStandInventoryMovie movie = {};
    unsigned owner = 0u;
    unsigned heroPbg = 0u;
    mutable dow2::NativeLastStandWargearTooltip tooltip = {};
    mutable unsigned lastHoverCode = 0u;
    mutable dow2::InventoryWargearImage tooltipImage = {};

    HostInventoryPresentation Begin(const FinalStandHostProfile& profile, const LocalHostMissionLoadout& native) const;
    bool ReadEdits(FinalStandHostProfile& profile, const LocalHostMissionLoadout& native, bool* changed) const;
    void End() const;
};

bool SetHostInventoryStockInput(unsigned image, DWORD thread, const dow2::NativeLastStandInventoryMovie&, bool stock);

} // namespace lss::final_stand

#endif
