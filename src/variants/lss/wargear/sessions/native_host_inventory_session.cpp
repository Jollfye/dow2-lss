#include "native_host_inventory_session.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

#include "../../../../adapters/dow2/runtime/services/diagnostics_sink.h"
#include "../../../../adapters/dow2/ui/hero_selection/roster/native_hero_roster.h"
#include "../../../../adapters/dow2/ui/hero_selection/preview/native_last_stand_equipment_preview.h"
#include "../../../../adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_inventory.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include "../../../../core/editor/hero_gear_edit.h"
#include "../../../../core/model/rules/last_stand_settings.h"
#include "../../../../core/session/session_coordinator.h"
#include "../../hero_selection/host/host_native_editor.h"
#include "../../hero_selection/host/lss_host_hero_editor.h"
#include "../../hero_selection/preview/lss_hero_preview.h"
#include "../../lobby/lifecycle/native_lobby_lifecycle.h"
#include "../../lobby/party/native_lobby_preview.h"
#include "../../runtime/game_image/native_runtime_access.h"
#include "../../runtime/native_settings.h"
#include "native_companion_inventory_session.h"
#include "detached_inventory_editor.h"
#include "../catalog/native_wargear_catalogue.h"
#include "../presentation/native_wargear_operations.h"
#include "../catalog/native_wargear_record.h"
#include "native_host_loadout.h"

