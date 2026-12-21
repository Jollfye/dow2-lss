#include "tests/support/allure_test_helpers.h"
#include "tests/support/settings_test_helpers.h"
#include "../../src/variants/lss/hero_selection/host/host_native_editor.h"
#include "../../src/variants/lss/hero_selection/host/native_host_stock_snapshot.h"

#include <ostream>
#include <sstream>
#include <string>

namespace {

using lss::test::AbsentSettingsOrigins;
using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckTrue;
using lss::test::JsonEscape;
using lss::ui::HOST_EDITOR_GEAR;
using lss::ui::HOST_EDITOR_HERO;
using lss::ui::HOST_NATIVE_FIRST_READY;
using lss::ui::HOST_NATIVE_GEAR;
using lss::ui::HOST_NATIVE_HERO;
using lss::ui::HOST_NATIVE_NONE;
using lss::ui::HOST_NATIVE_READY_COMMITTED;
using lss::ui::HOST_NATIVE_READY_COMMITTED_CLEANUP_PENDING;
using lss::ui::HOST_NATIVE_READY_REFUSED;
using lss::ui::HOST_NATIVE_RECOVERY;
using lss::ui::HostEditorContext;
using lss::ui::HostEditorDraft;
using lss::ui::HostEditorPorts;
using lss::ui::HostNativeEditor;
using lss::ui::HostNativeEditorCleanup;
using lss::ui::HostNativeEditorIdentity;
using lss::ui::HostNativeEditorPhase;
using lss::ui::HostNativeEditorPorts;
using lss::ui::HostNativeReadyResult;
using lss::ui::NativeHostHeroPresentationClose;
using lss::ui::NativeHostPanelSelectionMatches;
using lss::ui::SameHostNativeEditorIdentity;

const char* PhaseName(HostNativeEditorPhase phase) {
    switch (phase) {
    case HOST_NATIVE_NONE: return "NONE";
    case HOST_NATIVE_HERO: return "HERO";
    case HOST_NATIVE_FIRST_READY: return "FIRST_READY";
    case HOST_NATIVE_GEAR: return "GEAR";
    case lss::ui::HOST_NATIVE_RETURNED: return "RETURNED";
    case HOST_NATIVE_RECOVERY: return "RECOVERY";
    default: return "UNKNOWN";
    }
}

lss::HostHeroProfile BaselineValue() {
    lss::HostHeroProfile p = {};
    p.has_loadout = true;
    p.level = 10u;
    p.gear.present = true;
    p.gear.has_cells = true;
    p.gear.validation = lss::CONFIG_VALID;
    p.gear.count = 2u;
    p.gear.ordinal[0] = 11u;
    p.gear.cells[0] = 3u;
    p.gear.ordinal[1] = 12u;
    p.gear.cells[1] = 5u;
    return p;
}

struct Fake {
    HostEditorDraft draft;
    lss::LastStandSettings settings = {};
    lss::LastStandSettingsOrigins origins = {};
    HostNativeEditorIdentity current = {};
    unsigned revision = 1u;
    unsigned proofs = 0u;
    unsigned prepares = 0u;
    unsigned cleanups = 0u;
    unsigned commits = 0u;
    unsigned failProofAt = 0u;
    bool companionActive = false;
    bool prepareOk = true;
    bool cleanupOk = true;
    bool corruptReadback = false;
    bool reconcileOk = false;
    bool publishOk = true;
    bool probeReentry = false;
    bool reentryRefused = false;
    bool probeHoldReentry = false;
    bool holdReentryAccepted = false;
    unsigned holdReentryAttempts = 0u;
    bool retryReentryAttempted = false;
    bool retryReentryAllowed = false;
    bool retryReentryAccepted = false;
    const NativeHostHeroPresentationClose* probeClose = nullptr;
    bool stockBackReturned = false;
    unsigned publications = 0u;
    HostNativeEditor* transactionOwner = nullptr;
    lss::HostHeroProfile projection = {};
};

std::string FormatEditorStateJson(const Fake& f, const HostNativeEditor& owner, const char* why) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"active\": " << (owner.active() ? "true" : "false") << ",\n"
        << "  \"phase\": \"" << PhaseName(owner.phase()) << "\",\n"
        << "  \"ingress_held\": " << (owner.ingressHeld() ? "true" : "false") << ",\n"
        << "  \"committed\": " << (owner.committed() ? "true" : "false") << ",\n"
        << "  \"draft_active\": " << (f.draft.active() ? "true" : "false") << ",\n"
        << "  \"proofs\": " << f.proofs << ",\n"
        << "  \"prepares\": " << f.prepares << ",\n"
        << "  \"cleanups\": " << f.cleanups << ",\n"
        << "  \"commits\": " << f.commits << ",\n"
        << "  \"publications\": " << f.publications << ",\n"
        << "  \"reason\": \"" << JsonEscape(why ? why : "") << "\"\n"
        << "}";
    return oss.str();
}

bool Copy(void* raw, lss::LastStandSettings* settings, unsigned* revision,
          lss::LastStandSettingsOrigins* origins) {
    Fake& f = *static_cast<Fake*>(raw);
    *settings = f.settings;
    *revision = f.revision;
    *origins = f.origins;
    if (f.corruptReadback && f.commits) {
        lss::HostProfileForMode(*settings, f.current.draft.mode, f.current.draft.hero)->level = 2u;
    }
    return true;
}

bool Commit(void* raw, const lss::LastStandSettings& settings, unsigned revision, const char**) {
    Fake& f = *static_cast<Fake*>(raw);
    if (revision != f.revision) {
        return false;
    }
    f.settings = settings;
    ++f.revision;
    ++f.commits;
    for (unsigned h = 0u; h < lss::kHeroCount; ++h) {
        if (f.settings.host_profiles.solo[h].has_loadout) {
            f.origins.host_profiles.solo[h] = lss::CONFIG_ORIGIN_VALID;
        }
        if (f.settings.host_profiles.ai[h].has_loadout) {
            f.origins.host_profiles.ai[h] = lss::CONFIG_ORIGIN_VALID;
        }
    }
    return true;
}

bool Baseline(void*, const HostEditorContext&, lss::HostHeroProfile* out, const char**) {
    *out = BaselineValue();
    return true;
}

