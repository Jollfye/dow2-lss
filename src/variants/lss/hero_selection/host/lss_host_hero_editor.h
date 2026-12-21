#pragma once

#include "host_native_editor.h"

namespace lss::ui {

HostNativeEditor& LssHostEditorInstance();
bool LssHostHeroEditorActive();
unsigned LssHostOpenSerial();
void RecordLssHostPreparedLevelLabels(unsigned form);
bool NativeHostIdentityMatches(const HostNativeEditorIdentity& identity);
void RefreshLssHostHeroEditor();
void ResetLssHostHeroEditor();
void RepublishLssHostHeroAfterInventoryBack();

bool LssHostHeroCleanup(void* opaque, const HostNativeEditorIdentity& identity,
                        HostNativeEditorCleanup kind, const char** why);

} // namespace lss::ui
