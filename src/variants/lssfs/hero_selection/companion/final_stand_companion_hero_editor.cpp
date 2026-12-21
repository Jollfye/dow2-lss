#include "final_stand_companion_hero_editor.h"

#include "../callbacks/final_stand_hero_callbacks.h"
#include "../../wargear/final_stand_host_equipment.h"
#include "../../wargear/final_stand_host_inventory_editor.h"
#include "../../lobby/start/final_stand_local_start.h"
#include "../roster/final_stand_roster.h"
#include "../../../../core/model/rules/settings_values.h"
#include "../../../../utils/scoped_bool_flag.h"
#include "../../../../adapters/dow2/ui/controls/movie_callback_payload.h"
#include "../../../../adapters/dow2/ui/hero_selection/callbacks/native_hero_movie_callbacks.h"
#include "../../../../adapters/dow2/ui/hero_selection/roster/native_hero_roster.h"
#include "../../../../adapters/dow2/ui/hero_selection/preview/native_last_stand_equipment_preview.h"
#include "../../../../adapters/dow2/ui/hero_selection/preview/native_last_stand_preview_paint.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_wargear.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include <cstring>

namespace lss::final_stand {
namespace {

using MovieValue = dow2::NativeLastStandMovieValue;
using dow2::NativeHeroMovieView;
constexpr ULONGLONG kInventoryPreviewRetryMilliseconds = 750u;
constexpr ULONGLONG kHeroPreviewRetryMilliseconds = 250u;

struct CompanionHeroEditor {
    unsigned image = 0u;
    dow2::NativeCompanionHeroOwner owner = {};
    NativeHeroMovieView view = {};
    const FinalStandSettings* settings = nullptr;
    CompanionEditorPorts ports = {};
    unsigned slot = 0u;
    unsigned heroPbg = 0u;
    lss::ui::HeroSelectionCopiedRow hero = {};
    FinalStandCompanionLoadout draft = {};
    FinalStandCompanionSettings editedHeroes = {};
    bool heroEdited = false;
    dow2::NativeLastStandReward reward = {};
    NativeHeroReward rewardCallback = {};
    dow2::NativeLastStandWargearTooltip rewardTooltip = {};
    ULONGLONG nextRewardCheck = 0u;
    bool rewardPresented = false;
    NativeHeroMovieView paintedView = {};
    ULONGLONG heroPreviewAfter = 0u;
    bool paintPresented = false;
    FinalStandHostProfile inventoryDraft = {};
    LocalHostMissionLoadout starterEquipment = {};
    dow2::NativeLastStandCompanionInventoryOwner inventoryOwner = {};
    HostInventoryEditor inventoryEditor = {};
    ULONGLONG inventoryPreviewAfter = 0u;
    bool inventoryModelDirty = true;
    bool inventorySummaryDirty = true;
    bool readyForInventory = false;
    bool heroClosed = false;
    bool lobbyHidden = false;
    bool commitOnClose = false;
    bool closing = false;
    bool selected = false;
    bool cancelBound = false;
    bool levelBound = false;
    bool busy = false;

    bool Begin(unsigned, const dow2::NativeLastStandLobbyMovie&, unsigned, unsigned,
               const FinalStandSettings&, const CompanionEditorPorts&);
    void Refresh(bool editable);
    void Close();
    bool CloseHero();
    bool BeginInventory();
    FinalStandCompanionLoadout InventoryLoadout() const;
    void PresentInventoryActor(bool edited);
    void FinishInventory(dow2::NativeLastStandInventoryExit);

