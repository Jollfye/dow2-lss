#ifndef LSS_HOST_NATIVE_EDITOR_H
#define LSS_HOST_NATIVE_EDITOR_H

#include "host_native_editor_identity.h"
#include "../../../../core/model/rules/settings_values.h"
#include "../../../../adapters/dow2/ui/hero_selection/roster/hero_selection_roster_identity.h"

namespace lss::ui {

inline bool HostNativeSidebarFrameMatches(unsigned frame, unsigned savedForm, unsigned parent,
        unsigned returnAddress, unsigned expectedReturn, unsigned pair, unsigned pairFirst,
        unsigned pairSecond) {
    return frame >= 12u && parent && expectedReturn && savedForm == parent && returnAddress == expectedReturn &&
        pair == frame - 12u && pairFirst == 0u && pairSecond == 0u;
}

enum HostNativeEditorPhase {
    HOST_NATIVE_NONE,
    HOST_NATIVE_HERO,
    HOST_NATIVE_FIRST_READY,
    HOST_NATIVE_GEAR,
    // A distinct proof request after stock Back hides inventory and returns
    // the actual hero panel. This is not an active-gear proof.
    HOST_NATIVE_RETURNED,
    HOST_NATIVE_RECOVERY
};

enum HostNativeEditorCleanup {
    HOST_NATIVE_CLEANUP_GEAR,
    HOST_NATIVE_CLEANUP_ALL
};

enum HostNativeReadyResult {
    HOST_NATIVE_READY_REFUSED,
    HOST_NATIVE_READY_COMMITTED,
    HOST_NATIVE_READY_COMMITTED_CLEANUP_PENDING
};

// Synchronous, borrowed for one owner. prove must join the current native
// panel, selector, roster, session, thread and competing editor owner. prepare
// installs the complete gear ingress guards before stock first Ready runs.
// cleanup must hide/release the relevant native projection before unhooking;
// false retains the owner and keeps ingress closed until a successful retry.
// A blocked draft also needs a separate verified configuration reconciliation;
// absent reconciliation leaves the owner held even after projection cleanup.
struct HostNativeEditorPorts {
    void* context;
    HostEditorDraft* draftOwner;
    HostEditorPorts draftPorts;
    bool (*beginDraft)(void*, HostEditorDraft*, const HostEditorContext&,
                       const HostEditorPorts&, const char**);
    bool (*prove)(void*, const HostNativeEditorIdentity&, HostNativeEditorPhase, const char**);
    bool (*prepareGear)(void*, const HostNativeEditorIdentity&, const char**);
    bool (*cleanup)(void*, const HostNativeEditorIdentity&, HostNativeEditorCleanup, const char**);
    bool (*reconcileCommit)(void*, const HostNativeEditorIdentity&, const char**);
};

struct NativeHostHeroPresentationClose {
    bool held, closing;
    HostNativeEditorIdentity identity;
};

class HostNativeEditor {
public:
    HostNativeEditor() : phase_(HOST_NATIVE_NONE), busy_(false), committed_(false) {}
    HostNativeEditor(const HostNativeEditor&) = delete;
    HostNativeEditor& operator=(const HostNativeEditor&) = delete;

    bool Begin(const HostNativeEditorIdentity& identity, const HostNativeEditorPorts& ports,
               const char** why) {
        if (busy_ || active() || !Valid(identity) || !ports.draftOwner || ports.draftOwner->active() || !ports.beginDraft ||
            !ports.prove || !ports.prepareGear ||
            !ports.cleanup) return Refuse(why, "host_native_begin_context");
        BusyScope scope(busy_);
        if (!ports.prove(ports.context, identity, HOST_NATIVE_HERO, why)) return false;
        identity_ = identity;
        ports_ = ports;
        if (!ports.beginDraft(ports.context, ports.draftOwner, identity.draft,
                              ports.draftPorts, why)) {
            if (ports.draftOwner->active()) phase_ = HOST_NATIVE_RECOVERY;
            else Reset();
            return false;
        }
        if (!ports.draftOwner->active() || ports.draftOwner->stage() != HOST_EDITOR_HERO) {
            phase_ = HOST_NATIVE_RECOVERY;
            return Refuse(why, "host_native_draft_admission_unverified");
        }
        phase_ = HOST_NATIVE_HERO;
        if (!ports_.prove(ports_.context, identity_, phase_, why)) {
            phase_ = HOST_NATIVE_RECOVERY;
            return false;
        }
        return true;
    }

