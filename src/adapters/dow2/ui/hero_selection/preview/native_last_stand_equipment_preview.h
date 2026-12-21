#ifndef LSS_NATIVE_LAST_STAND_EQUIPMENT_PREVIEW_H
#define LSS_NATIVE_LAST_STAND_EQUIPMENT_PREVIEW_H

#include "../callbacks/native_hero_movie_callbacks.h"
#include "../../wargear/native_last_stand_inventory.h"
#include "../../wargear/native_last_stand_loadout.h"

namespace lss::dow2 {

using NativeLastStandHeroEquipmentProjection = bool (*)(unsigned image, const NativeHeroMovieView& view,
    const NativeLastStandHostLoadout& stock, NativeLastStandInventoryRecord* projected);

// Supply an owned host loadout to the native constructor on hero and paint changes.
bool ObserveNativeLastStandHeroEquipment(unsigned image, DWORD uiThread,
                                        NativeLastStandHeroEquipmentProjection project);

// Render a validated, detached equipment row in the current native preview.
// The caller supplies the live UI thread and a native paint definition for the
// current hero. Neither preview takes ownership of provider or profile data.
bool RenderNativeLastStandHeroEquipmentPreview(unsigned image, DWORD uiThread,
                                              const NativeHeroMovieView& view,
                                              const NativeLastStandHostLoadout& stock,
                                              const NativeLastStandInventoryRecord& projected,
                                              const void* paint);

bool RenderNativeLastStandInventoryEquipmentPreview(unsigned image, DWORD uiThread,
                                                   const NativeLastStandInventoryView& view,
                                                   const NativeLastStandInventoryRecord& projected);

// Refresh the host inventory's native stats and abilities from a detached row.
// The row's first reserved word holds the authored XP as a float.
bool RefreshNativeLastStandInventorySummary(unsigned image, DWORD uiThread,
                                            const NativeLastStandInventoryView& view,
                                            const NativeLastStandInventoryRecord& projected);

// Draw the companion's native actor and detached equipment in its owned
// inventory scene. The inventory's carrier and native profiles stay intact.
// The caller provides the companion's current native roster item, gear and
// optional borrowed native paint definition. nullptr keeps native default paint.
bool RenderNativeLastStandCompanionInventoryEquipmentPreview(
    unsigned image, const NativeLastStandCompanionInventoryOwner& owner, unsigned actorNativeItem,
    const NativeLastStandInventoryRecord& projected, const void* paint);

// Refresh the native inventory summary from the same detached companion row.
// The row's first reserved word holds the authored XP as a float.
bool RefreshNativeLastStandCompanionInventorySummary(
    unsigned image, const NativeLastStandCompanionInventoryOwner& owner, unsigned actorNativeItem,
    const NativeLastStandInventoryRecord& projected);

} // namespace lss::dow2

#endif