namespace lss::ui {
namespace {

using lss::dow2::NativeLastStandInventoryExit;
using lss::dow2::NativeLastStandInventoryMovie;
using lss::dow2::NativeLastStandInventoryRecord;
using lss::dow2::NativeLastStandInventoryView;

constexpr DWORD kHostPreviewRetryMs = 250u;

struct HostInventorySessionState {
    unsigned image = 0u;
    DWORD thread = 0u;
    void* lobby = nullptr;
    LssGlobalModeV1 mode = LSS_MODE_VANILLA;
    unsigned generation = 0u;
    unsigned hero = 0u;
    unsigned heroPbg = 0u;
    bool active = false;
    bool fromHeroEditor = false;
    bool changed = false;
    bool closingObserved = false;
    NativeLastStandInventoryExit pendingExit = NativeLastStandInventoryExit::Back;
    bool previewDirty = false;
    bool previewAttempted = false;
    DWORD previewTick = 0u;
    DetachedInventoryPresentation presentation = DetachedInventoryPresentation::Waiting;
    NativeLastStandInventoryView view = {};
    DetachedInventoryEditor editor = {};
    lss::HostHeroProfile profile = {};
    lss::HeroGear starter = {};
    NativeLastStandInventoryRecord defaultsRecord = {};
};

HostInventorySessionState g_hostSession;
bool g_observingOpen = false;
NativeLastStandInventoryMovie g_configuredMovie = {};
bool g_configuredStockValid = false;
bool g_configuredStock = false;
bool g_inSessionCall = false;

void HostInventoryLog(const char* fmt, ...) {
    if (!lss::runtime::LastStandDiagnostics().ShouldLog()) return;
    char buf[512];
    va_list args;
    va_start(args, fmt);
    const int n = vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    if (n > 0) {
        buf[sizeof(buf) - 1u] = '\0';
        LogToRuntime("%s", buf);
    }
}

void ConfigureStockMode(unsigned image, DWORD thread, const NativeLastStandInventoryMovie& movie, bool stock) {
    if (g_configuredStockValid && g_configuredMovie == movie && g_configuredStock == stock) return;
    if (lss::ui::SetDetachedInventoryStockInput(image, thread, movie, stock)) {
        g_configuredMovie = movie;
        g_configuredStock = stock;
        g_configuredStockValid = true;
    }
}

bool CommitHostProfileSettings(LssGlobalModeV1 mode, unsigned heroIndex, const lss::HostHeroProfile& profile);

void CompleteHostEditorOnReady(const HostInventorySessionState& completed) {
    auto& host = LssHostEditorInstance();
    int commitResult = -1;
    const char* why = nullptr;
    bool cancelOk = false;
    const char* cancelWhy = nullptr;
    if (completed.fromHeroEditor && host.active() && host.phase() == HOST_NATIVE_HERO) {
        const HostNativeReadyResult res = host.CommitFromHero(host.identity(), completed.profile.gear, &why);
        commitResult = static_cast<int>(res);
        if (res == HOST_NATIVE_READY_REFUSED && completed.changed)
            (void)CommitHostProfileSettings(completed.mode, completed.hero, completed.profile);
        if (res != HOST_NATIVE_READY_COMMITTED && host.active())
            cancelOk = host.CancelOrClose(&cancelWhy);
    } else {
        if (completed.changed)
            (void)CommitHostProfileSettings(completed.mode, completed.hero, completed.profile);
        if ((completed.fromHeroEditor || host.active()) && host.active())
            cancelOk = host.CancelOrClose(&cancelWhy);
    }
    if (!host.active()) ResetLssHostHeroEditor();
    HostInventoryLog(
        "LSS_UI HOST_INVENTORY finish from_hero=%u changed=%u commit=%d why=%s "
        "cancel_ok=%u cancel_why=%s host_active=%u host_phase=%u",
        completed.fromHeroEditor ? 1u : 0u, completed.changed ? 1u : 0u, commitResult,
        why ? why : "none", cancelOk ? 1u : 0u, cancelWhy ? cancelWhy : "none",
        host.active() ? 1u : 0u, static_cast<unsigned>(host.phase()));
    RefreshEditableSession(true);
}

void RetireSession() {
    if (!g_hostSession.active) return;
    const auto closing = g_hostSession;
    g_hostSession = {};
    const auto& host = LssHostEditorInstance();
    HostInventoryLog(
        "LSS_UI HOST_INVENTORY retire closing=%u exit=%u from_hero=%u host_active=%u host_phase=%u",
        closing.closingObserved ? 1u : 0u, static_cast<unsigned>(closing.pendingExit),
        closing.fromHeroEditor ? 1u : 0u, host.active() ? 1u : 0u, static_cast<unsigned>(host.phase()));
    if (closing.editor.owner) closing.editor.End();
    if (closing.image && closing.thread)
        (void)lss::dow2::RetireNativeLastStandInventoryReady(closing.image, closing.thread);
    if (closing.closingObserved && closing.pendingExit == NativeLastStandInventoryExit::Ready)
        CompleteHostEditorOnReady(closing);
}

bool SeedHostProfile(unsigned image, const NativeLastStandInventoryView& view, LssGlobalModeV1 mode,
                     unsigned heroIndex, const lss::HeroGear& starter,
                     lss::HostHeroProfile* out, bool* fromHeroOut) {
    if (!out || !fromHeroOut) return false;
    *out = {};
    *fromHeroOut = false;

    auto& host = LssHostEditorInstance();
    if (host.active() && host.phase() == HOST_NATIVE_HERO &&
        host.identity().draft.mode == mode && host.identity().draft.hero == heroIndex) {
        *fromHeroOut = true;
        const char* why = nullptr;
        if (host.CopyCurrent(host.identity(), out, &why) && out->has_loadout) {
            if (!EnsureNativeHeroGearCells(heroIndex, view.loadout.heroPbg, out->level, &out->gear) ||
                !ValidateNativeDetachedHostLoadout(nullptr, heroIndex, out->level, out->gear)) {
                if (out->level < 1u || out->level > 20u) out->level = 1u;
                out->gear = {};
                if (!BuildNativeStarterGear(heroIndex, out->level, &out->gear, nullptr, nullptr))
                    return false;
            }
            return true;
        }
        HostInventoryLog("LSS_UI HOST_INVENTORY seed_copy_failed phase=%u reason=%s",
                         static_cast<unsigned>(host.phase()), why ? why : "none");
    }

    lss::LastStandSettings settings = {};
    lss::LastStandSettingsOrigins origins = {};
    unsigned revision = 0u;
    if (!CopyUnifiedSettings(&settings, &revision, &origins)) return false;
    const auto* saved = lss::HostProfileForMode(settings, mode, heroIndex);
    const auto* origin = lss::HostProfileOriginForMode(origins, mode, heroIndex);
    if (saved && origin && *origin == lss::CONFIG_ORIGIN_VALID && saved->has_loadout) {
        *out = *saved;
        if (EnsureNativeHeroGearCells(heroIndex, view.loadout.heroPbg, out->level, &out->gear) &&
            ValidateNativeDetachedHostLoadout(nullptr, heroIndex, out->level, out->gear))
            return true;
    }

    unsigned stockLevel = 0u;
    NativeHeroCatalogueView env = {};
    lss::HeroGear stockGear = {};
    if (!lss::dow2::ReadNativeLastStandHostLevel(image, view.loadout, &stockLevel) ||
        stockLevel < 1u || stockLevel > 20u || !view.loadout.selectedRow ||
        !NativeDefaultPreflight(heroIndex, &env, nullptr) ||
        !ReadNativeRecordGearValues(heroIndex, stockLevel, env.catalogue, *view.loadout.selectedRow,
                                    false, &stockGear, nullptr)) {
        out->has_loadout = true;
        out->level = stockLevel >= 1u && stockLevel <= 20u ? stockLevel : 1u;
        out->gear = starter;
        return BuildNativeStarterGear(heroIndex, out->level, &out->gear, nullptr, nullptr);
    }
    out->has_loadout = true;
    out->level = stockLevel;
    out->gear = stockGear;
    return EnsureNativeHeroGearCells(heroIndex, view.loadout.heroPbg, out->level, &out->gear);
}

bool CommitHostProfileSettings(LssGlobalModeV1 mode, unsigned heroIndex, const lss::HostHeroProfile& profile) {
    lss::LastStandSettings settings = {};
    lss::LastStandSettingsOrigins origins = {};
    unsigned revision = 0u;
    if (!CopyUnifiedSettings(&settings, &revision, &origins)) return false;
    auto* target = lss::HostProfileForMode(settings, mode, heroIndex);
    if (!target) return false;
    *target = profile;
    target->has_loadout = true;
    target->gear.validation = lss::CONFIG_VALID;
    return CommitUnifiedSettings(settings, revision) == lss::CONFIG_OK;
}

bool RefreshPreviewAndSummary(const HostInventorySessionState& s) {
    NativeLastStandInventoryRecord projected = {};
    if (!BuildNativeProjectedInventoryRecord(s.hero, s.profile.level, s.profile.gear, &projected, nullptr, true))
        return false;
    const bool modelOk = lss::dow2::RenderNativeLastStandInventoryEquipmentPreview(
        s.image, s.thread, s.view, projected);
    const bool summaryOk = lss::dow2::RefreshNativeLastStandInventorySummary(
        s.image, s.thread, s.view, projected);
    return modelOk && summaryOk;
}

bool BeforeInventoryClose(void*, NativeLastStandInventoryExit exit, const NativeLastStandInventoryView& view) {
    if (g_inSessionCall || !g_hostSession.active ||
        g_hostSession.view.form != view.form || g_hostSession.view.movie != view.movie ||
        !(g_hostSession.view.loadout == view.loadout))
        return exit == NativeLastStandInventoryExit::Back;
    g_hostSession.closingObserved = false;
    if (g_hostSession.presentation != DetachedInventoryPresentation::Visible)
        return exit == NativeLastStandInventoryExit::Back;
    ScopedBoolFlag call(g_inSessionCall);
    const bool ok = g_hostSession.editor.ReadEdits(g_hostSession.hero, g_hostSession.heroPbg,
                                                   g_hostSession.profile.level, g_hostSession.starter,
                                                   g_hostSession.defaultsRecord,
                                                   &g_hostSession.profile.gear, &g_hostSession.changed);
    if (!ok && exit == NativeLastStandInventoryExit::Ready) return false;
    g_hostSession.pendingExit = exit;
    g_hostSession.closingObserved = true;
    return true;
}

void FinishInventory(void*, NativeLastStandInventoryExit exit, const NativeLastStandInventoryView& closed) {
    if (g_inSessionCall) return;
    ScopedBoolFlag call(g_inSessionCall);
    const auto completed = g_hostSession;
    g_hostSession = {};
    if (completed.editor.owner) completed.editor.End();
    if (!completed.active || GetCurrentThreadId() != completed.thread ||
        closed.form != completed.view.form || closed.movie != completed.view.movie ||
        closed.lobby != completed.lobby || !(closed.loadout == completed.view.loadout)) {
        HostInventoryLog(
            "LSS_UI HOST_INVENTORY finish_ignored exit=%u active=%u same_thread=%u same_form=%u "
            "same_movie=%u same_lobby=%u same_loadout=%u",
            static_cast<unsigned>(exit), completed.active ? 1u : 0u,
            GetCurrentThreadId() == completed.thread ? 1u : 0u,
            closed.form == completed.view.form ? 1u : 0u,
            closed.movie == completed.view.movie ? 1u : 0u,
            closed.lobby == completed.lobby ? 1u : 0u,
            (closed.loadout == completed.view.loadout) ? 1u : 0u);
        return;
    }

    auto& host = LssHostEditorInstance();
    if (exit == NativeLastStandInventoryExit::Back) {
        if (completed.fromHeroEditor && host.active() && host.phase() == HOST_NATIVE_HERO) {
            if (completed.changed) {
                const char* why = nullptr;
                (void)host.SetHeroDraftGear(host.identity(), completed.profile.gear, &why);
            }
            RepublishLssHostHeroAfterInventoryBack();
            (void)RefreshLssHostHeroEquipmentPreview(host.identity(), "inventory_back");
        }
        HostInventoryLog("LSS_UI HOST_INVENTORY back from_hero=%u changed=%u host_active=%u host_phase=%u",
                         completed.fromHeroEditor ? 1u : 0u, completed.changed ? 1u : 0u,
                         host.active() ? 1u : 0u, static_cast<unsigned>(host.phase()));
        return;
    }

    CompleteHostEditorOnReady(completed);
}

void OnInventoryOpened(unsigned, const NativeLastStandInventoryView&) {
    RefreshNativeHostInventorySession();
}

}  // namespace

void RefreshNativeHostInventorySession() {
    if (g_inSessionCall) return;
    ScopedBoolFlag call(g_inSessionCall);

    if (NativeCompanionInventorySessionActive()) {
        RetireSession();
        return;
    }

    const auto& lobbyBindings = NativeLobbyPreviewBindings();
    const unsigned image = lobbyBindings.imageBase;
    const DWORD thread = lobbyBindings.engineThread;
    if (!image || !thread || GetCurrentThreadId() != thread || !VerifiedStandaloneGameImage()) {
        RetireSession();
        g_configuredStockValid = false;
        return;
    }

    lss::dow2::NativeLastStandLobbyMovie lobby = {};
    if (!lss::dow2::ReadCurrentNativeLastStandLobbyMovie(image, &lobby)) {
        RetireSession();
        g_configuredStockValid = false;
        g_observingOpen = false;
        return;
    }

    NativeLastStandInventoryMovie registered = {};
    if (!lss::dow2::ReadRegisteredNativeLastStandInventoryMovie(image, thread, &registered)) {
        RetireSession();
        return;
    }

    const LssSessionStateV1& session = lobbyBindings.session.Current();
    const auto mode = static_cast<LssGlobalModeV1>(session.global_mode);
    const bool editableLocal = session.phase == LSS_SESSION_EDITABLE &&
        (mode == LSS_MODE_SOLO || mode == LSS_MODE_AI);

    if (!editableLocal) {
        RetireSession();
        ConfigureStockMode(image, thread, registered, true);
        return;
    }

    ConfigureStockMode(image, thread, registered, false);
    if (!g_observingOpen)
        g_observingOpen = lss::dow2::ObserveNativeLastStandInventoryOpen(image, thread, &OnInventoryOpened);

    NativeLastStandInventoryView view = {};
    if (!lss::dow2::ReadCurrentNativeLastStandInventory(image, thread, &view) ||
        view.lobby != lobby.form) {
        RetireSession();
        return;
    }

    if (g_hostSession.active &&
        (g_hostSession.image != image || g_hostSession.thread != thread ||
         g_hostSession.lobby != view.lobby || g_hostSession.view.form != view.form ||
         g_hostSession.view.movie != view.movie || !(g_hostSession.view.loadout == view.loadout) ||
         g_hostSession.mode != mode || g_hostSession.generation != session.generation)) {
        RetireSession();
    }

    if (!g_hostSession.active) {
        const char* why = nullptr;
        const int heroInt = NativeCurrentHeroBlueprint(view.loadout.heroPbg, &why);
        if (heroInt < 0 || heroInt >= static_cast<int>(lss::kHeroCount)) return;
        const unsigned heroIndex = static_cast<unsigned>(heroInt);

        lss::HeroGear baseStarter = {};
        NativeLastStandInventoryRecord baseDefaults = {};
        unsigned stockLevel = 1u;
        (void)lss::dow2::ReadNativeLastStandHostLevel(image, view.loadout, &stockLevel);
        if (stockLevel < 1u || stockLevel > 20u) stockLevel = 1u;
        if (!BuildNativeStarterGear(heroIndex, stockLevel, &baseStarter, &baseDefaults, nullptr)) return;

        lss::HostHeroProfile profile = {};
        bool fromHero = false;
        if (!SeedHostProfile(image, view, mode, heroIndex, baseStarter, &profile, &fromHero)) return;
        if (profile.level != stockLevel &&
            !BuildNativeStarterGear(heroIndex, profile.level, &baseStarter, &baseDefaults, nullptr))
            return;

        const unsigned owner = NextDetachedInventoryOwner();
        if (!owner) return;

        if (!lss::dow2::ObserveNativeLastStandInventoryReady(
                image, thread, view, &g_hostSession, &FinishInventory, &BeforeInventoryClose))
            return;

        g_hostSession.image = image;
        g_hostSession.thread = thread;
        g_hostSession.lobby = view.lobby;
        g_hostSession.mode = mode;
        g_hostSession.generation = session.generation;
        g_hostSession.hero = heroIndex;
        g_hostSession.heroPbg = view.loadout.heroPbg;
        g_hostSession.active = true;
        g_hostSession.fromHeroEditor = fromHero;
        g_hostSession.changed = false;
        g_hostSession.previewDirty = true;
        g_hostSession.previewAttempted = false;
        g_hostSession.previewTick = 0u;
        g_hostSession.presentation = DetachedInventoryPresentation::Waiting;
        g_hostSession.view = view;
        g_hostSession.editor = { image, thread, { view.form, view.movie }, owner, true };
        g_hostSession.profile = profile;
        g_hostSession.starter = baseStarter;
        g_hostSession.defaultsRecord = baseDefaults;
    }

    bool edited = false;
    if (g_hostSession.presentation != DetachedInventoryPresentation::Visible) {
        g_hostSession.presentation = g_hostSession.editor.Begin(
            g_hostSession.hero, g_hostSession.heroPbg, g_hostSession.profile.level,
            g_hostSession.profile.gear, g_hostSession.starter, g_hostSession.defaultsRecord);
    } else if (!g_hostSession.editor.ReadEdits(
            g_hostSession.hero, g_hostSession.heroPbg, g_hostSession.profile.level,
            g_hostSession.starter, g_hostSession.defaultsRecord,
            &g_hostSession.profile.gear, &edited)) {
        g_hostSession.changed |= edited;
        g_hostSession.previewDirty |= edited;
        g_hostSession.editor.End();
        g_hostSession.editor.owner = NextDetachedInventoryOwner();
        if (!g_hostSession.editor.owner) {
            RetireSession();
            return;
        }
        g_hostSession.presentation = DetachedInventoryPresentation::Waiting;
        return;
    }

    g_hostSession.changed |= edited;
    g_hostSession.previewDirty |= edited;
    const DWORD now = GetTickCount();
    if (g_hostSession.presentation == DetachedInventoryPresentation::Visible &&
        g_hostSession.previewDirty &&
        (edited || !g_hostSession.previewAttempted ||
         static_cast<DWORD>(now - g_hostSession.previewTick) >= kHostPreviewRetryMs)) {
        g_hostSession.previewDirty = !RefreshPreviewAndSummary(g_hostSession);
        g_hostSession.previewAttempted = true;
        g_hostSession.previewTick = now;
    }
}

bool NativeHostInventorySessionActive() {
    return g_hostSession.active;
}

bool NativeHostInventoryTransitionActive() {
    return g_hostSession.active || g_inSessionCall;
}

void ResetNativeHostInventorySession() {
    if (g_inSessionCall) return;
    ScopedBoolFlag call(g_inSessionCall);
    RetireSession();
    g_configuredStockValid = false;
    g_observingOpen = false;
}

}  // namespace lss::ui
