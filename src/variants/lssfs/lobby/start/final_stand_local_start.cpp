#include "final_stand_local_start.h"

#include <string.h>
#include "../../runtime/final_stand_host.h"
#include "../../wargear/final_stand_host_equipment.h"
#include "../final_stand_local_lobby.h"
#include "../../match/mission/final_stand_mission_lua.h"
#include "../../hero_selection/roster/final_stand_roster.h"
#include "../../match/host/final_stand_native_map_stage.h"
#include "../../match/host/final_stand_scenario_start.h"
#include "../../../../core/match/match_runtime.h"
#include "../../../../adapters/dow2/ui/controls/movie_callback_payload.h"
#include "../../../../adapters/dow2/ui/hero_selection/roster/native_hero_roster.h"
#include "../../../../adapters/dow2/ui/hero_selection/preview/native_last_stand_preview_paint.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include <stdint.h>

namespace lss::final_stand {
namespace {

#include "final_stand_random_pool.generated.h"
static_assert(kCompanionPartySlots == 2u && ARRAYSIZE(kRandomSquads) > 0u);

unsigned ReadCompanionGearId(unsigned image, const HeroProgressRequest& hero, const char* blueprint) {
    const int index = FindAuthoredHero(hero.roster[hero.nativeItem].filename);
    if (index < 0) return 0u;
    unsigned id = 0u;
    return FindNativeCompanionWargear(image, hero.heroPbg, static_cast<unsigned>(index), hero.level, blueprint, &id)
        ? id : 0u;
}

bool VerifyReadyCompanion(void* context, const HeroProgressRequest& hero, const HeroEditorWargear& equipped) {
    const auto& ready = *static_cast<const ReadyCompanionLoadout*>(context);
    if (&hero != &ready.hero || &equipped != &ready.equipped) return false;
    for (const auto& cell : equipped.cells)
        if (cell.item.itemId && ReadCompanionGearId(ready.image, hero, cell.item.blueprint) != cell.item.itemId)
            return false;
    return true;
}

bool PrepareCompanionSlot(const LssSessionStateV1& session, unsigned slot,
                          const NativeReadyCompanion& ready, CompanionMissionSlot* result) {
    const auto& selection = session.slots[slot];
    result->playerId = ready.playerId;
    result->kind = static_cast<LssSlotKindV1>(selection.kind);
    if (result->kind == LSS_SLOT_AI_RANDOM) result->randomLevel = selection.level;
    if (result->kind == LSS_SLOT_EMPTY || result->kind == LSS_SLOT_AI_RANDOM)
        return !ready.hero && !ready.equipped && !ready.gearPorts && !ready.paintChapter;
    if (result->kind != LSS_SLOT_AI_CUSTOM || !ready.hero || !ready.equipped || !ready.gearPorts ||
        ready.hero->mode != session.global_mode || ready.hero->level != selection.level)
        return false;
    unsigned equippedCount = 0;
    for (const auto& cell : ready.equipped->cells) {
        if (!cell.item.itemId) continue;
        if (equippedCount == selection.gear_count || cell.item.itemId != selection.gear[equippedCount])
            return false;
        ++equippedCount;
    }
    if (equippedCount != selection.gear_count ||
        !PrepareCompanionMissionLoadout(*ready.hero, *ready.equipped, *ready.gearPorts, &result->loadout))
        return false;
    const char* name = lss::BlueprintBasename(result->loadout.squadBlueprint);
    if (!*name || strcmp(name, selection.hero) != 0) return false;
    if (ready.paintChapter && ready.paintChapter[0]) {
        if (!LssFrozenAiPaintKeySafeV1(ready.paintChapter)) return false;
        strcpy(result->paintChapter, ready.paintChapter);
    }
    return true;
}

bool ValidPartyPlayerIds(const LocalCompanionPlayerIds& playerIds, bool allowDeferred = false) {
    if (!playerIds.hostId && !allowDeferred) return false;
    for (unsigned slot = 0; slot < kCompanionPartySlots; ++slot) {
        const unsigned id = playerIds.companions[slot];
        if (!playerIds.hostId) {
            if (id) return false;
            continue;
        }
        if (!id || id == playerIds.hostId) return false;
        for (unsigned prior = 0; prior < slot; ++prior)
            if (playerIds.companions[prior] == id) return false;
    }
    return true;
}

unsigned FindCompanionRosterItem(const lss::ui::HeroSelectionCopiedRow* roster, unsigned rosterCount,
                                 const char* squad) {
    unsigned nativeItem = rosterCount;
    for (unsigned index = 0u; index < rosterCount; ++index) {
        if (!SameBlueprint(roster[index].filename, squad)) continue;
        if (nativeItem != rosterCount || !roster[index].pbg) return rosterCount;
        nativeItem = index;
    }
    return nativeItem;
}

bool FreezeRandomCompanions(unsigned image, LocalCompanionPlan* plan) {
    if (plan->companions[0].kind != LSS_SLOT_AI_RANDOM && plan->companions[1].kind != LSS_SLOT_AI_RANDOM) return true;

    lss::ui::HeroSelectionCopiedRow roster[dow2::kNativeHeroSelectorCapacity];
    unsigned rosterCount = 0u;
    if (image) dow2::CopyNativeHeroRoster(image, roster, ARRAYSIZE(roster), &rosterCount);
    const DWORD thread = GetCurrentThreadId();
    LARGE_INTEGER clock = {};
    QueryPerformanceCounter(&clock);
    const unsigned seed = GetTickCount() ^ clock.LowPart ^ plan->freezeGeneration;
    for (unsigned slot = 0; slot < kCompanionPartySlots; ++slot) {
        auto& companion = plan->companions[slot];
        if (companion.kind != LSS_SLOT_AI_RANDOM) continue;

        const auto& other = plan->companions[1u - slot];
        unsigned taken = MatchRuntime::kUnset;
        if (other.loadout.squadBlueprint) {
            for (unsigned index = 0; index < ARRAYSIZE(kRandomSquads); ++index) {
                if (strcmp(other.loadout.squadBlueprint, kRandomSquads[index]) == 0) {
                    taken = index;
                    break;
                }
            }
        }
        const unsigned chosen = MatchRuntime::DrawExcluding(seed, slot + 1u, ARRAYSIZE(kRandomSquads), taken);
        if (!RollRandomCompanionEquipment(kRandomSquads[chosen], companion.randomLevel,
                                          seed ^ (slot + 1u), &companion.loadout)) return false;
        const unsigned nativeItem = FindCompanionRosterItem(roster, rosterCount, companion.loadout.squadBlueprint);
        if (nativeItem < rosterCount)
            dow2::ResolveNativeRandomCompanionPaintChapter(image, thread, nativeItem, roster[nativeItem].pbg,
                seed, kCompanionPartySlots + slot + 1u, companion.paintChapter);
    }
    return true;
}

bool PrepareCompanionParty(LssQuerySessionStateV1Fn query, const NativeLocalStartParty& party,
                           unsigned expectedMode, bool allowDeferred, unsigned image, LocalCompanionPlan* plan) {
    LssSessionStateV1 frozen = {};
    if (!query || !query(&frozen, sizeof(frozen)) || !LssSessionAllowsLocalWritesV1(&frozen) ||
        !LssProductSessionSnapshotShapeValidV1(&frozen) || party.freezeGeneration != frozen.freeze_generation ||
        (expectedMode != LSS_MODE_VANILLA && frozen.global_mode != expectedMode))
        return false;

    LocalCompanionPlayerIds playerIds = {party.hostId, {}};
    for (unsigned slot = 0; slot < kCompanionPartySlots; ++slot)
        playerIds.companions[slot] = party.companions[slot].playerId;
    if (!ValidPartyPlayerIds(playerIds, allowDeferred)) return false;

    plan->freezeGeneration = frozen.freeze_generation;
    plan->hostId = party.hostId;
    for (unsigned slot = 0; slot < kCompanionPartySlots; ++slot) {
        if (!PrepareCompanionSlot(frozen, slot, party.companions[slot], &plan->companions[slot])) return false;
        const auto& palette = party.paintPalettes[slot];
        if (palette.present) {
            const auto& companion = plan->companions[slot];
            if (companion.kind != LSS_SLOT_AI_CUSTOM || !companion.paintChapter[0] || !LssArmyPainterPaletteValid(palette)) return false;
            plan->paintPalettes[slot] = palette;
        }
    }
    if (!FreezeRandomCompanions(image, plan)) return false;

    // Native roster and gear checks can reenter the lobby.
    LssSessionStateV1 current = {};
    return query(&current, sizeof(current)) && memcmp(&frozen, &current, sizeof(frozen)) == 0;
}

LocalCompanionPlanPublisher missionPlan;

} // namespace

bool ReadLocalCompanionStartPaint(unsigned image, DWORD thread, unsigned nativeItem, unsigned heroPbg,
                                 const HeroPaint& saved, char (&chapter)[LSS_FROZEN_AI_PAINT_KEY_CAP],
                                 LssArmyPainterPalette& palette) {
    dow2::NativePaintResolution result = dow2::NativePaintResolution::Unavailable;
    if (dow2::ResolveFinalStandCompanionPaintChapter(image, thread, nativeItem, heroPbg, saved, chapter, &palette,
                                                    nullptr, &result))
        return true;
    if (!saved.present || result != dow2::NativePaintResolution::Missing) return false;
    // A removed scheme uses the hero's current default.
    return dow2::ResolveFinalStandCompanionPaintChapter(image, thread, nativeItem, heroPbg, {}, chapter, &palette);
}

bool ReadReadyCompanionLoadout(unsigned image, unsigned owner, const lss::ui::HeroSelectionCopiedRow* roster,
                              unsigned rosterCount, const FinalStandCompanionLoadout& profile,
                              LssSessionSlotV1* slot, ReadyCompanionLoadout* ready) {
    if (!slot || !ready || !roster || !owner || !profile.hasGear) return false;
    LocalCompanionEquipment equipment;
    if (!ProjectLocalCompanionEquipment(profile, &equipment)) return false;

    const unsigned nativeItem = FindCompanionRosterItem(roster, rosterCount, profile.hero);
    if (nativeItem == rosterCount) return false;
    const HeroProgressRequest hero = {LSS_MODE_AI, owner, nativeItem, roster[nativeItem].pbg,
                                      profile.level, rosterCount, roster, nullptr};
    HeroProgress progress;
    if (!ResolveHeroProgress(hero, &progress)) return false;
    const char* basename = lss::BlueprintBasename(progress.heroBlueprint);
    if (!*basename || strlen(basename) >= sizeof(slot->hero)) return false;

    LssSessionSlotV1 selection = {};
    selection.kind = LSS_SLOT_AI_CUSTOM;
    selection.fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR;
    selection.level = profile.level;
    strcpy(selection.hero, basename);
    HeroEditorWargear equipped = {};
    static_assert(ARRAYSIZE(equipped.cells) == ARRAYSIZE(equipment.cells));
    for (unsigned cell = 0u; cell < ARRAYSIZE(equipped.cells); ++cell) {
        const char* blueprint = equipment.cells[cell];
        if (!*blueprint) continue;
        const unsigned id = ReadCompanionGearId(image, hero, blueprint);
        if (!id) return false;
        auto& item = equipped.cells[cell].item;
        item.owner = owner;
        item.heroPbg = hero.heroPbg;
        item.itemId = id;
        static_assert(sizeof(item.blueprint) == sizeof(equipment.cells[0]));
        const size_t bpLen = strnlen(blueprint, sizeof(item.blueprint));
        if (bpLen >= sizeof(item.blueprint)) return false;
        memcpy(item.blueprint, blueprint, bpLen + 1u);
        selection.gear[selection.gear_count++] = id;
    }
    char paintChapter[LSS_FROZEN_AI_PAINT_KEY_CAP] = {};
    LssArmyPainterPalette palette = {};
    if (!ReadLocalCompanionStartPaint(image, GetCurrentThreadId(), nativeItem, hero.heroPbg, profile.paint,
                                      paintChapter, palette) && profile.paint.present) return false;
    *ready = {image, hero, equipped, {ready, &VerifyReadyCompanion}, {}};
    memcpy(ready->paintChapter, paintChapter, sizeof(ready->paintChapter));
    ready->paintPalette = palette;
    *slot = selection;
    return true;
}

bool ReadLocalStartSelection(unsigned imageBase, unsigned lobby, unsigned confirmedMode,
                             const char* payload, LocalStartSelection* selection) {
    if (!selection) return false;
    *selection = {};
    if (!imageBase || imageBase > UINT_MAX - dow2::kLastStandLobbyVtableRva ||
        (confirmedMode != LSS_MODE_SOLO && confirmedMode != LSS_MODE_AI) ||
        !payload || strnlen(payload, kLocalStartPayloadCapacity) == kLocalStartPayloadCapacity) return false;
    unsigned mode = 0u, index = 0u;
    if (!lss::ui::ReadMovieCallbackUnsigned(payload, &mode, true) || mode != confirmedMode ||
        !lss::ui::ReadMovieCallbackUnsigned(payload, &index, false)) return false;

    lss::ui::LocalMatchMapBorrowedKey map;
    dow2::BorrowNativeLastStandSelectedMap(imageBase, lobby, imageBase + dow2::kLastStandLobbyVtableRva, &map);
    if (map.status != lss::ui::LocalMatchMapKeyStatus::Ready || map.index != index ||
        !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, map.key, static_cast<int>(map.bytes), nullptr, 0))
        return false;
    selection->mode = mode;
    selection->mapIndex = index;
    memcpy(selection->mapKey, map.key, map.bytes + 1u);
    return true;
}

