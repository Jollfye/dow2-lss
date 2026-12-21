#include "native_settings.h"
#include <initializer_list>
#include "../../../core/model/wargear/gear_catalog.h"

#include "../hero_selection/preview/lss_hero_preview.h"
#include "../wargear/catalog/native_wargear_catalogue.h"
#include "../../../utils/scoped_bool_flag.h"
#include "game_image/native_game_image.h"
#include "game_image/native_runtime_access.h"

namespace lss::ui {

#if defined(LSS_UNIFIED_RUNTIME)
// The service is host-owned for the process lifetime. It is only dereferenced
// from the proven engine/UI thread; startup data is a separate immutable copy.
lss::ConfigurationService* g_unifiedConfiguration = 0;
lss::LastStandSettings g_unifiedStartupSettings = {};
bool g_unifiedSettingsBusy = false;

// An unavailable native context remains pending, never a valid or rejected
// profile. A new edit can commit only after the existing native checks pass.
lss::SettingsValidation ValidateUnifiedGear(void*, unsigned hero, unsigned level,
                                             const lss::HeroGear& gear) {
    const DWORD thread = NativeEngineThreadId();
    if (!g_gameImage || !thread || GetCurrentThreadId() != thread ||
        !gear.present) return lss::CONFIG_PENDING;
    const char* why = 0;
    // The settings codec rejects prestige in every companion field before this
    // callback. A saved host ordinal still needs its current native entitlement.
    const auto valid = RequiredStandalonePrestige(gear.ordinal, gear.count)
        ? &NativeHostLoadoutValid : &NativeCustomLoadoutValid;
    return valid(hero, level, gear.ordinal, gear.count, &why,
                                   gear.has_cells ? gear.cells : NULL)
        ? lss::CONFIG_VALID : lss::CONFIG_PENDING;
}
lss::SettingsValidation ValidateUnifiedPaint(void*, unsigned hero, const lss::HeroPaint& paint) {
    const DWORD thread = NativeEngineThreadId();
    if (!g_gameImage || !thread || GetCurrentThreadId() != thread ||
        !paint.present) return lss::CONFIG_PENDING;
    return ValidateLssCompanionPaint(hero, paint)
        ? lss::CONFIG_VALID : lss::CONFIG_PENDING;
}
const char* UnifiedSettingsReason(lss::SettingsStatus status) {
    switch (status) {
    case lss::CONFIG_OK: return "configuration_ok";
    case lss::CONFIG_CONFLICT: return "configuration_conflict";
    case lss::CONFIG_VALIDATION_REQUIRED: return "configuration_native_validation_pending";
    case lss::CONFIG_INVALID_UPDATE: return "configuration_invalid_update";
    case lss::CONFIG_UNSAFE_PATH: return "configuration_unsafe_path";
    case lss::CONFIG_IO_FAILED: return "configuration_io_failed";
    case lss::CONFIG_RECOVERY_REQUIRED: return "configuration_recovery_required";
    case lss::CONFIG_FUTURE_VERSION: return "configuration_future_version";
    case lss::CONFIG_MALFORMED: return "configuration_malformed";
    case lss::CONFIG_UNREADABLE: return "configuration_unreadable";
    case lss::CONFIG_ABSENT: return "configuration_absent";
    default: return "configuration_refused";
    }
}
bool CopyUnifiedSettings(lss::LastStandSettings* out, unsigned* revision,
                         lss::LastStandSettingsOrigins* origins) {
    const DWORD thread = NativeEngineThreadId();
    if (!out || !g_unifiedConfiguration || !thread ||
        GetCurrentThreadId() != thread || g_unifiedSettingsBusy ||
        !NativeEditorInputEnabled()) return false;
    const lss::ScopedBoolFlag busyScope(g_unifiedSettingsBusy);
    if (!NativeEditorInputEnabled()) return false;
    const lss::SettingsStatus state = g_unifiedConfiguration->status();
    bool ok = true;
    if (state == lss::CONFIG_OK || state == lss::CONFIG_ABSENT) {
        const lss::NativeSettingsValidation native = { 0, &ValidateUnifiedGear, &ValidateUnifiedPaint };
        lss::SettingsReport report = {};
        ok = g_unifiedConfiguration->RevalidatePending(&native, &report) == lss::CONFIG_OK;
    }
    if (ok) {
        lss::LastStandSettings copy;
        lss::LastStandSettingsOrigins sourceOrigins = {};
        unsigned sourceRevision = 0u;
        if (!g_unifiedConfiguration->CopySnapshotWithOrigins(&copy, &sourceOrigins, &sourceRevision)) {
            if (state == lss::CONFIG_OK) ok = false;
            else {
                // Defaults are readable for absent/refused configuration, but
                // origins remain UNAVAILABLE until the service proves them.
                copy = g_unifiedConfiguration->snapshot();
                sourceRevision = g_unifiedConfiguration->revision();
            }
        }
        if (ok) {
            // A previously valid local profile may belong to a different save.
            // Recheck before it can be frozen for a local match or shown in the lobby.
            for (unsigned hero = 0u; hero < lss::kHeroCount; ++hero) {
                for (const auto mode : {LSS_MODE_SOLO, LSS_MODE_AI}) {
                    auto* profile = lss::HostProfileForMode(copy, mode, hero);
                    const auto& gear = profile->gear;
                    if (!profile->has_loadout || gear.validation != lss::CONFIG_VALID ||
                        !RequiredStandalonePrestige(gear.ordinal, gear.count)) continue;
                    unsigned earnedRank = 0u;
                    if (!StandalonePrestigeLoadoutAllowed(hero, gear.ordinal, gear.count, true, &earnedRank)) {
                        profile->gear.validation = lss::CONFIG_PENDING;
                        *lss::HostProfileOriginForMode(sourceOrigins, mode, hero) = lss::CONFIG_ORIGIN_PENDING;
                    }
                }
            }
            *out = copy;
            if (origins) *origins = sourceOrigins;
            if (revision) *revision = sourceRevision;
        }
    }
    return ok;
}
lss::SettingsStatus CommitUnifiedSettings(const lss::LastStandSettings& value, unsigned revision) {
    const DWORD thread = NativeEngineThreadId();
    if (!g_unifiedConfiguration || !thread ||
        GetCurrentThreadId() != thread || g_unifiedSettingsBusy ||
        !NativeEditorInputEnabled())
        return lss::CONFIG_CONFLICT;
    const lss::ScopedBoolFlag busyScope(g_unifiedSettingsBusy);
    if (!NativeEditorInputEnabled()) return lss::CONFIG_CONFLICT;
    lss::SettingsReport report = {};
    const lss::SettingsStatus result = g_unifiedConfiguration->Commit(value, revision, &report);
    return result;
}
#endif

}  // namespace lss::ui
