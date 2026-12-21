#ifndef LSS_FINAL_STAND_HOST_PREVIEW_H
#define LSS_FINAL_STAND_HOST_PREVIEW_H

#include "../../runtime/final_stand_settings.h"
#include "../../../../adapters/dow2/ui/hero_selection/preview/native_last_stand_equipment_preview.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"

namespace lss::final_stand {

struct LocalHostMissionLoadout;

bool BuildLocalHostPreviewRecord(unsigned image, const dow2::NativeLastStandHostLoadout& stock,
                                 const LocalHostMissionLoadout& native, const FinalStandHostProfile& profile,
                                 dow2::NativeLastStandInventoryRecord* record);
bool ShowLocalHostHeroEquipmentPreview(unsigned image, DWORD thread, const dow2::NativeHeroMovieView& view,
                                       unsigned heroPbg, const FinalStandHostProfile& profile, const void* paint);
bool ShowLocalHostInventoryEquipmentPreview(unsigned image, DWORD thread,
                                            const dow2::NativeLastStandInventoryView& view,
                                            const LocalHostMissionLoadout& native, const FinalStandHostProfile& profile);
bool ShowLocalHostInventorySummary(unsigned image, DWORD thread,
                                   const dow2::NativeLastStandInventoryView& view,
                                   const LocalHostMissionLoadout& native, const FinalStandHostProfile& profile);

} // namespace lss::final_stand

#endif
