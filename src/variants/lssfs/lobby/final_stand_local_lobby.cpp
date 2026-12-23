#include "final_stand_local_lobby.h"

#include "../hero_selection/companion/final_stand_companion_hero_editor.h"
#include "../hero_selection/callbacks/final_stand_hero_callbacks.h"
#include "../wargear/final_stand_host_equipment.h"
#include "../hero_selection/host/final_stand_host_level_editor.h"
#include "../hero_selection/preview/final_stand_host_preview.h"
#include "controls/final_stand_lobby_callbacks.h"
#include "../loading/final_stand_loading_party.h"
#include "final_stand_local_lobby_view.h"
#include "../match/mission/final_stand_local_progression.h"
#include "../match/mission/final_stand_match_hud.h"
#include "../match/mission/final_stand_summon_portraits.h"
#include "../wargear/final_stand_wargear_icons.h"
#include "../match/host/final_stand_native_map_stage.h"
#include "../match/host/final_stand_open_admission.h"
#include "../match/host/final_stand_scenario_start.h"
#include "../wargear/final_stand_party_wargear.h"
#include "../runtime/final_stand_profile.h"
#include "../hero_selection/roster/final_stand_roster.h"
#include "../../../core/match/match_runtime.h"
#include "../../../core/model/rules/session_rules.h"
#include "../runtime/final_stand_settings.h"
#include "../../../core/model/heroes/blueprint_identity.h"
#include "../../../core/network/lobby_invite_link.h"
#include "../../../storage/config/lobby_invite_base_url.h"
#include "../../../ui/lobby/guest_lobby_projection.h"
#include "../../../ui/lobby/lobby_invite_ui_state.h"
#include "../../../adapters/dow2/network/lobby_invite_ipc_server.h"
#include "../../../adapters/dow2/network/online_compatibility_identity.h"
#include "../../../adapters/dow2/network/open_party_sync.h"
#include "../../../adapters/dow2/runtime/game_image/native_memory_guard.h"
#include "../../../adapters/dow2/ui/lobby/controls/companion_slot_controls.h"
#include "../../../adapters/dow2/ui/lobby/lobby_sync_controller.h"
#include "../../../adapters/dow2/ui/controls/movie_callback_payload.h"
#include "../../../adapters/dow2/ui/hero_selection/callbacks/native_hero_movie_callbacks.h"
#include "../../../adapters/dow2/ui/hero_selection/preview/native_last_stand_preview_paint.h"
#include "../../../adapters/dow2/ui/hero_selection/roster/native_hero_roster.h"
#include "../../../adapters/dow2/ui/wargear/native_last_stand_inventory.h"
#include "../../../adapters/dow2/ui/wargear/native_last_stand_wargear.h"
#include "../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include <stdio.h>
#include <string.h>
#include <wchar.h>

namespace lss::final_stand {
namespace {

using dow2::NativeLastStandLobbyMovie;

struct LobbyHostPresentation {
    dow2::NativeLastStandHostLoadout loadout;
    LocalHostMissionLoadout projected;
    unsigned level;
    unsigned rankHero;
    unsigned rankLevel;
    unsigned gearOwner;
    unsigned replacedCells;
    bool localGear;
    bool current;
};

struct PartyContext {
    bool valid = false;
    unsigned memberCount = 1u;
    bool isHost = true;
    bool isGuest = false;
    dow2::NativeLastStandPartySnapshot snapshot = {};
};

HostEditorVisit HostVisit(unsigned generation, const PartyContext& party) {
    const auto& snapshot = party.snapshot;
    return {generation, snapshot.localUidLo, snapshot.localUidHi,
            snapshot.partyUidLo, snapshot.partyUidHi, party.isGuest};
}

struct OpenStartPending {
    bool active = false;
    bool acked = false;
    bool mapApplied = false;
    bool matchLoadingStarted = false;
    unsigned expectedHumans = 0u;
    unsigned freezeGeneration = 0u;
    DWORD ackedAtMs = 0u;
    char scenarioKey[lss::ui::kLocalMatchMapKeyCapacity] = {};
    lss::open_sync::SyncSnapshotV3Payload v3 = {};
};

struct GuestOpenMatch {
    unsigned localGeneration;
    unsigned hostGeneration;
    unsigned hostUidLo;
    unsigned hostUidHi;
};

bool SameHostPreviewProfile(const FinalStandHostProfile& a, const FinalStandHostProfile& b) {
    if (a.mode != b.mode || a.level != b.level || a.hasGear != b.hasGear || !SameBlueprint(a.hero, b.hero))
        return false;
    if (!a.hasGear) return true;
    for (unsigned i = 0u; i < kFinalStandHostGearCells; ++i) {
        if (!SameBlueprint(a.desiredGear[i], b.desiredGear[i])) return false;
    }
    return true;
}

struct PeerRowOverlayCache {
    bool active = false;
    unsigned uidLo = 0u;
    unsigned uidHi = 0u;
    unsigned partyForm = 0u;
    unsigned level = 0u;
    bool gearEnabled = false;
    uint8_t heroIndex = 0xFFu;
    unsigned gearIds[dow2::kNativeLastStandGearCells] = {};
};

PartyContext ReadPartyContext(unsigned image) {
    PartyContext ctx = {};
    if (dow2::ReadNativeLastStandPartySnapshot(image, &ctx.snapshot) &&
        ctx.snapshot.serviceValid && ctx.snapshot.hasParty) {
        if (ctx.snapshot.memberCount >= 1u && ctx.snapshot.memberCount <= 3u) {
            ctx.valid = true;
            ctx.memberCount = ctx.snapshot.memberCount;
            ctx.isHost = ctx.snapshot.localIsHost;
            ctx.isGuest = !ctx.snapshot.localIsHost && ctx.snapshot.memberCount >= 2u;
        }
        return ctx;
    }
    unsigned size = 0u;
    if (dow2::ReadNativeLastStandPartySize(image, &size) && size == 1u) {
        ctx.valid = true;
        ctx.memberCount = 1u;
        ctx.isHost = true;
        ctx.isGuest = false;
    }
    return ctx;
}

bool SlotLevelItemLookup(unsigned level, unsigned* itemOut) {
    if (!itemOut || level == 0u || level > lss::ui::kSlotLevelMax) return false;
    *itemOut = level - 1u;
    return true;
}

const char* HeroBasename(const char* path) {
    return lss::BlueprintBasename(path);
}

bool BuildCompactPeerWargearIcons(uint8_t heroIndex, const lss::open_sync::PeerAiProfileEntry& entry,
                                  bool* enabledOut,
                                  char (&icons)[dow2::kNativeLastStandGearCells][kPartyGearIconCapacity],
                                  unsigned (&gearIds)[dow2::kNativeLastStandGearCells]) {
    if (enabledOut) *enabledOut = false;
    memset(icons, 0, sizeof(icons));
    memset(gearIds, 0, sizeof(gearIds));
    if (heroIndex >= AuthoredHeroCount() || !entry.valid || !entry.hasCells ||
        entry.gearCount > dow2::kNativeLastStandGearCells) {
        return true;
    }
    const unsigned wgCount = AuthoredWargearCount();
    for (unsigned i = 0u; i < entry.gearCount; ++i) {
        const unsigned id = entry.gear[i];
        const unsigned cell = entry.cells[i];
        if (!id || id > wgCount || cell >= dow2::kNativeLastStandGearCells || gearIds[cell] != 0u) {
            return true;
        }
        const char* bp = AuthoredWargearBlueprint(id - 1u);
        if (!bp || !ReadPartyGearIcon(heroIndex, bp, icons[cell])) {
            memset(icons, 0, sizeof(icons));
            memset(gearIds, 0, sizeof(gearIds));
            return false;
        }
        gearIds[cell] = id;
    }
    if (enabledOut) *enabledOut = true;
    return true;
}

bool SameHostSlotsSnapshot(const lss::open_sync::HostLobbySlotsSnapshot& a,
                           const lss::open_sync::HostLobbySlotsSnapshot& b) {
    if (a.valid != b.valid) return false;
    if (!a.valid) return true;
    return a.slots[0] == b.slots[0] && a.slots[1] == b.slots[1];
}

bool ProjectCustomLobbyCard(const FinalStandCompanionLoadout& loadout, bool ready,
                            lss::open_sync::HostLobbySlotEntry& out) {
    const int hero = FindAuthoredHero(loadout.hero);
    LocalCompanionEquipment equipment = {};
    if (hero < 0 || static_cast<unsigned>(hero) >= lss::open_sync::kMaxSyncedHeroCount ||
        loadout.level > lss::ui::kSlotLevelMax || !ProjectLocalCompanionEquipment(loadout, &equipment)) return false;

    lss::open_sync::HostLobbySlotEntry card = {};
    card.kind = LSS_SLOT_AI_CUSTOM;
    card.heroIndex = static_cast<uint8_t>(hero);
    card.level = static_cast<uint8_t>(loadout.level);
    card.hasCells = 1u;
    const unsigned wgCount = AuthoredWargearCount();
    for (unsigned cell = 0u; cell < kFinalStandCompanionGearCells; ++cell) {
        if (!equipment.cells[cell][0]) continue;
        const auto* item = FindAuthoredHeroWargear(static_cast<unsigned>(hero), equipment.cells[cell]);
        if (!item || item->blueprintIndex >= wgCount || item->blueprintIndex >= 0xFFFFu) return false;
        card.gear[card.gearCount] = static_cast<uint16_t>(item->blueprintIndex + 1u);
        card.cells[card.gearCount] = static_cast<uint8_t>(cell);
        ++card.gearCount;
    }
    card.customReady = ready;
    out = card;
    return true;
}

bool PeerProfilePayloadMatches(const lss::open_sync::PeerAiProfileSnapshot& a,
                               const lss::open_sync::PeerAiProfileSnapshot& b) {
    if (a.valid != b.valid || a.hasPaint != b.hasPaint || a.hasSelectedHero != b.hasSelectedHero) {
        return false;
    }
    if (a.hasSelectedHero && a.selectedHeroIndex != b.selectedHeroIndex) return false;
    if (a.hasPaint &&
        (a.paint.hero_id != b.paint.hero_id || strcmp(a.paint.chapter_key, b.paint.chapter_key) != 0 ||
         memcmp(&a.paint.palette, &b.paint.palette, sizeof(a.paint.palette)) != 0)) {
        return false;
    }
    if (a.valid) {
        for (unsigned i = 0u; i < lss::open_sync::kMaxSyncedHeroCount; ++i) {
            if (!(a.heroes[i] == b.heroes[i])) return false;
        }
    }
    return true;
}

unsigned FindRosterItemIndex(const lss::ui::HeroSelectionCopiedRow* roster, unsigned count,
                             const char* squad) {
    if (!roster || !squad) return count;
    for (unsigned i = 0u; i < count; ++i) {
        if (roster[i].pbg && SameBlueprint(roster[i].filename, squad)) return i;
    }
    return count;
}

class LocalLobby {
public:
    void Refresh(unsigned image, bool applyingLobbyChoice = false);
    void EditSlot(unsigned slot, bool level, void* form, const char* payload);
    void CopyLobbyLink(void* form, const char* payload);
    void EditCompanionPortrait(void* party, const char* payload);
    void HoverHostWargear(void* form, const char* payload);
    unsigned ResolveLobbyWargearHover(unsigned image, unsigned panel, unsigned row, unsigned cell,
                                      unsigned original) const;
    const FinalStandHostProfile* HostProfile(LssGlobalModeV1 mode, const char* hero) const;
    static int __cdecl CopyFrozen(LssSessionStateV1*, LssU32);

private:
    struct CopyLinkEval {
        lss::ui::LobbyCopyLinkVisibility vis = {};
        uint32_t lobbyId = 0u;
        bool isHost = false;
        int memberCount = 1;
    };

    bool LoadSettings();
    FinalStandSettingsStatus ReadOccupiedPartySettings();
    void ReleaseView();
    bool AttachView(unsigned image);
    LssGlobalModeV1 EffectiveHostMode(const PartyContext& party, bool aiReady) const;
    bool AutoPromoteOpenSlots(const PartyContext& party, LssGlobalModeV1 effectiveMode);
    void SyncLocalLobbyProfile(unsigned image, bool lobbyVisible, bool editing);
    void SyncHostLobbySlots(unsigned image, LssGlobalModeV1 effectiveMode);
    CopyLinkEval EvaluateCopyLink(unsigned image, const PartyContext& party,
                                  LssGlobalModeV1 hostEffectiveMode, bool modalEditorActive,
                                  bool hostPartyLocked, bool inMatch) const;
    void SyncCopyLinkAndRotation(unsigned image, const PartyContext& party,
                                 LssGlobalModeV1 effectiveMode, bool aiReady,
                                 bool lobbyVisible, bool pushUiState);
    bool Present(unsigned image, const PartyContext& party, bool soloReady, bool aiReady,
                 LssGlobalModeV1 mode, bool startEnabled);
    void PresentHostProfile(unsigned image, unsigned partyForm, LssGlobalModeV1 mode, bool repaint);
    void ApplyPeerRowOverlay(unsigned image, unsigned partyForm, unsigned rowIndex, bool enabled,
                             uint8_t heroIndex, unsigned level, bool gearEnabled,
                             const char (&icons)[dow2::kNativeLastStandGearCells][kPartyGearIconCapacity],
                             const unsigned (&gearIds)[dow2::kNativeLastStandGearCells]);
    void ClearAllPeerOverlays(unsigned image, unsigned partyForm);
    bool ReadHumanRowProfile(unsigned image, const PartyContext& party, unsigned row,
                             lss::open_sync::PeerAiProfileSnapshot* profile) const;
    void PresentHumanRow(unsigned image, unsigned partyForm, const PartyContext& party, unsigned row);
    void PresentHostPeerOverlays(unsigned image, unsigned partyForm, const PartyContext& party,
                                 LssGlobalModeV1 mode);
    void PresentGuestView(unsigned image, unsigned partyForm, const PartyContext& party,
                          const lss::open_sync::HostLobbySlotsSnapshot& hostSlots,
                          const lss::ui::GuestLobbyViewProjection& proj);
    void CloseHostWargearTooltip(unsigned image);
    bool HasLocalMap(unsigned image) const;
    bool CanStart(unsigned image, LssGlobalModeV1 mode) const;
    LssSlotKindV1 CompanionKind(unsigned slot) const;
    bool OccupiedCompanionSlot(unsigned memberCount, unsigned slot) const;
    const FinalStandCompanionLoadout* ReadyCompanion(unsigned slot) const;
    void Apply(unsigned image, const FinalStandSettings& candidate);
    bool BuildLocalPeerProfile(unsigned image, lss::open_sync::PeerAiProfileSnapshot* out) const;
    bool StartOpenMatch(unsigned image, const NativeLastStandLobbyMovie& lobby,
                        unsigned confirmedMode, const char* payload);
    void PollPendingOpenStart(unsigned image, bool lobbyVisible, const PartyContext& party);
    void SyncGuestOpenMatchArming(unsigned image, bool lobbyVisible, const PartyContext& party);
    void SyncNativeMapStaging(unsigned image, bool lobbyOpen, LssGlobalModeV1 hostEffectiveMode);
    void OnNativeMapDropdownSelected(unsigned image, const char* payload);
    void DisarmOpenRun(unsigned image, unsigned generation, bool rollbackHostAsync);

    static bool Observe(void*, LocalLobbyState*);
    static void InventoryOpened(unsigned image, const dow2::NativeLastStandInventoryView&);
    static bool ProjectHeroPreview(unsigned image, const dow2::NativeHeroMovieView&,
                                   const dow2::NativeLastStandHostLoadout&,
                                   dow2::NativeLastStandInventoryRecord*);
    static void SelectMode(void*, LssGlobalModeV1);
    static void SelectNativeMap(void*, const char* payload);
    static const FinalStandHostProfile* ReadHostProfile(void*, LssGlobalModeV1, const char* hero);
    static bool NativePreviewMatches(void*, const dow2::NativeHeroMovieView&, LssGlobalModeV1,
                                     unsigned heroPbg, const FinalStandHostProfile&);
    HostLevelEditorPorts HostEditorPorts();
    static bool CanSaveEditorSettings(void*);
    static HostProfileCommit CommitHostProfile(void*, const HostEditorVisit&, const FinalStandHostProfile*, unsigned);
    static bool CommitCompanionProfile(void*, unsigned slot, unsigned generation, const FinalStandCompanionSettings& edits,
                                       const FinalStandCompanionLoadout&);
    static bool Freeze(void*, const LocalStartSelection&, NativeLocalStartParty*);
    static bool StartOpen(void*, const NativeLastStandLobbyMovie&, unsigned confirmedMode,
                          const char* payload);
    static void Cancel(void*, unsigned);

