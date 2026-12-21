#pragma once

#include "../../session/session_state.h"
#include "../heroes/hero_identity.h"
#include "../heroes/hero_paint_scheme.h"

namespace lss {

enum { kCompanionCount = 2, kHeroGearMax = 7, kLobbyInviteBaseUrlCapacity = 128 };
enum SettingsValidation { CONFIG_VALID, CONFIG_REJECTED, CONFIG_PENDING };
enum SettingsSeedProfile { SETTINGS_RELEASE, SETTINGS_DEVELOPMENT };
struct DiagnosticsSettings {
    bool logs, tracing, developer_probes;
    char lobby_invite_base_url[kLobbyInviteBaseUrlCapacity];
};

struct HeroGear {
    bool present;
    unsigned count;
    unsigned ordinal[kHeroGearMax];
    bool has_cells;
    unsigned cells[kHeroGearMax];
    SettingsValidation validation;
};
struct HeroPaint {
    bool present;
    unsigned race, ordinal, definition;
    SettingsValidation validation;
    HeroPaintScheme scheme;
};
struct HeroLoadout {
    bool has_loadout;
    unsigned level;
    HeroGear gear;
    HeroPaint paint;
};
struct HostHeroProfile {
    bool has_loadout;
    unsigned level;
    HeroGear gear;
};
struct HostProfiles {
    HostHeroProfile solo[kHeroCount];
    HostHeroProfile ai[kHeroCount];
};
struct CompanionSettings {
    LssSlotKindV1 kind;
    unsigned level;
    bool has_hero;
    unsigned hero;  // Shared roster index when has_hero is set.
    HeroGear selected_gear;
    HeroLoadout hero_loadouts[kHeroCount];
    unsigned random_level;  // Zero inherits the per-slot level in an older INI.
};
inline unsigned CompanionLobbyLevel(const CompanionSettings& slot, LssSlotKindV1 kind) {
    return kind == LSS_SLOT_AI_RANDOM && slot.random_level ? slot.random_level : slot.level;
}
struct LastStandSettings {
    LssGlobalModeV1 game_mode;
    bool native_hero_editor_enabled;
    DiagnosticsSettings diagnostics;
    CompanionSettings companions[kCompanionCount];
    HostProfiles host_profiles;
};
enum SettingsOrigin {
    CONFIG_ORIGIN_UNAVAILABLE = 0,
    CONFIG_ORIGIN_ABSENT,
    CONFIG_ORIGIN_VALID,
    CONFIG_ORIGIN_PENDING,
    CONFIG_ORIGIN_INVALID
};
struct HeroProfileOrigins {
    SettingsOrigin loadout;
    SettingsOrigin paint;
};
struct CompanionSettingsOrigins {
    SettingsOrigin active_level;
    SettingsOrigin hero_identity;
    SettingsOrigin selected_gear;
    HeroProfileOrigins hero_profiles[kHeroCount];
};
struct HostProfileOrigins {
    SettingsOrigin solo[kHeroCount];
    SettingsOrigin ai[kHeroCount];
};
struct LastStandSettingsOrigins {
    CompanionSettingsOrigins companions[kCompanionCount];
    HostProfileOrigins host_profiles;
};

inline LastStandSettings DefaultLastStandSettings(SettingsSeedProfile profile = SETTINGS_RELEASE) {
    LastStandSettings out{};
    out.game_mode = LSS_MODE_VANILLA;
    out.native_hero_editor_enabled = true;
    const bool development = profile == SETTINGS_DEVELOPMENT;
    out.diagnostics = {development, development, development, {}};
    for (auto& companion : out.companions) {
        companion.kind = LSS_SLOT_AI_RANDOM;
        companion.level = 20u;
    }
    return out;
}

namespace settings_model_detail {

template <typename Profiles>
auto ProfileForMode(Profiles& profiles, LssGlobalModeV1 mode, unsigned hero)
    -> decltype(&profiles.solo[0]) {
    if (hero >= kHeroCount) return nullptr;
    if (mode == LSS_MODE_SOLO) return &profiles.solo[hero];
    if (mode == LSS_MODE_AI) return &profiles.ai[hero];
    return nullptr;
}

}  // namespace settings_model_detail

// Only local modes own mod profiles. Consult the origin as well as presence.
// An absent profile can seed a verified native baseline. Invalid and pending
// profiles must be resolved before use.
inline HostHeroProfile* HostProfileForMode(LastStandSettings& settings,
                                           LssGlobalModeV1 mode, unsigned hero) {
    return settings_model_detail::ProfileForMode(settings.host_profiles, mode, hero);
}

inline const HostHeroProfile* HostProfileForMode(const LastStandSettings& settings,
                                                 LssGlobalModeV1 mode, unsigned hero) {
    return settings_model_detail::ProfileForMode(settings.host_profiles, mode, hero);
}

inline SettingsOrigin* HostProfileOriginForMode(LastStandSettingsOrigins& origins,
                                                LssGlobalModeV1 mode, unsigned hero) {
    return settings_model_detail::ProfileForMode(origins.host_profiles, mode, hero);
}

inline const SettingsOrigin* HostProfileOriginForMode(const LastStandSettingsOrigins& origins,
                                                      LssGlobalModeV1 mode, unsigned hero) {
    return settings_model_detail::ProfileForMode(origins.host_profiles, mode, hero);
}

}  // namespace lss
