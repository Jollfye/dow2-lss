#pragma once

namespace lss::ui {

// Poll and synchronize the detached host inventory overlay with the active
// LSS mode (VANILLA uses stock movie handlers; SOLO/AI uses DetachedInventoryEditor).
void RefreshNativeHostInventorySession();
bool NativeHostInventorySessionActive();
bool NativeHostInventoryTransitionActive();
void ResetNativeHostInventorySession();

}  // namespace lss::ui