    NativeLastStandLobbyMovie movie_ = {};
    unsigned viewGeneration_ = 0u;
    unsigned freezeGeneration_ = 0u;
    unsigned slotCallbacks_ = 0u;
    unsigned partyForm_ = 0u;
    unsigned hoverCallbackParty_ = 0u;
    unsigned portraitCallbackParty_ = 0u;
    unsigned lastGearOwner_ = 0u;
    unsigned hoveredWargear_ = 0u;
    LobbyHostPresentation displayedHost_ = {};
    dow2::NativeLastStandWargearTooltip hostTooltip_ = {};
    DWORD thread_ = 0u;
    LssGlobalModeV1 mode_ = LSS_MODE_VANILLA;
    FinalStandSettings settings_ = {};
    lss::ui::HeroSelectionCopiedRow startRoster_[dow2::kNativeHeroSelectorCapacity] = {};
    ReadyCompanionLoadout readyCompanions_[kFinalStandCompanionCount] = {};
    LssSessionStateV1 frozen_ = {};
    wchar_t settingsPath_[MAX_PATH] = {};
    PartyContext party_ = {};
    lss::dow2::LobbySyncState syncState_ = {};
    OpenStartPending pendingOpen_ = {};
    GuestOpenMatch armedGuest_ = {};
    bool soloReady_ = false;
    bool aiReady_ = false;
    bool configuredSolo_ = false;
    bool configuredAi_ = false;
    bool configuredGuest_ = false;
    unsigned lastAutoOpenMembers_ = 0u;
    LssGlobalModeV1 lastAutoOpenMode_ = LSS_MODE_VANILLA;
    bool retryOccupiedSettings_ = false;
    DWORD lastOccupiedSettingsAttempt_ = 0u;
    unsigned lastPublishedMode_ = 0xFFFFFFFFu;
    bool hasPublishedHostSlots_ = false;
    lss::open_sync::HostLobbySlotsSnapshot lastPublishedHostSlots_ = {};
    bool hasPublishedProfile_ = false;
    bool lastPublishedEditing_ = false;
    lss::open_sync::PeerAiProfileSnapshot lastPublishedProfile_ = {};
    unsigned localProfileRevision_ = 1u;
    unsigned cachedLocalPaintHeroPbg_ = 0u;
    lss::LocalHostPaint cachedLocalPaint_ = {};
    void* cachedLocalPaintLobby_ = nullptr;
    PeerRowOverlayCache peerOverlays_[3] = {};
    LssGlobalModeV1 guestMirroredMode_ = LSS_MODE_VANILLA;
    unsigned guestPartyForm_ = 0u;
    LssSlotKindV1 guestCardKinds_[2] = {LSS_SLOT_EMPTY, LSS_SLOT_EMPTY};
    bool guestCardSwapRows_ = false;
    lss::open_sync::HostLobbySlotsSnapshot guestCustomSlots_ = {};
    bool hasLastAiBlock_ = false;
    bool lastAiBlocked_ = false;
    lss::AiStartBlockReason lastAiBlockReason_ = lss::AiStartBlockReason::None;
    bool checkedInstall_ = false;
    bool localInstall_ = false;
    DWORD lastSettingsRead_ = 0;
    bool returningFromLocal_ = false;
    bool bound_ = false;
    struct ProjectedHeroPreview {
        bool valid = false;
        dow2::NativeHeroMovieView view = {};
        LssGlobalModeV1 mode = LSS_MODE_VANILLA;
        unsigned heroPbg = 0u;
        FinalStandHostProfile profile = {};
    };

