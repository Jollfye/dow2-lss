#ifndef LSS_COMPANION_LEVEL_SETTINGS_H
#define LSS_COMPANION_LEVEL_SETTINGS_H

#include "../../model/rules/last_stand_settings.h"

namespace lss::ui {

// The configuration service remains the sole owner; callbacks are synchronous.
struct CompanionLevelSettingsPorts {
    void* context;
    bool (*copy)(void*, lss::LastStandSettings*, unsigned*, lss::LastStandSettingsOrigins*);
    bool (*commit)(void*, const lss::LastStandSettings&, unsigned, const char**);
    bool (*gear)(void*, unsigned, unsigned, const lss::HeroGear&, const char**);
    bool (*normalizeDownlevel)(void*, unsigned, unsigned, unsigned, const lss::HeroGear&,
                               lss::HeroGear*, const char**);
};

// On refusal, restoreLevel is the verified previous selection, or zero if the
// configuration cannot prove one. A successful commit is read back before acceptance.
bool ChangeCustomCompanionLevel(unsigned slot, unsigned level, bool enabled,
                                const CompanionLevelSettingsPorts& ports,
                                unsigned* restoreLevel, const char** why);
bool CanObserveCompanionLobbyLevels(bool heroEditorActive, bool gearEditorActive, bool draftActive);
bool CustomCompanionLevelAccepted(const lss::LastStandSettings& settings,
                                  const lss::LastStandSettingsOrigins& origins,
                                  unsigned slot, unsigned level);

}  // namespace lss::ui
#endif