bool StartLocalMatch(unsigned imageBase, const dow2::NativeLastStandLobbyMovie& lobby, unsigned confirmedMode,
                     const char* payload, const LocalStartPorts& ports) {
    const unsigned form = static_cast<unsigned>(reinterpret_cast<uintptr_t>(lobby.form));
    LocalStartSelection selection;
    if (!ports || !ReadLocalStartSelection(imageBase, form, confirmedMode, payload, &selection))
        return false;

    wchar_t executable[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, executable, ARRAYSIZE(executable));
    if (!length || length >= ARRAYSIZE(executable)) return false;
    const char* scenarioKey = ResolveLocalScenario(executable, selection.mapKey);
    const auto* scenario = dow2::FindNativeLastStandScenario(imageBase, scenarioKey);
    dow2::NativeLastStandHostLoadout host;
    LocalHostMissionLoadout hostLoadout = {};
    if (!scenario || !dow2::ReadNativeLastStandHostLoadout(imageBase, &host) ||
        !CopyNativeHostEquipment(imageBase, host, &hostLoadout)) return false;
    const auto mode = static_cast<LssGlobalModeV1>(selection.mode);
    const auto* saved = FindLocalHostProfile(mode, hostLoadout.squad);
    if (saved || HasUnearnedLocalHostPrestige(hostLoadout)) {
        // A first local Start may inherit a prestige-only award equipped in
        // stock Final Stand that this hero never earned in Retribution.
        FinalStandHostProfile baseline = {};
        if (!saved) {
            baseline.mode = mode;
            if (!dow2::ReadNativeLastStandHostLevel(imageBase, host, &baseline.level)) return false;
            lstrcpynA(baseline.hero, hostLoadout.squad, ARRAYSIZE(baseline.hero));
        }
        LocalHostMissionLoadout projected = {};
        if (!ProjectLocalHostEquipment(saved ? *saved : baseline, hostLoadout, &projected)) return false;
        if (saved) {
            projected.displayLevel = saved->level;
            projected.displayThread = GetCurrentThreadId();
        }
        hostLoadout = projected;
    }
    const LocalStartRoute route = {selection, scenarioKey, scenario, host};

    NativeLocalStartParty party = {};
    if (!ports.freeze(ports.context, selection, &party) || !party.freezeGeneration) return false;

    dow2::ReadNativeLastStandHostPaintChapter(imageBase, GetCurrentThreadId(), lobby, host,
                                             hostLoadout.paintChapter, &hostLoadout.paintPalette);
    if (!missionPlan.Publish(ports.query, party, &route, &hostLoadout, imageBase)) {
        ports.cancel(ports.context, party.freezeGeneration);
        return false;
    }

    dow2::NativeLastStandLobbyMovie live;
    LocalStartSelection current;
    dow2::NativeLastStandHostLoadout currentHost;
    if (dow2::ReadCurrentNativeLastStandLobbyMovie(imageBase, &live) && live == lobby &&
        ReadLocalStartSelection(imageBase, form, confirmedMode, payload, &current) &&
        strcmp(selection.mapKey, current.mapKey) == 0 &&
        dow2::FindNativeLastStandScenario(imageBase, route.scenarioKey) == route.nativeScenario &&
        dow2::ReadNativeLastStandHostLoadout(imageBase, &currentHost) && currentHost == route.hostLoadout) {
        // Clear any staged native Final Stand map files before starting a SOLO/AI
        // match so staged NIS/atmosphere files cannot leak into survive01/survive_lssfs_*.
        ClearStagedNativeFinalStandMap();
        const bool launched = ports.launch
            ? ports.launch(ports.context, route, party.freezeGeneration, party.hostId)
            : !party.hostId && StartPreparedLocalLastStand(imageBase, route, party.freezeGeneration);
        if (launched) return true;
    }
    missionPlan.Cancel(party.freezeGeneration);
    ports.cancel(ports.context, party.freezeGeneration);
    return false;
}