bool Gear(void*, unsigned, unsigned level, const lss::HeroGear& gear, const char**) {
    return level >= 1u && level <= 20u && gear.present && gear.has_cells && gear.count == 2u;
}

bool BeginDraft(void* raw, HostEditorDraft* draft, const HostEditorContext& context,
                const HostEditorPorts& ports, const char** why) {
    Fake& f = *static_cast<Fake*>(raw);
    return !f.companionActive && draft == &f.draft && draft->Begin(context, ports, why);
}

bool Prove(void* raw, const HostNativeEditorIdentity& id,
           HostNativeEditorPhase phase, const char**) {
    Fake& f = *static_cast<Fake*>(raw);
    ++f.proofs;
    if (f.probeHoldReentry && f.transactionOwner) {
        ++f.holdReentryAttempts;
        if (f.transactionOwner->HoldHeroPresentation(id)) {
            f.holdReentryAccepted = true;
        }
    }
    return (phase != lss::ui::HOST_NATIVE_RETURNED || f.stockBackReturned) &&
        f.failProofAt != f.proofs &&
        id.parent == f.current.parent &&
        id.panel == f.current.panel &&
        id.ownerToken == f.current.ownerToken &&
        id.draft.mode == f.current.draft.mode &&
        id.draft.generation == f.current.draft.generation &&
        id.draft.hero == f.current.draft.hero &&
        id.selectorIndex == f.current.selectorIndex &&
        id.heroPbg == f.current.heroPbg;
}

bool Prepare(void* raw, const HostNativeEditorIdentity&, const char**) {
    Fake& f = *static_cast<Fake*>(raw);
    ++f.prepares;
    return f.prepareOk;
}

bool Cleanup(void* raw, const HostNativeEditorIdentity&,
             HostNativeEditorCleanup, const char** why) {
    Fake& f = *static_cast<Fake*>(raw);
    ++f.cleanups;
    if (f.probeClose && f.transactionOwner) {
        const NativeHostHeroPresentationClose* close = f.probeClose;
        f.probeClose = nullptr;
        f.retryReentryAttempted = true;
        f.retryReentryAllowed = f.transactionOwner->CanFinishHeroPresentationClose(*close);
        f.retryReentryAccepted = f.transactionOwner->FinishHeroPresentationClose(*close, why);
    }
    return f.cleanupOk;
}

bool Reconcile(void* raw, const HostNativeEditorIdentity&, const char**) {
    return static_cast<Fake*>(raw)->reconcileOk;
}

bool BeginPublication(void*, const char**) {
    return true;
}

bool Publish(void* raw, const lss::HostHeroProfile& profile, const char** why) {
    Fake& f = *static_cast<Fake*>(raw);
    ++f.publications;
    if (f.probeReentry) {
        f.reentryRefused = !f.transactionOwner->SetGear(f.current, profile.gear, why);
    }
    if (!f.publishOk) {
        return false;
    }
    f.projection = profile;
    return true;
}

void Init(Fake& f) {
    f.settings.game_mode = LSS_MODE_SOLO;
    f.origins = AbsentSettingsOrigins();
    f.current.parent = 1u;
    f.current.panel = 2u;
    f.current.ownerToken = 17u;
    f.current.draft.mode = LSS_MODE_SOLO;
    f.current.draft.generation = 5u;
    f.current.draft.hero = lss::HERO_CAPTAIN;
    f.current.selectorIndex = 3u;
    f.current.heroPbg = 99u;
}

HostNativeEditorPorts Ports(Fake& f) {
    const HostEditorPorts draft = {&f, &Copy, &Commit, &Baseline, &Gear, nullptr};
    const HostNativeEditorPorts ports = {
        &f, &f.draft, draft, &BeginDraft, &Prove, &Prepare, &Cleanup, &Reconcile
    };
    return ports;
}

TEST(HostNativeEditorSuite, ExcludesCompanionsEnforcesSingleOwnerAndRetriesPendingCleanup) {
    allure::test()
        .name("Coordinator excludes companion editors, enforces single ownership, and retries pending cleanup")
        .description(
            "When the host opens the native hero selection panel, only one host editor session may "
            "borrow the private draft at a time, stale owner tokens are rejected, and a failed "
            "post-commit cleanup holds ingress closed until a retry succeeds without double-committing.\n\n"
            "**Technical terms:**\n\n"
            "1. `HostNativeEditor` — coordinator locking native panel ingress around `HostEditorDraft`.\n"
            "2. `PrepareFirstReady` / `CompleteFirstReady` — two-phase transition before/after stock Ready.\n"
            "3. `HOST_NATIVE_READY_COMMITTED_CLEANUP_PENDING` — state where settings committed once while cleanup awaits retry.")
        .epic("Hero Editor & Wargear")
        .feature("Host Native Hero Editor Coordinator")
        .story("Single-owner admission, Ready guard sequencing, and cleanup retry")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-hero")
        .severity("critical")
        .tag("cpp");

    Fake f;
    Init(f);
    HostNativeEditor owner;
    const char* why = nullptr;

    allure::step("Reject companion takeover and enforce single host draft owner", [&]() {
        f.companionActive = true;
        const bool compBegin = owner.Begin(f.current, Ports(f), &why);
        CheckFalse("Begin refused while companion editor is active", compBegin);
        CheckFalse("Owner remains inactive after companion refusal", owner.active());

        f.companionActive = false;
        const bool hostBegin = owner.Begin(f.current, Ports(f), &why);
        CheckTrue("Host Begin succeeds through coordinator", hostBegin);

        HostNativeEditor second;
        CheckFalse("Second coordinator cannot borrow active draft", second.Begin(f.current, Ports(f), &why));

        HostNativeEditorIdentity stale = f.current;
        ++stale.ownerToken;
        CheckFalse("Stale owner token refused for SetLevel", owner.SetLevel(stale, 9u, &why));
        CheckTrue("Valid owner sets level on private draft", owner.SetLevel(f.current, 9u, &why));
    });

    allure::step("Sequence PrepareFirstReady and CompleteFirstReady guards", [&]() {
        CheckFalse("CompleteFirstReady cannot precede PrepareFirstReady",
                   owner.CompleteFirstReady(f.current, &why));
        CheckTrue("PrepareFirstReady installs guards once",
                  owner.PrepareFirstReady(f.current, &why));
        CheckEq("Prepare count equals 1", f.prepares, 1u);
        CheckTrue("Ingress is held during FIRST_READY", owner.ingressHeld());
        CheckFalse("PrepareFirstReady cannot execute twice",
                   owner.PrepareFirstReady(f.current, &why));
        CheckFalse("HoldHeroPresentation cannot replace FIRST_READY ownership",
                   owner.HoldHeroPresentation(f.current));
        CheckEq("Phase remains HOST_NATIVE_FIRST_READY",
                static_cast<unsigned>(owner.phase()),
                static_cast<unsigned>(HOST_NATIVE_FIRST_READY));
        CheckTrue("CompleteFirstReady transitions to gear phase",
                  owner.CompleteFirstReady(f.current, &why));
        CheckTrue("Private gear readback stages cleanly",
                  owner.SetGear(f.current, BaselineValue().gear, &why));
    });

    allure::step("Commit once with failed cleanup and retire safely on retry", [&]() {
        f.cleanupOk = false;
        const HostNativeReadyResult firstReady = owner.Ready(f.current, &why);
        AttachJson("Committed with pending cleanup", FormatEditorStateJson(f, owner, why));

        CheckEq("Ready returns COMMITTED_CLEANUP_PENDING",
                static_cast<unsigned>(firstReady),
                static_cast<unsigned>(HOST_NATIVE_READY_COMMITTED_CLEANUP_PENDING));
        CheckEq("Commit count equals 1", f.commits, 1u);
        CheckTrue("Owner remains active until cleanup succeeds", owner.active());
        CheckTrue("Ingress stays held while cleanup is pending", owner.ingressHeld());

        const HostNativeReadyResult secondReady = owner.Ready(f.current, &why);
        CheckEq("Held cleanup refuses second Ready commit",
                static_cast<unsigned>(secondReady),
                static_cast<unsigned>(HOST_NATIVE_READY_REFUSED));
        CheckEq("Commit count still equals 1", f.commits, 1u);

        f.cleanupOk = true;
        const bool retired = owner.CancelOrClose(&why);
        CheckTrue("CancelOrClose cleanup retry succeeds", retired);
        CheckFalse("Owner retires after cleanup retry", owner.active());
        CheckEq("Commit count remains 1 without rewriting", f.commits, 1u);
    });
}

