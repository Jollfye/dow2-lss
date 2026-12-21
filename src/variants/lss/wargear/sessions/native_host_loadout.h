#pragma once

#include <windows.h>

#include "../../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include "../../../../core/editor/host_editor_draft.h"
#include "../../hero_selection/host/host_native_editor.h"

namespace lss::ui {

struct NativeHostProfileContext {
    HostNativeEditorIdentity identity;
};

struct NativeHostLoadoutPorts {
    const HostNativeEditor& editor;
    const HostEditorDraft& draft;
    const DWORD& engineThread;
    bool (*companionIngressBusy)();
    bool (*verifiedImage)();
    decltype(HostEditorPorts::copy) copySettings;
    decltype(HostEditorPorts::commit) commitSettings;
    LevelGearCheck gearValid;
};

const NativeHostLoadoutPorts& HostLoadoutPorts();

extern NativeHostProfileContext g_nativeHostProfileContext;

HostEditorPorts NativeHostDraftPorts(NativeHostProfileContext* context);
bool BuildNativeHostOwnedCurrentRecord(const HostNativeEditorIdentity& identity,
                                       const lss::HostHeroProfile& profile,
                                       lss::dow2::NativeLastStandInventoryRecord* out,
                                       const char** why);

}  // namespace lss::ui