    // Called only after stock selection has returned and the new selector/PBG
    // join has been read back. It does not select or restore a native hero.
    bool SelectAfterStock(const HostNativeEditorIdentity& selected, const char** why) {
        if (busy_ || phase_ != HOST_NATIVE_HERO || !SameEditor(selected) || !Valid(selected))
            return Refuse(why, "host_native_selection_owner");
        BusyScope scope(busy_);
        if (!ports_.prove(ports_.context, selected, HOST_NATIVE_HERO, why) ||
            !ports_.draftOwner->SelectHero(selected.draft, why)) {
            phase_ = HOST_NATIVE_RECOVERY;
            return false;
        }
        identity_ = selected;
        if (!ports_.prove(ports_.context, identity_, phase_, why)) {
            phase_ = HOST_NATIVE_RECOVERY;
            return false;
        }
        return true;
    }

    bool SetLevel(const HostNativeEditorIdentity& identity, unsigned level, const char** why) {
        if (busy_ || phase_ != HOST_NATIVE_HERO || !SameIdentity(identity))
            return Refuse(why, "host_native_level_owner");
        BusyScope scope(busy_);
        if (!Prove(why)) { phase_ = HOST_NATIVE_RECOVERY; return false; }
        if (!ports_.draftOwner->SetLevel(identity.draft, level, why)) return false;
        return ProveOrRecover(why);
    }

    // A true result authorizes exactly one original stock first Ready call.
    // Gear guards must already be live before that call can activate the form.
    bool PrepareFirstReady(const HostNativeEditorIdentity& identity, const char** why) {
        if (busy_ || phase_ != HOST_NATIVE_HERO || !SameIdentity(identity))
            return Refuse(why, "host_native_first_ready_owner");
        BusyScope scope(busy_);
        if (!Prove(why)) { phase_ = HOST_NATIVE_RECOVERY; return false; }
        if (!ports_.draftOwner->EnterGear(identity.draft, why)) return false;
        phase_ = HOST_NATIVE_FIRST_READY;
        if (!ports_.prepareGear(ports_.context, identity_, why) || !Prove(why)) {
            phase_ = HOST_NATIVE_RECOVERY;
            return false;
        }
        return true;
    }

    // A native post-return check must prove activation and every projection and
    // edit guard. An ActionScript return is not that check.
    bool CompleteFirstReady(const HostNativeEditorIdentity& identity, const char** why) {
        if (busy_ || phase_ != HOST_NATIVE_FIRST_READY || !SameIdentity(identity))
            return Refuse(why, "host_native_first_ready_completion_owner");
        BusyScope scope(busy_);
        if (!ports_.prove(ports_.context, identity_, HOST_NATIVE_GEAR, why)) {
            phase_ = HOST_NATIVE_RECOVERY;
            return false;
        }
        phase_ = HOST_NATIVE_GEAR;
        return true;
    }

    // gear is read back from the guarded private record, never a native writer.
    bool SetGear(const HostNativeEditorIdentity& identity, const lss::HeroGear& gear,
                 const char** why) {
        if (busy_ || phase_ != HOST_NATIVE_GEAR || !SameIdentity(identity))
            return Refuse(why, "host_native_gear_owner");
        BusyScope scope(busy_);
        if (!Prove(why) || !ports_.draftOwner->SetGear(identity.draft, gear, why)) {
            phase_ = HOST_NATIVE_RECOVERY;
            return false;
        }
        return ProveOrRecover(why);
    }

    // publish must install a fully staged private projection without invoking
    // engine code. The owner remains busy until draft and projection have both
    // been read back; any failure retains the editor in recovery.
    bool SetGearAndPublish(const HostNativeEditorIdentity& identity, const lss::HeroGear& gear,
                           bool (*beginPublish)(void*, const char**),
                           bool (*publish)(void*, const lss::HostHeroProfile&, const char**),
                           void* context, const char** why) {
        if (busy_ || phase_ != HOST_NATIVE_GEAR || !SameIdentity(identity) || !beginPublish || !publish)
            return Refuse(why, "host_native_gear_transaction_owner");
        BusyScope scope(busy_);
        lss::HostHeroProfile before = {}, current = {};
        if (!Prove(why) || !ports_.draftOwner->CopyCurrent(identity_.draft, &before) ||
            !beginPublish(context, why) ||
            !ports_.draftOwner->SetGear(identity_.draft, gear, why) ||
            !ports_.draftOwner->CopyCurrent(identity_.draft, &current)) {
            phase_ = HOST_NATIVE_RECOVERY;
            return false;
        }
        lss::HostHeroProfile expected = before;
        expected.gear = gear;
        if (!lss::SameHostProfileValues(current, expected) ||
            current.gear.validation != expected.gear.validation ||
            !publish(context, current, why) || !Prove(why) ||
            !ports_.draftOwner->CopyCurrent(identity_.draft, &current) ||
            !lss::SameHostProfileValues(current, expected) ||
            current.gear.validation != expected.gear.validation) {
            phase_ = HOST_NATIVE_RECOVERY;
            return false;
        }
        return true;
    }