TEST(HostNativeEditorSuite, HeroPresentationHoldAndCloseCleanupLifecycle) {
    allure::test()
        .name("Hero presentation hold locks recovery custody until close cleanup succeeds")
        .description(
            "When the game's native hero presentation starts closing, the coordinator locks the hero "
            "into recovery mode so reentrant edits or premature cleanup cannot mutate the draft until "
            "the native presentation finishes closing and cleanup succeeds.\n\n"
            "**Technical terms:**\n\n"
            "1. `HoldHeroPresentation` — transitions active `HOST_NATIVE_HERO` owner into `HOST_NATIVE_RECOVERY`.\n"
            "2. `FinishHeroPresentationClose` — validates non-held closing close-descriptor and runs cleanup.")
        .epic("Hero Editor & Wargear")
        .feature("Host Native Hero Editor Coordinator")
        .story("Native hero presentation hold and close cleanup")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-hero")
        .severity("critical")
        .tag("cpp");

    Fake f;
    Init(f);
    HostNativeEditor owner;
    f.transactionOwner = &owner;
    const char* why = nullptr;

    allure::step("Verify presentation hold requires active valid hero and rejects reentrancy", [&]() {
        CheckFalse("HoldHeroPresentation fails before Begin", owner.HoldHeroPresentation(f.current));
        CheckFalse("Owner remains inactive", owner.active());

        CheckTrue("Begin succeeds", owner.Begin(f.current, Ports(f), &why));
        HostNativeEditorIdentity stale = f.current;
        ++stale.ownerToken;
        CheckFalse("Stale presentation owner cannot hold ingress", owner.HoldHeroPresentation(stale));
        CheckEq("Phase remains HOST_NATIVE_HERO",
                static_cast<unsigned>(owner.phase()),
                static_cast<unsigned>(HOST_NATIVE_HERO));
        CheckTrue("Draft remains active", f.draft.active());

        f.probeHoldReentry = true;
        const bool changed = owner.SetLevel(f.current, 9u, &why);
        f.probeHoldReentry = false;
        CheckTrue("SetLevel succeeds during non-held hero phase", changed);
        CheckTrue("Reentrant HoldHeroPresentation was attempted", f.holdReentryAttempts > 0u);
        CheckFalse("Busy transaction refuses reentrant presentation hold", f.holdReentryAccepted);
        CheckEq("Phase remains HOST_NATIVE_HERO after busy transaction",
                static_cast<unsigned>(owner.phase()),
                static_cast<unsigned>(HOST_NATIVE_HERO));
    });

    allure::step("Enter recovery on HoldHeroPresentation and validate close preconditions", [&]() {
        CheckTrue("HoldHeroPresentation succeeds", owner.HoldHeroPresentation(f.current));
        CheckTrue("Owner remains active", owner.active());
        CheckTrue("Ingress is held in recovery", owner.ingressHeld());
        CheckEq("Phase transitions to HOST_NATIVE_RECOVERY",
                static_cast<unsigned>(owner.phase()),
                static_cast<unsigned>(HOST_NATIVE_RECOVERY));
        CheckTrue("Draft remains active in recovery", f.draft.active());
        CheckTrue("Identity is retained", SameHostNativeEditorIdentity(owner.identity(), f.current));
        CheckFalse("Recovery cannot begin presentation hold again",
                   owner.HoldHeroPresentation(f.current));

        NativeHostHeroPresentationClose close = {};
        close.identity = f.current;
        close.held = true;
        close.closing = true;
        CheckFalse("Uncertain (held=true) close refused", owner.FinishHeroPresentationClose(close, &why));
        CheckEq("No cleanup ran for held close", f.cleanups, 0u);
        CheckTrue("Owner stays active", owner.active());

        close.held = false;
        NativeHostHeroPresentationClose staleClose = close;
        ++staleClose.identity.ownerToken;
        CheckFalse("Stale close identity refused", owner.FinishHeroPresentationClose(staleClose, &why));
        CheckEq("No cleanup ran for stale close", f.cleanups, 0u);

        close.closing = false;
        CheckFalse("Uncompleted (closing=false) close refused",
                   owner.FinishHeroPresentationClose(close, &why));
        CheckEq("No cleanup ran for uncompleted close", f.cleanups, 0u);
    });

    allure::step("Retain custody on failed close cleanup and retire on successful retry", [&]() {
        NativeHostHeroPresentationClose close = {};
        close.identity = f.current;
        close.held = false;
        close.closing = true;
        f.cleanupOk = false;
        f.probeClose = &close;

        const bool firstClose = owner.FinishHeroPresentationClose(close, &why);
        AttachJson("Failed close cleanup state", FormatEditorStateJson(f, owner, why));

        CheckFalse("Failed presentation cleanup returns false", firstClose);
        CheckTrue("Owner stays active", owner.active());
        CheckTrue("Ingress remains held", owner.ingressHeld());
        CheckEq("Phase remains HOST_NATIVE_RECOVERY",
                static_cast<unsigned>(owner.phase()),
                static_cast<unsigned>(HOST_NATIVE_RECOVERY));
        CheckTrue("Draft remains active", f.draft.active());
        CheckEq("Zero commits performed", f.commits, 0u);
        CheckTrue("Reentrant close retry was probed", f.retryReentryAttempted);
        CheckFalse("Reentrant CanFinishHeroPresentationClose refused", f.retryReentryAllowed);
        CheckFalse("Reentrant FinishHeroPresentationClose refused", f.retryReentryAccepted);

        f.cleanupOk = true;
        const bool secondClose = owner.FinishHeroPresentationClose(close, &why);
        CheckTrue("Successful presentation close retry retires owner", secondClose);
        CheckFalse("Owner becomes inactive", owner.active());
        CheckFalse("Draft becomes inactive", f.draft.active());
        CheckEq("Total cleanups equal 2", f.cleanups, 2u);
        CheckEq("Zero commits performed", f.commits, 0u);
        CheckFalse("Retired presentation refuses further FinishHeroPresentationClose",
                   owner.FinishHeroPresentationClose(close, &why));
        CheckEq("Cleanup count stays 2", f.cleanups, 2u);
    });
}

