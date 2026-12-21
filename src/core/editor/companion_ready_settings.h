#ifndef LSS_COMPANION_READY_SETTINGS_H
#define LSS_COMPANION_READY_SETTINGS_H

#include "editor_draft.h"
#include "../model/rules/last_stand_settings.h"

namespace lss::ui {

// All ports and their context are borrowed for this synchronous operation.
// Native validation and settings ownership remain with the caller's adapters.
struct CompanionReadySettingsPorts {
    void* context;
    bool (*copy)(void*, lss::LastStandSettings*, unsigned*, lss::LastStandSettingsOrigins*);
    bool (*commit)(void*, const lss::LastStandSettings&, unsigned, const char**);
    int (*heroIndex)(void*, const char*);
    bool (*gear)(void*, unsigned, unsigned, const unsigned*, unsigned,
                 const char**, const unsigned*);
    bool (*paint)(void*, unsigned hero, const HeroPaint&);
    // Pure value predicate over the snapshot already copied by this policy.
    bool (*profileWhollyAbsent)(void*, const lss::CompanionSettingsOrigins&);
    bool (*starterGear)(void*, unsigned hero, unsigned level, lss::HeroGear*, const char** why) = nullptr;
};

// The caller admits the current owner draft before entering this operation.
bool WriteCompanionReadySettings(const LssSessionStateV1& current, unsigned slot,
                                 const DetachedAiCustomDraft& draft,
                                 const CompanionReadySettingsPorts& ports,
                                 const char** whyOut);

}  // namespace lss::ui
#endif
