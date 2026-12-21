#include "final_stand_host_preview.h"

#include "../../wargear/final_stand_host_equipment.h"
#include "../../lobby/start/final_stand_local_start.h"
#include "../progression/final_stand_hero_progress.h"
#include "../roster/final_stand_roster.h"
#include "../../../../adapters/dow2/runtime/game_image/native_memory_guard.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_wargear.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include <string.h>

namespace lss::final_stand {

bool BuildLocalHostPreviewRecord(unsigned image, const dow2::NativeLastStandHostLoadout& stock,
                                 const LocalHostMissionLoadout& native, const FinalStandHostProfile& profile,
                                 dow2::NativeLastStandInventoryRecord* record) {
    const int hero = FindAuthoredHero(native.squad);
    LocalHostMissionLoadout effective;
    AuthoredHeroExperience experience;
    if (hero < 0 || !ProjectLocalHostEquipment(profile, native, &effective) ||
        !ReadAuthoredHeroExperience(profile.level, &experience) ||
        !dow2::native_memory::RangeReadable(reinterpret_cast<unsigned>(stock.selectedRow), sizeof(*record))) return false;

    auto rendered = *stock.selectedRow;
    if (rendered.heroPbg != stock.heroPbg) return false;
    // The native rank/stats reader expects the selected level's XP as a float.
    const float xp = static_cast<float>(experience.currentXp);
    static_assert(sizeof(xp) == sizeof(rendered.reserved[0]));
    memcpy(rendered.reserved, &xp, sizeof(xp));
    for (unsigned cell = 0u; cell < dow2::kNativeLastStandGearCells; ++cell) {
        const char* blueprint = effective.equipped[cell];
        if (SameBlueprint(blueprint, native.equipped[cell])) continue;
        rendered.gear[cell] = {};
        if (!*blueprint) continue;

        // A native item can be reused when the local loadout moves it to another cell.
        for (unsigned source = 0u; source < dow2::kNativeLastStandGearCells; ++source) {
            if (SameBlueprint(blueprint, native.equipped[source])) {
                rendered.gear[cell] = stock.gear[source];
                break;
            }
        }
        if (rendered.gear[cell].nativeItem) continue;
        const auto* item = FindAuthoredHeroWargear(static_cast<unsigned>(hero), blueprint);
        if (!item) return false;
        const unsigned unlock = item->isDefault ? 0u : item->minimumLevel;
        const unsigned nativeItem = item->minimumLevel ?
            dow2::FindNativeLastStandEquippedWargear(image, stock.heroPbg, unlock, blueprint) :
            FindLocalHostPrestigeItem(image, stock.heroPbg, native, blueprint);
        if (!nativeItem) return false;
        rendered.gear[cell] = {nativeItem, 0u};
    }
    *record = rendered;
    return true;
}

bool ShowLocalHostHeroEquipmentPreview(unsigned image, DWORD thread, const dow2::NativeHeroMovieView& view,
                                       unsigned heroPbg, const FinalStandHostProfile& profile, const void* paint) {
    dow2::NativeLastStandHostLoadout stock;
    LocalHostMissionLoadout native;
    dow2::NativeLastStandInventoryRecord record;
    return dow2::ReadNativeLastStandHeroLoadout(image, view, heroPbg, &stock) &&
        CopyNativeHostEquipment(image, stock, &native) && BuildLocalHostPreviewRecord(image, stock, native, profile, &record) &&
        dow2::RenderNativeLastStandHeroEquipmentPreview(image, thread, view, stock, record, paint);
}

bool ShowLocalHostInventoryEquipmentPreview(unsigned image, DWORD thread,
                                            const dow2::NativeLastStandInventoryView& view,
                                            const LocalHostMissionLoadout& native, const FinalStandHostProfile& profile) {
    dow2::NativeLastStandInventoryRecord record;
    return BuildLocalHostPreviewRecord(image, view.loadout, native, profile, &record) &&
        dow2::RenderNativeLastStandInventoryEquipmentPreview(image, thread, view, record);
}

bool ShowLocalHostInventorySummary(unsigned image, DWORD thread,
                                   const dow2::NativeLastStandInventoryView& view,
                                   const LocalHostMissionLoadout& native, const FinalStandHostProfile& profile) {
    dow2::NativeLastStandInventoryRecord record;
    return BuildLocalHostPreviewRecord(image, view.loadout, native, profile, &record) &&
        dow2::RefreshNativeLastStandInventorySummary(image, thread, view, record);
}

} // namespace lss::final_stand