TEST(HostNativeEditorSuite, FailedFirstReadyGuardInstallationAndCancel) {
    allure::test()
        .name("Failed first-Ready guard installation holds ingress until CancelOrClose cleanup succeeds")
        .description(
            "If installing native gear guards fails before stock Ready executes, the coordinator "
            "locks ingress in recovery and retains ownership until CancelOrClose cleanup succeeds.\n\n"
            "**Technical terms:**\n\n"
            "1. `prepareGear` — port installing native gear projection guards prior to `HOST_NATIVE_FIRST_READY`.\n"
            "2. `CancelOrClose` — discards private draft changes without committing.")
        .epic("Hero Editor & Wargear")
        .feature("Host Native Hero Editor Coordinator")
        .story("Guard installation failure recovery")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-hero")
        .severity("critical")
        .tag("cpp");

    Fake f;
    Init(f);
    HostNativeEditor owner;
    const char* why = nullptr;

    allure::step("Fail PrepareFirstReady guard installation", [&]() {
        CheckTrue("Begin succeeds", owner.Begin(f.current, Ports(f), &why));
        f.prepareOk = false;
        CheckFalse("PrepareFirstReady fails when guard installation fails",
                   owner.PrepareFirstReady(f.current, &why));
        CheckTrue("Ingress is held after guard failure", owner.ingressHeld());
    });

    allure::step("Retry CancelOrClose until cleanup succeeds without commit", [&]() {
        f.cleanupOk = false;
        CheckFalse("Failed Cancel cleanup retains owner", owner.CancelOrClose(&why));
        CheckTrue("Owner stays active after failed cleanup", owner.active());
        f.cleanupOk = true;
        CheckTrue("CancelOrClose succeeds once cleanup succeeds", owner.CancelOrClose(&why));
        AttachJson("Post-cancel state", FormatEditorStateJson(f, owner, why));
        CheckEq("Zero commits on Cancel", f.commits, 0u);
    });
}

TEST(HostNativeEditorSuite, CopyCurrentPostReadbackFailureHoldsIngress) {
    allure::test()
        .name("Post-readback proof failure preserves caller output and holds ingress")
        .description(
            "If native ownership proof fails after reading the private draft, `CopyCurrent` must "
            "leave the caller's output struct untouched and close ingress.\n\n"
            "**Technical terms:**\n\n"
            "1. `CopyCurrent` — reads current hero profile bracketed by pre- and post-proof checks.")
        .epic("Hero Editor & Wargear")
        .feature("Host Native Hero Editor Coordinator")
        .story("Post-readback proof failure isolation")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-hero")
        .severity("normal")
        .tag("cpp");

    Fake f;
    Init(f);
    HostNativeEditor owner;
    const char* why = nullptr;

    allure::step("Trigger proof failure on second proof during CopyCurrent", [&]() {
        CheckTrue("Begin succeeds", owner.Begin(f.current, Ports(f), &why));
        lss::HostHeroProfile out = BaselineValue();
        out.level = 19u;
        f.failProofAt = f.proofs + 2u;
        const bool copied = owner.CopyCurrent(f.current, &out, &why);
        AttachJson("Post-readback failure state", FormatEditorStateJson(f, owner, why));

        CheckFalse("CopyCurrent fails on post-readback proof error", copied);
        CheckEq("Caller output level remains 19", out.level, 19u);
        CheckTrue("Ingress is held after proof error", owner.ingressHeld());
        CheckTrue("CancelOrClose cleans up", owner.CancelOrClose(&why));
    });
}