bool LocalCompanionPlanPublisher::Publish(LssQuerySessionStateV1Fn query, const NativeLocalStartParty& party,
                                          const LocalStartRoute* route, const LocalHostMissionLoadout* hostLoadout,
                                          unsigned image) {
    const unsigned mode = route ? route->selection.mode : static_cast<unsigned>(LSS_MODE_VANILLA);
    const char* scenarioKey = route ? route->scenarioKey : nullptr;
    const size_t bytes = scenarioKey ? strnlen(scenarioKey, sizeof(pendingScenarioKey_)) : 0u;
    if (route && ((mode != LSS_MODE_SOLO && mode != LSS_MODE_AI) ||
        !bytes || bytes == sizeof(pendingScenarioKey_) || !hostLoadout || !hostLoadout->squad[0])) return false;
    LocalCompanionPlan plan = {};
    if (!PrepareCompanionParty(query, party, mode, route != nullptr, image, &plan)) return false;
    AcquireSRWLockExclusive(&lock_);
    const bool fresh = plan.freezeGeneration > lastFreezeGeneration_;
    if (fresh) {
        lastFreezeGeneration_ = plan.freezeGeneration;
        pending_ = plan;
        pendingHost_ = hostLoadout ? *hostLoadout : LocalHostMissionLoadout{};
        if (route) memcpy(pendingScenarioKey_, scenarioKey, bytes + 1u);
        else pendingScenarioKey_[0] = '\0';
    }
    ReleaseSRWLockExclusive(&lock_);
    return fresh;
}