    bool SelectInitialHero();
    FinalStandCompanionLoadout DraftForHero(const char* filename) const;
    bool ObserveHero(const NativeHeroMovieView&, const lss::ui::HeroSelectionCopiedRow&, HeroEditorDisplayState*);
    void DeliverHero(const HeroProgressRequest&, const HeroEditorEvent&);
    bool BindPaintDropdown();
    bool ResolveEditorPaint(unsigned ordinal, bool validateSaved, HeroPaint*, const void**);
    bool PresentHeroPaint(unsigned ordinal, bool validateSaved);
    void PresentSavedHeroPaint();
    void SelectPaint(unsigned ordinal);
    void RetireReward();
    void PresentReward();
};

CompanionHeroEditor editor;

void __fastcall CancelCompanionHero(void* panel, void*, const char* payload) {
    if (editor.busy || !editor.owner.token || panel != editor.view.panel ||
        GetCurrentThreadId() != editor.owner.uiThread) return;
    char text[12];
    const char* cursor = text;
    unsigned token = 0u;
    if (!dow2::CopyNativeMoviePayload(payload, text, ARRAYSIZE(text)) ||
        !lss::ui::ReadMovieCallbackUnsigned(cursor, &token, false) || token != editor.owner.token) return;
    editor.closing = true;
    editor.Refresh(false);
}

bool CompanionHeroEditor::Begin(unsigned base, const dow2::NativeLastStandLobbyMovie& lobby,
                                unsigned generation, unsigned index, const FinalStandSettings& profiles,
                                const CompanionEditorPorts& callbacks) {
    if (owner.token || busy || index >= kFinalStandCompanionCount || !callbacks.commit) return false;
    const unsigned token = NextFinalStandHeroEditorOwner();
    if (!token) return false;
    const lss::ScopedBoolFlag call(busy);
    owner = {lobby, GetCurrentThreadId(), generation, token};
    image = base;
    slot = index;
    settings = &profiles;
    ports = callbacks;
    const auto arg = MovieValue::Number(token);
    if (!dow2::InvokeRegisteredCompanionHeroMovie(image, owner, "Receive_BindLssCompanionHero", &arg, 1u)) {
        *this = {};
        return false;
    }
    if (!dow2::OpenNativeCompanionHeroPanel(image, owner, &view) || !BindPaintDropdown()) {
        closing = true;
        Close();
        return false;
    }
    return true;
}

bool CompanionHeroEditor::SelectInitialHero() {
    lss::ui::HeroSelectionCopiedRow rows[dow2::kNativeHeroSelectorCapacity];
    unsigned count = 0u;
    if (!dow2::CopyNativeHeroRoster(image, rows, ARRAYSIZE(rows), &count) || !count) return false;
    unsigned item = 0u;
    if (const auto* profile = FindFinalStandCompanionLoadout(*settings, slot)) {
        for (unsigned index = 0u; index < count; ++index)
            if (SameBlueprint(rows[index].filename, profile->hero)) { item = index; break; }
    }
    if (FindAuthoredHero(rows[item].filename) < 0) return false;
    return dow2::SelectNativeCompanionHero(image, owner, item, rows[item].pbg, &view);
}

FinalStandCompanionLoadout CompanionHeroEditor::DraftForHero(const char* filename) const {
    if (const auto* profile = FindCompanionLoadout(editedHeroes, filename)) return *profile;
    if (const auto* profile = FindFinalStandCompanionLoadout(*settings, slot, filename)) return *profile;
    FinalStandCompanionLoadout initial = {};
    initial.level = AuthoredMaximumLevel();
    lstrcpynA(initial.hero, filename, ARRAYSIZE(initial.hero));
    return initial;
}

bool CompanionHeroEditor::ObserveHero(const NativeHeroMovieView& current, const lss::ui::HeroSelectionCopiedRow& hero,
                                      HeroEditorDisplayState* display) {
    if (closing || !(view == current) || FindAuthoredHero(hero.filename) < 0) return false;
    if (heroPbg != hero.pbg) {
        if (heroEdited && !StoreCompanionLoadout(editedHeroes, draft)) return false;
        heroEdited = false;
        RetireReward();
        draft = DraftForHero(hero.filename);
        heroPbg = hero.pbg;
        this->hero = hero;
    }
    *display = {LSS_MODE_AI, owner.token, draft.level, rewardCallback.itemId ? &rewardCallback : nullptr};
    return true;
}

void CompanionHeroEditor::DeliverHero(const HeroProgressRequest& before, const HeroEditorEvent& event) {
    if (busy || closing || !levelBound || event.owner != owner.token || event.heroPbg != heroPbg ||
        before.level != draft.level || readyForInventory) return;
    if (event.action == HeroEditorAction::Ready) {
        const lss::ScopedBoolFlag call(busy);
        HeroPaint identity;
        const void* paint = nullptr;
        if (ResolveEditorPaint(draft.paint.present ? draft.paint.ordinal : 0u, true, &identity, &paint))
            draft.paint = identity;
        readyForInventory = true;
        return;
    }
    if (event.action == HeroEditorAction::ShowNextWargear && event.rewardId == reward.itemId) {
        dow2::ShowNativeLastStandRewardTooltip(image, view, heroPbg, draft.level + 1u, reward, &rewardTooltip);
        return;
    }
    if (event.action == HeroEditorAction::HideNextWargear) {
        dow2::HideNativeLastStandWargearTooltip(image, &rewardTooltip);
        return;
    }
    if (event.action != HeroEditorAction::SelectLevel) return;
    const lss::ScopedBoolFlag call(busy);
    auto updated = draft;
    updated.level = event.level;
    if (!NormalizeLocalCompanionEquipment(updated)) return;
    const MovieValue args[] = {
        MovieValue::Number(event.mode), MovieValue::Number(event.owner), MovieValue::Number(event.nativeItem),
        MovieValue::Number(before.level), MovieValue::Number(event.level)
    };
    if (dow2::InvokeNativeHeroMovie(image, view, "Receive_ConfirmLssHeroLevel", args, ARRAYSIZE(args))) {
        RetireReward();
        heroEdited |= draft.level != updated.level;
        draft = updated;
        paintPresented = false;
        heroPreviewAfter = 0u;
    }
}

bool CompanionHeroEditor::BindPaintDropdown() {
    return dow2::BindNativeCompanionPaintDropdown(image, owner, view, this,
        [](void* context, unsigned selection) { static_cast<CompanionHeroEditor*>(context)->SelectPaint(selection); });
}

bool CompanionHeroEditor::ResolveEditorPaint(unsigned ordinal, bool validateSaved, HeroPaint* identity,
                                             const void** paint) {
    if (validateSaved && draft.paint.present) {
        const auto result = dow2::ResolveNativeCompanionPaint(image, owner.uiThread, view.nativeItem,
                                                             heroPbg, draft.paint, identity, paint);
        if (result != dow2::NativePaintResolution::Missing) return result == dow2::NativePaintResolution::Resolved;
        ordinal = 0u;
    }
    return dow2::ReadNativeCompanionPaint(image, owner.uiThread, view.nativeItem, heroPbg, ordinal, identity, paint);
}

bool CompanionHeroEditor::PresentHeroPaint(unsigned ordinal, bool validateSaved) {
    if (!heroPbg || !BindPaintDropdown()) return false;
    const void* stockPaint = nullptr;
    if (!(paintedView == view) &&
        !dow2::ReadNativeLastStandHeroPreviewPaint(image, owner.uiThread, view, &stockPaint)) return false;
    dow2::NativeLastStandHostLoadout stock;
    dow2::NativeLastStandInventoryRecord equipment;
    HeroPaint identity;
    const void* paint = nullptr;
    if (!dow2::ReadNativeLastStandHeroLoadout(image, view, heroPbg, &stock) ||
        !BuildCompanionPreviewRecord(image, heroPbg, draft, &equipment) ||
        !ResolveEditorPaint(ordinal, validateSaved, &identity, &paint)) return false;
    // Native rendering may update the panel before its readback. Remember the
    // view for close even if the renderer or dropdown check needs a retry.
    paintedView = view;
    if (!dow2::RenderNativeLastStandHeroEquipmentPreview(image, owner.uiThread, view, stock, equipment, paint) ||
        !dow2::ShowNativeCompanionPaintDropdown(image, owner, view, identity)) return false;
    draft.paint = identity;
    return true;
}

void CompanionHeroEditor::PresentSavedHeroPaint() {
    const auto now = GetTickCount64();
    if (paintPresented || now < heroPreviewAfter) return;
    heroPreviewAfter = now + kHeroPreviewRetryMilliseconds;
    paintPresented = PresentHeroPaint(draft.paint.present ? draft.paint.ordinal : 0u, true);
}

void CompanionHeroEditor::SelectPaint(unsigned ordinal) {
    if (busy || closing || readyForInventory || !levelBound || !(paintedView == view))
        return;
    const lss::ScopedBoolFlag call(busy);
    const auto previousPaint = draft.paint;
    paintPresented = PresentHeroPaint(ordinal, false);
    if (paintPresented && !SamePaintValues(previousPaint, draft.paint)) heroEdited = true;
    if (!paintPresented) heroPreviewAfter = 0u;
}

void CompanionHeroEditor::RetireReward() {
    dow2::HideNativeLastStandWargearTooltip(image, &rewardTooltip);
    reward = {};
    rewardCallback = {};
    nextRewardCheck = 0u;
    rewardPresented = false;
}

void CompanionHeroEditor::PresentReward() {
    const auto now = GetTickCount64();
    if (rewardPresented || now < nextRewardCheck) return;
    nextRewardCheck = now + 1000u;
    rewardPresented = ShowFinalStandHeroNextWargear(image, view, hero, LSS_MODE_AI, owner.token, draft.level, &reward);
    if (!rewardPresented || !reward.itemId) return;
    rewardCallback = {owner.token, heroPbg, draft.level + 1u, reward.itemId, {}};
    lstrcpynA(rewardCallback.blueprint, reward.blueprint, ARRAYSIZE(rewardCallback.blueprint));
}

bool CompanionHeroEditor::CloseHero() {
    if (heroClosed) return true;
    RetireReward();
    if (levelBound) {
        LssFsClearHeroEditorCallbacksV1(view.panel, owner.token);
        levelBound = false;
    }
    NativeHeroMovieView current;
    if (paintedView.panel && dow2::ReadCurrentNativeHeroSelection(image, &current) && current == paintedView) {
        if (!dow2::RestoreNativeCompanionPaintPreview(image, owner, current)) return false;
    }
    paintedView = {};
    if (!dow2::UnbindNativeCompanionPaintDropdown(image, owner)) return false;
    if (!dow2::CloseNativeCompanionHeroPanel(image, owner)) return false;
    const auto arg = MovieValue::Number(owner.token);
    heroClosed = dow2::InvokeRegisteredCompanionHeroMovie(image, owner, "Receive_UnbindLssCompanionHero", &arg, 1u);
    return heroClosed;
}

void CompanionHeroEditor::Close() {
    if (commitOnClose) {
        commitOnClose = false;
        if (!ports.commit(ports.context, slot, owner.generation, editedHeroes, draft)) {
            // Keep the inventory available for another Ready or Back.
            closing = false;
            return;
        }
    }
    if (inventoryOwner.token) {
        if (inventoryEditor.owner) {
            inventoryEditor.End();
            inventoryEditor = {};
        }
        if (!dow2::CloseNativeLastStandCompanionInventory(image, inventoryOwner)) return;
        inventoryOwner = {};
    }
    if (!CloseHero()) return;
    if (lobbyHidden && !dow2::SetNativeLastStandCompanionLobbyVisible(image, owner.uiThread, owner.lobby, true))
        return;
    *this = {};
}

bool CompanionHeroEditor::BeginInventory() {
    LocalCompanionEquipment starter;
    auto defaults = draft;
    defaults.hasGear = false;
    if (!ProjectLocalCompanionEquipment(defaults, &starter)) return false;
    lstrcpynA(starterEquipment.squad, draft.hero, ARRAYSIZE(starterEquipment.squad));
    std::memcpy(starterEquipment.equipped, starter.cells, sizeof(starterEquipment.equipped));
    inventoryDraft.mode = LSS_MODE_AI;
    inventoryDraft.level = draft.level;
    lstrcpynA(inventoryDraft.hero, draft.hero, ARRAYSIZE(inventoryDraft.hero));
    inventoryDraft.hasGear = draft.hasGear;
    std::memcpy(inventoryDraft.desiredGear, draft.desiredGear, sizeof(inventoryDraft.desiredGear));

    dow2::NativeLastStandHostLoadout host;
    dow2::NativeLastStandInventoryMovie movie;
    lss::ui::HeroSelectionCopiedRow rows[dow2::kNativeHeroSelectorCapacity];
    unsigned count = 0u;
    if (!dow2::ReadNativeLastStandHostLoadout(image, &host) ||
        !dow2::ReadRegisteredNativeLastStandInventoryMovie(image, owner.uiThread, &movie) ||
        !dow2::CopyNativeHeroRoster(image, rows, ARRAYSIZE(rows), &count)) return false;
    unsigned item = 0u;
    while (item < count && rows[item].pbg != host.heroPbg) ++item;
    const unsigned token = NextFinalStandHeroEditorOwner();
    if (item == count || !host.heroPbg || !token) return false;
    inventoryOwner = {owner.lobby, movie, owner.uiThread, owner.generation, token};
    const auto terminal = [](void* context, dow2::NativeLastStandInventoryExit exit,
                             const dow2::NativeLastStandCompanionInventoryOwner&) {
        static_cast<CompanionHeroEditor*>(context)->FinishInventory(exit);
    };
    if (!dow2::BindNativeLastStandCompanionInventory(image, inventoryOwner, item, host.heroPbg, this, terminal) ||
        !SetHostInventoryStockInput(image, owner.uiThread, movie, false) ||
        !dow2::ShowNativeLastStandCompanionInventory(image, inventoryOwner)) return false;
    inventoryEditor = {image, owner.uiThread, movie, token, heroPbg};
    if (inventoryEditor.Begin(inventoryDraft, starterEquipment) != HostInventoryPresentation::Visible) return false;
    lobbyHidden = true;
    return dow2::SetNativeLastStandCompanionLobbyVisible(image, owner.uiThread, owner.lobby, false);
}

FinalStandCompanionLoadout CompanionHeroEditor::InventoryLoadout() const {
    auto loadout = draft;
    loadout.hasGear = inventoryDraft.hasGear;
    std::memcpy(loadout.desiredGear, inventoryDraft.desiredGear, sizeof(loadout.desiredGear));
    return loadout;
}

void CompanionHeroEditor::PresentInventoryActor(bool edited) {
    inventoryModelDirty |= edited;
    inventorySummaryDirty |= edited;
    if (!inventoryModelDirty && !inventorySummaryDirty) return;
    const auto now = GetTickCount64();
    if (!edited && now < inventoryPreviewAfter) return;
    inventoryPreviewAfter = now + kInventoryPreviewRetryMilliseconds;

    dow2::NativeLastStandInventoryRecord equipment;
    if (!BuildCompanionPreviewRecord(image, heroPbg, InventoryLoadout(), &equipment)) return;
    if (inventoryModelDirty) {
        const void* paint = nullptr;
        if (draft.paint.present) {
            HeroPaint identity;
            if (ResolveEditorPaint(draft.paint.ordinal, true, &identity, &paint))
                draft.paint = identity;
        }
        inventoryModelDirty = !dow2::RenderNativeLastStandCompanionInventoryEquipmentPreview(
            image, inventoryOwner, view.nativeItem, equipment, paint);
    }
    if (inventorySummaryDirty)
        inventorySummaryDirty = !dow2::RefreshNativeLastStandCompanionInventorySummary(
            image, inventoryOwner, view.nativeItem, equipment);
}

void CompanionHeroEditor::FinishInventory(dow2::NativeLastStandInventoryExit exit) {
    if (busy || closing || !inventoryEditor.owner || GetCurrentThreadId() != owner.uiThread) return;
    const lss::ScopedBoolFlag call(busy);
    if (exit == dow2::NativeLastStandInventoryExit::Ready) {
        if (ports.canSave && !ports.canSave(ports.context)) return;
        bool changed = false;
        LocalHostMissionLoadout effective;
        if (!inventoryEditor.ReadEdits(inventoryDraft, starterEquipment, &changed) ||
            !ProjectLocalHostEquipment(inventoryDraft, starterEquipment, &effective)) return;
        draft.hasGear = true;
        std::memcpy(draft.desiredGear, effective.equipped, sizeof(draft.desiredGear));
        commitOnClose = true;
    }
    // Close on the next UI tick after the movie's terminal event has returned.
    closing = true;
}

void CompanionHeroEditor::Refresh(bool editable) {
    if (!owner.token || busy || GetCurrentThreadId() != owner.uiThread) return;
    const lss::ScopedBoolFlag call(busy);
    dow2::NativeLastStandLobbyMovie currentLobby;
    if (dow2::ReadCurrentNativeLastStandLobbyMovie(image, &currentLobby) && currentLobby != owner.lobby) {
        if (levelBound) LssFsClearHeroEditorCallbacksV1(view.panel, owner.token);
        commitOnClose = false;
        closing = true;
    }
    if (closing || !editable) {
        if (!editable) commitOnClose = false;
        closing = true;
        Close();
        return;
    }
    if (inventoryEditor.owner) {
        bool changed = false;
        if (inventoryEditor.ReadEdits(inventoryDraft, starterEquipment, &changed)) PresentInventoryActor(changed);
        return;
    }
    if (readyForInventory) {
        if (!CloseHero()) return;
        readyForInventory = false;
        if (!BeginInventory()) {
            closing = true;
            Close();
        }
        return;
    }
    if (!cancelBound) {
        cancelBound = dow2::RegisterNativeHeroMovieCallback(image, view.panel, "OnLssCancelCompanionHero",
                                                           &CancelCompanionHero);
        if (!cancelBound) return;
    }
    if (!selected) {
        selected = SelectInitialHero();
        if (!selected) return;
    }
    NativeHeroMovieView current;
    if (!dow2::ReadCurrentNativeHeroSelection(image, &current) || current.panel != view.panel ||
        current.lobby != owner.lobby.form || current.movie != view.movie) return;
    if (!(view == current)) {
        if (levelBound) LssFsClearHeroEditorCallbacksV1(view.panel, owner.token);
        levelBound = false;
        paintedView = {};
        paintPresented = false;
        heroPreviewAfter = 0u;
        view = current;
    }
    if (levelBound) {
        PresentSavedHeroPaint();
        PresentReward();
        return;
    }
    const HeroEditorCallbackPorts callbacks = {
        this,
        [](void* context, const NativeHeroMovieView& movie, const lss::ui::HeroSelectionCopiedRow& hero,
           HeroEditorDisplayState* display) {
            return static_cast<CompanionHeroEditor*>(context)->ObserveHero(movie, hero, display);
        },
        [](void* context, void*, const HeroProgressRequest& before, const HeroEditorEvent& event) {
            static_cast<CompanionHeroEditor*>(context)->DeliverHero(before, event);
        }
    };
    if (!LssFsBindHeroEditorCallbacksV1(view.panel, FinalStandHeroRegistryGeneration(view), &callbacks)) return;
    levelBound = ShowFinalStandHeroLevel(image, view, LSS_MODE_AI, owner.token, draft.level, hero.filename);
    if (!levelBound) LssFsClearHeroEditorCallbacksV1(view.panel, owner.token);
    else {
        PresentSavedHeroPaint();
        PresentReward();
    }
}

} // namespace

bool OpenLocalCompanionHeroEditor(unsigned image, const dow2::NativeLastStandLobbyMovie& lobby,
                                  unsigned generation, unsigned slot, const FinalStandSettings& settings,
                                  const CompanionEditorPorts& ports) {
    if (!editor.Begin(image, lobby, generation, slot, settings, ports)) return false;
    editor.Refresh(true);
    return true;
}

bool LocalCompanionHeroEditorActive() { return editor.owner.token != 0u; }

void RefreshLocalCompanionHeroEditor(bool editable, unsigned lobbyGeneration) {
    const bool ownsSlot = editor.owner.token && editable && lobbyGeneration == editor.owner.generation &&
        (!editor.ports.ownsSlot || editor.ports.ownsSlot(editor.ports.context, editor.slot));
    editor.Refresh(ownsSlot);
}

bool ReadLocalCompanionLobbyDraft(unsigned image, const dow2::NativeLastStandLobbyMovie& lobby,
                                  unsigned generation, unsigned slot, FinalStandCompanionLoadout* out) {
    if (!out || !editor.owner.token || !editor.heroPbg || image != editor.image ||
        lobby != editor.owner.lobby || generation != editor.owner.generation || slot != editor.slot ||
        GetCurrentThreadId() != editor.owner.uiThread || (editor.closing && !editor.commitOnClose)) return false;
    *out = editor.inventoryEditor.owner && !editor.closing ? editor.InventoryLoadout() : editor.draft;
    return true;
}

bool BuildLocalCompanionHeroPreviewRecord(unsigned image, const NativeHeroMovieView& view,
                                          unsigned heroPbg, const char* hero,
                                          dow2::NativeLastStandInventoryRecord* record) {
    if (editor.image != image || !editor.settings || editor.closing || editor.readyForInventory ||
        FindAuthoredHero(hero) < 0 || !dow2::IsOwnedNativeCompanionHeroSelection(image, editor.owner, view))
        return false;
    if (editor.heroPbg == heroPbg) return BuildCompanionPreviewRecord(image, heroPbg, editor.draft, record);
    return BuildCompanionPreviewRecord(image, heroPbg, editor.DraftForHero(hero), record);
}

} // namespace lss::final_stand