TEST(HostNativeEditorSuite, UncertainCommitRequiresReconciliationBeforeRetirement) {
    allure::test()
        .name("Uncertain commit holds ingress until configuration reconciliation succeeds")
        .description(
            "When a settings readback mismatch leaves a Ready commit uncertain, cleanup alone "
            "cannot retire the coordinator until `reconcileCommit` proves configuration consistency.\n\n"
            "**Technical terms:**\n\n"
            "1. `reconcileCommit` — port proving stored settings match after a blocked draft commit.\n"
            "2. `host_native_commit_reconciliation_required` — refusal reason when blocked draft lacks reconciliation.")
        .epic("Hero Editor & Wargear")
        .feature("Host Native Hero Editor Coordinator")
        .story("Uncertain commit blocking and reconciliation")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-hero")
        .severity("critical")
        .tag("cpp");

    Fake f;
    Init(f);
    HostNativeEditor owner;
    const char* why = nullptr;

    allure::step("Enter gear stage and trigger readback mismatch on Ready", [&]() {
        CheckTrue("Begin succeeds", owner.Begin(f.current, Ports(f), &why));
        CheckTrue("PrepareFirstReady succeeds", owner.PrepareFirstReady(f.current, &why));
        CheckTrue("CompleteFirstReady succeeds", owner.CompleteFirstReady(f.current, &why));

        f.corruptReadback = true;
        const HostNativeReadyResult res = owner.Ready(f.current, &why);
        AttachJson("Uncertain commit state", FormatEditorStateJson(f, owner, why));

        CheckEq("Ready returns REFUSED on readback corruption",
                static_cast<unsigned>(res),
                static_cast<unsigned>(HOST_NATIVE_READY_REFUSED));
        CheckTrue("Ingress stays held", owner.ingressHeld());
        CheckEq("Underlying commit counter incremented once", f.commits, 1u);
    });

    allure::step("Require reconcileCommit before CancelOrClose retires owner", [&]() {
        CheckFalse("CancelOrClose alone cannot retire uncertain commit", owner.CancelOrClose(&why));
        CheckTrue("Owner remains active before reconciliation", owner.active());

        f.corruptReadback = false;
        f.reconcileOk = true;
        CheckTrue("Verified reconciliation allows retirement", owner.CancelOrClose(&why));
        CheckFalse("Owner is inactive after reconciliation", owner.active());
        CheckEq("Commit count remains 1 without second commit", f.commits, 1u);
    });
}

TEST(HostNativeEditorSuite, SelectAfterStockUpdatesDraftHeroWithoutCommit) {
    allure::test()
        .name("SelectAfterStock switches draft hero identity without committing stored profiles")
        .description(
            "When a player clicks a different hero in the Last Stand roster, `SelectAfterStock` "
            "updates the active draft hero after proving the new selector/PBG identity while keeping "
            "stored INI settings untouched until Ready.\n\n"
            "**Technical terms:**\n\n"
            "1. `SelectAfterStock` — updates `HostNativeEditor` and `HostEditorDraft` to the new hero identity.")
        .epic("Hero Editor & Wargear")
        .feature("Host Native Hero Editor Coordinator")
        .story("Hero switching during active native session")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-hero")
        .severity("normal")
        .tag("cpp");

    Fake f;
    Init(f);
    HostNativeEditor owner;
    const char* why = nullptr;

    allure::step("Switch hero after stock selection and cancel without committing", [&]() {
        CheckTrue("Begin succeeds", owner.Begin(f.current, Ports(f), &why));
        HostNativeEditorIdentity selected = f.current;
        selected.draft.hero = lss::HERO_CAPTAIN + 1u;
        selected.selectorIndex = 4u;
        selected.heroPbg = 100u;
        f.current = selected;

        CheckTrue("SelectAfterStock succeeds", owner.SelectAfterStock(selected, &why));
        AttachJson("Switched hero identity state", FormatEditorStateJson(f, owner, why));
        CheckEq("Coordinator identity updates to new hero",
                owner.identity().draft.hero, selected.draft.hero);
        CheckTrue("CancelOrClose succeeds", owner.CancelOrClose(&why));
        CheckEq("Zero commits performed on Cancel", f.commits, 0u);
    });
}

TEST(HostNativeEditorSuite, SetGearAndPublishRefusesStaleAndReentryAndDiscardsOnCancel) {
    allure::test()
        .name("SetGearAndPublish blocks stale tokens and reentrancy and discards staged gear on Cancel")
        .description(
            "Editing wargear in the native gear view publishes the updated profile to the preview "
            "projection while refusing stale owner tokens and reentrant mutations, and cancelling "
            "discards the staged draft without touching saved settings.\n\n"
            "**Technical terms:**\n\n"
            "1. `SetGearAndPublish` — atomic transaction updating draft gear and publishing native preview.\n"
            "2. `BusyScope` — reentrancy guard holding `ingressHeld()` true during publication.")
        .epic("Hero Editor & Wargear")
        .feature("Host Native Hero Editor Coordinator")
        .story("Gear publication transaction and reentrancy guard")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-hero")
        .severity("critical")
        .tag("cpp");

    Fake f;
    Init(f);
    HostNativeEditor owner;
    f.transactionOwner = &owner;
    const char* why = nullptr;

    allure::step("Stage gear publication, block stale token and reentry, then cancel", [&]() {
        CheckTrue("Begin succeeds", owner.Begin(f.current, Ports(f), &why));
        CheckTrue("PrepareFirstReady succeeds", owner.PrepareFirstReady(f.current, &why));
        CheckTrue("CompleteFirstReady succeeds", owner.CompleteFirstReady(f.current, &why));

        lss::HeroGear changed = BaselineValue().gear;
        changed.ordinal[1] = 14u;
        HostNativeEditorIdentity stale = f.current;
        ++stale.ownerToken;
        CheckFalse("Stale token cannot publish gear",
                   owner.SetGearAndPublish(stale, changed, &BeginPublication, &Publish, &f, &why));
        CheckEq("Zero publications from stale token", f.publications, 0u);

        f.probeReentry = true;
        const bool published = owner.SetGearAndPublish(
            f.current, changed, &BeginPublication, &Publish, &f, &why);
        f.probeReentry = false;
        AttachJson("Published gear transaction state", FormatEditorStateJson(f, owner, why));

        CheckTrue("SetGearAndPublish succeeds for valid owner", published);
        CheckTrue("Reentrant SetGear was refused during publication", f.reentryRefused);
        CheckEq("Projection ordinal[1] updated to 14", f.projection.gear.ordinal[1], 14u);

        CheckTrue("CancelOrClose succeeds", owner.CancelOrClose(&why));
        CheckEq("Zero commits on Cancel", f.commits, 0u);
        CheckFalse("Stored host profile remains unpopulated",
                   lss::HostProfileForMode(f.settings, f.current.draft.mode, f.current.draft.hero)->has_loadout);
    });
}