    bool Back(const HostNativeEditorIdentity& identity, const char** why) {
        if (busy_ || phase_ != HOST_NATIVE_GEAR || !SameIdentity(identity))
            return Refuse(why, "host_native_back_owner");
        BusyScope scope(busy_);
        if (!ports_.prove(ports_.context, identity_, HOST_NATIVE_RETURNED, why)) {
            phase_ = HOST_NATIVE_RECOVERY;
            return false;
        }
        phase_ = HOST_NATIVE_RECOVERY;
        if (!ports_.cleanup(ports_.context, identity_, HOST_NATIVE_CLEANUP_GEAR, why) ||
            !ports_.draftOwner->BackToHero(identity_.draft, why) ||
            !ports_.prove(ports_.context, identity_, HOST_NATIVE_HERO, why)) return false;
        phase_ = HOST_NATIVE_HERO;
        return true;
    }

    // The native Back has already returned. Retry only the remaining cleanup,
    // draft transition and hero witness; never call the stock callback again.
    bool RetryReturnedBack(const HostNativeEditorIdentity& identity, const char** why) {
        if (busy_ || phase_ != HOST_NATIVE_RECOVERY || committed_ || !SameIdentity(identity) ||
            !ports_.draftOwner || !ports_.draftOwner->active())
            return Refuse(why, "host_native_back_retry_owner");
        BusyScope scope(busy_);
        if (!ports_.cleanup(ports_.context, identity_, HOST_NATIVE_CLEANUP_GEAR, why)) return false;
        if (ports_.draftOwner->stage() == HOST_EDITOR_GEAR) {
            if (!ports_.draftOwner->BackToHero(identity_.draft, why)) return false;
        } else if (ports_.draftOwner->stage() != HOST_EDITOR_HERO) {
            return Refuse(why, "host_native_back_retry_stage");
        }
        if (!ports_.prove(ports_.context, identity_, HOST_NATIVE_HERO, why)) return false;
        phase_ = HOST_NATIVE_HERO;
        return true;
    }

    HostNativeReadyResult Ready(const HostNativeEditorIdentity& identity, const char** why) {
        if (busy_ || phase_ != HOST_NATIVE_GEAR || !SameIdentity(identity)) {
            Refuse(why, "host_native_ready_owner");
            return HOST_NATIVE_READY_REFUSED;
        }
        BusyScope scope(busy_);
        if (!Prove(why)) { phase_ = HOST_NATIVE_RECOVERY; return HOST_NATIVE_READY_REFUSED; }
        if (!ports_.draftOwner->Ready(identity_.draft, why)) {
            if (ports_.draftOwner->blocked()) phase_ = HOST_NATIVE_RECOVERY;
            return HOST_NATIVE_READY_REFUSED;
        }
        committed_ = true;
        phase_ = HOST_NATIVE_RECOVERY;
        if (!ports_.cleanup(ports_.context, identity_, HOST_NATIVE_CLEANUP_ALL, why))
            return HOST_NATIVE_READY_COMMITTED_CLEANUP_PENDING;
        Reset();
        return HOST_NATIVE_READY_COMMITTED;
    }

    // Update the unsaved hero-stage draft after returning from detached Wargear.
    bool SetHeroDraftGear(const HostNativeEditorIdentity& identity, const lss::HeroGear& gear,
                          const char** why) {
        if (busy_ || phase_ != HOST_NATIVE_HERO || !SameIdentity(identity))
            return Refuse(why, "host_native_hero_gear_owner");
        BusyScope scope(busy_);
        if (!Prove(why)) { phase_ = HOST_NATIVE_RECOVERY; return false; }
        if (!ports_.draftOwner->SetHeroGear(identity.draft, gear, why)) return false;
        return ProveOrRecover(why);
    }

