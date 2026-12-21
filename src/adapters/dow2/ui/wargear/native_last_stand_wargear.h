#ifndef LSS_DOW2_NATIVE_LAST_STAND_WARGEAR_H
#define LSS_DOW2_NATIVE_LAST_STAND_WARGEAR_H

#include <stddef.h>

#include "../../runtime/game_image/verified_game_image.h"
#include "../../../../bootstrap/verification/supported_game.h"
#include "../hero_selection/roster/hero_selection_roster_rows.h"
#include "../hero_selection/callbacks/native_hero_movie_callbacks.h"

namespace lss::dow2 {

// The process image is immutable during an inventory visit. The movie still
// checks its owner and the renderer still checks the current item and manager.
class InventoryWargearImage {
public:
    bool Bind(unsigned image, DWORD thread) {
        *this = {};
        runtime::VerifiedGameImage proof = {};
        if (!thread || thread != GetCurrentThreadId() || !image ||
            !runtime::GetVerifiedGameImage(&proof) || proof.module != GetModuleHandleW(nullptr) ||
            proof.image_base != image || reinterpret_cast<ULONG_PTR>(proof.module) != image ||
            lstrcmpiA(proof.sha256, LSS_SUPPORTED_GAME_SHA256) != 0)
            return false;
        image_ = image;
        thread_ = thread;
        return true;
    }

    bool Matches(unsigned image) const {
        return image_ && image_ == image && thread_ == GetCurrentThreadId() &&
            image == reinterpret_cast<ULONG_PTR>(GetModuleHandleW(nullptr));
    }

private:
    unsigned image_ = 0u;
    DWORD thread_ = 0u;
};

struct NativeLastStandReward {
    unsigned nativeItem;
    unsigned itemId;
    char blueprint[lss::ui::kHeroSelectionFilenameCapacity];
};

struct NativeLastStandWargearTooltip {
    unsigned manager;
    DWORD threadId;
};

// Use on the verified game's UI thread. The item is engine-owned. Revalidate
// the identity before calling a native renderer with the borrowed pointer.
bool ReadNativeLastStandReward(unsigned imageBase, const NativeHeroMovieView& view,
                              unsigned heroPbg, unsigned nextLevel, const char* expectedBlueprint,
                              NativeLastStandReward* out);
bool ShowNativeLastStandRewardTooltip(unsigned imageBase, const NativeHeroMovieView& view,
                                     unsigned heroPbg, unsigned nextLevel,
                                     const NativeLastStandReward& reward, NativeLastStandWargearTooltip* tooltip);
// Wargear equipped through a local profile is matched by blueprint in its
// native unlock group. Group zero contains the hero's starting equipment.
unsigned FindNativeLastStandEquippedWargear(unsigned imageBase, unsigned heroPbg, unsigned unlockGroup,
                                           const char* blueprint, unsigned* itemId = nullptr);
// Confirm a blueprint in the separate prestige family of this hero's catalogue.
// The caller establishes the host's ownership before projecting local equipment.
unsigned FindNativeLastStandPrestigeWargear(unsigned imageBase, unsigned heroPbg, unsigned prestigeGroup,
                                           const char* blueprint, const InventoryWargearImage* inventory = nullptr);
unsigned FindNativeLastStandHeroWargear(unsigned imageBase, unsigned heroPbg, unsigned hintGroup,
                                       const char* blueprint, unsigned* itemId = nullptr,
                                       const InventoryWargearImage* inventory = nullptr);
bool ReadNativeLastStandWargearBlueprint(unsigned imageBase, unsigned itemPbg,
                                         char* blueprintOut, size_t capacity);
unsigned FindNativeLastStandWargearDefinitionByBlueprint(unsigned imageBase, const char* blueprint);
bool ShowNativeLastStandEquippedWargearTooltip(unsigned imageBase, unsigned heroPbg, unsigned unlockGroup,
                                             const char* blueprint, NativeLastStandWargearTooltip* tooltip);
bool ShowNativeLastStandInventoryWargearTooltip(unsigned imageBase, unsigned itemPbg, bool equipped,
                                              unsigned slotIndex, NativeLastStandWargearTooltip* tooltip,
                                              const InventoryWargearImage* inventory = nullptr);
void HideNativeLastStandWargearTooltip(unsigned imageBase, NativeLastStandWargearTooltip* tooltip,
                                      const InventoryWargearImage* inventory = nullptr);

} // namespace lss::dow2

#endif