TEST(HostNativeEditorSuite, BackRetiresGearProjectionAndPreservesDraft) {
    allure::test()
        .name("Back retires gear projection and returns draft to hero stage")
        .description(
            "When the player clicks Back from the wargear screen to the hero list, the coordinator "
            "releases gear projection hooks once stock Back is proved while preserving unsaved draft "
            "changes until Ready or Cancel.\n\n"
            "**Technical terms:**\n\n"
            "1. `HOST_NATIVE_RETURNED` — proof phase confirming stock UI returned to the hero screen.\n"
            "2. `HOST_EDITOR_HERO` — hero-stage draft state preserving edited level and gear.")
        .epic("Hero Editor & Wargear")
        .feature("Host Native Hero Editor Coordinator")
        .story("Back navigation from wargear to hero stage")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-hero")
        .severity("critical")
        .tag("cpp");

    Fake f;
    Init(f);
    HostNativeEditor owner;
    const char* why = nullptr;

    allure::step("Verify stale token refusal and proved Back transition", [&]() {
        CheckTrue("Begin succeeds", owner.Begin(f.current, Ports(f), &why));
        CheckTrue("PrepareFirstReady succeeds", owner.PrepareFirstReady(f.current, &why));
        CheckTrue("CompleteFirstReady succeeds", owner.CompleteFirstReady(f.current, &why));

        HostNativeEditorIdentity stale = f.current;
        ++stale.ownerToken;
        CheckFalse("Stale token cannot execute Back", owner.Back(stale, &why));
        CheckEq("No cleanup ran for stale Back", f.cleanups, 0u);

        f.stockBackReturned = true;
        CheckTrue("Proved Back succeeds", owner.Back(f.current, &why));
        AttachJson("Post-Back hero stage state", FormatEditorStateJson(f, owner, why));

        CheckEq("Coordinator phase returns to HOST_NATIVE_HERO",
                static_cast<unsigned>(owner.phase()),
                static_cast<unsigned>(HOST_NATIVE_HERO));
        CheckEq("Gear cleanup ran once", f.cleanups, 1u);
        CheckEq("Zero commits performed on Back", f.commits, 0u);
        CheckEq("Draft stage returns to HOST_EDITOR_HERO",
                static_cast<unsigned>(f.draft.stage()),
                static_cast<unsigned>(HOST_EDITOR_HERO));

        CheckTrue("Cancel after Back succeeds", owner.CancelOrClose(&why));
        CheckEq("Zero commits after Cancel", f.commits, 0u);
    });
}

TEST(HostNativeEditorSuite, UnprovedBackRetainsCustodyWithoutCleanup) {
    allure::test()
        .name("Unproved Back transition retains custody without running cleanup")
        .description(
            "If the native adapter cannot prove that the stock UI actually returned from the "
            "wargear view, Back must hold ingress closed without running cleanup.\n\n"
            "**Technical terms:**\n\n"
            "1. `HOST_NATIVE_RETURNED` — witness phase required before running `HOST_NATIVE_CLEANUP_GEAR`.")
        .epic("Hero Editor & Wargear")
        .feature("Host Native Hero Editor Coordinator")
        .story("Unproved Back custody protection")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-hero")
        .severity("normal")
        .tag("cpp");

    Fake f;
    Init(f);
    HostNativeEditor owner;
    const char* why = nullptr;

    allure::step("Attempt Back without stock return proof", [&]() {
        CheckTrue("Begin succeeds", owner.Begin(f.current, Ports(f), &why));
        CheckTrue("PrepareFirstReady succeeds", owner.PrepareFirstReady(f.current, &why));
        CheckTrue("CompleteFirstReady succeeds", owner.CompleteFirstReady(f.current, &why));

        const bool backed = owner.Back(f.current, &why);
        AttachJson("Unproved Back state", FormatEditorStateJson(f, owner, why));
        CheckFalse("Unproved Back is refused", backed);
        CheckTrue("Ingress stays held in recovery", owner.ingressHeld());
        CheckEq("Zero cleanups ran", f.cleanups, 0u);
    });
}

TEST(HostNativeEditorSuite, FailedBackCleanupRetainsGearDraftUntilRetry) {
    allure::test()
        .name("Failed Back cleanup retains gear draft and owner until later cleanup succeeds")
        .description(
            "When stock Back succeeds but releasing gear projection hooks fails, the coordinator "
            "retains the gear draft and ownership until a subsequent cleanup succeeds.\n\n"
            "**Technical terms:**\n\n"
            "1. `HOST_EDITOR_GEAR` — wargear-stage draft state retained on cleanup failure.")
        .epic("Hero Editor & Wargear")
        .feature("Host Native Hero Editor Coordinator")
        .story("Back cleanup failure recovery")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-hero")
        .severity("normal")
        .tag("cpp");

    Fake f;
    Init(f);
    HostNativeEditor owner;
    const char* why = nullptr;

    allure::step("Fail Back cleanup then discard via CancelOrClose", [&]() {
        CheckTrue("Begin succeeds", owner.Begin(f.current, Ports(f), &why));
        CheckTrue("PrepareFirstReady succeeds", owner.PrepareFirstReady(f.current, &why));
        CheckTrue("CompleteFirstReady succeeds", owner.CompleteFirstReady(f.current, &why));

        f.stockBackReturned = true;
        f.cleanupOk = false;
        CheckFalse("Back returns false when cleanup fails", owner.Back(f.current, &why));
        CheckTrue("Ingress stays held", owner.ingressHeld());
        CheckEq("Draft stage stays HOST_EDITOR_GEAR",
                static_cast<unsigned>(f.draft.stage()),
                static_cast<unsigned>(HOST_EDITOR_GEAR));
        CheckEq("Zero commits performed", f.commits, 0u);

        f.cleanupOk = true;
        CheckTrue("Later CancelOrClose succeeds", owner.CancelOrClose(&why));
        AttachJson("Post-retry discard state", FormatEditorStateJson(f, owner, why));
        CheckFalse("Owner becomes inactive", owner.active());
        CheckEq("Zero commits performed", f.commits, 0u);
    });
}