    ProjectedHeroPreview lastProjectedHero_ = {};
    bool configured_ = false;
    bool available_ = false;
    bool observingInventoryOpen_ = false;
    bool observingHeroPreview_ = false;
    bool startEnabled_ = false;
    bool presenting_ = false;
    bool dirty_ = true;
    lss::ui::LobbyCopyLinkCopiedTracker copyLinkCopied_ = {};
    bool copyLinkTextPushed_ = false;
    bool copyLinkStatePushed_ = false;
    bool lastCopyLinkShow1_ = false;
    bool lastCopyLinkShow2_ = false;
    bool lastCopyLinkCopied1_ = false;
    bool lastCopyLinkCopied2_ = false;
    uint32_t lastCopyLinkLobbyId_ = 0u;
    unsigned lastCopyLinkMembers_ = 0u;
    unsigned lastNativeMapDropdown_ = 0u;
};

LocalLobby lobby;

unsigned GameImage() { return reinterpret_cast<unsigned>(GetModuleHandleW(nullptr)); }

template <unsigned Slot, bool Level>
void __fastcall SelectCompanion(void* form, void*, const char* payload) {
    lobby.EditSlot(Slot, Level, form, payload);
}

void __fastcall OnLocalHostWargearHover(void* form, void*, const char* payload) {
    lobby.HoverHostWargear(form, payload);
}

void __fastcall OnLocalCompanionPortrait(void* form, void*, const char* payload) {
    lobby.EditCompanionPortrait(form, payload);
}

void __fastcall OnLocalCopyLobbyLink(void* form, void*, const char* payload) {
    lobby.CopyLobbyLink(form, payload);
}

bool LocalLobby::LoadSettings() {
    if (checkedInstall_) {
        if (settings_.loadStatus != FinalStandSettingsStatus::IoFailed ||
            GetTickCount() - lastSettingsRead_ < 1000u) return localInstall_;
    } else {
        checkedInstall_ = true;
        const DWORD length = GetModuleFileNameW(nullptr, settingsPath_, ARRAYSIZE(settingsPath_));
        if (!length || length >= ARRAYSIZE(settingsPath_) || !HasLocalFinalStandMission(settingsPath_)) return false;
        constexpr wchar_t relative[] = L"LSSFS\\LSSFS.ini";
        wchar_t* leaf = wcsrchr(settingsPath_, L'\\');
        if (!leaf || static_cast<size_t>(leaf + 1 - settingsPath_) + ARRAYSIZE(relative) > ARRAYSIZE(settingsPath_))
            return false;
        wcscpy(leaf + 1, relative);
    }
    lastSettingsRead_ = GetTickCount();
    localInstall_ = LoadFinalStandSettings(settingsPath_, &settings_) != FinalStandSettingsStatus::IoFailed;
    return localInstall_;
}

void LocalLobby::ReleaseView() {
    CloseHostWargearTooltip(GameImage());
    if (bound_) LssFsClearLocalLobbyCallbacksV1(movie_.form, viewGeneration_);
    movie_ = {};
    mode_ = LSS_MODE_VANILLA;
    if (!pendingOpen_.active && !armedGuest_.localGeneration) frozen_ = {};
    slotCallbacks_ = 0u;
    partyForm_ = 0u;
    hoverCallbackParty_ = 0u;
    portraitCallbackParty_ = 0u;
    displayedHost_ = {};
    syncState_.Reset();
    configuredSolo_ = configuredAi_ = configuredGuest_ = false;
    lastAutoOpenMembers_ = 0u;
    lastAutoOpenMode_ = LSS_MODE_VANILLA;
    retryOccupiedSettings_ = false;
    lastPublishedMode_ = 0xFFFFFFFFu;
    hasPublishedHostSlots_ = false;
    lastPublishedHostSlots_ = {};
    hasPublishedProfile_ = false;
    lastPublishedEditing_ = false;
    lastPublishedProfile_ = {};
    cachedLocalPaintHeroPbg_ = 0u;
    cachedLocalPaint_ = {};
    cachedLocalPaintLobby_ = nullptr;
    lastProjectedHero_ = {};
    for (auto& p : peerOverlays_) p = {};
    guestMirroredMode_ = LSS_MODE_VANILLA;
    guestPartyForm_ = 0u;
    guestCardKinds_[0] = guestCardKinds_[1] = LSS_SLOT_EMPTY;
    guestCardSwapRows_ = false;
    guestCustomSlots_ = {};
    hasLastAiBlock_ = false;
    lastAiBlocked_ = false;
    lastAiBlockReason_ = lss::AiStartBlockReason::None;
    bound_ = configured_ = available_ = startEnabled_ = false;
    dirty_ = true;
    copyLinkCopied_.Reset();
    copyLinkTextPushed_ = false;
    copyLinkStatePushed_ = false;
    lastCopyLinkShow1_ = false;
    lastCopyLinkShow2_ = false;
    lastCopyLinkCopied1_ = false;
    lastCopyLinkCopied2_ = false;
    lastCopyLinkLobbyId_ = 0u;
    lastCopyLinkMembers_ = 0u;
    lastNativeMapDropdown_ = 0u;
}

bool LocalLobby::AttachView(unsigned image) {
    if (!bound_) {
        const LocalLobbyPorts ports = {
            this, &Observe, &SelectMode, {this, &CopyFrozen, &Freeze, nullptr, &Cancel},
            &StartOpen, &SelectNativeMap
        };
        if (!LssFsBindLocalLobbyCallbacksV2(movie_.form, viewGeneration_, &ports)) return false;
        bound_ = true;
    }

    static const struct { const char* name; dow2::NativeLastStandMovieCallback callback; } slots[] = {
        {"OnSelectAi1Kind", &SelectCompanion<0u, false>}, {"OnSelectAi2Kind", &SelectCompanion<1u, false>},
        {"OnSelectAi1Level", &SelectCompanion<0u, true>}, {"OnSelectAi2Level", &SelectCompanion<1u, true>},
        {"OnLssCopyLobbyLink", &OnLocalCopyLobbyLink}
    };
    while (slotCallbacks_ < ARRAYSIZE(slots)) {
        const auto& slot = slots[slotCallbacks_];
        if (!dow2::RegisterNativeLastStandLobbyCallback(image, movie_, slot.name, slot.callback)) return false;
        ++slotCallbacks_;
    }
    return true;
}

LssGlobalModeV1 LocalLobby::EffectiveHostMode(const PartyContext& party, bool aiReady) const {
    if (!party.valid || !party.isHost) return LSS_MODE_VANILLA;
    return lss::ui::ResolveHostModeOnGuestArrival(settings_.mode, party.memberCount, aiReady);
}

bool LocalLobby::AutoPromoteOpenSlots(const PartyContext& party, LssGlobalModeV1 effectiveMode) {
    if (!party.valid || !party.isHost || effectiveMode != LSS_MODE_AI) {
        lastAutoOpenMembers_ = party.valid ? party.memberCount : 0u;
        lastAutoOpenMode_ = effectiveMode;
        return false;
    }
    if (party.memberCount == lastAutoOpenMembers_ && lastAutoOpenMode_ == LSS_MODE_AI) return false;
    lastAutoOpenMembers_ = party.memberCount;
    lastAutoOpenMode_ = LSS_MODE_AI;
    const lss::ui::PromotedAiSlots promoted =
        lss::ui::ComputePromotedAiSlotsOnGuestArrival(
            party.memberCount, CompanionKind(0u), CompanionKind(1u));
    if (promoted.slot0_promoted) settings_.companions[0].kind = promoted.slot0;
    if (promoted.slot1_promoted) settings_.companions[1].kind = promoted.slot1;
    if (promoted.Changed()) dirty_ = true;
    return promoted.Changed();
}

bool WritableSettingsSnapshot(FinalStandSettingsStatus status) {
    return status == FinalStandSettingsStatus::Ok || status == FinalStandSettingsStatus::Missing;
}

FinalStandSettingsStatus LocalLobby::ReadOccupiedPartySettings() {
    // A future or malformed INI permits temporary choices for this session.
    if (!WritableSettingsSnapshot(settings_.loadStatus)) return settings_.loadStatus;
    FinalStandSettings current;
    const auto status = LoadFinalStandSettings(settingsPath_, &current);
    if (WritableSettingsSnapshot(status)) {
        settings_ = current;
        dirty_ = true;
    }
    return status;
}

bool LocalLobby::HasLocalMap(unsigned image) const {
    lss::ui::LocalMatchMapBorrowedKey map;
    dow2::BorrowNativeLastStandSelectedMap(image, reinterpret_cast<unsigned>(movie_.form),
                                           image + dow2::kLastStandLobbyVtableRva, &map);
    return map.status == lss::ui::LocalMatchMapKeyStatus::Ready &&
        dow2::FindNativeLastStandScenario(image, FindLocalScenarioKey(map.key));
}

bool LocalLobby::CanStart(unsigned image, LssGlobalModeV1 mode) const {
    if (frozen_.freeze_generation || pendingOpen_.active || LocalCompanionHeroEditorActive() ||
        !party_.valid || !party_.isHost || !HasLocalMap(image)) {
        return false;
    }
    if (mode == LSS_MODE_SOLO) return party_.memberCount == 1u;
    if (mode != LSS_MODE_AI) return false;

    lss::GuestModCompatStatus guestCompats[lss::open_sync::kMaxSyncedGuests] = {};
    bool guestEditing[lss::open_sync::kMaxSyncedGuests] = {};
    unsigned compatCount = 0u;
    if (party_.memberCount >= 2u) {
        lss::open_sync::QueryHostGuestModCompatList(guestCompats, guestEditing, &compatCount);
    }
    if (lss::ClassifyAiStartBlock(CompanionKind(0u), CompanionKind(1u), party_.memberCount,
                                  guestCompats, guestEditing, compatCount, nullptr) !=
        lss::AiStartBlockReason::None) {
        return false;
    }
    for (unsigned slot = 0u; slot < kFinalStandCompanionCount; ++slot) {
        if (CompanionKind(slot) == LSS_SLOT_AI_CUSTOM && !ReadyCompanion(slot)) return false;
    }
    return true;
}

LssSlotKindV1 LocalLobby::CompanionKind(unsigned slot) const {
    return settings_.companions[slot].kind;
}

bool LocalLobby::OccupiedCompanionSlot(unsigned memberCount, unsigned slot) const {
    if (memberCount == 3u) return true;
    if (memberCount != 2u) return false;
    // The first guest takes AI1 unless AI2 was the only OPEN seat.
    const unsigned guestSlot = CompanionKind(1u) == LSS_SLOT_OPEN && CompanionKind(0u) != LSS_SLOT_OPEN ? 1u : 0u;
    return slot == guestSlot;
}

const FinalStandCompanionLoadout* LocalLobby::ReadyCompanion(unsigned slot) const {
    if (CompanionKind(slot) != LSS_SLOT_AI_CUSTOM) return nullptr;
    const auto* profile = FindFinalStandCompanionLoadout(settings_, slot);
    LocalCompanionEquipment equipment;
    return profile && profile->hasGear && ProjectLocalCompanionEquipment(*profile, &equipment) ? profile : nullptr;
}

bool LocalLobby::BuildLocalPeerProfile(unsigned image, lss::open_sync::PeerAiProfileSnapshot* out) const {
    if (!out) return false;
    lss::open_sync::PeerAiProfileSnapshot prof = {};
    prof.valid = true;
    const unsigned heroCount = AuthoredHeroCount();
    const unsigned wgCount = AuthoredWargearCount();
    const auto clampLevel = [](unsigned lvl) -> unsigned {
        const unsigned maxLvl = AuthoredMaximumLevel();
        const unsigned bound = (maxLvl && maxLvl < lss::ui::kSlotLevelMax) ? maxLvl : lss::ui::kSlotLevelMax;
        if (lvl < 1u) return 1u;
        if (lvl > bound) return bound;
        return lvl;
    };
    const auto fillEntryFromEquipment =
        [&](unsigned heroIdx, unsigned level,
            const char (&equipped)[kFinalStandHostGearCells][kBlueprintPathCapacity],
            lss::open_sync::PeerAiProfileEntry* dst) {
            *dst = {};
            dst->valid = true;
            dst->level = clampLevel(level);
            dst->hasCells = true;
            dst->gearCount = 0u;
            for (unsigned cell = 0u; cell < kFinalStandHostGearCells; ++cell) {
                const char* bp = equipped[cell];
                if (!bp[0]) continue;
                const AuthoredWargear* item = FindAuthoredHeroWargear(heroIdx, bp);
                if (!item || item->blueprintIndex >= wgCount || item->blueprintIndex >= 0xFFFFu) {
                    continue;
                }
                dst->gear[dst->gearCount] = item->blueprintIndex + 1u;
                dst->cells[dst->gearCount] = cell;
                ++dst->gearCount;
            }
        };

    dow2::NativeLastStandHostLoadout nativeHost = {};
    LocalHostMissionLoadout nativeEq = {};
    int selectedHeroIdx = -1;
    const bool hasNative = dow2::ReadNativeLastStandHostLoadout(image, &nativeHost) &&
        CopyNativeHostEquipment(image, nativeHost, &nativeEq);
    if (hasNative) {
        const int heroIdx = FindAuthoredHero(nativeEq.squad);
        if (heroIdx >= 0 && static_cast<unsigned>(heroIdx) < heroCount &&
            static_cast<unsigned>(heroIdx) < lss::open_sync::kMaxSyncedHeroCount) {
            selectedHeroIdx = heroIdx;
        }
    }

    FinalStandHostProfile liveDraft = {};
    const bool hasLiveDraft = CopyActiveHostEditorProfile(LSS_MODE_AI, &liveDraft);
    const int liveHeroIdx = hasLiveDraft ? FindAuthoredHero(liveDraft.hero) : -1;
    if (liveHeroIdx >= 0 && static_cast<unsigned>(liveHeroIdx) < heroCount &&
        static_cast<unsigned>(liveHeroIdx) < lss::open_sync::kMaxSyncedHeroCount) {
        selectedHeroIdx = liveHeroIdx;
    }

    for (unsigned h = 0u; h < heroCount && h < lss::open_sync::kMaxSyncedHeroCount; ++h) {
        const char* heroBp = AuthoredHeroBlueprint(h);
        const FinalStandHostProfile* hp =
            (hasLiveDraft && static_cast<int>(h) == liveHeroIdx)
                ? &liveDraft
                : (heroBp ? FindFinalStandHostProfile(settings_, LSS_MODE_AI, heroBp) : nullptr);
        if (!hp) continue;
        if (hasNative && SameBlueprint(hp->hero, nativeEq.squad)) {
            LocalHostMissionLoadout projected = {};
            if (ProjectLocalHostEquipment(*hp, nativeEq, &projected)) {
                fillEntryFromEquipment(h, hp->level, projected.equipped, &prof.heroes[h]);
            } else {
                fillEntryFromEquipment(h, hp->level, hp->hasGear ? hp->desiredGear : nativeEq.equipped, &prof.heroes[h]);
            }
        } else {
            FinalStandCompanionLoadout comp = {};
            comp.level = clampLevel(hp->level);
            lstrcpynA(comp.hero, heroBp, ARRAYSIZE(comp.hero));
            comp.hasGear = hp->hasGear;
            if (hp->hasGear) memcpy(comp.desiredGear, hp->desiredGear, sizeof(comp.desiredGear));
            LocalCompanionEquipment eq = {};
            if (ProjectLocalCompanionEquipment(comp, &eq)) {
                fillEntryFromEquipment(h, comp.level, eq.cells, &prof.heroes[h]);
            } else if (hp->hasGear) {
                fillEntryFromEquipment(h, comp.level, hp->desiredGear, &prof.heroes[h]);
            } else {
                lss::open_sync::PeerAiProfileEntry& dst = prof.heroes[h];
                dst = {};
                dst.valid = true;
                dst.level = comp.level;
                dst.hasCells = false;
                dst.gearCount = 0u;
            }
        }
    }

    if (selectedHeroIdx >= 0) {
        const unsigned uh = static_cast<unsigned>(selectedHeroIdx);
        prof.hasSelectedHero = true;
        prof.selectedHeroIndex = static_cast<uint8_t>(uh);
        if (!prof.heroes[uh].valid) {
            unsigned nativeLevel = 1u;
            (void)dow2::ReadNativeLastStandHostLevel(image, nativeHost, &nativeLevel);
            FinalStandHostProfile nativeProf = {};
            nativeProf.mode = LSS_MODE_AI;
            lstrcpynA(nativeProf.hero, nativeEq.squad, ARRAYSIZE(nativeProf.hero));
            nativeProf.level = clampLevel(nativeLevel);
            nativeProf.hasGear = false;
            LocalHostMissionLoadout projected = {};
            if (ProjectLocalHostEquipment(nativeProf, nativeEq, &projected)) {
                fillEntryFromEquipment(uh, nativeProf.level, projected.equipped, &prof.heroes[uh]);
            } else {
                fillEntryFromEquipment(uh, nativeProf.level, nativeEq.equipped, &prof.heroes[uh]);
            }
        }
        if (hasNative && cachedLocalPaintHeroPbg_ == nativeHost.heroPbg &&
            SameBlueprint(nativeEq.squad, AuthoredHeroBlueprint(uh)) &&
            LssFrozenAiPaintKeySafeV1(cachedLocalPaint_.chapter_key)) {
            prof.hasPaint = true;
            prof.paint = cachedLocalPaint_;
            prof.paint.hero_id = static_cast<LssU32>(uh);
        }
    }
    *out = prof;
    return true;
}

void LocalLobby::SyncLocalLobbyProfile(unsigned image, bool lobbyVisible, bool editing) {
    if (lobbyVisible && !editing) {
        if (cachedLocalPaintLobby_ != movie_.form) {
            cachedLocalPaintLobby_ = movie_.form;
            cachedLocalPaintHeroPbg_ = 0u;
            cachedLocalPaint_ = {};
        }
        dow2::NativeLastStandHostLoadout host = {};
        lss::LocalHostPaint paint = {};
        if (dow2::ReadNativeLastStandHostLoadout(image, &host) &&
            dow2::ReadNativeLastStandHostPaintChapter(image, thread_, movie_, host, paint.chapter_key, &paint.palette) &&
            LssFrozenAiPaintKeySafeV1(paint.chapter_key)) {
            cachedLocalPaintHeroPbg_ = host.heroPbg;
            cachedLocalPaint_ = paint;
        } else {
            cachedLocalPaintHeroPbg_ = 0u;
            cachedLocalPaint_ = {};
        }
    }
    if (!party_.valid || party_.memberCount < 2u) {
        hasPublishedProfile_ = false;
        return;
    }
    lss::open_sync::PeerAiProfileSnapshot prof = {};
    if (!BuildLocalPeerProfile(image, &prof)) return;
    if (!hasPublishedProfile_ || lastPublishedEditing_ != editing ||
        !PeerProfilePayloadMatches(lastPublishedProfile_, prof)) {
        if (hasPublishedProfile_) ++localProfileRevision_;
        prof.revision = localProfileRevision_;
        lastPublishedProfile_ = prof;
        lastPublishedEditing_ = editing;
        hasPublishedProfile_ = true;
        lss::open_sync::SetOpenSyncLocalLobbyProfile(image, prof, editing);
    }
}

void LocalLobby::SyncHostLobbySlots(unsigned image, LssGlobalModeV1 effectiveMode) {
    if (!party_.valid || !party_.isHost) return;
    const unsigned wireMode = static_cast<unsigned>(effectiveMode);
    if (lastPublishedMode_ != wireMode) {
        lastPublishedMode_ = wireMode;
        lss::open_sync::SetOpenSyncHostLobbyMode(image, wireMode);
    }
    if (party_.memberCount < 2u || effectiveMode != LSS_MODE_AI) {
        hasPublishedHostSlots_ = false;
        lastPublishedHostSlots_ = {};
        return;
    }
    const lss::ui::PromotedAiSlots promoted = lss::ui::ComputePromotedAiSlotsOnGuestArrival(
        party_.memberCount, CompanionKind(0u), CompanionKind(1u));
    const LssSlotKindV1 effKinds[kFinalStandCompanionCount] = {promoted.slot0, promoted.slot1};
    lss::open_sync::HostLobbySlotsSnapshot hs = {};
    hs.valid = true;
    for (unsigned s = 0u; s < kFinalStandCompanionCount; ++s) {
        const auto k = effKinds[s];
        lss::open_sync::HostLobbySlotEntry& dst = hs.slots[s];
        dst.kind = static_cast<uint8_t>(k);
        dst.heroIndex = 0xFFu;
        if (k == LSS_SLOT_AI_RANDOM) {
            dst.level = static_cast<uint8_t>(settings_.companions[s].level);
        } else if (k == LSS_SLOT_AI_CUSTOM) {
            FinalStandCompanionLoadout draft = {};
            if (!frozen_.freeze_generation &&
                ReadLocalCompanionLobbyDraft(image, movie_, viewGeneration_, s, &draft) &&
                ProjectCustomLobbyCard(draft, false, dst)) continue;
            if (const auto* ready = ReadyCompanion(s))
                (void)ProjectCustomLobbyCard(*ready, true, dst);
        }
    }
    if (!hasPublishedHostSlots_ || !SameHostSlotsSnapshot(lastPublishedHostSlots_, hs)) {
        lastPublishedHostSlots_ = hs;
        hasPublishedHostSlots_ = true;
        lss::open_sync::SetOpenSyncHostLobbySlots(image, hs);
    }
}

LocalLobby::CopyLinkEval LocalLobby::EvaluateCopyLink(unsigned image, const PartyContext& party,
                                                      LssGlobalModeV1 hostEffectiveMode,
                                                      bool modalEditorActive,
                                                      bool hostPartyLocked, bool inMatch) const {
    CopyLinkEval out = {};
    out.isHost = party.valid && party.isHost;
    const bool isGuest = party.valid && party.isGuest;
    out.memberCount = party.valid ? static_cast<int>(party.memberCount) : 1;

    bool isAiMode = false;
    bool isSoloMode = false;
    bool isFinalStandMode = false;
    bool slot0Open = false;
    bool slot1Open = false;
    bool readinessOk = false;
    bool busyOrSearching = false;

    if (isGuest) {
        busyOrSearching = (frozen_.freeze_generation != 0u) ||
            (armedGuest_.localGeneration != 0u) || inMatch;
        unsigned hostMode = LSS_MODE_VANILLA;
        auto hostCompat = lss::GuestModCompatStatus::None;
        if (lss::open_sync::QueryGuestHostHelloMode(&hostMode, &hostCompat)) {
            if (hostCompat == lss::GuestModCompatStatus::Compatible) {
                isFinalStandMode = (hostMode == LSS_MODE_VANILLA);
                isAiMode = (hostMode == LSS_MODE_AI);
                isSoloMode = (hostMode == LSS_MODE_SOLO);
                if (isAiMode) {
                    lss::open_sync::HostLobbySlotsSnapshot hostSlots = {};
                    if (lss::open_sync::ReadOpenSyncRemoteHostLobbySlots(&hostSlots) &&
                        hostSlots.valid) {
                        slot0Open = (hostSlots.slots[0].kind == LSS_SLOT_OPEN);
                        slot1Open = (hostSlots.slots[1].kind == LSS_SLOT_OPEN);
                    }
                }
                if (network::IsOnlineCompatibilityIdentityActive() &&
                    (!isAiMode || FinalStandOpenAdmissionReady()) &&
                    lss::open_sync::QueryGuestHostInviteLobbyId(&out.lobbyId) &&
                    out.lobbyId != 0u) {
                    readinessOk = true;
                }
            }
        } else {
            isFinalStandMode = true;
            if (network::IsOnlineCompatibilityIdentityActive() &&
                lss_network::ReadNativeGuestInviteLobbyId(&out.lobbyId, image) &&
                out.lobbyId != 0u) {
                readinessOk = true;
            }
        }
    } else {
        isAiMode = (hostEffectiveMode == LSS_MODE_AI);
        isSoloMode = (hostEffectiveMode == LSS_MODE_SOLO);
        isFinalStandMode = (hostEffectiveMode == LSS_MODE_VANILLA);
        if (isAiMode) {
            if (party.valid && party.memberCount >= 2u) {
                const lss::ui::PromotedAiSlots promoted =
                    lss::ui::ComputePromotedAiSlotsOnGuestArrival(
                        party.memberCount, CompanionKind(0u), CompanionKind(1u));
                slot0Open = (promoted.slot0 == LSS_SLOT_OPEN);
                slot1Open = (promoted.slot1 == LSS_SLOT_OPEN);
            } else {
                slot0Open = (CompanionKind(0u) == LSS_SLOT_OPEN);
                slot1Open = (CompanionKind(1u) == LSS_SLOT_OPEN);
            }
        }
        busyOrSearching = (frozen_.freeze_generation != 0u) ||
            pendingOpen_.active || hostPartyLocked || inMatch;
        readinessOk =
            network::IsOnlineCompatibilityIdentityActive() &&
            (!isAiMode || FinalStandOpenAdmissionReady()) &&
            lss_network::ReadNativeHostInviteLobbyId(&out.lobbyId, image) &&
            out.lobbyId != 0u;
    }

    out.vis = lss::ui::ComputeLobbyCopyLinkVisibility(
        out.isHost, readinessOk, modalEditorActive, busyOrSearching,
        isAiMode, isSoloMode, isFinalStandMode, out.memberCount, slot0Open, slot1Open);
    return out;
}

void LocalLobby::SyncCopyLinkAndRotation(unsigned image, const PartyContext& party,
                                         LssGlobalModeV1 effectiveMode, bool aiReady,
                                         bool lobbyVisible, bool pushUiState) {
    if (!lobbyVisible) {
        copyLinkCopied_.Reset();
    }

    bool hostPartyLocked = false;
    bool inMatch = false;
    if (party.valid && party.isHost) {
        (void)lss_network::ReadNativeHostPartyLocked(&hostPartyLocked, image);
    }
    (void)lss_network::ReadNativeDow2InMatchFlag(image, &inMatch);

    const bool modalEditorActive = HostLevelEditorActive() || LocalCompanionHeroEditorActive();
    const CopyLinkEval eval = EvaluateCopyLink(
        image, party, effectiveMode, modalEditorActive, hostPartyLocked, inMatch);

    if (eval.lobbyId != lastCopyLinkLobbyId_ ||
        static_cast<unsigned>(eval.memberCount) != lastCopyLinkMembers_) {
        copyLinkCopied_.Reset();
        lastCopyLinkLobbyId_ = eval.lobbyId;
        lastCopyLinkMembers_ = static_cast<unsigned>(eval.memberCount);
    }

    if (pushUiState && lobbyVisible) {
        if (!copyLinkTextPushed_ && SetLocalLobbyCopyLinkText(image, movie_)) {
            copyLinkTextPushed_ = true;
        }
        const uint32_t now = GetTickCount();
        const bool copied1 = eval.vis.show1 && copyLinkCopied_.IsCopied(0u, now);
        const bool copied2 = eval.vis.show2 && copyLinkCopied_.IsCopied(1u, now);
        if (!copyLinkStatePushed_ || lastCopyLinkShow1_ != eval.vis.show1 ||
            lastCopyLinkShow2_ != eval.vis.show2 || lastCopyLinkCopied1_ != copied1 ||
            lastCopyLinkCopied2_ != copied2) {
            if (SetLocalLobbyCopyLinkState(
                    image, movie_, eval.vis.show1, eval.vis.show2, copied1, copied2)) {
                copyLinkStatePushed_ = true;
                lastCopyLinkShow1_ = eval.vis.show1;
                lastCopyLinkShow2_ = eval.vis.show2;
                lastCopyLinkCopied1_ = copied1;
                lastCopyLinkCopied2_ = copied2;
            }
        }
    }

    if (!eval.isHost) {
        return;
    }

    const lss::ui::EffectiveHostPauseState pauseState =
        lss::ui::ResolveEffectivePauseStateOnGuestArrival(
            settings_.mode, static_cast<unsigned>(eval.memberCount), aiReady,
            CompanionKind(0u), CompanionKind(1u));
    const bool localStart = pauseState.is_vanilla_or_fs_mode && (hostPartyLocked || inMatch);
    (void)lss::open_sync::EvaluateAndRotateSharedInviteLobby(
        pauseState.is_ai_mode, pauseState.is_solo_mode, pauseState.is_vanilla_or_fs_mode,
        eval.memberCount, pauseState.open_slot_count, localStart, image);

    const bool hostBusy =
        (frozen_.freeze_generation != 0u) || pendingOpen_.active || hostPartyLocked || inMatch;
    uint32_t shareableForGuest = 0u;
    if (eval.memberCount == 2 && !hostBusy &&
        network::IsOnlineCompatibilityIdentityActive() &&
        (!pauseState.is_ai_mode || FinalStandOpenAdmissionReady()) &&
        (pauseState.is_vanilla_or_fs_mode ||
         (pauseState.is_ai_mode && pauseState.open_slot_count >= 2))) {
        uint32_t liveLo32 = 0u;
        if (lss_network::ReadNativeHostInviteLobbyId(&liveLo32, image) && liveLo32 != 0u) {
            shareableForGuest = liveLo32;
        }
    }
    lss::open_sync::SetOpenSyncHostShareableInviteLobbyId(image, shareableForGuest);
}

void LocalLobby::PresentHostProfile(unsigned image, unsigned partyForm, LssGlobalModeV1 mode, bool repaint) {
    dow2::NativeLastStandHostLoadout host = {};
    const bool hasProfiles = mode != LSS_MODE_VANILLA && settings_.hostProfileCount;
    if (!partyForm || (hasProfiles && !dow2::ReadNativeLastStandHostLoadout(image, &host))) {
        CloseHostWargearTooltip(image);
        displayedHost_.rankHero = 0xFFFFFFFFu;
        displayedHost_.rankLevel = 0u;
        displayedHost_.current = false;
        return;
    }
    if (hasProfiles && hoverCallbackParty_ != partyForm &&
        dow2::RegisterNativeLastStandPartyCallback(image, partyForm, "OnLssFsLocalHostWargearHover",
                                                   &OnLocalHostWargearHover)) hoverCallbackParty_ = partyForm;
    // A native party refresh can replace the projected card after its receiver succeeds.
    const bool sameHost = !repaint && displayedHost_.current && host == displayedHost_.loadout;
    if (sameHost && (!displayedHost_.localGear ||
                     HostLevelEditorActive() || LocalCompanionHeroEditorActive() ||
                     IsLocalHostCardCurrent(image, partyForm, displayedHost_.gearOwner))) return;

    CloseHostWargearTooltip(image);
    displayedHost_.gearOwner = 0u;
    const FinalStandHostProfile* profile = nullptr;
    int hostHeroIdx = -1;
    if (hasProfiles) {
        const auto filename = dow2::ResolveNativeBlueprintFilename(image);
        char blueprint[kBlueprintPathCapacity];
        if (!filename || !dow2::CopyNativeHeroFilename(
                reinterpret_cast<unsigned>(filename(reinterpret_cast<void*>(host.heroPbg))),
                blueprint, sizeof(blueprint))) return;
        profile = FindFinalStandHostProfile(settings_, mode, blueprint);
        if (profile) hostHeroIdx = FindAuthoredHero(blueprint);
    }

    const unsigned level = profile ? profile->level : 0u;
    const bool levelShown = (!level && !displayedHost_.level) || ShowLocalHostLevel(image, partyForm, level);
    if (levelShown) displayedHost_.level = level;

    const unsigned rankHero =
        (profile && hostHeroIdx >= 0 && level >= 1u && level <= lss::ui::kSlotLevelMax)
        ? static_cast<unsigned>(hostHeroIdx)
        : 0xFFFFFFFFu;
    const unsigned rankLevel = (rankHero != 0xFFFFFFFFu) ? level : 0u;
    const bool rankShown =
        (!rankLevel && !displayedHost_.rankLevel) ||
        ShowPartyRowRank(image, partyForm, 0u, rankHero, rankLevel);
    if (rankShown) {
        displayedHost_.rankHero = rankHero;
        displayedHost_.rankLevel = rankLevel;
    }

    LocalHostMissionLoadout native, projected;
    const bool project = profile && CopyNativeHostEquipment(image, host, &native) &&
                         ProjectLocalHostEquipment(*profile, native, &projected);
    unsigned replacedCells = 0u;
    if (project) {
        for (unsigned cell = 0u; cell < dow2::kNativeLastStandGearCells; ++cell) {
            if (!SameBlueprint(native.equipped[cell], projected.equipped[cell])) replacedCells |= 1u << cell;
        }
    }
    const unsigned owner = project && lastGearOwner_ < UINT_MAX ? ++lastGearOwner_ : 0u;
    const bool gearShown = (!project && !displayedHost_.localGear) ||
        ((!project || owner) && ShowLocalHostWargear(image, partyForm, project ? &projected : nullptr,
                                                     owner, replacedCells));
    if (gearShown) {
        displayedHost_.localGear = project;
        displayedHost_.gearOwner = owner;
        displayedHost_.replacedCells = replacedCells;
        if (project) displayedHost_.projected = projected;
    }

    displayedHost_.loadout = host;
    displayedHost_.current = levelShown && rankShown && gearShown && (!profile || project);
}

void LocalLobby::ApplyPeerRowOverlay(unsigned image, unsigned partyForm, unsigned rowIndex, bool enabled,
                                     uint8_t heroIndex, unsigned level, bool gearEnabled,
                                     const char (&icons)[dow2::kNativeLastStandGearCells][kPartyGearIconCapacity],
                                     const unsigned (&gearIds)[dow2::kNativeLastStandGearCells]) {
    if (!partyForm || rowIndex >= 3u) return;
    PeerRowOverlayCache& cache = peerOverlays_[rowIndex];
    if (cache.partyForm == partyForm && cache.active == enabled &&
        (!enabled || (cache.level == level && cache.gearEnabled == gearEnabled && cache.heroIndex == heroIndex &&
                      memcmp(cache.gearIds, gearIds, sizeof(gearIds)) == 0))) {
        return;
    }
    const bool levelShown = ShowPartyRowLevel(image, partyForm, rowIndex, enabled ? level : 0u);
    const bool rankShown = (enabled && heroIndex == 0xFFu)
        ? true
        : ShowPartyRowRank(image, partyForm, rowIndex, enabled ? heroIndex : 0xFFu, enabled ? level : 0u);
    const bool gearShown = ShowPeerWargear(image, partyForm, rowIndex, enabled && gearEnabled, icons);
    if (!levelShown || !rankShown || !gearShown) {
        // Either part can already show the new player while the other still shows the previous one.
        cache = {};
        return;
    }
    cache.active = enabled;
    cache.partyForm = partyForm;
    if (enabled) {
        cache.level = level;
        cache.gearEnabled = gearEnabled;
        cache.heroIndex = heroIndex;
        memcpy(cache.gearIds, gearIds, sizeof(gearIds));
    }
}

void LocalLobby::ClearAllPeerOverlays(unsigned image, unsigned partyForm) {
    char emptyIcons[dow2::kNativeLastStandGearCells][kPartyGearIconCapacity] = {};
    unsigned emptyIds[dow2::kNativeLastStandGearCells] = {};
    for (unsigned r = 0u; r < 3u; ++r) {
        ApplyPeerRowOverlay(image, partyForm, r, false, 0xFFu, 0u, false, emptyIcons, emptyIds);
    }
}

bool LocalLobby::ReadHumanRowProfile(unsigned image, const PartyContext& party, unsigned row,
                                    lss::open_sync::PeerAiProfileSnapshot* profile) const {
    if (!profile || !party.valid || row >= party.memberCount || row >= ARRAYSIZE(party.snapshot.members)) return false;
    const auto& member = party.snapshot.members[row];
    if (!lss::open_sync::IsValidAccountUid(member.uidLo, member.uidHi)) return false;
    const bool local = member.uidLo == party.snapshot.localUidLo && member.uidHi == party.snapshot.localUidHi;
    const bool read = local ? BuildLocalPeerProfile(image, profile)
        : lss::open_sync::ReadOpenSyncRemoteLobbyProfileByUid(member.uidLo, member.uidHi, profile);
    return read && profile->valid && profile->hasSelectedHero && profile->selectedHeroIndex < AuthoredHeroCount() &&
           profile->selectedHeroIndex < ARRAYSIZE(profile->heroes) && profile->heroes[profile->selectedHeroIndex].valid;
}

void LocalLobby::PresentHumanRow(unsigned image, unsigned partyForm, const PartyContext& party, unsigned row) {
    const auto& member = party.snapshot.members[row];
    auto& cache = peerOverlays_[row];
    if (cache.uidLo != member.uidLo || cache.uidHi != member.uidHi) cache = {};
    lss::open_sync::PeerAiProfileSnapshot profile = {};
    char icons[dow2::kNativeLastStandGearCells][kPartyGearIconCapacity] = {};
    unsigned ids[dow2::kNativeLastStandGearCells] = {};
    bool gearEnabled = false;
    const bool present = ReadHumanRowProfile(image, party, row, &profile);
    unsigned level = 0u;
    if (present) {
        const auto& hero = profile.heroes[profile.selectedHeroIndex];
        level = hero.level <= lss::ui::kSlotLevelMax ? hero.level : 0u;
        BuildCompactPeerWargearIcons(profile.selectedHeroIndex, hero, &gearEnabled, icons, ids);
    }
    ApplyPeerRowOverlay(image, partyForm, row, present, present ? profile.selectedHeroIndex : 0xFFu, level,
                        gearEnabled, icons, ids);
    cache.uidLo = member.uidLo;
    cache.uidHi = member.uidHi;
}

void LocalLobby::PresentHostPeerOverlays(unsigned image, unsigned partyForm, const PartyContext& party,
                                         LssGlobalModeV1 mode) {
    char emptyIcons[dow2::kNativeLastStandGearCells][kPartyGearIconCapacity] = {};
    unsigned emptyIds[dow2::kNativeLastStandGearCells] = {};
    // Row 0 is handled by PresentHostProfile on Host.
    if (peerOverlays_[0].active) {
        ApplyPeerRowOverlay(image, partyForm, 0u, false, 0xFFu, 0u, false, emptyIcons, emptyIds);
    }
    if (!partyForm || mode != LSS_MODE_AI || !party.valid || party.memberCount < 2u) {
        ApplyPeerRowOverlay(image, partyForm, 1u, false, 0xFFu, 0u, false, emptyIcons, emptyIds);
        ApplyPeerRowOverlay(image, partyForm, 2u, false, 0xFFu, 0u, false, emptyIcons, emptyIds);
        return;
    }
    for (unsigned row = 1u; row < 3u; ++row) {
        if (row < party.memberCount) PresentHumanRow(image, partyForm, party, row);
        else ApplyPeerRowOverlay(image, partyForm, row, false, 0xFFu, 0u, false, emptyIcons, emptyIds);
    }
}

void LocalLobby::PresentGuestView(unsigned image, unsigned partyForm, const PartyContext& party,
                                  const lss::open_sync::HostLobbySlotsSnapshot& hostSlots,
                                  const lss::ui::GuestLobbyViewProjection& proj) {
    wchar_t guestTip[256] = {};
    (void)CopyGuestStartTooltip(image, guestTip, ARRAYSIZE(guestTip));
    const bool levelPopulated[2] = {configured_, configured_};
    (void)dow2::ApplyGuestLobbyMirror(
        image, movie_, proj, configured_, configured_, viewGeneration_, guestTip,
        levelPopulated, &SlotLevelItemLookup, syncState_);

    guestMirroredMode_ = static_cast<LssGlobalModeV1>(proj.desiredMode);

    if (!partyForm) {
        guestPartyForm_ = 0u;
        return;
    }
    char emptyIcons[dow2::kNativeLastStandGearCells][kPartyGearIconCapacity] = {};
    unsigned emptyIds[dow2::kNativeLastStandGearCells] = {};
    if (proj.desiredMode != LSS_MODE_AI) {
        if (guestPartyForm_ == partyForm &&
            ShowLocalLobbyParty(image, partyForm, LSS_MODE_VANILLA, LSS_SLOT_EMPTY, LSS_SLOT_EMPTY, false)) {
            guestPartyForm_ = 0u;
        }
        ClearAllPeerOverlays(image, partyForm);
        return;
    }

    const LssSlotKindV1 row1Kind = proj.swapRows
        ? LSS_SLOT_OPEN : lss::ui::SlotKindFromItem(proj.slotItems[0]);
    const LssSlotKindV1 row2Kind = proj.swapRows
        ? lss::ui::SlotKindFromItem(proj.slotItems[0]) : lss::ui::SlotKindFromItem(proj.slotItems[1]);
    const bool partyChanged = (guestPartyForm_ != partyForm ||
        guestCardKinds_[0] != row1Kind || guestCardKinds_[1] != row2Kind ||
        guestCardSwapRows_ != proj.swapRows ||
        !SameHostSlotsSnapshot(guestCustomSlots_, hostSlots));
    if (partyChanged) {
        if (ShowLocalLobbyParty(image, partyForm, LSS_MODE_AI, row1Kind, row2Kind, proj.swapRows)) {
            bool cardsShown = true;
            for (unsigned s = 0u; s < kFinalStandCompanionCount; ++s) {
                const LssSlotKindV1 srcKind = lss::ui::SlotKindFromItem(proj.slotItems[s]);
                const unsigned displaySlot = proj.swapRows ? (1u - s) : s;
                if (srcKind != LSS_SLOT_AI_CUSTOM) continue;
                if (!hostSlots.valid || !ShowGuestCustomCompanion(image, partyForm, displaySlot, hostSlots.slots[s]))
                    cardsShown = false;
            }
            guestPartyForm_ = partyForm;
            guestCardKinds_[0] = row1Kind;
            guestCardKinds_[1] = row2Kind;
            guestCardSwapRows_ = proj.swapRows;
            // A receiver can reject a row while its native clips are being rebuilt.
            // Retry this snapshot on the next refresh and enable hover after it is visible.
            guestCustomSlots_ = cardsShown ? hostSlots : lss::open_sync::HostLobbySlotsSnapshot{};
            for (auto& p : peerOverlays_) p = {};
        }
    }

    PresentHumanRow(image, partyForm, party, 0u);
    for (unsigned rowIndex = 1u; rowIndex < 3u; ++rowIndex) {
        const LssSlotKindV1 rowKind = (rowIndex == 1u) ? row1Kind : row2Kind;
        if (rowIndex < party.memberCount) {
            PresentHumanRow(image, partyForm, party, rowIndex);
        } else if (rowKind == LSS_SLOT_AI_RANDOM || rowKind == LSS_SLOT_AI_CUSTOM) {
            const unsigned logicalSlot = (rowIndex == 1u) ? 0u : (proj.swapRows ? 0u : 1u);
            const unsigned aiLevel = (logicalSlot < 2u) ? proj.slotLevels[logicalSlot] : 0u;
            ApplyPeerRowOverlay(image, partyForm, rowIndex, true, 0xFFu, aiLevel, false, emptyIcons, emptyIds);
        } else {
            ApplyPeerRowOverlay(image, partyForm, rowIndex, false, 0xFFu, 0u, false, emptyIcons, emptyIds);
        }
    }
}

void LocalLobby::CloseHostWargearTooltip(unsigned image) {
    hoveredWargear_ = 0u;
    if (hostTooltip_.manager) dow2::HideNativeLastStandWargearTooltip(image, &hostTooltip_);
}

void LocalLobby::HoverHostWargear(void* form, const char* payload) {
    const auto& shown = displayedHost_;
    if (presenting_ || dirty_ || !available_ || !party_.isHost || !shown.current || !shown.gearOwner ||
        mode_ == LSS_MODE_VANILLA || frozen_.freeze_generation || GetCurrentThreadId() != thread_ ||
        !partyForm_ || hoverCallbackParty_ != partyForm_ || reinterpret_cast<unsigned>(form) != partyForm_) return;

    char data[sizeof("4294967295;6;1")];
    const char* cursor = data;
    unsigned owner = 0u, cell = 0u, show = 0u;
    if (!dow2::CopyNativeMoviePayload(payload, data, ARRAYSIZE(data)) ||
        !lss::ui::ReadMovieCallbackUnsigned(cursor, &owner, true) || owner != shown.gearOwner ||
        !lss::ui::ReadMovieCallbackUnsigned(cursor, &cell, true) || cell >= dow2::kNativeLastStandGearCells ||
        !lss::ui::ReadMovieCallbackUnsigned(cursor, &show, false) || show > 1u ||
        !(shown.replacedCells & (1u << cell))) return;

    const unsigned image = GameImage();
    if (!show) {
        if (hoveredWargear_ == cell + 1u) CloseHostWargearTooltip(image);
        return;
    }
    if (hoveredWargear_ == cell + 1u) return;
    CloseHostWargearTooltip(image);
    dow2::NativeLastStandHostLoadout current;
    const PartyContext liveParty = ReadPartyContext(image);
    if (dow2::ReadCurrentNativeLastStandPartyForm(image) != partyForm_ || !liveParty.valid || !liveParty.isHost ||
        !dow2::ReadNativeLastStandHostLoadout(image, &current) || !(current == shown.loadout)) return;
    const int hero = FindAuthoredHero(shown.projected.squad);
    const char* blueprint = shown.projected.equipped[cell];
    const auto* item = hero >= 0 && *blueprint ? FindAuthoredHeroWargear(static_cast<unsigned>(hero), blueprint) : nullptr;
    if (!item) return;
    const unsigned pbg = item->minimumLevel ?
        dow2::FindNativeLastStandEquippedWargear(image, current.heroPbg, item->isDefault ? 0u : item->minimumLevel,
                                                blueprint) :
        FindLocalHostPrestigeItem(image, current.heroPbg, shown.projected, blueprint);
    if (pbg && dow2::ShowNativeLastStandInventoryWargearTooltip(image, pbg, false, 0u, &hostTooltip_))
        hoveredWargear_ = cell + 1u;
}

bool LocalLobby::Present(unsigned image, const PartyContext& party, bool soloReady, bool aiReady,
                         LssGlobalModeV1 mode, bool startEnabled) {
    if (configuredGuest_ && !party.isGuest && syncState_.guestLobbySuppressed) {
        const unsigned slotItems[2] = {
            lss::ui::SlotItemFromKind(CompanionKind(0u)),
            lss::ui::SlotItemFromKind(CompanionKind(1u)),
        };
        const bool slotPopulated[2] = {true, true};
        const unsigned slotLevels[2] = {
            (CompanionKind(0u) == LSS_SLOT_AI_CUSTOM && ReadyCompanion(0u)) ? ReadyCompanion(0u)->level - 1u
                                                                             : settings_.companions[0].level - 1u,
            (CompanionKind(1u) == LSS_SLOT_AI_CUSTOM && ReadyCompanion(1u)) ? ReadyCompanion(1u)->level - 1u
                                                                             : settings_.companions[1].level - 1u,
        };
        const bool levelPopulated[2] = {true, true};
        if (!dow2::RestoreHostLobbyFromGuestMirror(
            image, movie_, static_cast<unsigned>(mode), slotItems, slotPopulated, slotLevels,
            levelPopulated, syncState_)) {
            dirty_ = true;
            return false;
        }
        guestMirroredMode_ = LSS_MODE_VANILLA;
        guestPartyForm_ = 0u;
    }

    if (!configured_ || party.valid != available_ || soloReady != configuredSolo_ ||
        aiReady != configuredAi_ || party.isGuest != configuredGuest_) {
        configured_ = ConfigureLocalLobbyView(image, movie_, soloReady, aiReady, party.isGuest);
        if (!configured_) return false;
        available_ = party.valid;
        configuredSolo_ = soloReady;
        configuredAi_ = aiReady;
        configuredGuest_ = party.isGuest;
        syncState_.ResetGuestMirrorOnly();
        hasLastAiBlock_ = false;
        dirty_ = true;
    }

    if (party.isGuest) {
        unsigned hostMode = LSS_MODE_VANILLA;
        auto hostCompat = lss::GuestModCompatStatus::None;
        lss::open_sync::HostLobbySlotsSnapshot hostSlots = {};
        lss::ui::GuestLobbyViewInput guestInput = {};
        guestInput.isGuest = true;
        guestInput.memberCount = party.memberCount;
        if (lss::open_sync::QueryGuestHostHelloMode(&hostMode, &hostCompat) &&
            hostCompat == lss::GuestModCompatStatus::Compatible) {
            guestInput.hostCompat = true;
            guestInput.hostGlobalMode = hostMode;
            if (hostMode == LSS_MODE_AI &&
                lss::open_sync::ReadOpenSyncRemoteHostLobbySlots(&hostSlots) && hostSlots.valid) {
                guestInput.hostSlotsValid = true;
                for (unsigned s = 0u; s < 2u; ++s) {
                    const auto& src = hostSlots.slots[s];
                    auto& dst = guestInput.hostSlots[s];
                    dst.kind = src.kind;
                    dst.level = src.level;
                    dst.heroIndex = src.heroIndex;
                    dst.customReady = (src.customReady != 0u);
                    dst.gearCount = src.gearCount;
                    dst.hasCells = (src.hasCells != 0u);
                    for (unsigned k = 0u; k < LSS_FROZEN_HOST_GEAR_MAX; ++k) {
                        dst.gear[k] = src.gear[k];
                        dst.cells[k] = src.cells[k];
                    }
                }
            }
        }
        const auto proj = lss::ui::ProjectGuestLobbyView(guestInput);
        const unsigned partyForm = dow2::ReadCurrentNativeLastStandPartyForm(image);
        if (partyForm != partyForm_) {
            CloseHostWargearTooltip(image);
            if (!partyForm) hoverCallbackParty_ = 0u;
        }
        PresentGuestView(image, partyForm, party, hostSlots, proj);
        partyForm_ = partyForm;
        mode_ = LSS_MODE_VANILLA;
        startEnabled_ = false;
        dirty_ = false;
        return true;
    }

    const unsigned item0 = (mode == LSS_MODE_AI) ? lss::ui::SlotItemFromKind(CompanionKind(0u)) : 0u;
    const unsigned item1 = (mode == LSS_MODE_AI) ? lss::ui::SlotItemFromKind(CompanionKind(1u)) : 0u;
    const unsigned layoutMembers = (mode == LSS_MODE_AI && party.valid) ? party.memberCount : 1u;
    const auto layout = lss::ui::ComputePartySlotLayout(layoutMembers, true, item0, item1);
    const unsigned g0Lo = (party.valid && party.memberCount >= 2u) ? party.snapshot.members[1].uidLo : 0u;
    const unsigned g0Hi = (party.valid && party.memberCount >= 2u) ? party.snapshot.members[1].uidHi : 0u;
    const bool layoutUpdated = dow2::ApplyHostPartySlotLayout(
        image, movie_, layoutMembers, item0, item1, g0Lo, g0Hi, viewGeneration_, syncState_);

    if (mode == LSS_MODE_AI && party.valid) {
        lss::GuestModCompatStatus guestCompats[lss::open_sync::kMaxSyncedGuests] = {};
        bool guestEditing[lss::open_sync::kMaxSyncedGuests] = {};
        unsigned compatCount = 0u;
        if (party.memberCount >= 2u) {
            lss::open_sync::QueryHostGuestModCompatList(guestCompats, guestEditing, &compatCount);
        }
        const auto reason = lss::ClassifyAiStartBlock(
            CompanionKind(0u), CompanionKind(1u), party.memberCount,
            guestCompats, guestEditing, compatCount, nullptr);
        const bool blocked = (reason != lss::AiStartBlockReason::None);
        if (!hasLastAiBlock_ || lastAiBlocked_ != blocked || lastAiBlockReason_ != reason) {
            if (SetLocalLobbyAiBlocked(image, movie_, blocked, reason)) {
                hasLastAiBlock_ = true;
                lastAiBlocked_ = blocked;
                lastAiBlockReason_ = reason;
            }
        }
    } else if (!hasLastAiBlock_ || lastAiBlocked_ || lastAiBlockReason_ != lss::AiStartBlockReason::None) {
        if (SetLocalLobbyAiBlocked(image, movie_, false, lss::AiStartBlockReason::None)) {
            hasLastAiBlock_ = true;
            lastAiBlocked_ = false;
            lastAiBlockReason_ = lss::AiStartBlockReason::None;
        }
    }

    const bool repaint = dirty_ || mode != mode_ || layoutUpdated;
    if (repaint) {
        if (!ShowLocalLobbyMode(image, movie_, mode)) return false;
        if (mode == LSS_MODE_AI) {
            for (unsigned slot = 0u; slot < kFinalStandCompanionCount; ++slot) {
                const auto& selection = settings_.companions[slot];
                const auto kind = CompanionKind(slot);
                const auto* ready = ReadyCompanion(slot);
                const unsigned level = kind == LSS_SLOT_AI_CUSTOM ? (ready ? ready->level : 0u) : selection.level;
                if (!ShowLocalLobbySlot(image, movie_, slot, kind, level)) return false;
            }
        }
    }
    const unsigned partyForm = dow2::ReadCurrentNativeLastStandPartyForm(image);
    if (partyForm != partyForm_) {
        CloseHostWargearTooltip(image);
        if (!partyForm) hoverCallbackParty_ = 0u;
    }
    const bool projectsParty = mode != LSS_MODE_VANILLA || mode_ != LSS_MODE_VANILLA;
    if (projectsParty && (repaint || partyForm != partyForm_)) {
        if (mode == LSS_MODE_AI && portraitCallbackParty_ != partyForm) {
            if (!dow2::RegisterNativeLastStandPartyCallback(image, partyForm, "OnLssFsEditCompanion",
                                                           &OnLocalCompanionPortrait)) return false;
            portraitCallbackParty_ = partyForm;
        }
        const LssSlotKindV1 row1Kind = layout.swapRows ? LSS_SLOT_OPEN : CompanionKind(0u);
        const LssSlotKindV1 row2Kind = layout.swapRows ? CompanionKind(0u) : CompanionKind(1u);
        if (!ShowLocalLobbyParty(image, partyForm, mode, row1Kind, row2Kind, layout.swapRows)) return false;
        if (mode == LSS_MODE_AI) {
            for (unsigned slot = 0u; slot < kFinalStandCompanionCount; ++slot) {
                const unsigned displaySlot = layout.swapRows ? (1u - slot) : slot;
                if (CompanionKind(slot) == LSS_SLOT_AI_CUSTOM &&
                    !ShowLocalCustomCompanion(image, partyForm, displaySlot, ReadyCompanion(slot))) return false;
            }
        }
        for (auto& p : peerOverlays_) p = {};
    }
    PresentHostPeerOverlays(image, partyForm, party, mode);
    PresentHostProfile(image, partyForm, mode, repaint || partyForm != partyForm_);

    if (mode != LSS_MODE_VANILLA && (repaint || startEnabled != startEnabled_) &&
        !SetLocalLobbyStartEnabled(image, movie_, startEnabled)) return false;
    partyForm_ = partyForm;
    mode_ = mode;
    startEnabled_ = startEnabled;
    dirty_ = false;
    return true;
}

void LocalLobby::Refresh(unsigned image, bool applyingLobbyChoice) {
    if (presenting_ || (thread_ && GetCurrentThreadId() != thread_)) return;
    if (!LoadSettings()) return;
    (void)EnsureFinalStandSummonPortraits(image);
    (void)EnsureFinalStandWargearIcons(image);
    if (!thread_) thread_ = GetCurrentThreadId();
    if (!observingHeroPreview_)
        observingHeroPreview_ = dow2::ObserveNativeLastStandHeroEquipment(image, thread_, &ProjectHeroPreview);
    if (returningFromLocal_ && dow2::IsNativeMainMenuVisible(image)) {
        returningFromLocal_ = !dow2::ResetNativeLastStandMapForActivation(image);
    }

    party_ = ReadPartyContext(image);
    NativeLastStandLobbyMovie current = {};
    const bool lobbyOpen = dow2::ReadCurrentNativeLastStandLobbyMovie(image, &current);
    bool lobbyVisible = false;
    if (lobbyOpen) {
        unsigned char vis = 0u;
        lobbyVisible = !current.movie ||
            (dow2::native_memory::ReadU8(current.movie + 0x1Cu, &vis) && vis == 1u);
    }

    PollPendingOpenStart(image, lobbyOpen && lobbyVisible, party_);
    SyncGuestOpenMatchArming(image, lobbyOpen && lobbyVisible, party_);

    if (!lobbyOpen) {
        LssGlobalModeV1 closedHostMode = LSS_MODE_VANILLA;
        if (party_.valid && party_.isHost) {
            aiReady_ = (party_.memberCount == 1u) || FinalStandOpenAdmissionReady();
            closedHostMode = EffectiveHostMode(party_, aiReady_);
            SyncHostLobbySlots(image, closedHostMode);
            SyncCopyLinkAndRotation(image, party_, closedHostMode, aiReady_, false, false);
        }
        SyncNativeMapStaging(image, false, closedHostMode);
        RefreshLocalCompanionHeroEditor(false, viewGeneration_);
        if (movie_.form) {
            if (hasPublishedProfile_ && lastPublishedEditing_) SyncLocalLobbyProfile(image, false, false);
            ReleaseView();
        }
        RefreshHostLevelEditor(image, LSS_MODE_VANILLA, HostEditorPorts());
        return;
    }

    if (current != movie_) {
        if (!pendingOpen_.active && !armedGuest_.localGeneration) {
            ClearLocalLoadingParty();
            ClearLocalHostCombatLevel();
        }
        ReleaseView();
        movie_ = current;
        ++viewGeneration_;
    }

    soloReady_ = party_.valid && party_.isHost && party_.memberCount == 1u;
    aiReady_ = party_.valid && party_.isHost &&
        (party_.memberCount == 1u || FinalStandOpenAdmissionReady());

    const bool modalEditorActive = HostLevelEditorActive() || LocalCompanionHeroEditorActive();
    const bool occupied = party_.valid && party_.isHost && party_.memberCount >= 2u && !frozen_.freeze_generation;
    bool canSaveOccupied = false;
    if (!occupied) retryOccupiedSettings_ = false;
    if (occupied && !applyingLobbyChoice && !modalEditorActive &&
        (party_.memberCount != lastAutoOpenMembers_ ||
         (aiReady_ && (settings_.mode == LSS_MODE_AI || settings_.mode == LSS_MODE_SOLO) &&
          lastAutoOpenMode_ != LSS_MODE_AI) ||
         (retryOccupiedSettings_ && GetTickCount() - lastOccupiedSettingsAttempt_ >= 1000u))) {
        lastOccupiedSettingsAttempt_ = GetTickCount();
        const auto status = ReadOccupiedPartySettings();
        canSaveOccupied = WritableSettingsSnapshot(status);
        retryOccupiedSettings_ = status == FinalStandSettingsStatus::IoFailed;
        lastAutoOpenMembers_ = 0u;
    }
    const LssGlobalModeV1 postArrivalMode =
        party_.isGuest ? LSS_MODE_VANILLA : EffectiveHostMode(party_, aiReady_);
    const LssGlobalModeV1 mode =
        (!party_.isGuest && modalEditorActive && party_.valid && party_.isHost)
            ? mode_
            : postArrivalMode;
    bool adoptedSoloToAi = false;
    if (occupied && !modalEditorActive && aiReady_ && settings_.mode == LSS_MODE_SOLO && mode == LSS_MODE_AI) {
        settings_.mode = LSS_MODE_AI;
        dirty_ = true;
        adoptedSoloToAi = true;
    }
    if (party_.valid && !frozen_.freeze_generation && !LocalCompanionHeroEditorActive())
        ObserveFinalStandHostPaintReady(image, current, viewGeneration_);

    if (party_.isHost && party_.valid && !frozen_.freeze_generation && !modalEditorActive) {
        const bool promoted = AutoPromoteOpenSlots(party_, mode);
        if ((promoted || adoptedSoloToAi) && canSaveOccupied)
            retryOccupiedSettings_ = SaveFinalStandSettings(settingsPath_, settings_) == FinalStandSettingsStatus::IoFailed;
    }

    presenting_ = true;
    const bool presented = AttachView(image) &&
        Present(image, party_, soloReady_, aiReady_, mode, mode != LSS_MODE_VANILLA && CanStart(image, mode));
    presenting_ = false;
    SyncNativeMapStaging(image, true, mode);

    const LssGlobalModeV1 editorMode = (presented && party_.valid && !frozen_.freeze_generation)
        ? (party_.isGuest ? (guestMirroredMode_ == LSS_MODE_AI ? LSS_MODE_AI : LSS_MODE_VANILLA) : mode_)
        : LSS_MODE_VANILLA;
    if (LocalCompanionHeroEditorActive()) {
        RefreshLocalCompanionHeroEditor(party_.isHost && party_.valid && mode == LSS_MODE_AI &&
                                        !frozen_.freeze_generation, viewGeneration_);
    } else {
        if (editorMode != LSS_MODE_VANILLA && !observingInventoryOpen_)
            observingInventoryOpen_ = dow2::ObserveNativeLastStandInventoryOpen(image, thread_, &InventoryOpened);
        RefreshHostLevelEditor(image, editorMode, HostEditorPorts());
    }
    if (party_.isHost && party_.valid) {
        SyncHostLobbySlots(image, postArrivalMode);
    } else {
        lastPublishedMode_ = 0xFFFFFFFFu;
        hasPublishedHostSlots_ = false;
    }
    const bool selfEditing = HostLevelEditorActive() || LocalCompanionHeroEditorActive();
    SyncLocalLobbyProfile(image, lobbyVisible, selfEditing);
    SyncCopyLinkAndRotation(image, party_, postArrivalMode, aiReady_, lobbyVisible, presented);
}

void LocalLobby::InventoryOpened(unsigned image, const dow2::NativeLastStandInventoryView& inventory) {
    const bool activeAi = lobby.party_.isGuest ? (lobby.guestMirroredMode_ == LSS_MODE_AI)
                                               : (lobby.mode_ != LSS_MODE_VANILLA);
    if (activeAi && inventory.lobby == lobby.movie_.form) lobby.Refresh(image);
}

bool LocalLobby::ProjectHeroPreview(unsigned image, const dow2::NativeHeroMovieView& view,
                                    const dow2::NativeLastStandHostLoadout& stock,
                                    dow2::NativeLastStandInventoryRecord* projected) {
    const auto clearMatching = [&]() {
        if (lobby.lastProjectedHero_.valid && lobby.lastProjectedHero_.view == view)
            lobby.lastProjectedHero_ = {};
    };
    if (!lobby.localInstall_ || lobby.frozen_.freeze_generation) {
        clearMatching();
        return false;
    }
    const PartyContext party = ReadPartyContext(image);
    if (!party.valid) {
        clearMatching();
        return false;
    }
    const bool aiReady = party.isHost && (party.memberCount == 1u || FinalStandOpenAdmissionReady());
    const bool deferredSoloEditor =
        HostLevelEditorActive() && lobby.mode_ == LSS_MODE_SOLO &&
        lobby.settings_.mode == LSS_MODE_SOLO;
    const LssGlobalModeV1 mode = party.isGuest
        ? (lobby.guestMirroredMode_ == LSS_MODE_AI ? LSS_MODE_AI : LSS_MODE_VANILLA)
        : (deferredSoloEditor ? LSS_MODE_SOLO : lobby.EffectiveHostMode(party, aiReady));
    if (mode != LSS_MODE_SOLO && mode != LSS_MODE_AI) {
        clearMatching();
        return false;
    }

    LocalHostMissionLoadout native;
    if (!CopyNativeHostEquipment(image, stock, &native)) {
        clearMatching();
        return false;
    }
    if (!party.isGuest && LocalCompanionHeroEditorActive())
        return mode == LSS_MODE_AI && BuildLocalCompanionHeroPreviewRecord(image, view, stock.heroPbg,
                                                                           native.squad, projected);
    if (!dow2::IsLocalNativeHeroMemberRow(image, view.memberRow)) {
        clearMatching();
        return false;
    }
    FinalStandHostProfile draft;
    const auto* profile = CopyHostHeroPreviewDraft(view, mode, stock.heroPbg, &draft)
        ? &draft : FindFinalStandHostProfile(lobby.settings_, mode, native.squad);
    if (!profile || !BuildLocalHostPreviewRecord(image, stock, native, *profile, projected)) {
        clearMatching();
        return false;
    }
    lobby.lastProjectedHero_ = {true, view, mode, stock.heroPbg, *profile};
    return true;
}

void LocalLobby::Apply(unsigned image, const FinalStandSettings& candidate) {
    const auto previous = settings_;
    settings_ = candidate;
    dirty_ = true;
    Refresh(image, true);
    // The mode, slot edit and any forced OPEN seats are one confirmed choice.
    const bool sessionOnly = previous.loadStatus == FinalStandSettingsStatus::FutureVersion ||
                             previous.loadStatus == FinalStandSettingsStatus::Malformed;
    if (!dirty_ && (sessionOnly ||
        SaveFinalStandSettings(settingsPath_, settings_) == FinalStandSettingsStatus::Ok)) return;
    settings_ = previous;
    lastAutoOpenMembers_ = 0u;
    dirty_ = true;
}

bool LocalLobby::Observe(void* context, LocalLobbyState* state) {
    const auto& self = *static_cast<LocalLobby*>(context);
    if (self.presenting_ || self.dirty_ || LocalCompanionHeroEditorActive()) return false;
    const PartyContext party = ReadPartyContext(GameImage());
    if (!party.valid || party.isGuest) {
        *state = {LSS_MODE_VANILLA, false, false};
        return true;
    }
    const bool solo = party.memberCount == 1u;
    const bool ai = party.memberCount == 1u || FinalStandOpenAdmissionReady();
    *state = {self.EffectiveHostMode(party, ai), self.available_ && solo, self.available_ && ai};
    return true;
}

void LocalLobby::SelectMode(void* context, LssGlobalModeV1 mode) {
    auto& self = *static_cast<LocalLobby*>(context);
    if (mode == LSS_MODE_AI && ReadPartyContext(GameImage()).memberCount >= 2u &&
        WritableSettingsSnapshot(self.settings_.loadStatus) &&
        !WritableSettingsSnapshot(self.ReadOccupiedPartySettings())) {
        self.dirty_ = true;
        return;
    }
    auto candidate = self.settings_;
    candidate.mode = mode;
    if (mode == LSS_MODE_VANILLA) ClearLocalProgressionIsolation();
    else ClearStagedNativeFinalStandMap();
    self.Apply(GameImage(), candidate);
}

void LocalLobby::SelectNativeMap(void* context, const char* payload) {
    static_cast<LocalLobby*>(context)->OnNativeMapDropdownSelected(GameImage(), payload);
}

void LocalLobby::OnNativeMapDropdownSelected(unsigned image, const char* payload) {
    if (!payload || !payload[0]) return;
    const char* cursor = payload;
    unsigned dropdownIdx = 0u;
    if (!lss::ui::ReadMovieCallbackUnsigned(cursor, &dropdownIdx, false)) return;

    const PartyContext liveParty = ReadPartyContext(image);
    const bool aiReady = liveParty.valid && liveParty.isHost &&
        (liveParty.memberCount == 1u || FinalStandOpenAdmissionReady());
    const bool nativeFsActive = liveParty.isGuest
        ? (guestMirroredMode_ == LSS_MODE_VANILLA && armedGuest_.localGeneration == 0u &&
           !lss::open_sync::HasActiveGuestOpenSession())
        : (EffectiveHostMode(liveParty, aiReady) == LSS_MODE_VANILLA &&
           !frozen_.freeze_generation && !pendingOpen_.active);

    if (dropdownIdx == kNativeMapDropdownLaunchTarget) {
        // OnClickStart switches dropdown 0 to index 1 (survive02) immediately before
        // launch; preserve the already-staged pak (or recover from last selection / party key).
        if (nativeFsActive && CurrentStagedNativeFinalStandPakIndex() == 0u) {
            unsigned pakIdx = 0u;
            if (NativeMapPakIndexFromDropdown(lastNativeMapDropdown_, &pakIdx) ||
                (liveParty.valid && liveParty.snapshot.hasParty &&
                 NativeMapPakIndexFromScenarioKey(liveParty.snapshot.partyMapKey, &pakIdx))) {
                (void)StageNativeFinalStandMapByPakIndex(pakIdx);
            }
        }
        return;
    }

    lastNativeMapDropdown_ = dropdownIdx;
    if (!nativeFsActive) {
        if (CurrentStagedNativeFinalStandPakIndex() != 0u) ClearStagedNativeFinalStandMap();
        return;
    }
    if (dropdownIdx == 0u) {
        if (CurrentStagedNativeFinalStandPakIndex() != 0u) ClearStagedNativeFinalStandMap();
        return;
    }
    (void)StageNativeFinalStandMapByDropdown(dropdownIdx);
}

void LocalLobby::SyncNativeMapStaging(unsigned image, bool lobbyOpen, LssGlobalModeV1 hostEffectiveMode) {
    bool nativeFsActive = false;
    if (party_.isGuest) {
        nativeFsActive = (guestMirroredMode_ == LSS_MODE_VANILLA &&
                          armedGuest_.localGeneration == 0u &&
                          !lss::open_sync::HasActiveGuestOpenSession());
    } else if (party_.valid && party_.isHost) {
        nativeFsActive = (hostEffectiveMode == LSS_MODE_VANILLA &&
                          !frozen_.freeze_generation && !pendingOpen_.active);
    } else {
        nativeFsActive = (!frozen_.freeze_generation && !pendingOpen_.active &&
                          armedGuest_.localGeneration == 0u &&
                          !lss::open_sync::HasActiveGuestOpenSession());
    }

    if (!nativeFsActive) {
        if (CurrentStagedNativeFinalStandPakIndex() != 0u) ClearStagedNativeFinalStandMap();
        return;
    }

    if (party_.valid && party_.snapshot.hasParty && party_.snapshot.partyMapKey[0]) {
        unsigned pakIdx = 0u;
        if (NativeMapPakIndexFromScenarioKey(party_.snapshot.partyMapKey, &pakIdx)) {
            (void)StageNativeFinalStandMapByPakIndex(pakIdx);
            return;
        }
    }

    if (lobbyOpen && CurrentStagedNativeFinalStandPakIndex() == 0u) {
        unsigned pakIdx = 0u;
        if (NativeMapPakIndexFromDropdown(lastNativeMapDropdown_, &pakIdx)) {
            (void)StageNativeFinalStandMapByPakIndex(pakIdx);
            return;
        }
        lss::ui::LocalMatchMapBorrowedKey map = {};
        dow2::BorrowNativeLastStandSelectedMap(image, reinterpret_cast<unsigned>(movie_.form),
                                               image + dow2::kLastStandLobbyVtableRva, &map);
        if (map.status == lss::ui::LocalMatchMapKeyStatus::Ready &&
            NativeMapPakIndexFromScenarioKey(map.key, &pakIdx)) {
            (void)StageNativeFinalStandMapByPakIndex(pakIdx);
        }
    }
}

const FinalStandHostProfile* LocalLobby::HostProfile(LssGlobalModeV1 mode, const char* hero) const {
    if (presenting_ || GetCurrentThreadId() != thread_ || !party_.valid) return nullptr;
    if (party_.isGuest) {
        if (guestMirroredMode_ != LSS_MODE_AI || mode != LSS_MODE_AI) return nullptr;
        return FindFinalStandHostProfile(settings_, mode, hero);
    }
    const bool deferredSoloEditor =
        HostLevelEditorActive() && mode == LSS_MODE_SOLO &&
        mode_ == LSS_MODE_SOLO && settings_.mode == LSS_MODE_SOLO;
    if (!available_ || mode_ != mode ||
        (!deferredSoloEditor && EffectiveHostMode(party_, aiReady_) != mode)) return nullptr;
    return FindFinalStandHostProfile(settings_, mode, hero);
}

const FinalStandHostProfile* LocalLobby::ReadHostProfile(void* context, LssGlobalModeV1 mode, const char* hero) {
    return static_cast<LocalLobby*>(context)->HostProfile(mode, hero);
}

bool LocalLobby::NativePreviewMatches(void* context, const dow2::NativeHeroMovieView& view,
                                      LssGlobalModeV1 mode, unsigned heroPbg,
                                      const FinalStandHostProfile& profile) {
    const auto& self = *static_cast<const LocalLobby*>(context);
    const auto& projected = self.lastProjectedHero_;
    return projected.valid && projected.mode == mode && projected.heroPbg == heroPbg &&
        projected.view == view && SameHostPreviewProfile(projected.profile, profile);
}

HostLevelEditorPorts LocalLobby::HostEditorPorts() {
    return {this, &ReadHostProfile, &CommitHostProfile, observingHeroPreview_,
            HostVisit(viewGeneration_, party_), &CanSaveEditorSettings, &NativePreviewMatches};
}

bool LocalLobby::CanSaveEditorSettings(void* context) {
    return CanSaveFinalStandSettings(static_cast<LocalLobby*>(context)->settingsPath_);
}

HostProfileCommit LocalLobby::CommitHostProfile(void* context, const HostEditorVisit& visit,
                                               const FinalStandHostProfile* profiles, unsigned count) {
    auto& self = *static_cast<LocalLobby*>(context);
    if (!profiles || !count || count > kFinalStandHostProfileCapacity) return HostProfileCommit::Rejected;
    const auto mode = profiles[0].mode;
    const unsigned image = GameImage();
    NativeLastStandLobbyMovie current;
    const PartyContext party = ReadPartyContext(image);
    if (!self.bound_ || !party.valid || self.presenting_ || self.frozen_.freeze_generation ||
        GetCurrentThreadId() != self.thread_ || !dow2::ReadCurrentNativeLastStandLobbyMovie(image, &current) ||
        current != self.movie_ || !(visit == HostVisit(self.viewGeneration_, party)))
        return HostProfileCommit::Rejected;

    if (party.isGuest) {
        if (self.guestMirroredMode_ != LSS_MODE_AI || mode != LSS_MODE_AI) return HostProfileCommit::Rejected;
    } else {
        const bool deferredSoloCommit =
            mode == LSS_MODE_SOLO && self.mode_ == LSS_MODE_SOLO &&
            self.settings_.mode == LSS_MODE_SOLO;
        const LssGlobalModeV1 eff = deferredSoloCommit
            ? LSS_MODE_SOLO : self.EffectiveHostMode(party, self.aiReady_);
        if (!self.available_ || mode != self.mode_ || mode != eff) return HostProfileCommit::Rejected;
    }

    auto candidate = self.settings_;
    for (unsigned i = 0; i < count; ++i) {
        if (profiles[i].mode != mode || !StoreFinalStandHostProfile(candidate, profiles[i]))
            return HostProfileCommit::Rejected;
    }
    if (SaveFinalStandSettings(self.settingsPath_, candidate) != FinalStandSettingsStatus::Ok)
        return HostProfileCommit::StorageFailure;
    self.settings_ = candidate;
    self.dirty_ = true;
    self.lastProjectedHero_ = {};
    return HostProfileCommit::Saved;
}

bool LocalLobby::CommitCompanionProfile(void* context, unsigned slot, unsigned generation, const FinalStandCompanionSettings& edits,
                                       const FinalStandCompanionLoadout& profile) {
    auto& self = *static_cast<LocalLobby*>(context);
    const unsigned image = GameImage();
    NativeLastStandLobbyMovie current;
    const PartyContext party = ReadPartyContext(image);
    if (generation != self.viewGeneration_ || slot >= kFinalStandCompanionCount ||
        self.CompanionKind(slot) != LSS_SLOT_AI_CUSTOM || !profile.hasGear ||
        !self.bound_ || !self.available_ || !party.valid || !party.isHost ||
        self.OccupiedCompanionSlot(party.memberCount, slot) ||
        self.presenting_ || self.frozen_.freeze_generation ||
        GetCurrentThreadId() != self.thread_ || self.mode_ != LSS_MODE_AI ||
        !dow2::ReadCurrentNativeLastStandLobbyMovie(image, &current) || current != self.movie_) return false;
    auto candidate = self.settings_;
    candidate.companions[slot].kind = LSS_SLOT_AI_CUSTOM;
    for (unsigned index = 0u; index < edits.loadoutCount; ++index) {
        const auto& edited = edits.loadouts[index];
        if (!SameBlueprint(edited.hero, profile.hero) && !StoreCompanionLoadout(candidate.companions[slot], edited))
            return false;
    }
    if (!StoreFinalStandCompanionLoadout(candidate, slot, profile) ||
        SaveFinalStandSettings(self.settingsPath_, candidate) != FinalStandSettingsStatus::Ok) return false;
    self.settings_ = candidate;
    self.dirty_ = true;
    return true;
}

void LocalLobby::EditSlot(unsigned slot, bool level, void* form, const char* payload) {
    if (presenting_ || dirty_ || mode_ != LSS_MODE_AI || frozen_.freeze_generation || LocalCompanionHeroEditorActive() ||
        form != movie_.form || GetCurrentThreadId() != thread_ || slot >= kFinalStandCompanionCount) return;
    const unsigned image = GameImage();
    NativeLastStandLobbyMovie current;
    const PartyContext party = ReadPartyContext(image);
    if (!dow2::ReadCurrentNativeLastStandLobbyMovie(image, &current) || current != movie_ ||
        !party.valid || !party.isHost) return;
    if (OccupiedCompanionSlot(party.memberCount, slot)) {
        dirty_ = true;
        Refresh(image);
        return;
    }

    char data[12];
    const char* cursor = data;
    unsigned item = 0u;
    if (!dow2::CopyNativeMoviePayload(payload, data, ARRAYSIZE(data)) ||
        !lss::ui::ReadMovieCallbackUnsigned(cursor, &item, false)) return;

    auto candidate = settings_;
    const unsigned other = 1u - slot;
    if (OccupiedCompanionSlot(party.memberCount, other)) candidate.companions[other].kind = LSS_SLOT_OPEN;
    auto& selection = candidate.companions[slot];
    if (level) {
        if (item >= lss::ui::kSlotLevelItemCount) return;
        if (CompanionKind(slot) == LSS_SLOT_AI_RANDOM) {
            selection.level = item + 1u;
        } else {
            const auto* ready = ReadyCompanion(slot);
            if (!ready) return;
            auto updated = *ready;
            updated.level = item + 1u;
            if (!NormalizeLocalCompanionEquipment(updated) ||
                !StoreFinalStandCompanionLoadout(candidate, slot, updated)) return;
        }
    } else {
        const auto kind = lss::ui::CompanionKindFromItem(item);
        if (kind == LSS_SLOT_UNKNOWN) return;
        if (!AiLobbyCompositionValid(kind, candidate.companions[other].kind)) {
            dirty_ = true;
            Refresh(image);
            return;
        }
        // The kind is a lobby preference. Only editor Ready creates a loadout.
        selection.kind = kind;
    }
    Apply(image, candidate);
}

void LocalLobby::CopyLobbyLink(void* form, const char* payload) {
    if (presenting_ || !bound_ || form != movie_.form || GetCurrentThreadId() != thread_ ||
        frozen_.freeze_generation || pendingOpen_.active || armedGuest_.localGeneration != 0u ||
        HostLevelEditorActive() || LocalCompanionHeroEditorActive()) {
        return;
    }
    char data[12];
    const char* cursor = data;
    unsigned slotIdx = 0u;
    if (!dow2::CopyNativeMoviePayload(payload, data, ARRAYSIZE(data)) ||
        !lss::ui::ReadMovieCallbackUnsigned(cursor, &slotIdx, false) ||
        slotIdx >= 2u) {
        return;
    }

    const unsigned image = GameImage();
    NativeLastStandLobbyMovie current = {};
    const PartyContext liveParty = ReadPartyContext(image);
    if (!dow2::ReadCurrentNativeLastStandLobbyMovie(image, &current) || current != movie_ ||
        !liveParty.valid) {
        return;
    }

    bool hostPartyLocked = false;
    bool inMatch = false;
    if (liveParty.isHost) {
        (void)lss_network::ReadNativeHostPartyLocked(&hostPartyLocked, image);
    }
    (void)lss_network::ReadNativeDow2InMatchFlag(image, &inMatch);

    const bool aiReady = liveParty.memberCount == 1u || FinalStandOpenAdmissionReady();
    const LssGlobalModeV1 effectiveMode =
        liveParty.isHost ? EffectiveHostMode(liveParty, aiReady) : LSS_MODE_VANILLA;
    const CopyLinkEval eval =
        EvaluateCopyLink(image, liveParty, effectiveMode, false, hostPartyLocked, inMatch);
    const bool rowVisible = (slotIdx == 0u) ? eval.vis.show1 : eval.vis.show2;
    if (!rowVisible || eval.lobbyId == 0u) {
        if (SetLocalLobbyCopyLinkState(
                image, current, eval.vis.show1, eval.vis.show2, false, false)) {
            copyLinkStatePushed_ = true;
            lastCopyLinkShow1_ = eval.vis.show1;
            lastCopyLinkShow2_ = eval.vis.show2;
            lastCopyLinkCopied1_ = false;
            lastCopyLinkCopied2_ = false;
        }
        return;
    }

    const std::wstring baseUrl = lss::ResolveLobbyInviteBaseUrlW(
        lss_network::InviteModTarget::kLssFs, settings_.lobbyInviteBaseUrl);
    const std::wstring inviteLink = lss_network::FormatShareableLobbyInviteW(
        lss_network::InviteModTarget::kLssFs, eval.lobbyId, baseUrl);
    if (inviteLink.empty()) return;

    const uint32_t now = GetTickCount();
    const bool copied = lss::ui::CopyUnicodeTextToClipboard(inviteLink.c_str());
    if (copied) {
        copyLinkCopied_.Arm(slotIdx, now);
        if (liveParty.isHost) {
            (void)lss::open_sync::MarkInviteLinkSharedForActiveParty(image);
        }
    }
    const bool copied1 = eval.vis.show1 && copyLinkCopied_.IsCopied(0u, now);
    const bool copied2 = eval.vis.show2 && copyLinkCopied_.IsCopied(1u, now);
    if (!copyLinkTextPushed_ && SetLocalLobbyCopyLinkText(image, current)) {
        copyLinkTextPushed_ = true;
    }
    if (SetLocalLobbyCopyLinkState(
            image, current, eval.vis.show1, eval.vis.show2, copied1, copied2)) {
        copyLinkStatePushed_ = true;
        lastCopyLinkShow1_ = eval.vis.show1;
        lastCopyLinkShow2_ = eval.vis.show2;
        lastCopyLinkCopied1_ = copied1;
        lastCopyLinkCopied2_ = copied2;
    }
}

void LocalLobby::EditCompanionPortrait(void* party, const char* payload) {
    if (presenting_ || dirty_ || !available_ || mode_ != LSS_MODE_AI || frozen_.freeze_generation ||
        reinterpret_cast<unsigned>(party) != partyForm_ || GetCurrentThreadId() != thread_ ||
        LocalCompanionHeroEditorActive()) return;
    const unsigned image = GameImage();
    NativeLastStandLobbyMovie current;
    const PartyContext liveParty = ReadPartyContext(image);
    if (!liveParty.valid || !liveParty.isHost || dow2::ReadCurrentNativeLastStandPartyForm(image) != partyForm_ ||
        !dow2::ReadCurrentNativeLastStandLobbyMovie(image, &current) || current != movie_) return;
    char data[12];
    const char* cursor = data;
    unsigned displaySlot = 0u;
    if (!dow2::CopyNativeMoviePayload(payload, data, ARRAYSIZE(data)) ||
        !lss::ui::ReadMovieCallbackUnsigned(cursor, &displaySlot, false) ||
        displaySlot >= kFinalStandCompanionCount || displaySlot + 1u < liveParty.memberCount) return;

    const auto layout = lss::ui::ComputePartySlotLayout(
        liveParty.memberCount, true,
        lss::ui::SlotItemFromKind(CompanionKind(0u)),
        lss::ui::SlotItemFromKind(CompanionKind(1u)));
    const unsigned logicalSlot = layout.swapRows ? (1u - displaySlot) : displaySlot;
    if (logicalSlot >= kFinalStandCompanionCount || CompanionKind(logicalSlot) != LSS_SLOT_AI_CUSTOM) return;
    CloseHostWargearTooltip(image);
    RefreshHostLevelEditor(image, LSS_MODE_VANILLA, HostEditorPorts());
    OpenLocalCompanionHeroEditor(image, movie_, viewGeneration_, logicalSlot, settings_,
        {this, &CommitCompanionProfile, &CanSaveEditorSettings, [](void* context, unsigned slot) {
            auto& self = *static_cast<LocalLobby*>(context);
            return self.CompanionKind(slot) == LSS_SLOT_AI_CUSTOM &&
                !self.OccupiedCompanionSlot(self.party_.memberCount, slot);
        }});
}

int __cdecl LocalLobby::CopyFrozen(LssSessionStateV1* out, LssU32 bytes) {
    if (!out || bytes < sizeof(*out) || !lobby.frozen_.freeze_generation) return 0;
    *out = lobby.frozen_;
    return 1;
}

bool LocalLobby::Freeze(void* context, const LocalStartSelection& selected, NativeLocalStartParty* party) {
    auto& self = *static_cast<LocalLobby*>(context);
    const unsigned image = GameImage();
    const PartyContext liveParty = ReadPartyContext(image);
    if (!party || !self.startEnabled_ || selected.mode != self.mode_ ||
        !liveParty.valid || !liveParty.isHost || liveParty.memberCount != 1u ||
        !self.CanStart(image, self.mode_)) return false;

    LssSessionStateV1 snapshot = {};
    snapshot.abi_version = LSS_SESSION_STATE_ABI_V1;
    snapshot.struct_size = sizeof(snapshot);
    snapshot.phase = LSS_SESSION_FROZEN;
    snapshot.start_kind = LSS_START_LOCAL;
    snapshot.global_mode = self.mode_;
    snapshot.generation = snapshot.freeze_generation = ++self.freezeGeneration_;
    snapshot.validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
    NativeLocalStartParty readyParty = {};
    unsigned rosterCount = 0u;
    for (unsigned index = 0u; index < ARRAYSIZE(snapshot.slots); ++index) {
        auto& slot = snapshot.slots[index];
        const auto kind = self.mode_ == LSS_MODE_SOLO ? LSS_SLOT_EMPTY : self.CompanionKind(index);
        // The admitted local roster contains one human, so a vacant slot has no mission participant.
        slot.kind = IsVacantCompanionKind(kind) ? LSS_SLOT_EMPTY : kind;
        slot.fields = LSS_SLOT_HAS_KIND;
        if (slot.kind == LSS_SLOT_AI_RANDOM) {
            slot.fields |= LSS_SLOT_HAS_LEVEL;
            slot.level = self.settings_.companions[index].level;
        } else if (slot.kind == LSS_SLOT_AI_CUSTOM) {
            const auto* profile = self.ReadyCompanion(index);
            if (!profile || (!rosterCount && !dow2::CopyNativeHeroRoster(image, self.startRoster_,
                    ARRAYSIZE(self.startRoster_), &rosterCount))) return false;
            auto& ready = self.readyCompanions_[index];
            if (!ReadReadyCompanionLoadout(image, self.viewGeneration_, self.startRoster_, rosterCount,
                                          *profile, &slot, &ready)) return false;
            readyParty.companions[index] = {0u, &ready.hero, &ready.equipped, &ready.gearPorts, ready.paintChapter};
            readyParty.paintPalettes[index] = ready.paintPalette;
            snapshot.validity |= LSS_SNAPSHOT_CUSTOM_COMPLETE;
        }
    }
    if (!LssProductSessionSnapshotShapeValidV1(&snapshot)) return false;
    ClearLocalProgressionIsolation();
    self.frozen_ = snapshot;
    self.returningFromLocal_ = true;
    {
        const bool isAi = (self.mode_ == LSS_MODE_AI);
        const bool isSolo = (self.mode_ == LSS_MODE_SOLO);
        const bool isFs = (self.mode_ == LSS_MODE_VANILLA);
        const int openSlots =
            isAi ? ((self.CompanionKind(0u) == LSS_SLOT_OPEN ? 1 : 0) +
                    (self.CompanionKind(1u) == LSS_SLOT_OPEN ? 1 : 0))
                 : 0;
        (void)lss::open_sync::EvaluateAndRotateSharedInviteLobby(
            isAi, isSolo, isFs, static_cast<int>(liveParty.memberCount), openSlots, true, image);
    }
    readyParty.freezeGeneration = snapshot.freeze_generation;
    *party = readyParty;
    return true;
}

bool LocalLobby::StartOpen(void* context, const NativeLastStandLobbyMovie& lobbyMovie,
                           unsigned confirmedMode, const char* payload) {
    return static_cast<LocalLobby*>(context)->StartOpenMatch(GameImage(), lobbyMovie, confirmedMode, payload);
}

bool LocalLobby::StartOpenMatch(unsigned image, const NativeLastStandLobbyMovie& lobbyMovie,
                                unsigned confirmedMode, const char* payload) {
    const PartyContext party = ReadPartyContext(image);
    if (!party.valid || !party.isHost || party.memberCount == 1u) return false;
    if (confirmedMode != LSS_MODE_AI || !startEnabled_ || pendingOpen_.active ||
        frozen_.freeze_generation || LocalCompanionHeroEditorActive() ||
        HostLevelEditorActive() || !FinalStandOpenAdmissionReady()) {
        return true; // Do not fall through to 1-human StartLocalMatch while multi-human.
    }

    const unsigned form = static_cast<unsigned>(reinterpret_cast<uintptr_t>(lobbyMovie.form));
    LocalStartSelection selection = {};
    if (!ReadLocalStartSelection(image, form, confirmedMode, payload, &selection)) return true;

    wchar_t executable[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(nullptr, executable, ARRAYSIZE(executable));
    if (!length || length >= ARRAYSIZE(executable)) return true;
    const char* scenarioKey = ResolveLocalScenario(executable, selection.mapKey);
    if (!scenarioKey || !scenarioKey[0] || !dow2::FindNativeLastStandScenario(image, scenarioKey)) return true;

    lss::GuestModCompatStatus guestCompats[lss::open_sync::kMaxSyncedGuests] = {};
    bool guestEditing[lss::open_sync::kMaxSyncedGuests] = {};
    unsigned compatCount = 0u;
    lss::open_sync::QueryHostGuestModCompatList(guestCompats, guestEditing, &compatCount);
    if (lss::ClassifyAiStartBlock(CompanionKind(0u), CompanionKind(1u), party.memberCount,
                                  guestCompats, guestEditing, compatCount, nullptr) !=
        lss::AiStartBlockReason::None) {
        return true;
    }

    lss::open_sync::PeerAiProfileSnapshot hostProfile = {};
    if (!BuildLocalPeerProfile(image, &hostProfile) || !hostProfile.hasSelectedHero ||
        hostProfile.selectedHeroIndex >= AuthoredHeroCount()) {
        return true;
    }

    lss::open_sync::SyncSnapshotV3Payload v3 = {};
    const unsigned gen = ++freezeGeneration_;
    v3.session.abi_version = LSS_SESSION_STATE_ABI_V1;
    v3.session.struct_size = sizeof(v3.session);
    v3.session.phase = LSS_SESSION_FROZEN;
    v3.session.start_kind = LSS_START_LOCAL;
    v3.session.global_mode = LSS_MODE_AI;
    v3.session.legacy_mode = LSS_MODE_AI;
    v3.session.generation = gen;
    v3.session.freeze_generation = gen;
    v3.session.validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
    v3.hasArenaKey = true;
    lstrcpynA(v3.arenaKey, scenarioKey, ARRAYSIZE(v3.arenaKey));
    v3.guestCount = static_cast<uint8_t>(party.memberCount - 1u);
    const unsigned origAiSlot = (party.memberCount == 2u && CompanionKind(0u) == LSS_SLOT_OPEN) ? 1u : 0u;
    v3.origAiSlot = static_cast<uint8_t>(origAiSlot);

    unsigned hostUidLo = 0u, hostUidHi = 0u;
    if (lss::open_sync::IsValidAccountUid(party.snapshot.localUidLo, party.snapshot.localUidHi)) {
        hostUidLo = party.snapshot.localUidLo;
        hostUidHi = party.snapshot.localUidHi;
    } else {
        hostUidLo = party.snapshot.members[0].uidLo;
        hostUidHi = party.snapshot.members[0].uidHi;
    }
    unsigned guestUidLo[lss::open_sync::kMaxSyncedGuests] = {};
    unsigned guestUidHi[lss::open_sync::kMaxSyncedGuests] = {};
    unsigned guestUidCount = 0u;
    for (unsigned i = 0u;
         i < party.memberCount && i < 3u && guestUidCount < lss::open_sync::kMaxSyncedGuests;
         ++i) {
        const unsigned lo = party.snapshot.members[i].uidLo;
        const unsigned hi = party.snapshot.members[i].uidHi;
        if (!lss::open_sync::IsValidAccountUid(lo, hi)) continue;
        if (lo == hostUidLo && hi == hostUidHi) continue;
        bool dup = false;
        for (unsigned j = 0u; j < guestUidCount; ++j) {
            if (guestUidLo[j] == lo && guestUidHi[j] == hi) {
                dup = true;
                break;
            }
        }
        if (!dup) {
            guestUidLo[guestUidCount] = lo;
            guestUidHi[guestUidCount] = hi;
            ++guestUidCount;
        }
    }
    if (guestUidCount != v3.guestCount) return true;

    if (!lss::open_sync::FillCompactPeerSlotFromLobbyProfile(
            1u, hostUidLo, hostUidHi, hostProfile, &v3.hostSlot)) {
        return true;
    }
    for (unsigned g = 0u; g < v3.guestCount; ++g) {
        lss::open_sync::PeerAiProfileSnapshot gp = {};
        bool gpEditing = false;
        if (!lss::open_sync::ReadOpenSyncRemoteLobbyProfileByUid(guestUidLo[g], guestUidHi[g], &gp, &gpEditing) ||
            gpEditing || !gp.valid || !gp.hasSelectedHero ||
            gp.selectedHeroIndex >= AuthoredHeroCount()) {
            return true;
        }
        if (!lss::open_sync::FillCompactPeerSlotFromLobbyProfile(
                static_cast<uint8_t>(2u + g),
                guestUidLo[g], guestUidHi[g],
                gp, &v3.guestSlots[g])) {
            return true;
        }
    }

    v3.session.slots[0].kind = LSS_SLOT_HUMAN;
    v3.session.slots[0].fields = LSS_SLOT_HAS_KIND;

    if (v3.guestCount == 2u) {
        v3.session.slots[1].kind = LSS_SLOT_HUMAN;
        v3.session.slots[1].fields = LSS_SLOT_HAS_KIND;
    } else {
        const LssSlotKindV1 aiKind = CompanionKind(origAiSlot);
        auto& dst = v3.session.slots[1];
        dst.kind = IsVacantCompanionKind(aiKind) ? LSS_SLOT_EMPTY : aiKind;
        dst.fields = LSS_SLOT_HAS_KIND;
        if (dst.kind == LSS_SLOT_AI_RANDOM) {
            dst.level = settings_.companions[origAiSlot].level;
            dst.fields |= LSS_SLOT_HAS_LEVEL;
            const unsigned randCount = AuthoredRandomSquadCount();
            if (!randCount) return true;
            LARGE_INTEGER clock = {};
            QueryPerformanceCounter(&clock);
            const unsigned seed = GetTickCount() ^ clock.LowPart ^ gen;
            const unsigned chosenIdx = MatchRuntime::DrawExcluding(
                seed, origAiSlot + 1u, randCount, MatchRuntime::kUnset);
            const char* squadBp = AuthoredRandomSquadAt(chosenIdx);
            lss::ui::HeroSelectionCopiedRow roster[dow2::kNativeHeroSelectorCapacity] = {};
            unsigned rosterCount = 0u;
            char randChapter[LSS_FROZEN_AI_PAINT_KEY_CAP] = {};
            if (squadBp && dow2::CopyNativeHeroRoster(image, roster, ARRAYSIZE(roster), &rosterCount)) {
                const unsigned nativeItem = FindRosterItemIndex(roster, rosterCount, squadBp);
                if (nativeItem < rosterCount) {
                    (void)dow2::ResolveNativeRandomCompanionPaintChapter(
                        image, thread_, nativeItem, roster[nativeItem].pbg, seed, 3u, randChapter);
                }
            }
            v3.hasRandomPaint = true;
            for (unsigned h = 0u; h < LSS_FROZEN_RANDOM_HERO_COUNT; ++h) {
                auto& rp = v3.randomPaints[h];
                rp.abi_version = LSS_FROZEN_RANDOM_PAINT_ABI_V1;
                rp.struct_size = sizeof(rp);
                rp.world_slot = 3u;
                rp.generation = gen;
                rp.freeze_generation = gen;
                rp.hero_index = h;
                rp.valid = 0u;
            }
            v3.randomPaints[0].race = static_cast<uint8_t>(chosenIdx);
            if (randChapter[0] && LssFrozenAiPaintKeySafeV1(randChapter)) {
                v3.randomPaints[0].valid = 1u;
                lstrcpynA(v3.randomPaints[0].chapter_key, randChapter, ARRAYSIZE(v3.randomPaints[0].chapter_key));
            }
        } else if (dst.kind == LSS_SLOT_AI_CUSTOM) {
            const FinalStandCompanionLoadout* ready = ReadyCompanion(origAiSlot);
            if (!ready) return true;
            const int heroIdx = FindAuthoredHero(ready->hero);
            const char* basename = HeroBasename(ready->hero);
            if (heroIdx < 0 || !*basename || strlen(basename) >= sizeof(dst.hero)) return true;
            LocalCompanionEquipment eq = {};
            if (!ProjectLocalCompanionEquipment(*ready, &eq)) return true;
            dst.fields |= LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR;
            dst.level = ready->level;
            strcpy(dst.hero, basename);
            const unsigned wgCount = AuthoredWargearCount();
            for (unsigned cell = 0u; cell < kFinalStandCompanionGearCells; ++cell) {
                if (!eq.cells[cell][0]) continue;
                const AuthoredWargear* item = FindAuthoredHeroWargear(static_cast<unsigned>(heroIdx), eq.cells[cell]);
                if (!item || item->blueprintIndex >= wgCount) return true;
                dst.gear[dst.gear_count++] = item->blueprintIndex + 1u;
            }
            v3.session.validity |= LSS_SNAPSHOT_CUSTOM_COMPLETE;

            lss::ui::HeroSelectionCopiedRow roster[dow2::kNativeHeroSelectorCapacity] = {};
            unsigned rosterCount = 0u;
            char aiChapter[LSS_FROZEN_AI_PAINT_KEY_CAP] = {};
            LssArmyPainterPalette aiPalette = {};
            bool hasPaint = false;
            if (dow2::CopyNativeHeroRoster(image, roster, ARRAYSIZE(roster), &rosterCount)) {
                const unsigned nativeItem = FindRosterItemIndex(roster, rosterCount, ready->hero);
                if (nativeItem < rosterCount) {
                    hasPaint = ReadLocalCompanionStartPaint(
                        image, thread_, nativeItem, roster[nativeItem].pbg, ready->paint, aiChapter, aiPalette);
                }
            }
            if (!hasPaint && ready->paint.present) return true;
            if (hasPaint && aiChapter[0] && LssFrozenAiPaintKeySafeV1(aiChapter)) {
                v3.hasCustomPaint = true;
                v3.customPaint.abi_version = LSS_FROZEN_AI_PAINT_ABI_V1;
                v3.customPaint.struct_size = sizeof(v3.customPaint);
                v3.customPaint.world_slot = 3u;
                v3.customPaint.kind = LSS_SLOT_AI_CUSTOM;
                v3.customPaint.generation = gen;
                v3.customPaint.freeze_generation = gen;
                v3.customPaint.has_paint = 1u;
                lstrcpynA(v3.customPaint.hero, basename, ARRAYSIZE(v3.customPaint.hero));
                lstrcpynA(v3.customPaint.chapter_key, aiChapter, ARRAYSIZE(v3.customPaint.chapter_key));
                v3.customPaint.palette = aiPalette;
            }
        }
    }

    if (!lss::open_sync::ValidateSnapshotV3Payload(v3) ||
        !lss::open_sync::BeginHostOpenSyncV3(image, v3)) {
        return true;
    }
    ClearStagedNativeFinalStandMap();
    (void)lss::open_sync::EvaluateAndRotateSharedInviteLobby(
        true, false, false, static_cast<int>(party.memberCount), 0, true, image);
    frozen_ = v3.session;
    pendingOpen_ = {};
    pendingOpen_.active = true;
    pendingOpen_.expectedHumans = party.memberCount;
    pendingOpen_.freezeGeneration = gen;
    lstrcpynA(pendingOpen_.scenarioKey, scenarioKey, ARRAYSIZE(pendingOpen_.scenarioKey));
    pendingOpen_.v3 = v3;
    dirty_ = true;
    return true;
}

void LocalLobby::DisarmOpenRun(unsigned image, unsigned generation, bool rollbackHostAsync) {
    DisarmFinalStandOpenAdmission(image, rollbackHostAsync);
    DisarmOpenScenarioStart(generation);
    CancelOpenMissionPlan(generation);
    ClearLocalProgressionIsolation(generation);
    ClearLocalLoadingParty();
}

void LocalLobby::PollPendingOpenStart(unsigned image, bool lobbyVisible, const PartyContext& party) {
    if (!pendingOpen_.active) return;
    const auto status = lss::open_sync::HostOpenSyncStatus();
    if (!pendingOpen_.acked) {
        if (status == lss::open_sync::HostSyncStatus::Acked) {
            OpenMissionPlan plan = {};
            FinalStandOpenAdmissionContext ctx = {};
            ctx.isHost = true;
            ctx.hasAiSlot = (pendingOpen_.v3.guestCount == 1u &&
                             pendingOpen_.v3.session.slots[1].kind != LSS_SLOT_EMPTY);
            ctx.expectedHumans = pendingOpen_.expectedHumans;
            ctx.hostUidLo = pendingOpen_.v3.hostSlot.uidLo;
            ctx.hostUidHi = pendingOpen_.v3.hostSlot.uidHi;
            ctx.hostHeroIndex = pendingOpen_.v3.hostSlot.heroIndex;
            ctx.guestCount = pendingOpen_.v3.guestCount;
            for (unsigned g = 0u; g < ctx.guestCount && g < 2u; ++g) {
                ctx.guestUidLo[g] = pendingOpen_.v3.guestSlots[g].uidLo;
                ctx.guestUidHi[g] = pendingOpen_.v3.guestSlots[g].uidHi;
                ctx.guestHeroIndex[g] = pendingOpen_.v3.guestSlots[g].heroIndex;
            }
            ctx.freezeGeneration = pendingOpen_.freezeGeneration;
            ctx.origAiSlot = pendingOpen_.v3.origAiSlot;

            if (BuildOpenMissionPlanFromV3(image, thread_, pendingOpen_.v3, 0u, &plan) &&
                PublishOpenMissionPlan(plan) &&
                ArmOpenScenarioStart(image, plan.scenarioKey, plan.freezeGeneration) &&
                PrepareOpenProgressionIsolation(image, plan.scenarioKey, plan.freezeGeneration) &&
                (PrepareOpenLoadingParty(image, plan.scenarioKey, plan.freezeGeneration, plan), true) &&
                ArmFinalStandOpenAdmission(ctx)) {
                pendingOpen_.acked = true;
                pendingOpen_.ackedAtMs = GetTickCount();
                pendingOpen_.mapApplied = ApplyFinalStandOpenMapName(image, plan.scenarioKey);
            } else {
                lss::open_sync::CancelHostOpenSync(image);
                DisarmOpenRun(image, pendingOpen_.freezeGeneration, true);
                pendingOpen_ = {};
                frozen_ = {};
                dirty_ = true;
            }
        } else if (status == lss::open_sync::HostSyncStatus::TimedOut ||
                   status == lss::open_sync::HostSyncStatus::Cancelled ||
                   status == lss::open_sync::HostSyncStatus::Idle) {
            pendingOpen_ = {};
            frozen_ = {};
            dirty_ = true;
        }
        return;
    }

    if (!pendingOpen_.matchLoadingStarted) {
        if (!lobbyVisible) {
            pendingOpen_.matchLoadingStarted = true;
            return;
        }
        if (!pendingOpen_.mapApplied) {
            pendingOpen_.mapApplied = ApplyFinalStandOpenMapName(image, pendingOpen_.scenarioKey);
        }
        const bool mapTimedOut = !pendingOpen_.mapApplied &&
            (GetTickCount() - pendingOpen_.ackedAtMs) >= 5000u;
        if (mapTimedOut ||
            status != lss::open_sync::HostSyncStatus::Acked ||
            !party.valid || !party.isHost || party.memberCount != pendingOpen_.expectedHumans) {
            lss::open_sync::CancelHostOpenSync(image);
            DisarmOpenRun(image, pendingOpen_.freezeGeneration, true);
            pendingOpen_ = {};
            frozen_ = {};
            dirty_ = true;
        }
        return;
    }

    if (lobbyVisible) {
        lss::open_sync::CancelHostOpenSync(image);
        lss::open_sync::NotifyOpenMatchStopped(image);
        DisarmOpenRun(image, pendingOpen_.freezeGeneration, true);
        pendingOpen_ = {};
        frozen_ = {};
        dirty_ = true;
    }
}

void LocalLobby::SyncGuestOpenMatchArming(unsigned image, bool lobbyVisible, const PartyContext& party) {
    lss::open_sync::SyncSnapshotV3Payload v3 = {};
    if (lss::open_sync::HasActiveGuestOpenSession() &&
        lss::open_sync::ReadActiveOpenSyncV3Payload(&v3) &&
        v3.session.phase == LSS_SESSION_FROZEN && v3.session.freeze_generation != 0u) {
        if (armedGuest_.localGeneration) {
            if (armedGuest_.hostGeneration == v3.session.freeze_generation &&
                armedGuest_.hostUidLo == v3.hostSlot.uidLo && armedGuest_.hostUidHi == v3.hostSlot.uidHi) return;
            DisarmOpenRun(image, armedGuest_.localGeneration, false);
            armedGuest_ = {};
            frozen_ = {};
            dirty_ = true;
        }

        unsigned localHumanIndex = 0u;
        if (lss::open_sync::IsValidAccountUid(party.snapshot.localUidLo, party.snapshot.localUidHi)) {
            for (unsigned g = 0u; g < v3.guestCount && g < 2u; ++g) {
                if (v3.guestSlots[g].uidLo == party.snapshot.localUidLo &&
                    v3.guestSlots[g].uidHi == party.snapshot.localUidHi) {
                    localHumanIndex = 1u + g;
                    break;
                }
            }
        } else if (v3.guestCount == 1u) {
            localHumanIndex = 1u;
        }
        if (!localHumanIndex) return;

        OpenMissionPlan plan = {};
        if (!BuildOpenMissionPlanFromV3(image, thread_, v3, localHumanIndex, &plan)) return;
        // The host numbers its own matches. Local mission callbacks share a counter with SOLO and AI starts.
        plan.freezeGeneration = ++freezeGeneration_;
        FinalStandOpenAdmissionContext ctx = {};
        ctx.isHost = false;
        ctx.hasAiSlot = (v3.guestCount == 1u && v3.session.slots[1].kind != LSS_SLOT_EMPTY);
        ctx.expectedHumans = 1u + v3.guestCount;
        ctx.hostUidLo = v3.hostSlot.uidLo;
        ctx.hostUidHi = v3.hostSlot.uidHi;
        ctx.hostHeroIndex = v3.hostSlot.heroIndex;
        ctx.guestCount = v3.guestCount;
        for (unsigned g = 0u; g < ctx.guestCount && g < 2u; ++g) {
            ctx.guestUidLo[g] = v3.guestSlots[g].uidLo;
            ctx.guestUidHi[g] = v3.guestSlots[g].uidHi;
            ctx.guestHeroIndex[g] = v3.guestSlots[g].heroIndex;
        }
        ctx.freezeGeneration = plan.freezeGeneration;
        ctx.origAiSlot = v3.origAiSlot;

        if (PublishOpenMissionPlan(plan) &&
            ArmOpenScenarioStart(image, plan.scenarioKey, plan.freezeGeneration) &&
            PrepareOpenProgressionIsolation(image, plan.scenarioKey, plan.freezeGeneration) &&
            (PrepareOpenLoadingParty(image, plan.scenarioKey, plan.freezeGeneration, plan), true) &&
            ArmFinalStandOpenAdmission(ctx)) {
            ClearStagedNativeFinalStandMap();
            armedGuest_ = {plan.freezeGeneration, v3.session.freeze_generation, v3.hostSlot.uidLo, v3.hostSlot.uidHi};
            frozen_ = v3.session;
        } else {
            DisarmOpenRun(image, plan.freezeGeneration, false);
        }
        return;
    }

    if (armedGuest_.localGeneration && lobbyVisible) {
        DisarmOpenRun(image, armedGuest_.localGeneration, false);
        armedGuest_ = {};
        frozen_ = {};
        dirty_ = true;
    }
}

void LocalLobby::Cancel(void* context, unsigned generation) {
    auto& self = *static_cast<LocalLobby*>(context);
    if (self.frozen_.freeze_generation == generation) self.frozen_ = {};
}

unsigned ResolveAuthoredGearPbg(unsigned image, const char* heroBp, const char* gearBp) {
    if (!heroBp || !heroBp[0] || !gearBp || !gearBp[0]) return 0u;
    lss::ui::HeroSelectionCopiedRow roster[dow2::kNativeHeroSelectorCapacity] = {};
    unsigned rosterCount = 0u;
    if (!dow2::CopyNativeHeroRoster(image, roster, ARRAYSIZE(roster), &rosterCount)) return 0u;
    const unsigned heroIdx = FindRosterItemIndex(roster, rosterCount, heroBp);
    if (heroIdx >= rosterCount || !roster[heroIdx].pbg) return 0u;
    return dow2::FindNativeLastStandHeroWargear(image, roster[heroIdx].pbg, 1u, gearBp);
}

template <typename GearArray, typename CellArray>
unsigned ResolveCompactGearCell(unsigned image, unsigned heroIndex, unsigned gearCount,
                                bool hasCells, const GearArray& gear, const CellArray& cells,
                                unsigned cell) {
    if (heroIndex >= AuthoredHeroCount() || gearCount > dow2::kNativeLastStandGearCells ||
        cell >= dow2::kNativeLastStandGearCells) {
        return 0u;
    }
    const unsigned wgCount = AuthoredWargearCount();
    const char* heroBp = AuthoredHeroBlueprint(heroIndex);
    for (unsigned i = 0u; i < gearCount; ++i) {
        const unsigned c = hasCells ? static_cast<unsigned>(cells[i]) : i;
        if (c != cell) continue;
        const unsigned id = static_cast<unsigned>(gear[i]);
        if (!id || id > wgCount) return 0u;
        return ResolveAuthoredGearPbg(image, heroBp, AuthoredWargearBlueprint(id - 1u));
    }
    return 0u;
}

unsigned LocalLobby::ResolveLobbyWargearHover(unsigned image, unsigned panel, unsigned row,
                                              unsigned cell, unsigned original) const {
    if (cell >= dow2::kNativeLastStandGearCells || row > 2u || !partyForm_ || panel != partyForm_)
        return original;
    if (thread_ && GetCurrentThreadId() != thread_) return original;
    if (!party_.valid || !localInstall_ || frozen_.freeze_generation) return original;

    if (party_.isGuest && guestMirroredMode_ != LSS_MODE_AI) return original;
    if (!party_.isGuest && (row == 0u || mode_ == LSS_MODE_VANILLA)) return original;
    if (!party_.isGuest && mode_ == LSS_MODE_SOLO) return 0u;

    if (row < party_.memberCount) {
        lss::open_sync::PeerAiProfileSnapshot profile = {};
        if (!ReadHumanRowProfile(image, party_, row, &profile)) return original;
        const auto& hero = profile.heroes[profile.selectedHeroIndex];
        if (!hero.hasCells) return original;
        return ResolveCompactGearCell(image, profile.selectedHeroIndex, hero.gearCount,
                                      true, hero.gear, hero.cells, cell);
    }
    if (!party_.isGuest) {
        const auto layout = lss::ui::ComputePartySlotLayout(
            party_.memberCount, true,
            lss::ui::SlotItemFromKind(CompanionKind(0u)),
            lss::ui::SlotItemFromKind(CompanionKind(1u)));
        const unsigned logicalSlot = (row == 1u) ? 0u : (layout.swapRows ? 0u : 1u);
        if (CompanionKind(logicalSlot) != LSS_SLOT_AI_CUSTOM) return 0u;
        const FinalStandCompanionLoadout* ready = ReadyCompanion(logicalSlot);
        LocalCompanionEquipment eq;
        if (!ready || !ready->hero[0] || !ProjectLocalCompanionEquipment(*ready, &eq)) return 0u;
        return ResolveAuthoredGearPbg(image, ready->hero, eq.cells[cell]);
    }

    const LssSlotKindV1 rowKind = (row == 1u) ? guestCardKinds_[0] : guestCardKinds_[1];
    if (rowKind != LSS_SLOT_AI_CUSTOM) return 0u;
    const unsigned logicalSlot = (row == 1u) ? 0u : (guestCardSwapRows_ ? 0u : 1u);
    if (guestPartyForm_ != panel || !guestCustomSlots_.valid || logicalSlot >= 2u)
        return 0u;
    const auto& hs = guestCustomSlots_.slots[logicalSlot];
    if (hs.heroIndex >= AuthoredHeroCount()) return 0u;
    return ResolveCompactGearCell(image, hs.heroIndex, hs.gearCount, hs.hasCells != 0u,
                                  hs.gear, hs.cells, cell);
}

} // namespace

void RefreshLocalLobby() { lobby.Refresh(GameImage()); }

const FinalStandHostProfile* FindLocalHostProfile(LssGlobalModeV1 mode, const char* hero) {
    return lobby.HostProfile(mode, hero);
}

unsigned ResolveLocalLobbyWargearHover(unsigned image, unsigned panel, unsigned row, unsigned cell,
                                       unsigned original) {
    return lobby.ResolveLobbyWargearHover(image, panel, row, cell, original);
}

} // namespace lss::final_stand