bool LocalCompanionPlanPublisher::MatchesPending(unsigned freezeGeneration, unsigned hostId) const {
    return freezeGeneration && hostId && pending_.freezeGeneration == freezeGeneration && pending_.hostId == hostId;
}

bool LocalCompanionPlanPublisher::MatchesDeferred(unsigned freezeGeneration) const {
    return freezeGeneration && pending_.freezeGeneration == freezeGeneration &&
        !pending_.hostId && pendingScenarioKey_[0];
}

bool LocalCompanionPlanPublisher::HasPending(unsigned freezeGeneration, unsigned hostId, const char* scenarioKey) {
    AcquireSRWLockShared(&lock_);
    const bool matches = MatchesPending(freezeGeneration, hostId) &&
        (scenarioKey ? pendingScenarioKey_[0] && strcmp(pendingScenarioKey_, scenarioKey) == 0 :
                       !pendingScenarioKey_[0]);
    ReleaseSRWLockShared(&lock_);
    return matches;
}

bool LocalCompanionPlanPublisher::HasPendingDeferred(const char* scenarioKey, unsigned freezeGeneration) {
    return CopyDeferred(scenarioKey, freezeGeneration, nullptr);
}

bool LocalCompanionPlanPublisher::CopyDeferred(const char* scenarioKey, unsigned freezeGeneration,
                                             LocalCompanionPlan* plan) {
    if (plan) *plan = {};
    if (!scenarioKey) return false;
    AcquireSRWLockShared(&lock_);
    const bool matches = MatchesDeferred(freezeGeneration) && strcmp(pendingScenarioKey_, scenarioKey) == 0;
    if (matches && plan) *plan = pending_;
    ReleaseSRWLockShared(&lock_);
    return matches;
}

