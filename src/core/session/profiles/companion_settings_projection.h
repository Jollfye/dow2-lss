#ifndef LSS_COMPANION_SETTINGS_PROJECTION_H
#define LSS_COMPANION_SETTINGS_PROJECTION_H

#include "../../model/rules/last_stand_settings.h"
#include "../../model/heroes/companion_profile.h"

namespace lss::ui {

// These ports and their context are borrowed only during the synchronous call.
// Settings, native defaults, physical cells and session publication retain their owners.
struct CompanionSettingsProjectionPorts {
    void* context;
    void (*retireCells)(void*);
    LssSlotKindV1 (*kindFromText)(void*, const char*);
    bool (*effectiveDefault)(void*, unsigned, bool, LssSessionSlotV1*);
    bool (*freshIdentityOnly)(void*, unsigned, LssSessionSlotV1*);
    void (*copyHero)(void*, char*, const char*, unsigned);
    void (*captureCells)(void*, unsigned, unsigned, LssSessionSlotV1*, const unsigned*);
};

bool CompanionProfileWhollyAbsent(const lss::CompanionSettingsOrigins& origin);
StoredAiHeroProfileResult ProjectStoredCompanionHeroProfile(
    const lss::LastStandSettings& settings, const lss::LastStandSettingsOrigins& origins,
    unsigned slot, unsigned hero, StoredAiHeroProfile* out);
bool ProjectCompanionSettingsToSession(
    const char* const kinds[2], LssSessionStateV1* session,
    const lss::LastStandSettings& settings, const lss::LastStandSettingsOrigins& origins,
    const CompanionSettingsProjectionPorts& ports, bool explicitLevels = false);

}  // namespace lss::ui
#endif
