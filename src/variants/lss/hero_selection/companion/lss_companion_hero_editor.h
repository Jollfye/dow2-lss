#pragma once

struct LssSessionStateV1;
namespace lss::dow2 { struct NativeCompanionHeroOwner; }

namespace lss::ui {

bool LssCompanionHeroEditorActive();
bool LssCompanionHeroEditorBusy();
unsigned LssCompanionHeroEditorPanel();
unsigned LssCompanionHeroEditorParent();
unsigned LssCompanionHeroEditorSlot();
unsigned LssCompanionHeroEditorGeneration();
unsigned LssCompanionHeroEditorMemberRow();
unsigned LssCompanionHeroEditorNativeSelection();
unsigned LssCompanionHeroEditorOriginalHostNativeSelection();
unsigned LssCompanionHeroEditorOriginalHostPbg();
const lss::dow2::NativeCompanionHeroOwner& LssCompanionHeroEditorOwner();

bool OpenLssCompanionHeroEditor(unsigned parent, unsigned slot, unsigned requestedHero,
                                const LssSessionStateV1* currentState,
                                bool resumeExistingDraft = false);
bool CloseLssCompanionHeroEditorKeepDraft();
void RefreshLssCompanionHeroEditor();
void ResetLssCompanionHeroEditor();

} // namespace lss::ui