void LocalCompanionPlanPublisher::ClearPending() {
    pending_ = {};
    pendingHost_ = {};
    pendingScenarioKey_[0] = '\0';
}

void LocalCompanionPlanPublisher::ConsumePending(LocalCompanionPlan* plan, LocalHostMissionLoadout* hostLoadout) {
    *plan = pending_;
    if (hostLoadout) *hostLoadout = pendingHost_;
    ClearPending();
}

bool LocalCompanionPlanPublisher::Take(unsigned freezeGeneration, unsigned hostId, LocalCompanionPlan* plan,
                                       LocalHostMissionLoadout* hostLoadout) {
    if (!plan) return false;
    *plan = {};
    if (hostLoadout) *hostLoadout = {};
    AcquireSRWLockExclusive(&lock_);
    const bool matches = MatchesPending(freezeGeneration, hostId);
    if (matches) ConsumePending(plan, hostLoadout);
    ReleaseSRWLockExclusive(&lock_);
    return matches;
}

bool LocalCompanionPlanPublisher::TakeDeferred(unsigned freezeGeneration, const LocalCompanionPlayerIds& playerIds,
                                               LocalCompanionPlan* plan, LocalHostMissionLoadout* hostLoadout) {
    if (!plan || !hostLoadout) return false;
    *plan = {};
    *hostLoadout = {};
    if (!ValidPartyPlayerIds(playerIds)) return false;

    AcquireSRWLockExclusive(&lock_);
    const bool matches = MatchesDeferred(freezeGeneration);
    if (matches) {
        ConsumePending(plan, hostLoadout);
        plan->hostId = playerIds.hostId;
        for (unsigned slot = 0; slot < kCompanionPartySlots; ++slot)
            plan->companions[slot].playerId = playerIds.companions[slot];
    }
    ReleaseSRWLockExclusive(&lock_);
    return matches;
}

void LocalCompanionPlanPublisher::Cancel(unsigned freezeGeneration) {
    AcquireSRWLockExclusive(&lock_);
    if (freezeGeneration && freezeGeneration >= lastFreezeGeneration_) {
        lastFreezeGeneration_ = freezeGeneration;
        ClearPending();
    }
    ReleaseSRWLockExclusive(&lock_);
}