    // Atomically enter, set detached gear, and commit all edited hero drafts.
    HostNativeReadyResult CommitFromHero(const HostNativeEditorIdentity& identity,
                                       const lss::HeroGear& gear, const char** why) {
        if (busy_ || phase_ != HOST_NATIVE_HERO || !SameIdentity(identity)) {
            Refuse(why, "host_native_commit_owner");
            return HOST_NATIVE_READY_REFUSED;
        }
        BusyScope scope(busy_);
        if (!Prove(why)) { phase_ = HOST_NATIVE_RECOVERY; return HOST_NATIVE_READY_REFUSED; }
        if (!ports_.draftOwner->EnterGear(identity_.draft, why)) return HOST_NATIVE_READY_REFUSED;
        if (!ports_.draftOwner->SetGear(identity_.draft, gear, why)) {
            const char* backWhy = 0;
            if (!ports_.draftOwner->BackToHero(identity_.draft, &backWhy))
                phase_ = HOST_NATIVE_RECOVERY;
            return HOST_NATIVE_READY_REFUSED;
        }
        if (!ports_.draftOwner->Ready(identity_.draft, why)) {
            if (ports_.draftOwner->blocked()) {
                phase_ = HOST_NATIVE_RECOVERY;
            } else {
                const char* backWhy = 0;
                if (!ports_.draftOwner->BackToHero(identity_.draft, &backWhy))
                    phase_ = HOST_NATIVE_RECOVERY;
            }
            return HOST_NATIVE_READY_REFUSED;
        }
        committed_ = true;
        phase_ = HOST_NATIVE_RECOVERY;
        if (!ports_.cleanup(ports_.context, identity_, HOST_NATIVE_CLEANUP_ALL, why))
            return HOST_NATIVE_READY_COMMITTED_CLEANUP_PENDING;
        Reset();
        return HOST_NATIVE_READY_COMMITTED;
    }

    // A native presentation close owns the hero until its resources are settled.
    bool HoldHeroPresentation(const HostNativeEditorIdentity& identity) {
        if (busy_ || phase_ != HOST_NATIVE_HERO || !SameIdentity(identity)) return false;
        phase_ = HOST_NATIVE_RECOVERY;
        return true;
    }

    bool CanFinishHeroPresentationClose(const NativeHostHeroPresentationClose& close) const {
        return !busy_ && phase_ == HOST_NATIVE_RECOVERY && !committed_ && !close.held && close.closing &&
            SameIdentity(close.identity);
    }

    bool FinishHeroPresentationClose(const NativeHostHeroPresentationClose& close, const char** why) {
        if (!CanFinishHeroPresentationClose(close)) return Refuse(why, "host_native_presentation_cleanup_owner");
        return CancelOrClose(why);
    }

    // Also used for mode change, form close and shutdown. A failed cleanup
    // retains the owner; it never replays a captured native progression value.
    bool CancelOrClose(const char** why) {
        if (busy_ || !active()) return Refuse(why, "host_native_no_owner");
        BusyScope scope(busy_);
        phase_ = HOST_NATIVE_RECOVERY;
        if (!ports_.cleanup(ports_.context, identity_, HOST_NATIVE_CLEANUP_ALL, why)) return false;
        if (ports_.draftOwner->blocked() &&
            (!ports_.reconcileCommit || !ports_.reconcileCommit(ports_.context, identity_, why)))
            return Refuse(why, "host_native_commit_reconciliation_required");
        ports_.draftOwner->Abandon();
        Reset();
        return true;
    }

    bool CopyCurrent(const HostNativeEditorIdentity& identity, lss::HostHeroProfile* out,
                     const char** why) {
        if (busy_ || (phase_ != HOST_NATIVE_HERO && phase_ != HOST_NATIVE_GEAR) ||
            !SameIdentity(identity) || !out) return false;
        BusyScope scope(busy_);
        lss::HostHeroProfile copy = {};
        if (!Prove(why) || !ports_.draftOwner->CopyCurrent(identity_.draft, &copy) || !Prove(why)) {
            phase_ = HOST_NATIVE_RECOVERY;
            return false;
        }
        *out = copy;
        return true;
    }

