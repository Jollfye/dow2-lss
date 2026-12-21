#ifndef LSS_CORE_EDITOR_DRAFT_H
#define LSS_CORE_EDITOR_DRAFT_H

#include "../session/session_state.h"
#include "../model/heroes/companion_profile.h"
#include "../model/heroes/hero_identity.h"

namespace lss::ui {

// The UI adapter owns the source and lifetime checks; the draft borrows only
// the resulting value during this synchronous call.
typedef StoredAiHeroProfileResult (*EditorProfileReader)(unsigned slot, unsigned hero,
                                                         StoredAiHeroProfile* out);

struct EditorDraftPorts {
    EditorProfileReader readProfile;
    int (*heroIndex)(const char* token);
    bool (*isNativeDefault)(unsigned slot, const LssSessionSlotV1* tuple);
    void (*beforeRevision)();
    void (*reportExplicitPaint)();
};

// Native owner snapshots compare every byte, including the opaque native paint
// preview, so this value layout must keep its field order.
struct DetachedAiCustomDraft {
    bool active;
    unsigned slot;
    unsigned stage;
    unsigned generation;
    unsigned heroIndex;          // 9 is the native empty-selection sentinel.
    unsigned sourceHeroIndex;    // Hero at entry; identifies the source slot tuple.
    unsigned sourceLevel;        // Snapshot level captured at editor entry; never persisted from here.
    unsigned level;              // Editable draft level; committed only by final Ready.
    bool hasGear;
    unsigned gearCount;
    unsigned gear[7];
    bool stagedProfileValid[8];  // Per-hero edits retained while this one editor is open.
    bool stagedProfileHasGear[8];
    unsigned stagedProfileLevel[8];
    unsigned stagedProfileGearCount[8];
    unsigned stagedProfileGear[8][7];
    bool hasPaint;
    unsigned paintRace;
    unsigned paintOrdinal;
    unsigned paintDefinition;
    unsigned char paintPreview[0x130]; // exact object passed to stock 0x0048A738 for this draft.
    bool stagedProfileHasPaint[8];
    unsigned stagedProfilePaintRace[8];
    unsigned stagedProfilePaintOrdinal[8];
    unsigned stagedProfilePaintDefinition[8];
    unsigned revision;
    // Private optional map, paired with gear[]; appended to retain every existing draft offset.
    bool hasGearCells;
    unsigned gearCells[7];
    bool stagedProfileHasGearCells[8];
    unsigned stagedProfileGearCells[8][7];
    HeroPaintScheme paintScheme;
    HeroPaintScheme stagedProfilePaintScheme[kHeroCount];
};

// This draft has a fixed native snapshot layout; do not silently outgrow it.
static_assert(lss::kHeroCount ==
    sizeof(((DetachedAiCustomDraft*)0)->stagedProfileValid) / sizeof(bool),
    "fixed draft profile layout must match the hero count");

// The sole editable draft and its revision live together for LSS UI's lifetime.
// Observations are const borrows; native code remains responsible for its own
// owners, guards, record/mask custody, and synchronous publication.
class EditorDraftOwner {
public:
    explicit EditorDraftOwner(EditorDraftPorts ports);
    const DetachedAiCustomDraft& Current() const { return draft_; }
    unsigned Revision() const { return revision_; }

    bool Begin(unsigned slot, unsigned heroIndex, const LssSessionStateV1* state);
    bool SelectHero(unsigned slot, unsigned heroIndex, const LssSessionStateV1* state);
    bool EnterGear(unsigned stage, unsigned heroIndex);
    bool SetLevel(unsigned stage, unsigned heroIndex, unsigned level);
    bool ApplyGearClick(unsigned heroIndex, unsigned ordinal, bool nativeStageValid);

    // Callers retain native owner and ingress checks at each site.
    void ClearAfterNativeGuard();
    void CaptureNativePaint(unsigned hero, unsigned race, unsigned ordinal,
                            unsigned definition, const void* paint,
                            bool countExplicitPreview, const HeroPaintScheme& scheme = {});
    void CaptureVerifiedReadyCells(const unsigned cells[7]);
    void StageNativeCurrentRecord(const DetachedAiCustomDraft& before,
                                  const unsigned gear[7], unsigned count,
                                  const unsigned cells[7]);
    void RollbackNativeCurrentRecord(const DetachedAiCustomDraft& before);
    void AdoptNormalizedGear(const DetachedAiCustomDraft& before,
                             const unsigned gear[7], unsigned count,
                             const unsigned cells[7]);
    void RollbackNormalizationAfterOwnerProof(const DetachedAiCustomDraft& before);
    void RollbackLegacyGearProjection(const DetachedAiCustomDraft& before,
                                      unsigned failedRevision);
    void ReturnToHeroAfterNativeBack();
    void RollbackLevelAfterPublishFailure(unsigned priorLevel);
    void RollbackHeroAfterPreviewFailure(const DetachedAiCustomDraft& before);

private:
    EditorDraftOwner(const EditorDraftOwner&) = delete;
    EditorDraftOwner& operator=(const EditorDraftOwner&) = delete;
    friend struct EditorDraftOwnerTestAccess;
    void MarkChanged();
    DetachedAiCustomDraft draft_;
    unsigned revision_;
    const EditorDraftPorts ports_;
};

// Check the editable session and original slot represented by a borrowed draft.
bool DetachedAiDraftMatches(const DetachedAiCustomDraft* draft,
                            const LssSessionStateV1* state);

}  // namespace lss::ui
#endif