bool TakeLocalMissionPlan(unsigned freezeGeneration, unsigned hostId, LocalCompanionPlan* plan,
                          LocalHostMissionLoadout* hostLoadout) {
    return FinalStandHostActive() && missionPlan.Take(freezeGeneration, hostId, plan, hostLoadout);
}

bool TakeDeferredLocalMissionPlan(unsigned freezeGeneration, const LocalCompanionPlayerIds& playerIds,
                                 LocalCompanionPlan* plan, LocalHostMissionLoadout* hostLoadout) {
    return FinalStandHostActive() && missionPlan.TakeDeferred(freezeGeneration, playerIds, plan, hostLoadout);
}

bool HasPendingLocalCompanionPlan(const char* observedScenarioKey, unsigned freezeGeneration) {
    return FinalStandHostActive() && missionPlan.HasPendingDeferred(observedScenarioKey, freezeGeneration);
}

bool CopyPendingLocalCompanionPlan(const char* observedScenarioKey, unsigned freezeGeneration,
                                   LocalCompanionPlan* plan) {
    return plan && FinalStandHostActive() &&
        missionPlan.CopyDeferred(observedScenarioKey, freezeGeneration, plan);
}

bool BindPendingLocalCompanionScar(void* scar, const char* observedScenarioKey, unsigned freezeGeneration) {
    return scar && HasPendingLocalCompanionPlan(observedScenarioKey, freezeGeneration) &&
        BindLocalCompanionMissionScar(scar, freezeGeneration, 0u);
}

namespace {

SRWLOCK g_openPlanLock = SRWLOCK_INIT;
OpenMissionPlan g_pendingOpenPlan = {};
unsigned g_lastOpenGeneration = 0u;

const char* HeroBasename(const char* path) {
    return lss::BlueprintBasename(path);
}

bool FillCompactPeerIntoHostLoadout(const lss::open_sync::CompactPeerSlot& src,
                                     bool isLocal, DWORD displayThread,
                                     LocalHostMissionLoadout* dst) {
    if (!dst || !src.occupied) return false;
    *dst = {};
    const char* heroBp = AuthoredHeroBlueprint(src.heroIndex);
    if (!heroBp || strlen(heroBp) >= sizeof(dst->squad)) return false;
    strcpy(dst->squad, heroBp);
    const unsigned wgCount = AuthoredWargearCount();
    for (unsigned k = 0u; k < src.gearCount && k < LSS_FROZEN_HOST_GEAR_MAX; ++k) {
        const unsigned id = src.items[k].itemId;
        if (!id || id > wgCount) return false;
        const char* bp = AuthoredWargearBlueprint(id - 1u);
        if (!bp || strlen(bp) >= lss::ui::kHeroSelectionFilenameCapacity) return false;
        const unsigned cell = src.hasCells ? src.items[k].cellIndex : k;
        if (cell >= dow2::kNativeLastStandGearCells || dst->equipped[cell][0]) return false;
        strcpy(dst->equipped[cell], bp);
    }
    dst->displayLevel = src.level;
    dst->displayThread = isLocal ? displayThread : 0u;
    if (src.hasPaint && LssFrozenAiPaintKeySafeV1(src.chapterKey)) {
        lstrcpynA(dst->paintChapter, src.chapterKey, ARRAYSIZE(dst->paintChapter));
        dst->paintPalette = src.palette;
    }
    return true;
}

} // namespace

unsigned AuthoredRandomSquadCount() { return ARRAYSIZE(kRandomSquads); }

const char* AuthoredRandomSquadAt(unsigned index) {
    return index < ARRAYSIZE(kRandomSquads) ? kRandomSquads[index] : nullptr;
}

int FindAuthoredRandomSquadIndex(const char* blueprint) {
    if (!blueprint) return -1;
    for (unsigned i = 0u; i < ARRAYSIZE(kRandomSquads); ++i) {
        if (SameBlueprint(kRandomSquads[i], blueprint)) return static_cast<int>(i);
    }
    return -1;
}