    bool active() const { return phase_ != HOST_NATIVE_NONE; }
    bool ingressHeld() const { return busy_ || phase_ == HOST_NATIVE_FIRST_READY ||
                                    phase_ == HOST_NATIVE_RECOVERY; }
    bool committed() const { return committed_; }
    HostNativeEditorPhase phase() const { return phase_; }
    const HostNativeEditorIdentity& identity() const { return identity_; }

private:
    struct BusyScope {
        bool& busy;
        explicit BusyScope(bool& value) : busy(value) { busy = true; }
        ~BusyScope() { busy = false; }
    };
    static bool Refuse(const char** why, const char* reason) {
        if (why) *why = reason;
        return false;
    }
    static bool Valid(const HostNativeEditorIdentity& id) {
        return id.parent && id.panel && id.ownerToken && id.ownerToken <= 0x7FFFFFFFu &&
            id.draft.generation && id.draft.hero < lss::kHeroCount &&
            (id.draft.mode == LSS_MODE_SOLO || id.draft.mode == LSS_MODE_AI) &&
            id.selectorIndex < kHeroSelectionRosterCount && id.heroPbg;
    }
    bool SameEditor(const HostNativeEditorIdentity& id) const {
        return id.parent == identity_.parent && id.panel == identity_.panel && id.ownerToken == identity_.ownerToken &&
            id.draft.mode == identity_.draft.mode && id.draft.generation == identity_.draft.generation;
    }
    bool SameIdentity(const HostNativeEditorIdentity& id) const {
        return SameEditor(id) && id.draft.hero == identity_.draft.hero &&
            id.selectorIndex == identity_.selectorIndex && id.heroPbg == identity_.heroPbg;
    }
    bool Prove(const char** why) const {
        return ports_.prove && ports_.prove(ports_.context, identity_, phase_, why);
    }
    bool ProveOrRecover(const char** why) {
        if (Prove(why)) return true;
        phase_ = HOST_NATIVE_RECOVERY;
        return false;
    }
    void Reset() {
        phase_ = HOST_NATIVE_NONE;
        committed_ = false;
        identity_ = HostNativeEditorIdentity();
        ports_ = HostNativeEditorPorts();
    }

    HostNativeEditorPhase phase_;
    bool busy_, committed_;
    HostNativeEditorIdentity identity_ = {};
    HostNativeEditorPorts ports_ = {};
};

// Resolve an effective profile without committing or modifying native state.
// A missing profile is accepted only through the exact native baseline port.
inline bool CopyEffectiveHostProfile(const HostEditorContext& context, const HostEditorPorts& ports,
                                     lss::HostHeroProfile* out, const char** why) {
    if (!out || !ports.copy || !ports.baseline || !ports.gear || !context.generation ||
        context.hero >= lss::kHeroCount ||
        (context.mode != LSS_MODE_SOLO && context.mode != LSS_MODE_AI)) return false;
    lss::LastStandSettings before, after;
    lss::LastStandSettingsOrigins beforeOrigins, afterOrigins;
    unsigned beforeRevision = 0u, afterRevision = 0u;
    if (!ports.copy(ports.context, &before, &beforeRevision, &beforeOrigins)) return false;
    const lss::HostHeroProfile* saved = lss::HostProfileForMode(before, context.mode, context.hero);
    const lss::SettingsOrigin* origin = lss::HostProfileOriginForMode(beforeOrigins, context.mode, context.hero);
    if (!saved || !origin) return false;
    lss::HostHeroProfile result = {};
    if (*origin == lss::CONFIG_ORIGIN_ABSENT && !saved->has_loadout && !saved->gear.present) {
        if (!ports.baseline(ports.context, context, &result, why)) return false;
    } else if (*origin == lss::CONFIG_ORIGIN_VALID && saved->has_loadout) result = *saved;
    else return false;
    if (!result.has_loadout || result.level < 1u || result.level > 20u ||
        !result.gear.present || !result.gear.count || result.gear.count > lss::kHeroGearMax ||
        result.gear.validation != lss::CONFIG_VALID ||
        !ports.gear(ports.context, context.hero, result.level, result.gear, why) ||
        !ports.copy(ports.context, &after, &afterRevision, &afterOrigins)) return false;
    const lss::SettingsOrigin* afterOrigin =
        lss::HostProfileOriginForMode(afterOrigins, context.mode, context.hero);
    const lss::HostHeroProfile* afterSaved = lss::HostProfileForMode(after, context.mode, context.hero);
    if (!afterOrigin || !afterSaved || *afterOrigin != *origin || beforeRevision != afterRevision ||
        !lss::SameSettingsValues(before, after) || saved->gear.validation != afterSaved->gear.validation)
        return false;
    *out = result;
    return true;
}

}  // namespace lss::ui
#endif
