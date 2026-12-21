#include "final_stand_host_level_editor.h"

#include "../callbacks/final_stand_hero_callbacks.h"
#include "../../wargear/final_stand_host_equipment.h"
#include "../../wargear/final_stand_host_inventory_editor.h"
#include "../preview/final_stand_host_preview.h"
#include "../../lobby/start/final_stand_local_start.h"
#include "../roster/final_stand_roster.h"
#include "../../../../ui/controls/level_control_labels.h"
#include "../../../../utils/scoped_bool_flag.h"
#include "../../../../adapters/dow2/ui/hero_selection/callbacks/native_hero_movie_callbacks.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_inventory.h"
#include "../../../../adapters/dow2/ui/hero_selection/preview/native_last_stand_preview_paint.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_wargear.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include <algorithm>
#include <limits.h>
#include <string.h>
#include <utility>
#include <vector>

namespace lss::final_stand {
namespace {

using dow2::NativeHeroMovieView;
using dow2::NativeLastStandInventoryExit;
using dow2::NativeLastStandInventoryMovie;
using dow2::NativeLastStandInventoryView;
using MovieValue = dow2::NativeLastStandMovieValue;
constexpr ULONGLONG kHeroPaintPollMilliseconds = 200u;
constexpr ULONGLONG kPreviewRetryMilliseconds = 750u;

bool IsLocalParty(unsigned image) {
    dow2::NativeLastStandPartySnapshot party = {};
    if (dow2::ReadNativeLastStandPartySnapshot(image, &party) &&
        party.serviceValid && party.hasParty) {
        return party.memberCount >= 1u && party.memberCount <= 3u;
    }
    unsigned size = 0u;
    return dow2::ReadNativeLastStandPartySize(image, &size) && size == 1u;
}

struct HostNextWargear {
    NativeHeroReward callback;
    dow2::NativeLastStandReward native;
    dow2::NativeLastStandWargearTooltip tooltip;
    ULONGLONG retryAt;
    bool presented;
};

struct HostLevelDraft {
    unsigned image;
    NativeHeroMovieView movie;
    HostLevelEditorPorts ports;
    LssGlobalModeV1 mode;
    unsigned owner;
    lss::ui::HeroSelectionCopiedRow hero;
    unsigned level;
    unsigned initialLevel;
    unsigned nativeLevel;
    bool callbacksBound;
    HostNextWargear nextWargear;
    ULONGLONG previewAfter;
    unsigned previewLevel;
    const void* previewPaint;
    bool previewPending;

    bool SameVisit(unsigned currentImage, LssGlobalModeV1 currentMode, const HostLevelEditorPorts& currentPorts,
                   const NativeHeroMovieView& current) const {
        return image == currentImage && mode == currentMode && ports.context == currentPorts.context &&
            ports.profile == currentPorts.profile && ports.commit == currentPorts.commit &&
            ports.nativePreviewMatches == currentPorts.nativePreviewMatches && ports.visit == currentPorts.visit &&
            movie.lobby == current.lobby && movie.panel == current.panel && movie.movie == current.movie &&
            movie.memberRow == current.memberRow;
    }

    bool IsCurrent() const {
        NativeHeroMovieView current;
        return dow2::ReadCurrentNativeHeroSelection(image, &current) && current == movie &&
            dow2::IsLocalNativeHeroMemberRow(image, current.memberRow);
    }