bool BuildOpenMissionPlanFromV3(unsigned imageBase, DWORD displayThread,
                                const lss::open_sync::SyncSnapshotV3Payload& v3,
                                unsigned localHumanIndex, OpenMissionPlan* out) {
    (void)imageBase;
    if (!out || !lss::open_sync::ValidateSnapshotV3Payload(v3) ||
        !v3.hasArenaKey || !v3.arenaKey[0] ||
        (v3.guestCount != 1u && v3.guestCount != 2u) ||
        localHumanIndex > v3.guestCount) {
        return false;
    }
    OpenMissionPlan plan = {};
    plan.freezeGeneration = v3.session.freeze_generation;
    lstrcpynA(plan.scenarioKey, v3.arenaKey, ARRAYSIZE(plan.scenarioKey));
    plan.humanCount = 1u + v3.guestCount;
    plan.localHumanIndex = localHumanIndex;
    plan.origAiSlot = v3.origAiSlot;
    if (!FillCompactPeerIntoHostLoadout(v3.hostSlot, localHumanIndex == 0u, displayThread, &plan.humans[0])) {
        return false;
    }
    for (unsigned g = 0u; g < v3.guestCount; ++g) {
        if (!FillCompactPeerIntoHostLoadout(v3.guestSlots[g], localHumanIndex == (1u + g),
                                            displayThread, &plan.humans[1u + g])) {
            return false;
        }
    }
    plan.companions[0].kind = LSS_SLOT_HUMAN;
    if (v3.guestCount == 2u) {
        plan.companions[1].kind = LSS_SLOT_HUMAN;
    } else {
        const LssSessionSlotV1& aiSlot = v3.session.slots[1];
        auto& dst = plan.companions[1];
        dst.kind = static_cast<LssSlotKindV1>(aiSlot.kind);
        if (dst.kind == LSS_SLOT_AI_RANDOM) {
            dst.randomLevel = aiSlot.level;
            const unsigned randIdx = v3.hasRandomPaint ? (v3.randomPaints[0].race % ARRAYSIZE(kRandomSquads)) : 0u;
            // The host generation in the frozen party is shared by every participant.
            const unsigned seed = v3.session.freeze_generation ^ v3.hostSlot.uidLo ^ v3.hostSlot.uidHi;
            if (!RollRandomCompanionEquipment(kRandomSquads[randIdx], dst.randomLevel, seed, &dst.loadout)) return false;
            if (v3.hasRandomPaint && v3.randomPaints[0].valid &&
                LssFrozenAiPaintKeySafeV1(v3.randomPaints[0].chapter_key)) {
                lstrcpynA(dst.paintChapter, v3.randomPaints[0].chapter_key, ARRAYSIZE(dst.paintChapter));
            }
        } else if (dst.kind == LSS_SLOT_AI_CUSTOM) {
            const char* foundHero = nullptr;
            for (unsigned h = 0u; h < AuthoredHeroCount(); ++h) {
                const char* bp = AuthoredHeroBlueprint(h);
                if (bp && _stricmp(HeroBasename(bp), aiSlot.hero) == 0) {
                    foundHero = bp;
                    break;
                }
            }
            if (!foundHero) return false;
            dst.loadout.squadBlueprint = foundHero;
            dst.loadout.equippedCount = aiSlot.gear_count;
            const unsigned wgCount = AuthoredWargearCount();
            for (unsigned k = 0u; k < aiSlot.gear_count && k < kHeroGearMax; ++k) {
                const unsigned id = aiSlot.gear[k];
                if (!id || id > wgCount) return false;
                const char* bp = AuthoredWargearBlueprint(id - 1u);
                if (!bp || strlen(bp) >= lss::ui::kHeroSelectionFilenameCapacity) return false;
                strcpy(dst.loadout.equipped[k], bp);
            }
            if (v3.hasCustomPaint && v3.customPaint.has_paint &&
                LssFrozenAiPaintKeySafeV1(v3.customPaint.chapter_key)) {
                lstrcpynA(dst.paintChapter, v3.customPaint.chapter_key, ARRAYSIZE(dst.paintChapter));
                plan.customPaintPalette = v3.customPaint.palette;
            }
        } else if (dst.kind != LSS_SLOT_EMPTY) {
            return false;
        }
    }
    *out = plan;
    return true;
}

bool PublishOpenMissionPlan(const OpenMissionPlan& plan) {
    if (!FinalStandHostActive() || !plan.freezeGeneration || !plan.scenarioKey[0] ||
        (plan.humanCount != 2u && plan.humanCount != 3u) || plan.localHumanIndex >= plan.humanCount) {
        return false;
    }
    AcquireSRWLockExclusive(&g_openPlanLock);
    const bool fresh = plan.freezeGeneration > g_lastOpenGeneration;
    if (fresh) {
        g_lastOpenGeneration = plan.freezeGeneration;
        g_pendingOpenPlan = plan;
    }
    ReleaseSRWLockExclusive(&g_openPlanLock);
    return fresh;
}

bool HasPendingOpenMissionPlan(const char* observedScenarioKey, unsigned freezeGeneration) {
    return CopyPendingOpenMissionPlan(observedScenarioKey, freezeGeneration, nullptr);
}

