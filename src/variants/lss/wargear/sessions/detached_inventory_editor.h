#pragma once

#include "../../../../adapters/dow2/ui/wargear/detached_inventory_movie.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_wargear.h"
#include "../../../../utils/scoped_bool_flag.h"

namespace lss { struct HeroGear; }

namespace lss::ui {

using DetachedInventoryPresentation = lss::dow2::DetachedInventoryPresentation;
using ScopedBoolFlag = lss::ScopedBoolFlag;

unsigned NextDetachedInventoryOwner();

bool SetDetachedInventoryStockInput(unsigned image, DWORD thread,
                                    const lss::dow2::NativeLastStandInventoryMovie& movie,
                                    bool stock);

// Manages the detached AS2 inventory movie overlay for a caller-owned HeroGear
// draft without mutating DOW2's native gear provider.
struct DetachedInventoryEditor {
    unsigned image = 0u;
    DWORD thread = 0u;
    lss::dow2::NativeLastStandInventoryMovie movie = {};
    unsigned owner = 0u;
    bool localHost = false;
    mutable lss::dow2::NativeLastStandWargearTooltip tooltip = {};
    mutable unsigned lastHoverCode = 0u;

    DetachedInventoryPresentation Begin(unsigned heroIndex, unsigned heroPbg, unsigned level,
                                        const lss::HeroGear& gear, const lss::HeroGear& starter,
                                        const lss::dow2::NativeLastStandInventoryRecord& defaultsRecord) const;

    bool ReadEdits(unsigned heroIndex, unsigned heroPbg, unsigned level,
                   const lss::HeroGear& starter,
                   const lss::dow2::NativeLastStandInventoryRecord& defaultsRecord,
                   lss::HeroGear* gear, bool* changed) const;

    void End() const;
};

}  // namespace lss::ui