    FinalStandHostProfile Profile() const {
        const auto* saved = ports.profile(ports.context, mode, hero.filename);
        FinalStandHostProfile profile = {};
        if (saved) profile = *saved;
        profile.mode = mode;
        profile.level = level;
        lstrcpynA(profile.hero, hero.filename, ARRAYSIZE(profile.hero));
        return profile;
    }
};

struct HostReadyDraft {
    unsigned image;
    DWORD thread;
    void* lobby;
    unsigned heroPbg;
    ULONGLONG firstReady;
    HostLevelEditorPorts ports;
    FinalStandHostProfile profile;
    NativeLastStandInventoryView inventory;
    LocalHostMissionLoadout nativeEquipment;
    HostInventoryEditor editor;
    bool changed;
    HostInventoryPresentation inventoryPresentation;
    bool previewDirty;
    bool summaryDirty;
    ULONGLONG previewAfter;
    std::vector<FinalStandHostProfile> editedHeroes;
};

// A failed post-close write can be retried by reopening Wargear on the same
// selected hero. Only detached profile data survives the native form closure.
struct HostWargearRetry {
    HostEditorVisit visit;
    FinalStandHostProfile selected;
    bool selectedChanged;
    std::vector<FinalStandHostProfile> editedHeroes;
};

template<typename Edits>
auto FindHostEdit(Edits& edits, const char* hero) {
    return std::find_if(edits.begin(), edits.end(), [hero](const auto& profile) {
        return SameBlueprint(profile.hero, hero);
    });
}

class HostLevelEditor {
public:
    void Refresh(unsigned image, LssGlobalModeV1 mode, const HostLevelEditorPorts& ports);
    bool IsActive() const { return draft_.callbacksBound || ready_.image != 0u; }
    bool CopyPreviewDraft(const NativeHeroMovieView&, LssGlobalModeV1, unsigned heroPbg, FinalStandHostProfile*) const;
    bool CopyActiveProfile(LssGlobalModeV1 mode, FinalStandHostProfile* profile) const;

private:
    static bool Observe(void* context, const NativeHeroMovieView&, const lss::ui::HeroSelectionCopiedRow&,
                        HeroEditorDisplayState*);
    static void Deliver(void* context, void* panel, const HeroProgressRequest&, const HeroEditorEvent&);
    static bool BeforeInventoryClose(void*, NativeLastStandInventoryExit, const NativeLastStandInventoryView&);
    static void FinishInventory(void*, NativeLastStandInventoryExit, const NativeLastStandInventoryView&);
    bool Present() const;
    FinalStandHostProfile SelectedProfile() const;
    bool PrepareLevelChange(unsigned targetLevel, FinalStandHostProfile& next) const;
    void PresentNextWargear();
    void PresentHeroPreview();
    bool NativeProfileUnprojected() const;
    void UnbindHero();
    void Retire();
    void BeginReady();
    void RefreshReady(unsigned image, LssGlobalModeV1 mode, const HostLevelEditorPorts&);
    void RefreshHero(unsigned image, LssGlobalModeV1 mode, const HostLevelEditorPorts&);
    bool OpenInventoryDraft(unsigned image, LssGlobalModeV1 mode, const HostLevelEditorPorts&,
                            const NativeLastStandInventoryView&);
    bool ConfigureInventory(unsigned image, bool stock);
    void RetireReady();

