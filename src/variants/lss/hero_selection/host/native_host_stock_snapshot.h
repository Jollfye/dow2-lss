#pragma once

#include "../../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include "../../../../core/session/session_state.h"

namespace lss::ui {

struct HostNativeEditorIdentity;

struct NativeHostStockSnapshot {
    unsigned manager, provider, rowVector, row, selected;
    unsigned char managerMode;
    lss::dow2::NativeLastStandInventoryRecord record;
    LssSessionStateV1 session;
};

// Verify native hero panel visibility and selection offsets; allow 0xFF in +0x4C
// only after Ready hides the hero panel during the Wargear transition.
inline bool NativeHostPanelSelectionMatches(unsigned char panelVisible,
                                            unsigned char rosterIndex,
                                            unsigned selectionIndex,
                                            unsigned expectedSelectorIndex,
                                            bool allowHiddenPanel) {
    if (allowHiddenPanel) {
        if (panelVisible > 1u) return false;
    } else if (panelVisible != 1u) {
        return false;
    }
    if (selectionIndex != expectedSelectorIndex) return false;
    if (rosterIndex == expectedSelectorIndex) return true;
    return allowHiddenPanel && panelVisible == 0u && rosterIndex == 0xFFu;
}

bool CaptureNativeHostStockSnapshot(const HostNativeEditorIdentity& identity,
                                    NativeHostStockSnapshot* out, const char** why,
                                    bool allowHiddenPanel = false);
// The caller has established the selector and hero's current native ownership.
bool ReadNativeHostStockRecord(unsigned inventoryRoot, unsigned selectorIndex, unsigned heroPbg,
                               NativeHostStockSnapshot& out, const char** why);
bool NativeHostStockRecordMatches(unsigned inventoryRoot, unsigned selectorIndex,
                                  const NativeHostStockSnapshot& snapshot);
bool SameNativeHostStockSnapshot(const NativeHostStockSnapshot& a, const NativeHostStockSnapshot& b);

}  // namespace lss::ui