bool CopyPendingOpenMissionPlan(const char* observedScenarioKey, unsigned freezeGeneration,
                                OpenMissionPlan* out) {
    if (out) *out = {};
    if (!observedScenarioKey || !observedScenarioKey[0] || !freezeGeneration || !FinalStandHostActive()) {
        return false;
    }
    AcquireSRWLockShared(&g_openPlanLock);
    const bool matches = g_pendingOpenPlan.freezeGeneration == freezeGeneration &&
        strcmp(g_pendingOpenPlan.scenarioKey, observedScenarioKey) == 0;
    if (matches && out) *out = g_pendingOpenPlan;
    ReleaseSRWLockShared(&g_openPlanLock);
    return matches;
}

bool TakeDeferredOpenMissionPlan(unsigned freezeGeneration, const LocalCompanionPlayerIds& playerIds,
                                 OpenMissionPlan* out) {
    if (!out || !freezeGeneration || !FinalStandHostActive() || !ValidPartyPlayerIds(playerIds)) {
        return false;
    }
    *out = {};
    AcquireSRWLockExclusive(&g_openPlanLock);
    const bool matches = g_pendingOpenPlan.freezeGeneration == freezeGeneration;
    if (matches) {
        *out = g_pendingOpenPlan;
        g_pendingOpenPlan = {};
        out->companions[0].playerId = playerIds.companions[0];
        out->companions[1].playerId = playerIds.companions[1];
    }
    ReleaseSRWLockExclusive(&g_openPlanLock);
    return matches;
}

void CancelOpenMissionPlan(unsigned freezeGeneration) {
    AcquireSRWLockExclusive(&g_openPlanLock);
    if (!freezeGeneration || freezeGeneration >= g_lastOpenGeneration) {
        if (freezeGeneration > g_lastOpenGeneration) g_lastOpenGeneration = freezeGeneration;
        g_pendingOpenPlan = {};
    }
    ReleaseSRWLockExclusive(&g_openPlanLock);
}

bool BindPendingOpenCompanionScar(void* scar, const char* observedScenarioKey, unsigned freezeGeneration) {
    return scar && HasPendingOpenMissionPlan(observedScenarioKey, freezeGeneration) &&
        BindLocalCompanionMissionScar(scar, freezeGeneration, 0u);
}

} // namespace lss::final_stand

extern "C" __declspec(dllexport) BOOL WINAPI LssFsReadLocalStartSelectionV1(
        void* lobby, unsigned confirmedMode, const char* payload, lss::final_stand::LocalStartSelection* selection) {
    using namespace lss::final_stand;
    if (!selection) return FALSE;
    *selection = {};
    return FinalStandHostActive() && ReadLocalStartSelection(
        static_cast<unsigned>(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr))),
        static_cast<unsigned>(reinterpret_cast<uintptr_t>(lobby)), confirmedMode, payload, selection);
}

extern "C" __declspec(dllexport) BOOL WINAPI LssFsPublishLocalCompanionPlanV1(
    LssQuerySessionStateV1Fn query, const lss::final_stand::NativeLocalStartPartyV1* party) {
    using namespace lss::final_stand;
    if (!party || !FinalStandHostActive()) return FALSE;
    NativeLocalStartParty current = {};
    static_cast<NativeLocalStartPartyV1&>(current) = *party;
    return missionPlan.Publish(query, current);
}

extern "C" __declspec(dllexport) BOOL WINAPI LssFsTakeLocalCompanionPlanV1(
    unsigned freezeGeneration, unsigned hostId, lss::final_stand::LocalCompanionPlanV1* plan) {
    using namespace lss::final_stand;
    if (!plan) return FALSE;
    LocalCompanionPlan current = {};
    const bool found = TakeLocalMissionPlan(freezeGeneration, hostId, &current, nullptr);
    *plan = current;
    return found;
}

extern "C" __declspec(dllexport) void WINAPI LssFsCancelLocalCompanionPlanV1(unsigned freezeGeneration) {
    lss::final_stand::missionPlan.Cancel(freezeGeneration);
}

extern "C" __declspec(dllexport) BOOL WINAPI LssFsBindLocalCompanionMissionV1(
        void* missionLua, unsigned freezeGeneration, unsigned hostId) {
    using namespace lss::final_stand;
    return missionLua && FinalStandHostActive() && missionPlan.HasPending(freezeGeneration, hostId) &&
           BindLocalCompanionMissionLua(missionLua, freezeGeneration, hostId);
}

extern "C" __declspec(dllexport) BOOL WINAPI LssFsBindLocalCompanionScarV1(
        void* scar, const char* scenarioKey, unsigned freezeGeneration, unsigned hostId) {
    using namespace lss::final_stand;
    return scar && scenarioKey && FinalStandHostActive() &&
           missionPlan.HasPending(freezeGeneration, hostId, scenarioKey) &&
           BindLocalCompanionMissionScar(scar, freezeGeneration, hostId);
}