    HostLevelDraft draft_ = {};
    std::vector<FinalStandHostProfile> editedHeroes_;
    HostReadyDraft ready_ = {};
    HostWargearRetry retry_ = {};
    NativeLastStandInventoryMovie inventoryMovie_ = {};
    bool stockInventory_ = false;
    bool busy_ = false;
};

HostLevelEditor editor;

bool HostLevelEditor::Observe(void* context, const NativeHeroMovieView& movie,
                              const lss::ui::HeroSelectionCopiedRow& hero, HeroEditorDisplayState* display) {
    auto& self = *static_cast<HostLevelEditor*>(context);
    auto& draft = self.draft_;
    if (!draft.owner || !(movie == draft.movie) || !dow2::IsLocalNativeHeroMemberRow(draft.image, movie.memberRow))
        return false;
    if (!draft.level) {
        unsigned nativeLevel = 0u;
        if (!dow2::ReadNativeHeroMovieLevel(draft.image, movie, hero.pbg, &nativeLevel) ||
            nativeLevel < 1u || nativeLevel > lss::ui::kSlotLevelMax)
            return false;
        const auto* saved = draft.ports.profile(draft.ports.context, draft.mode, hero.filename);
        const unsigned level = saved ? saved->level : nativeLevel;
        if (!level || level > lss::ui::kSlotLevelMax) return false;
        draft.hero = hero;
        draft.initialLevel = level;
        draft.nativeLevel = nativeLevel;
        const auto edited = FindHostEdit(self.editedHeroes_, hero.filename);
        draft.level = edited == self.editedHeroes_.end() ? level : edited->level;
    }
    if (draft.hero.pbg != hero.pbg || !SameBlueprint(draft.hero.filename, hero.filename)) return false;
    const auto& reward = draft.nextWargear.callback;
    *display = {static_cast<unsigned>(draft.mode), draft.owner, draft.level, reward.itemId ? &reward : nullptr};
    return true;
}

void HostLevelEditor::Deliver(void* context, void* panel, const HeroProgressRequest& before,
                              const HeroEditorEvent& event) {
    auto& self = *static_cast<HostLevelEditor*>(context);
    auto& draft = self.draft_;
    if (self.busy_ || !draft.callbacksBound ||
        panel != draft.movie.panel || event.owner != draft.owner || event.mode != static_cast<unsigned>(draft.mode) ||
        event.nativeItem != draft.movie.nativeItem || event.heroPbg != draft.hero.pbg ||
        before.level != draft.level || !draft.IsCurrent()) return;

    const lss::ScopedBoolFlag call(self.busy_);
    if (event.action == HeroEditorAction::Ready) {
        dow2::HideNativeLastStandWargearTooltip(draft.image, &draft.nextWargear.tooltip);
        self.BeginReady();
        return;
    }
    if (event.action == HeroEditorAction::ShowNextWargear) {
        const auto& reward = draft.nextWargear;
        if (event.rewardId == reward.native.itemId)
            dow2::ShowNativeLastStandRewardTooltip(draft.image, draft.movie, draft.hero.pbg,
                                                  draft.level + 1u, reward.native, &draft.nextWargear.tooltip);
        return;
    }
    if (event.action == HeroEditorAction::HideNextWargear) {
        dow2::HideNativeLastStandWargearTooltip(draft.image, &draft.nextWargear.tooltip);
        return;
    }
    if (event.action != HeroEditorAction::SelectLevel) return;
    FinalStandHostProfile next;
    if (!self.PrepareLevelChange(event.level, next)) return;
    const MovieValue args[] = {
        MovieValue::Number(event.mode), MovieValue::Number(event.owner), MovieValue::Number(event.nativeItem),
        MovieValue::Number(before.level), MovieValue::Number(event.level)
    };
    if (!dow2::InvokeNativeHeroMovie(draft.image, draft.movie, "Receive_ConfirmLssHeroLevel", args, ARRAYSIZE(args)))
        return;
    dow2::HideNativeLastStandWargearTooltip(draft.image, &draft.nextWargear.tooltip);
    draft.nextWargear = {};
    draft.level = event.level;
    auto edited = FindHostEdit(self.editedHeroes_, draft.hero.filename);
    if (edited != self.editedHeroes_.end()) {
        if (draft.level == draft.initialLevel) self.editedHeroes_.erase(edited);
        else *edited = next;
    } else if (draft.level != draft.initialLevel) {
        self.editedHeroes_.push_back(next);
    }
    self.PresentNextWargear();
    draft.previewAfter = 0u;
    draft.previewPending = true;
    self.PresentHeroPreview();
}

FinalStandHostProfile HostLevelEditor::SelectedProfile() const {
    const auto edited = FindHostEdit(editedHeroes_, draft_.hero.filename);
    return edited == editedHeroes_.end() ? draft_.Profile() : *edited;
}

bool HostLevelEditor::PrepareLevelChange(unsigned targetLevel, FinalStandHostProfile& next) const {
    next = SelectedProfile();
    if (targetLevel == draft_.initialLevel) {
        next.level = targetLevel;
        return true;
    }
    return ChangeHostLevel(next, targetLevel, [&](FinalStandHostProfile& profile) {
        dow2::NativeLastStandHostLoadout stock;
        LocalHostMissionLoadout native;
        return dow2::ReadNativeLastStandHeroLoadout(draft_.image, draft_.movie, draft_.hero.pbg, &stock) &&
            CopyNativeHostEquipment(draft_.image, stock, &native) && NormalizeLocalHostEquipment(profile, native);
    });
}

void HostLevelEditor::PresentHeroPreview() {
    auto& draft = draft_;
    const ULONGLONG now = GetTickCount64();
    if (!draft.callbacksBound || !draft.level || now < draft.previewAfter) return;
    draft.previewAfter = now + kHeroPaintPollMilliseconds;

    const DWORD thread = GetCurrentThreadId();
    const void* paint = nullptr;
    if (!dow2::ReadNativeLastStandHeroPreviewPaint(draft.image, thread, draft.movie, &paint)) return;
    if (!draft.previewPending && draft.previewLevel == draft.level && draft.previewPaint == paint) return;

    if (ShowLocalHostHeroEquipmentPreview(draft.image, thread, draft.movie, draft.hero.pbg, SelectedProfile(), paint)) {
        draft.previewLevel = draft.level;
        draft.previewPaint = paint;
        draft.previewPending = false;
    } else {
        draft.previewAfter = now + kPreviewRetryMilliseconds;
    }
}

void HostLevelEditor::BeginReady() {
    RetireReady();

    ready_.profile = SelectedProfile();
    ready_.image = draft_.image;
    ready_.thread = GetCurrentThreadId();
    ready_.lobby = draft_.movie.lobby;
    ready_.heroPbg = draft_.hero.pbg;
    ready_.firstReady = GetTickCount64();
    ready_.ports = draft_.ports;
    ready_.changed = draft_.level != draft_.initialLevel;
    ready_.editedHeroes = editedHeroes_;
}

void HostLevelEditor::RetireReady() {
    if (!ready_.image) return;
    dow2::RetireNativeLastStandInventoryReady(ready_.image, ready_.thread);
    if (ready_.editor.owner) ready_.editor.End();
    ready_ = {};
}

bool HostLevelEditor::ConfigureInventory(unsigned image, bool stock) {
    const DWORD thread = GetCurrentThreadId();
    NativeLastStandInventoryMovie current;
    if (!dow2::ReadRegisteredNativeLastStandInventoryMovie(image, thread, &current)) {
        inventoryMovie_ = {};
        return false;
    }
    if (current == inventoryMovie_ && stockInventory_ == stock) return true;
    if (!SetHostInventoryStockInput(image, thread, current, stock)) return false;
    inventoryMovie_ = current;
    stockInventory_ = stock;
    return true;
}

bool HostLevelEditor::OpenInventoryDraft(unsigned image, LssGlobalModeV1 mode, const HostLevelEditorPorts& ports,
                                         const NativeLastStandInventoryView& view) {
    const unsigned inventoryOwner = NextFinalStandHeroEditorOwner();
    if (!inventoryOwner) return false;
    LocalHostMissionLoadout native;
    if (!CopyNativeHostEquipment(image, view.loadout, &native)) return false;

    if (!ready_.image) {
        // Change Wargear in the lobby enters the same transaction using the
        // confirmed profile or the selected hero's original rank.
        if (retry_.selected.mode == mode && retry_.visit == ports.visit && SameBlueprint(retry_.selected.hero, native.squad)) {
            ready_.profile = retry_.selected;
            ready_.changed = retry_.selectedChanged;
            ready_.editedHeroes = std::move(retry_.editedHeroes);
        } else {
            const auto* saved = ports.profile(ports.context, mode, native.squad);
            if (saved) ready_.profile = *saved;
            else if (!dow2::ReadNativeLastStandHostLevel(image, view.loadout, &ready_.profile.level)) return false;
        }
        retry_ = {};
        ready_.profile.mode = mode;
        lstrcpynA(ready_.profile.hero, native.squad, ARRAYSIZE(ready_.profile.hero));
        ready_.image = image;
        ready_.thread = GetCurrentThreadId();
        ready_.lobby = view.lobby;
        ready_.heroPbg = view.loadout.heroPbg;
        ready_.ports = ports;
    }

    if (!ready_.profile.hasGear && !NormalizeLocalHostEquipment(ready_.profile, native)) return false;
    ready_.inventory = view;
    ready_.nativeEquipment = native;
    ready_.editor = {image, ready_.thread, {view.form, view.movie}, inventoryOwner, ready_.heroPbg};
    ready_.previewDirty = true;
    ready_.summaryDirty = true;
    return true;
}

void HostLevelEditor::RefreshReady(unsigned image, LssGlobalModeV1 mode, const HostLevelEditorPorts& ports) {
    dow2::NativeLastStandLobbyMovie lobby;
    if (!dow2::ReadCurrentNativeLastStandLobbyMovie(image, &lobby) ||
        (ready_.image && (ready_.image != image || ready_.profile.mode != mode ||
         ready_.ports.context != ports.context || ready_.ports.commit != ports.commit ||
         !(ready_.ports.visit == ports.visit) || lobby.form != ready_.lobby))) {
        RetireReady();
        return;
    }

    NativeLastStandInventoryView view;
    if (!dow2::ReadCurrentNativeLastStandInventory(image, GetCurrentThreadId(), &view)) {
        // First Ready may advance the movie before the next view is available.
        if (ready_.image && (ready_.inventory.form || GetTickCount64() - ready_.firstReady > 5000u)) RetireReady();
        return;
    }
    if (ready_.image && (view.lobby != ready_.lobby || view.loadout.heroPbg != ready_.heroPbg)) {
        RetireReady();
        return;
    }
    if (!ConfigureInventory(image, false) ||
        (!ready_.inventory.form && !OpenInventoryDraft(image, mode, ports, view))) return;
    if (ready_.inventory.form != view.form || ready_.inventory.movie != view.movie ||
        !(ready_.inventory.loadout == view.loadout)) {
        RetireReady();
        return;
    }
    if (!dow2::ObserveNativeLastStandInventoryReady(image, ready_.thread, view, this, &FinishInventory,
                                                    &BeforeInventoryClose)) {
        ready_.inventoryPresentation = HostInventoryPresentation::ProbeUnavailable;
        return;
    }
    bool edited = false;
    if (ready_.inventoryPresentation != HostInventoryPresentation::Visible) {
        ready_.inventoryPresentation = ready_.editor.Begin(ready_.profile, ready_.nativeEquipment);
    } else if (!ready_.editor.ReadEdits(ready_.profile, ready_.nativeEquipment, &edited)) {
        ready_.changed |= edited;
        ready_.previewDirty |= edited;
        ready_.summaryDirty |= edited;
        ready_.editor.End();
        ready_.editor.owner = NextFinalStandHeroEditorOwner();
        if (!ready_.editor.owner) {
            RetireReady();
            return;
        }
        ready_.inventoryPresentation = HostInventoryPresentation::Waiting;
        return;
    }

    ready_.changed |= edited;
    ready_.previewDirty |= edited;
    ready_.summaryDirty |= edited;
    const ULONGLONG now = GetTickCount64();
    if (ready_.inventoryPresentation == HostInventoryPresentation::Visible &&
        (ready_.previewDirty || ready_.summaryDirty) && (edited || now >= ready_.previewAfter)) {
        dow2::NativeLastStandInventoryRecord record;
        if (BuildLocalHostPreviewRecord(image, view.loadout, ready_.nativeEquipment, ready_.profile, &record)) {
            if (ready_.previewDirty) {
                ready_.previewDirty = !dow2::RenderNativeLastStandInventoryEquipmentPreview(
                    image, ready_.thread, view, record);
            }
            if (ready_.summaryDirty) {
                ready_.summaryDirty = !dow2::RefreshNativeLastStandInventorySummary(
                    image, ready_.thread, view, record);
            }
        }
        ready_.previewAfter = now + kPreviewRetryMilliseconds;
    }
}

bool HostLevelEditor::BeforeInventoryClose(void* context, NativeLastStandInventoryExit exit,
                                            const NativeLastStandInventoryView& view) {
    if (exit == NativeLastStandInventoryExit::Back) return true;
    auto& self = *static_cast<HostLevelEditor*>(context);
    auto& ready = self.ready_;
    if (self.busy_ || ready.inventoryPresentation != HostInventoryPresentation::Visible ||
        !(ready.inventory.loadout == view.loadout)) return false;
    const lss::ScopedBoolFlag call(self.busy_);
    if (!ready.editor.ReadEdits(ready.profile, ready.nativeEquipment, &ready.changed)) return false;
    return (!ready.changed && ready.editedHeroes.empty()) || ready.ports.canSave(ready.ports.context);
}

void HostLevelEditor::FinishInventory(void* context, NativeLastStandInventoryExit exit,
                                      const NativeLastStandInventoryView& closed) {
    auto& self = *static_cast<HostLevelEditor*>(context);
    auto completed = std::move(self.ready_);
    self.ready_ = {};
    if (self.busy_) return;
    const lss::ScopedBoolFlag call(self.busy_);
    if (completed.editor.owner) completed.editor.End();
    if (GetCurrentThreadId() != completed.thread ||
        closed.form != completed.inventory.form || closed.movie != completed.inventory.movie ||
        closed.lobby != completed.lobby || !(closed.loadout == completed.inventory.loadout)) return;
    if (exit == NativeLastStandInventoryExit::Back) {
        self.Retire();
        self.RefreshHero(completed.image, completed.profile.mode, completed.ports);
        return;
    }
    if ((!completed.changed && completed.editedHeroes.empty()) || !completed.ports.commit) return;

    dow2::NativeLastStandHostLoadout current;
    if (!IsLocalParty(completed.image) || !dow2::ReadNativeLastStandHostLoadout(completed.image, &current) ||
        !(current == completed.inventory.loadout)) return;
    if (completed.changed) {
        auto edited = FindHostEdit(completed.editedHeroes, completed.profile.hero);
        if (edited == completed.editedHeroes.end()) completed.editedHeroes.push_back(completed.profile);
        else *edited = completed.profile;
    }
    if (completed.ports.commit(completed.ports.context, completed.ports.visit, completed.editedHeroes.data(),
                               completed.editedHeroes.size()) == HostProfileCommit::StorageFailure) {
        self.retry_ = {completed.ports.visit, completed.profile, completed.changed, std::move(completed.editedHeroes)};
    }
}

bool HostLevelEditor::Present() const {
    return ShowFinalStandHeroLevel(draft_.image, draft_.movie, draft_.mode, draft_.owner, draft_.level,
                                   draft_.hero.filename, draft_.nativeLevel);
}

void HostLevelEditor::PresentNextWargear() {
    auto& reward = draft_.nextWargear;
    if (reward.presented || GetTickCount64() < reward.retryAt || !draft_.IsCurrent()) return;
    // The movie and catalogue can finish loading after the level control.
    reward.retryAt = GetTickCount64() + 1000u;
    reward.presented = ShowFinalStandHeroNextWargear(draft_.image, draft_.movie, draft_.hero, draft_.mode,
                                                    draft_.owner, draft_.level, &reward.native);
    if (!reward.presented || !reward.native.itemId) return;
    reward.callback = {draft_.owner, draft_.hero.pbg, draft_.level + 1u, reward.native.itemId, {}};
    lstrcpynA(reward.callback.blueprint, reward.native.blueprint, ARRAYSIZE(reward.callback.blueprint));
}

void HostLevelEditor::UnbindHero() {
    dow2::HideNativeLastStandWargearTooltip(draft_.image, &draft_.nextWargear.tooltip);
    if (!draft_.callbacksBound) return;
    draft_.callbacksBound = false;
    LssFsClearHeroEditorCallbacksV1(draft_.movie.panel, draft_.owner);
    const MovieValue args[] = {MovieValue::Number(draft_.owner)};
    dow2::InvokeNativeHeroMovie(draft_.image, draft_.movie, "Receive_ClearLssHeroLevel", args, ARRAYSIZE(args));
}

void HostLevelEditor::Retire() {
    UnbindHero();
    draft_ = {};
    editedHeroes_.clear();
}

void HostLevelEditor::Refresh(unsigned image, LssGlobalModeV1 mode, const HostLevelEditorPorts& ports) {
    if (busy_) return;
    const lss::ScopedBoolFlag call(busy_);
    dow2::NativeLastStandLobbyMovie lobby;
    if (!dow2::ReadCurrentNativeLastStandLobbyMovie(image, &lobby)) {
        retry_ = {};
        RetireReady();
        Retire();
        inventoryMovie_ = {};
        return;
    }
    if ((mode != LSS_MODE_SOLO && mode != LSS_MODE_AI) || !ports.profile || !ports.commit ||
        !ports.canSave || !IsLocalParty(image)) {
        retry_ = {};
        RetireReady();
        Retire();
        ConfigureInventory(image, true);
        return;
    }
    if (!retry_.editedHeroes.empty() && (retry_.selected.mode != mode || !(retry_.visit == ports.visit)))
        retry_ = {};
    ConfigureInventory(image, false);
    RefreshReady(image, mode, ports);
    RefreshHero(image, mode, ports);
}

bool HostLevelEditor::NativeProfileUnprojected() const {
    if (!draft_.callbacksBound || !draft_.level || !draft_.hero.pbg || !draft_.hero.filename[0] ||
        !draft_.ports.profile || !draft_.ports.nativePreviewMatches) {
        return false;
    }
    const bool hasSavedProfile = draft_.ports.profile(draft_.ports.context, draft_.mode, draft_.hero.filename) != nullptr;
    if (!hasSavedProfile && draft_.level == draft_.initialLevel) return false;
    const FinalStandHostProfile active = SelectedProfile();
    return !draft_.ports.nativePreviewMatches(draft_.ports.context, draft_.movie, draft_.mode,
                                              draft_.hero.pbg, active);
}

void HostLevelEditor::RefreshHero(unsigned image, LssGlobalModeV1 mode, const HostLevelEditorPorts& ports) {
    NativeHeroMovieView current;
    if (!dow2::ReadCurrentNativeHeroSelection(image, &current)) {
        // The highlight and published selection may settle on different UI ticks.
        if (dow2::ReadCurrentNativeHeroMovie(image, &current) &&
            draft_.SameVisit(image, mode, ports, current) && dow2::IsLocalNativeHeroMemberRow(image, current.memberRow)) return;
        Retire();
        return;
    }
    if (!dow2::IsLocalNativeHeroMemberRow(image, current.memberRow)) {
        Retire();
        return;
    }
    // Entering the hero selector starts a fresh visit, including its Cancel semantics.
    retry_ = {};
    const bool sameVisit = draft_.SameVisit(image, mode, ports, current);
    if (draft_.callbacksBound && sameVisit && draft_.movie.nativeItem == current.nativeItem) {
        PresentNextWargear();
        if (draft_.previewPending || !ports.previewsAtNativeDraw || NativeProfileUnprojected()) PresentHeroPreview();
        return;
    }

    if (sameVisit) UnbindHero();
    else Retire();
    const unsigned owner = NextFinalStandHeroEditorOwner();
    const unsigned registryGeneration = FinalStandHeroRegistryGeneration(current);
    if (!owner || !registryGeneration) return;
    draft_ = {image, current, ports, mode, owner, {}, 0u, 0u, 0u, false, {}, 0u, 0u, nullptr, false};
    const HeroEditorCallbackPorts callbacks = {this, &Observe, &Deliver};
    draft_.callbacksBound = LssFsBindHeroEditorCallbacksV1(current.panel, registryGeneration, &callbacks) != FALSE;
    if (!draft_.callbacksBound || !Present()) {
        UnbindHero();
        return;
    }
    PresentNextWargear();
    if (!ports.previewsAtNativeDraw || NativeProfileUnprojected()) PresentHeroPreview();
}

bool HostLevelEditor::CopyPreviewDraft(const NativeHeroMovieView& view, LssGlobalModeV1 mode, unsigned heroPbg,
                                       FinalStandHostProfile* profile) const {
    if (!draft_.callbacksBound || !draft_.level || draft_.mode != mode ||
        !(draft_.movie == view) || draft_.hero.pbg != heroPbg) return false;
    *profile = SelectedProfile();
    return true;
}

bool HostLevelEditor::CopyActiveProfile(LssGlobalModeV1 mode, FinalStandHostProfile* profile) const {
    if (!profile) return false;
    if (ready_.image && ready_.profile.mode == mode && ready_.profile.hero[0]) {
        *profile = ready_.profile;
        return true;
    }
    if (draft_.callbacksBound && draft_.level && draft_.mode == mode && draft_.hero.filename[0]) {
        *profile = SelectedProfile();
        return true;
    }
    return false;
}

} // namespace

void RefreshHostLevelEditor(unsigned image, LssGlobalModeV1 mode, const HostLevelEditorPorts& ports) {
    editor.Refresh(image, mode, ports);
}

bool HostLevelEditorActive() {
    return editor.IsActive();
}

bool CopyHostHeroPreviewDraft(const dow2::NativeHeroMovieView& view, LssGlobalModeV1 mode, unsigned heroPbg,
                              FinalStandHostProfile* profile) {
    return editor.CopyPreviewDraft(view, mode, heroPbg, profile);
}

bool CopyActiveHostEditorProfile(LssGlobalModeV1 mode, FinalStandHostProfile* profile) {
    return editor.CopyActiveProfile(mode, profile);
}

} // namespace lss::final_stand
