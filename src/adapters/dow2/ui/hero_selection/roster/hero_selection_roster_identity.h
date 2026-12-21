#ifndef LSS_HERO_SELECTION_ROSTER_IDENTITY_H
#define LSS_HERO_SELECTION_ROSTER_IDENTITY_H

#include "../../../../../core/model/heroes/hero_identity.h"
#include "hero_selection_roster_rows.h"

namespace lss::ui {

constexpr unsigned kHeroSelectionRosterCount = lss::kHeroCount;

enum class HeroSelectionJoinOutcome {
    Joined,
    RowRefused,
    IndexConflict,
    PbgInvalid
};

struct HeroSelectionJoinResult {
    HeroSelectionJoinOutcome outcome;
    const char* refusal;  // Static text, valid after the synchronous call.
    HeroSelectionRowDiagnostic rows[kHeroSelectionRosterCount];
};

// One module-lifetime instance. PBGs are tokens, not native-object leases.
class HeroSelectionRosterIdentity {
public:
    constexpr HeroSelectionRosterIdentity()
        : indices_{}, mask_(0u), conflict_(false), generation_(0u), expectedOrder_(false),
          pbgs_{}, pbgGeneration_(0u), captureThread_(0u) {
        ResetNativeIndices();
    }
    HeroSelectionRosterIdentity(const HeroSelectionRosterIdentity&) = delete;
    HeroSelectionRosterIdentity& operator=(const HeroSelectionRosterIdentity&) = delete;
    HeroSelectionRosterIdentity(HeroSelectionRosterIdentity&&) = delete;
    HeroSelectionRosterIdentity& operator=(HeroSelectionRosterIdentity&&) = delete;

    static const char* Token(unsigned canonical);
    static int CanonicalFromToken(const char* token);

    // Reset the editor's roster state, retaining the previous capture thread.
    void BeginEditorCapture();
    // Both callbacks are borrowed for the join. The thread is captured only
    // after the row and PBG checks succeed.
    bool JoinCopiedRows(const HeroSelectionRosterPorts& ports, unsigned generation,
                        HeroSelectionJoinResult* result);
    bool Ready(unsigned generation) const;
    bool ExpectedOrder(unsigned generation) const;
    int CanonicalForNativeIndex(unsigned nativeIndex, unsigned generation) const;

    // The caller supplies a valid standalone hero ID.
    unsigned NativeIndex(unsigned canonical) const { return indices_[canonical]; }
    unsigned Pbg(unsigned canonical) const { return pbgs_[canonical]; }
    unsigned Mask() const { return mask_; }
    bool Conflict() const { return conflict_; }
    unsigned Generation() const { return generation_; }
    bool ExpectedOrderFlag() const { return expectedOrder_; }
    unsigned PbgGeneration() const { return pbgGeneration_; }
    unsigned CaptureThread() const { return captureThread_; }

private:
    constexpr void ResetNativeIndices() {
        for (auto& index : indices_) index = 0xFFFFFFFFu;
    }
    bool RecordTokenIndex(const char* token, unsigned nativeIndex);
    unsigned indices_[kHeroSelectionRosterCount];
    unsigned mask_;
    bool conflict_;
    unsigned generation_;
    bool expectedOrder_;
    unsigned pbgs_[kHeroSelectionRosterCount];
    unsigned pbgGeneration_;
    unsigned captureThread_;
#if !defined(LSS_UNIFIED_RUNTIME)
    friend struct HeroSelectionRosterIdentityTestAccess;
#endif
};

}  // namespace lss::ui
#endif
