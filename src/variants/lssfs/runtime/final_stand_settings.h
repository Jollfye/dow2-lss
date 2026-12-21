#ifndef LSS_FINAL_STAND_SETTINGS_H
#define LSS_FINAL_STAND_SETTINGS_H

#include "../../../core/model/heroes/blueprint_identity.h"
#include "../../../core/session/session_state.h"
#include "../../../core/model/rules/last_stand_settings.h"

namespace lss::final_stand {

constexpr unsigned kFinalStandCompanionCount = 2u;
constexpr unsigned kFinalStandHostGearCells = 7u;
constexpr unsigned kFinalStandHostProfileCapacity = 32u;
constexpr unsigned kFinalStandCompanionGearCells = kFinalStandHostGearCells;
constexpr unsigned kFinalStandCompanionLoadoutCapacity = 16u;

struct FinalStandCompanionLoadout {
    unsigned level;
    char hero[kBlueprintPathCapacity];
    bool hasGear;
    // Native cell order. An empty string is a deliberate empty cell when hasGear is true.
    char desiredGear[kFinalStandCompanionGearCells][kBlueprintPathCapacity];
    HeroPaint paint;
};

struct FinalStandCompanionSettings {
    LssSlotKindV1 kind;
    unsigned level; // RANDOM level. CUSTOM uses the selected loadout's level.
    char selectedHero[kBlueprintPathCapacity];
    unsigned loadoutCount;
    FinalStandCompanionLoadout loadouts[kFinalStandCompanionLoadoutCapacity];
};

struct FinalStandHostProfile {
    LssGlobalModeV1 mode;
    unsigned level;
    char hero[kBlueprintPathCapacity];
    bool hasGear;
    // Native cell order. An empty string is a deliberate empty cell when hasGear is true.
    char desiredGear[kFinalStandHostGearCells][kBlueprintPathCapacity];
};

enum class FinalStandSettingsStatus { Ok, Missing, FutureVersion, Malformed, IoFailed, InvalidArgument };

struct FinalStandSettings {
    LssGlobalModeV1 mode;
    FinalStandCompanionSettings companions[kFinalStandCompanionCount];
    unsigned hostProfileCount;
    FinalStandHostProfile hostProfiles[kFinalStandHostProfileCapacity];
    // An edit copied from fallback defaults must not replace an unreadable file.
    FinalStandSettingsStatus loadStatus;
    // Optional development-profile invite base URL override preserved across saves.
    char lobbyInviteBaseUrl[kLobbyInviteBaseUrlCapacity];
};

FinalStandSettings DefaultFinalStandSettings();

// The caller supplies the authored hero path. Find borrows a stored profile;
// Store replaces the full profile for that mode and hero.
const FinalStandHostProfile* FindFinalStandHostProfile(const FinalStandSettings&, LssGlobalModeV1 mode,
                                                       const char* hero);
bool StoreFinalStandHostProfile(FinalStandSettings&, const FinalStandHostProfile&);

const FinalStandCompanionLoadout* FindCompanionLoadout(const FinalStandCompanionSettings&, const char* hero);
// Replaces a hero's row in a slot or editor draft without changing the selected hero.
const FinalStandCompanionLoadout* StoreCompanionLoadout(FinalStandCompanionSettings&, const FinalStandCompanionLoadout&);
// Slots are zero-based. An omitted hero finds the slot's committed selection.
const FinalStandCompanionLoadout* FindFinalStandCompanionLoadout(const FinalStandSettings&, unsigned slot,
                                                               const char* hero = nullptr);
// Replaces the slot/hero loadout and selects that hero in memory. Kind and RANDOM level are separate.
bool StoreFinalStandCompanionLoadout(FinalStandSettings&, unsigned slot, const FinalStandCompanionLoadout&);

// Defaults are returned on missing or unreadable settings. For current files,
// missing or malformed lobby fields default independently. Profiles can load
// without a complete equipment snapshot. Loaded paint needs native validation.
FinalStandSettingsStatus LoadFinalStandSettings(const wchar_t* path, FinalStandSettings* out);

// A read-only check for a format or sharing conflict before closing an editor.
bool CanSaveFinalStandSettings(const wchar_t* path);
// The lobby thread saves confirmed edits. A future or unrecognized file stays intact.
FinalStandSettingsStatus SaveFinalStandSettings(const wchar_t* path, const FinalStandSettings& settings);

} // namespace lss::final_stand

#endif