TEST(HostNativeEditorSuite, ReadyCommitsPublishedPrivateDraft) {
    allure::test()
        .name("Ready commits the published private gear draft to settings")
        .description(
            "When the player clicks Ready after editing wargear, the coordinator commits the "
            "published private draft to settings storage and retires cleanly.\n\n"
            "**Technical terms:**\n\n"
            "1. `HOST_NATIVE_READY_COMMITTED` — terminal Ready status after commit and cleanup succeed.")
        .epic("Hero Editor & Wargear")
        .feature("Host Native Hero Editor Coordinator")
        .story("Gear Ready commit")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-hero")
        .severity("critical")
        .tag("cpp");

    Fake f;
    Init(f);
    HostNativeEditor owner;
    const char* why = nullptr;

    allure::step("Publish gear edit and commit via Ready", [&]() {
        CheckTrue("Begin succeeds", owner.Begin(f.current, Ports(f), &why));
        CheckTrue("PrepareFirstReady succeeds", owner.PrepareFirstReady(f.current, &why));
        CheckTrue("CompleteFirstReady succeeds", owner.CompleteFirstReady(f.current, &why));

        lss::HeroGear changed = BaselineValue().gear;
        changed.ordinal[0] = 15u;
        CheckTrue("SetGearAndPublish succeeds",
                  owner.SetGearAndPublish(f.current, changed, &BeginPublication, &Publish, &f, &why));
        const HostNativeReadyResult res = owner.Ready(f.current, &why);
        AttachJson("Committed Ready state", FormatEditorStateJson(f, owner, why));

        CheckEq("Ready returns HOST_NATIVE_READY_COMMITTED",
                static_cast<unsigned>(res),
                static_cast<unsigned>(HOST_NATIVE_READY_COMMITTED));
        CheckEq("Commit count equals 1", f.commits, 1u);
        CheckEq("Saved ordinal[0] equals 15",
                lss::HostProfileForMode(f.settings, f.current.draft.mode, f.current.draft.hero)->gear.ordinal[0],
                15u);
    });
}

TEST(HostNativeEditorSuite, FailedPublicationAndCleanupRetainOwnerWithoutCommit) {
    allure::test()
        .name("Failed gear publication and failed cleanup retain coordinator custody without committing")
        .description(
            "If publishing a wargear change fails and subsequent Cancel cleanup also fails, "
            "the coordinator retains ownership with ingress held and zero commits.\n\n"
            "**Technical terms:**\n\n"
            "1. `SetGearAndPublish` — transitions coordinator to `HOST_NATIVE_RECOVERY` on publish failure.")
        .epic("Hero Editor & Wargear")
        .feature("Host Native Hero Editor Coordinator")
        .story("Publication failure custody retention")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-hero")
        .severity("normal")
        .tag("cpp");

    Fake f;
    Init(f);
    HostNativeEditor owner;
    const char* why = nullptr;

    allure::step("Fail gear publication and verify failed Cancel cleanup holds owner", [&]() {
        CheckTrue("Begin succeeds", owner.Begin(f.current, Ports(f), &why));
        CheckTrue("PrepareFirstReady succeeds", owner.PrepareFirstReady(f.current, &why));
        CheckTrue("CompleteFirstReady succeeds", owner.CompleteFirstReady(f.current, &why));

        lss::HeroGear changed = BaselineValue().gear;
        changed.ordinal[0] = 16u;
        f.publishOk = false;
        f.cleanupOk = false;

        CheckFalse("SetGearAndPublish fails when publish port returns false",
                   owner.SetGearAndPublish(f.current, changed, &BeginPublication, &Publish, &f, &why));
        CheckTrue("Ingress is held after publish failure", owner.ingressHeld());
        CheckFalse("CancelOrClose returns false while cleanup fails", owner.CancelOrClose(&why));
        AttachJson("Failed publication and cleanup state", FormatEditorStateJson(f, owner, why));
        CheckTrue("Owner remains active", owner.active());
        CheckEq("Zero commits performed", f.commits, 0u);
    });
}

TEST(HostNativeEditorSuite, MultiHeroDetachedCommitFromHeroAppliesAllDirtyDraftsAtomically) {
    allure::test()
        .name("CommitFromHero atomically commits multiple edited hero levels and detached Back gear")
        .description(
            "When a host edits levels across multiple heroes and preserves wargear after Back in "
            "the detached hero-stage flow, `CommitFromHero` commits all dirty hero drafts in one "
            "atomic settings transaction.\n\n"
            "**Technical terms:**\n\n"
            "1. `SetHeroDraftGear` — stores edited wargear in the hero-stage draft after returning from wargear.\n"
            "2. `CommitFromHero` — enters gear, writes final detached gear, commits all dirty heroes, and retires.")
        .epic("Hero Editor & Wargear")
        .feature("Host Native Hero Editor Coordinator")
        .story("Multi-hero detached hero-stage commit")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-hero")
        .severity("critical")
        .tag("cpp");

    Fake f;
    Init(f);
    HostNativeEditor owner;
    const char* why = nullptr;

    allure::step("Edit levels across two heroes and stage detached Back gear", [&]() {
        CheckTrue("Begin succeeds for first hero", owner.Begin(f.current, Ports(f), &why));
        CheckTrue("SetLevel updates first hero to 12", owner.SetLevel(f.current, 12u, &why));

        HostNativeEditorIdentity second = f.current;
        second.draft.hero = lss::HERO_CAPTAIN + 1u;
        second.selectorIndex = 4u;
        second.heroPbg = 100u;
        f.current = second;

        CheckTrue("SelectAfterStock switches to second hero", owner.SelectAfterStock(second, &why));
        CheckTrue("SetLevel updates second hero to 8", owner.SetLevel(f.current, 8u, &why));

        lss::HeroGear backGear = BaselineValue().gear;
        backGear.ordinal[0] = 17u;
        HostNativeEditorIdentity stale = f.current;
        ++stale.ownerToken;
        CheckFalse("Stale token cannot update hero-stage draft gear",
                   owner.SetHeroDraftGear(stale, backGear, &why));
        CheckTrue("Valid owner stores Back gear in hero-stage draft",
                  owner.SetHeroDraftGear(f.current, backGear, &why));
        CheckEq("Zero commits performed before CommitFromHero", f.commits, 0u);

        lss::HostHeroProfile readback = {};
        CheckTrue("CopyCurrent succeeds", owner.CopyCurrent(f.current, &readback, &why));
        CheckEq("Readback level equals 8", readback.level, 8u);
        CheckEq("Readback Back gear ordinal[0] equals 17", readback.gear.ordinal[0], 17u);
    });

    allure::step("Commit all dirty hero drafts atomically via CommitFromHero", [&]() {
        lss::HeroGear readyGear = BaselineValue().gear;
        readyGear.ordinal[1] = 18u;
        const HostNativeReadyResult res = owner.CommitFromHero(f.current, readyGear, &why);
        AttachJson("Post-CommitFromHero state", FormatEditorStateJson(f, owner, why));

        CheckEq("CommitFromHero returns HOST_NATIVE_READY_COMMITTED",
                static_cast<unsigned>(res),
                static_cast<unsigned>(HOST_NATIVE_READY_COMMITTED));
        CheckFalse("Owner retires after CommitFromHero", owner.active());
        CheckEq("Single atomic commit executed", f.commits, 1u);
        CheckEq("First hero saved level equals 12",
                lss::HostProfileForMode(f.settings, LSS_MODE_SOLO, lss::HERO_CAPTAIN)->level,
                12u);
        CheckEq("Second hero saved level equals 8",
                lss::HostProfileForMode(f.settings, LSS_MODE_SOLO, lss::HERO_CAPTAIN + 1u)->level,
                8u);
        CheckEq("Second hero saved gear ordinal[1] equals 18",
                lss::HostProfileForMode(f.settings, LSS_MODE_SOLO, lss::HERO_CAPTAIN + 1u)->gear.ordinal[1],
                18u);
    });
}

