#pragma once

struct LssSessionStateV1;

namespace lss::ui {

struct EditorDraftPorts;
struct SessionEditorPorts;
extern const EditorDraftPorts kCompanionDraftPorts;
extern const SessionEditorPorts kCompanionReadyPorts;

int DetachedAiHeroIndex(const char* token);
const char* DetachedAiHeroToken(unsigned index);
bool DetachedAiDraftStateValid(const LssSessionStateV1* state, unsigned slot, unsigned generation);
bool BeginDetachedAiHeroDraft(unsigned form, unsigned slot, unsigned expectedGeneration,
                              const LssSessionStateV1* state);
bool ApplyDetachedAiHeroStageEvent(unsigned form, unsigned slot, unsigned expectedGeneration,
                                   unsigned action, unsigned pick, const LssSessionStateV1* state);
bool DispatchDetachedAiEditorEvent(unsigned form, unsigned slot, unsigned action,
                                   unsigned stage, unsigned heroIndex, unsigned gearOrdinal,
                                   const LssSessionStateV1* state);
void ClearDetachedAiDraft();

}  // namespace lss::ui
