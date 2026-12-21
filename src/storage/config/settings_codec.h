#ifndef LSS_SETTINGS_CODEC_H
#define LSS_SETTINGS_CODEC_H

#include "config_service.h"

namespace lss { namespace settings_detail {

// Origin-aware variants share the existing parser/validator/writer. Origins
// are owner-computed; callers cannot supply them in LastStandSettings.
SettingsStatus ReadV1WithOrigins(const unsigned char* bytes, unsigned size,
                                 const NativeSettingsValidation* native,
                                 LastStandSettings* out, LastStandSettingsOrigins* origins,
                                 SettingsReport* report);
SettingsStatus ValidateUpdateWithOrigins(LastStandSettings* value, LastStandSettingsOrigins* origins,
                                         const LastStandSettings* baseline,
                                         const LastStandSettingsOrigins* baseline_origins,
                                         const NativeSettingsValidation* native, SettingsReport* report);
bool RefreshPendingWithOrigins(LastStandSettings* value, LastStandSettingsOrigins* origins,
                               const NativeSettingsValidation* native, SettingsReport* report);
bool WriteV1WithOrigins(const LastStandSettings& value, const LastStandSettingsOrigins* origins,
                        unsigned char* out, unsigned capacity, unsigned* written);

SettingsStatus ReadV1(const unsigned char* bytes, unsigned size,
                      const NativeSettingsValidation* native,
                      LastStandSettings* out, SettingsReport* report);
SettingsStatus ValidateUpdate(LastStandSettings* value, const LastStandSettings* baseline,
                              const NativeSettingsValidation* native, SettingsReport* report);
bool RefreshPending(LastStandSettings* value, const NativeSettingsValidation* native,
                    SettingsReport* report);
bool WriteV1(const LastStandSettings& value, unsigned char* out, unsigned capacity,
             unsigned* written);

}} // namespace lss::settings_detail
#endif