struct PanelSelectionCase {
    const char* caseId;
    unsigned panelFlag;
    unsigned selectedIndex;
    unsigned expectedIndex;
    unsigned rosterCount;
    bool hiddenTransition;
    bool expectedMatch;
};

inline void PrintTo(const PanelSelectionCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

struct PanelSelectionParamName {
    std::string operator()(const ::testing::TestParamInfo<PanelSelectionCase>& info) const {
        return info.param.caseId;
    }
};

class NativeHostPanelSelectionSuite : public ::testing::TestWithParam<PanelSelectionCase> {};

TEST_P(NativeHostPanelSelectionSuite, ValidatesVisibleAndHiddenTransitionRosterReset) {
    const PanelSelectionCase& tc = GetParam();
    const std::string title = std::string("Native host panel selection match: ") + tc.caseId;

    allure::test()
        .name(title)
        .description(
            "When the native hero selection panel closes or opens, the roster index temporarily "
            "reports `0xFF` during hidden transitions; `NativeHostPanelSelectionMatches` must "
            "accept `0xFF` only when `hiddenTransition == true`.\n\n"
            "**Technical terms:**\n\n"
            "1. `NativeHostPanelSelectionMatches` — validates native panel visibility, selection index, and roster count.\n"
            "2. `0xFF` — sentinel selector index emitted while the native panel is hidden.")
        .epic("Hero Editor & Wargear")
        .feature("Host Native Hero Editor Coordinator")
        .story("Native panel selection and hidden 0xFF reset guard")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-hero")
        .severity("normal")
        .tag("cpp")
        .parameter("hidden_transition", tc.hiddenTransition ? "true" : "false")
        .parameter("selected_index", std::to_string(tc.selectedIndex))
        .hiddenParameter("value", tc.caseId);

    bool matched = false;
    allure::step("Evaluate NativeHostPanelSelectionMatches", [&]() {
        matched = NativeHostPanelSelectionMatches(
            tc.panelFlag, tc.selectedIndex, tc.expectedIndex, tc.rosterCount, tc.hiddenTransition);
        std::ostringstream oss;
        oss << "{\n"
            << "  \"case_id\": \"" << tc.caseId << "\",\n"
            << "  \"panel_flag\": " << tc.panelFlag << ",\n"
            << "  \"selected_index\": " << tc.selectedIndex << ",\n"
            << "  \"expected_index\": " << tc.expectedIndex << ",\n"
            << "  \"roster_count\": " << tc.rosterCount << ",\n"
            << "  \"hidden_transition\": " << (tc.hiddenTransition ? "true" : "false") << ",\n"
            << "  \"matched\": " << (matched ? "true" : "false") << "\n"
            << "}";
        AttachJson("Panel selection match result", oss.str());
    });

    allure::step("Verify panel selection match outcome", [&]() {
        CheckEq("Match outcome matches expectation", matched, tc.expectedMatch);
    });
}

INSTANTIATE_TEST_SUITE_P(
    PanelSelectionCases,
    NativeHostPanelSelectionSuite,
    ::testing::Values(
        PanelSelectionCase{"VisibleMatchingIndex", 1u, 2u, 2u, 2u, false, true},
        PanelSelectionCase{"HiddenFlagDuringVisibleMatchRejected", 0u, 2u, 2u, 2u, false, false},
        PanelSelectionCase{"ResetSentinel0xFFDuringVisibleRejected", 0u, 0xFFu, 2u, 2u, false, false},
        PanelSelectionCase{"ExactIndexDuringHiddenTransitionAllowed", 0u, 2u, 2u, 2u, true, true},
        PanelSelectionCase{"ResetSentinel0xFFDuringHiddenTransitionAllowed", 0u, 0xFFu, 2u, 2u, true, true},
        PanelSelectionCase{"VisibleFlagWith0xFFDuringHiddenTransitionRejected", 1u, 0xFFu, 2u, 2u, true, false},
        PanelSelectionCase{"MismatchedExpectedIndexWith0xFFRejected", 0u, 0xFFu, 1u, 2u, true, false},
        PanelSelectionCase{"MismatchedSelectedIndexDuringHiddenTransitionRejected", 0u, 1u, 2u, 2u, true, false},
        PanelSelectionCase{"InvalidPanelFlag2With0xFFRejected", 2u, 0xFFu, 2u, 2u, true, false}
    ),
    PanelSelectionParamName());

} // namespace
