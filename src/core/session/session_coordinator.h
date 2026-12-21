#ifndef LSS_CORE_SESSION_COORDINATOR_H
#define LSS_CORE_SESSION_COORDINATOR_H

#include "session_publisher.h"
#include "../editor/editor_draft.h"
#include "../editor/host_editor_draft.h"
#include "profiles/host_profile_projection.h"

namespace lss::ui {

// Runs synchronously after paint construction. It must recopy the configuration
// owner and compare settings, origins and revision with the borrowed input.
struct StartSettingsValidation {
    void* context;
    bool (*validate)(void*, const HostProfileFreezeInput&);
    bool (*captureHostPaint)(void*, lss::LocalHostPaint*) = nullptr;
};

// Synchronous adapter operations for the Start transaction. Paint builders
// fill caller-owned snapshots. The two notification operations are optional.
struct SessionStartPorts {
    bool (*freezeCustomPaint)(const LssSessionStateV1*, LssFrozenAiPaintV1*);
    bool (*freezeRandomPaint)(const LssSessionStateV1*,
                             LssFrozenRandomPaintV1 out[2][LSS_FROZEN_RANDOM_HERO_COUNT]);
    void (*reportInvalidPaint)(unsigned generation);
    void (*reportPublished)(const LssSessionStateV1&);
};

// The native editor provides validation, persistence and presentation for
// Ready. It also owns cleanup when a draft is closed.
struct SessionEditorPorts {
    bool (*validateReady)(const DetachedAiCustomDraft&, const char** whyOut);
    bool (*captureReadyCells)(const char** whyOut);
    bool (*persistReady)(const LssSessionStateV1&, unsigned slot, const DetachedAiCustomDraft&,
                         const char* hero, const char** whyOut);
    void (*capturePresentation)(unsigned slot, const DetachedAiCustomDraft&, const LssSessionSlotV1*);
    void (*clearDraft)();
    void (*reportReady)(bool ready, unsigned slot, unsigned generation, const char* why);
};

// The sole coordinator owns one session publisher and mutually exclusive host
// and companion editor drafts.
class SessionCoordinator {
public:
    SessionCoordinator(EditorDraftPorts draftPorts, SessionStartPorts startPorts,
                       SessionEditorPorts editorPorts, SessionPublicationPorts publicationPorts);

    // Retains the existing direct, const reads at native entry points. Callers
    // that need a coherent copy across threads use Snapshot instead.
    const LssSessionStateV1& Current() const { return publisher_.Current(); }
    bool Snapshot(LssSessionStateV1* out);
    int ReadCustomPaint(unsigned worldSlot, LssFrozenAiPaintV1* out, unsigned outSize);
    int ReadRandomPaint(unsigned worldSlot, unsigned hero, LssFrozenRandomPaintV1* out,
                        unsigned size);
    int ReadHostProfileBank(LssFrozenHostProfileBankV1* out, unsigned size);
    bool ReadHostPaint(const LssSessionStateV1& session, lss::LocalHostPaint* out);

    bool PublishPreview(LssSessionStateV1& preview);
    bool PrepareStartCandidate(unsigned mode, LssGlobalModeV1 globalMode,
                               LssStartKindV1 startKind, LssSessionStateV1* next) const;
    bool CommitStart(LssSessionStateV1* next);
    bool CommitStart(LssSessionStateV1* next, const HostProfileFreezeInput& host,
                     const StartSettingsValidation& validation, const char** whyOut);
    bool PublishFreshLobby(const LssSessionStateV1* next);

    // Native lifecycle code borrows this single stable object only after its own guards.
    EditorDraftOwner& NativeEditorDraft() { return editorDraft_; }
    HostEditorDraft& NativeHostEditorDraft() { return hostEditorDraft_; }
    // The host adapter admits its draft through this coordinator so it cannot
    // overlap the existing companion editor.
    bool BeginHostEditor(const HostEditorContext& context, const HostEditorPorts& ports,
                         const char** whyOut);
    bool EditorCanReady(const LssSessionStateV1* eventState,
                        LssSessionStateV1* currentOut, const char** whyOut);
    bool DispatchEditorCommand(unsigned slot, unsigned action, unsigned stage,
                               unsigned heroIndex, unsigned gearOrdinal,
                               const LssSessionStateV1* state);
    bool ApplyEditorGearClick(unsigned heroIndex, unsigned ordinal, bool nativeStageValid);

private:
    SessionCoordinator(const SessionCoordinator&) = delete;
    SessionCoordinator& operator=(const SessionCoordinator&) = delete;
    friend struct SessionCoordinatorTestAccess;
    bool CommitEditorReady(unsigned slot, const LssSessionStateV1* eventState,
                           const char** whyOut);
    bool CommitStartInternal(LssSessionStateV1* next, const HostProfileFreezeInput* host,
                             const StartSettingsValidation* validation, const char** whyOut);
    void PublishReady(const LssSessionStateV1& next);
    const SessionStartPorts startPorts_;
    const SessionEditorPorts editorPorts_;
    SessionPublisher publisher_;
    EditorDraftOwner editorDraft_;
    HostEditorDraft hostEditorDraft_;
};

}  // namespace lss::ui

#endif
