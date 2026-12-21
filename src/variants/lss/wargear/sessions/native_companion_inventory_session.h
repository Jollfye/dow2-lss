#pragma once

namespace lss { struct HeroGear; }

namespace lss::ui {

struct DetachedAiCustomDraft;
bool ReadLssCompanionDraftLobbyGear(const DetachedAiCustomDraft& draft, lss::HeroGear* gear);

// Opens the detached inventory screen for the active companion Hero Select draft.
// Handles downlevel normalization, actor/paint preview, Back to Hero Select, and Ready commit.
bool OpenNativeCompanionDetachedInventory(unsigned heroPanel);
void RefreshNativeCompanionInventorySession();
bool NativeCompanionInventorySessionActive();
void ResetNativeCompanionInventorySession();

}  // namespace lss::ui
