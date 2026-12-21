#pragma once

#include "../../../storage/config/config_service.h"

namespace lss::ui {

extern lss::ConfigurationService* g_unifiedConfiguration;
extern lss::LastStandSettings g_unifiedStartupSettings;
extern bool g_unifiedSettingsBusy;

lss::SettingsValidation ValidateUnifiedGear(void*, unsigned hero, unsigned level, const lss::HeroGear&);
lss::SettingsValidation ValidateUnifiedPaint(void*, unsigned hero, const lss::HeroPaint&);

bool CopyUnifiedSettings(lss::LastStandSettings* out, unsigned* revision,
                         lss::LastStandSettingsOrigins* origins = nullptr);
lss::SettingsStatus CommitUnifiedSettings(const lss::LastStandSettings& value, unsigned revision);
const char* UnifiedSettingsReason(lss::SettingsStatus status);

}  // namespace lss::ui
