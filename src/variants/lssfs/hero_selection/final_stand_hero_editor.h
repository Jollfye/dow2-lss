#ifndef LSS_FINAL_STAND_HERO_EDITOR_H
#define LSS_FINAL_STAND_HERO_EDITOR_H

#include "progression/final_stand_hero_progress.h"
#include "../../../core/model/rules/last_stand_settings.h"

namespace lss {
namespace final_stand {

inline constexpr char kHeroEditorLevelCallback[] = "OnLssHeroLevelSelected";
inline constexpr char kHeroEditorRewardCallback[] = "OnLssNextWargearHover";
inline constexpr char kHeroEditorReadyCallback[] = "OnLssHeroReady";

enum class HeroEditorAction : unsigned {
    None,
    SelectLevel,
    ShowNextWargear,
    HideNextWargear,
    Ready
};

struct HeroEditorEvent {
    HeroEditorAction action;
    unsigned mode;
    unsigned owner;
    unsigned nativeItem;
    unsigned heroPbg;
    unsigned level; // Requested level for SelectLevel, displayed level for other actions.
    unsigned rewardId;
};

// The editor owner supplies a fresh observation and copied strings from the
// same callback. The event is validated synchronously and does not apply a change.
bool DecodeHeroEditorCallback(const HeroProgressRequest& editor, const char* callback,
                              const char* payload, HeroEditorEvent* event);

struct HeroEditorWargearCell {
    NativeHeroWargear item;
    unsigned flags;
};

struct HeroEditorWargear {
    HeroEditorWargearCell cells[kHeroGearMax];
};

struct HeroEditorGearPorts {
    void* context;
    // Synchronous native checks on a detached loadout for the current actor.
    bool (*verify)(void*, const HeroProgressRequest&, const HeroEditorWargear&);
};

struct HeroEditorLevelSelection {
    HeroProgress progress;
    HeroEditorWargear gear;
};

struct CompanionMissionLoadout {
    const char* squadBlueprint;
    unsigned equippedCount;
    char equipped[kHeroGearMax][lss::ui::kHeroSelectionFilenameCapacity];
};

// Project the AI CUSTOM editor choice before handing it to the match owner.
// The squad blueprint lives with the DLL. Equipped paths use the authored catalogue spelling.
bool PrepareCompanionMissionLoadout(const HeroProgressRequest& editor, const HeroEditorWargear& equipped,
                                    const HeroEditorGearPorts& ports, CompanionMissionLoadout* result);

// Cells use native order. An item ID of zero denotes an empty cell.
// Target defaults are needed only when a known level lock requires fallback.
bool PrepareHeroEditorLevelSelection(const HeroProgressRequest& editor, const char* payload,
                                     const HeroEditorWargear& equipped, const HeroEditorWargear* targetDefaults,
                                     const HeroEditorGearPorts& ports, HeroEditorLevelSelection* result);

struct HeroEditorMoviePorts {
    void* context;
    // Invoke on the current movie and read its boolean return on the same UI thread.
    bool (*invoke)(void*, const char* receiver, const unsigned* args, unsigned count);
};

// Returns a validated draft after the active movie acknowledges the level.
bool ConfirmHeroEditorLevelSelection(const HeroProgressRequest& editor, const char* payload,
                                     const HeroEditorWargear& equipped, const HeroEditorWargear* targetDefaults,
                                     const HeroEditorGearPorts& gear, const HeroEditorMoviePorts& movie,
                                     HeroEditorLevelSelection* result);

} // namespace final_stand
} // namespace lss

extern "C" BOOL WINAPI LssFsDecodeHeroEditorCallbackV1(
    const lss::final_stand::HeroProgressRequest* editor, const char* callback, const char* payload,
    lss::final_stand::HeroEditorEvent* event);

extern "C" BOOL WINAPI LssFsPrepareHeroEditorLevelSelectionV1(
    const lss::final_stand::HeroProgressRequest* editor, const char* payload,
    const lss::final_stand::HeroEditorWargear* equipped, const lss::final_stand::HeroEditorWargear* targetDefaults,
    const lss::final_stand::HeroEditorGearPorts* ports, lss::final_stand::HeroEditorLevelSelection* result);

extern "C" BOOL WINAPI LssFsPrepareCompanionMissionLoadoutV1(
    const lss::final_stand::HeroProgressRequest* editor, const lss::final_stand::HeroEditorWargear* equipped,
    const lss::final_stand::HeroEditorGearPorts* ports, lss::final_stand::CompanionMissionLoadout* result);

extern "C" BOOL WINAPI LssFsConfirmHeroEditorLevelSelectionV1(
    const lss::final_stand::HeroProgressRequest* editor, const char* payload,
    const lss::final_stand::HeroEditorWargear* equipped, const lss::final_stand::HeroEditorWargear* targetDefaults,
    const lss::final_stand::HeroEditorGearPorts* gear, const lss::final_stand::HeroEditorMoviePorts* movie,
    lss::final_stand::HeroEditorLevelSelection* result);

#endif
