#include "final_stand_loading_party.h"

#include "../match/host/final_stand_local_game_info.h"
#include "../lobby/start/final_stand_local_start.h"
#include "../../../adapters/dow2/ui/loading/loading_companion_presentation.h"
#include "../../../adapters/dow2/ui/loading/native_host_profile_identity.h"
#include "../../../ui/lobby/lobby_mode_selection.h"
#include "../../../adapters/dow2/ui/hero_selection/roster/native_hero_roster.h"
#include "../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include <string.h>

namespace lss::final_stand {
namespace {

struct LoadingCard {
    unsigned seat;
    dow2::NativeLoadingParticipant presentation;
    char squad[lss::ui::kHeroSelectionFilenameCapacity];
    bool needsPortraitDraw;
    bool attemptedRetry;
    DWORD lastRetry;
};

struct LoadingParty {
    unsigned image;
    NativeLocalScenarioInfo scenario;
    unsigned generation;
    bool isOpen;
    unsigned occupiedSeats;
    unsigned heroBlueprints[dow2::kLastStandDebriefSeats];
    LoadingCard cards[dow2::kLastStandDebriefSeats];
};

SRWLOCK partyLock = SRWLOCK_INIT;
LoadingParty active = {};

void ResolveLoadingPortrait(unsigned image, const char* squad, unsigned* blueprint,
                            dow2::NativeLoadingParticipant* card) {
    // The loading movie can acquire its type-7 pages after the lobby editor
    // closes. Read this movie's catalogue directly when its original page is
    // missing or has moved. No editor or world player ID is needed here.
    if (card->hasHeroId && *blueprint && dow2::ReadNativeType7HeroPbg(image, card->heroId) == *blueprint)
        return;
    unsigned pageCount = 0u;
    card->hasHeroId = *blueprint && dow2::ResolveNativeType7HeroId(image, *blueprint, &card->heroId, &pageCount);
    if (card->hasHeroId) return;
    if (!squad[0]) return;
    unsigned keys[dow2::kHostCardType7MaxPages], count = 0u;
    if (!dow2::CopyNativeType7HeroPages(image, keys, &count)) return;
    const auto filename = dow2::ResolveNativeBlueprintFilename(image);
    if (!filename) return;
    unsigned match = count;
    for (unsigned i = 0u; i < count; ++i) {
        if (!keys[i]) continue;
        char path[lss::ui::kHeroSelectionFilenameCapacity];
        if (!dow2::LoadingRangeReadable(keys[i], sizeof(unsigned)) ||
            !dow2::CopyNativeHeroFilename(reinterpret_cast<unsigned>(filename(reinterpret_cast<void*>(keys[i]))),
                                          path, sizeof(path))) return;
        if (!SameBlueprint(path, squad)) continue;
        if (match != count) return;
        match = i;
    }
    if (match == count || dow2::ReadNativeType7HeroPbg(image, match) != keys[match]) return;
    *blueprint = keys[match];
    card->heroId = match;
    card->hasHeroId = true;
}

bool ReadLoadingParticipant(unsigned gameInfo, unsigned nativeSlot, unsigned index,
                            dow2::NativeLoadingParticipant* out, dow2::LoadingCardRead request) {
    if (!out || index >= dow2::kLastStandDebriefSeats) return false;

    AcquireSRWLockShared(&partyLock);
    const bool retry = request == dow2::LoadingCardRead::RetryPortrait;
    const auto& saved = active.cards[index];
    if (retry && (!saved.needsPortraitDraw ||
                  (saved.attemptedRetry && GetTickCount() - saved.lastRetry < 50u))) {
        ReleaseSRWLockShared(&partyLock);
        return false;
    }
    const auto scenario = active.scenario;
    const unsigned image = active.image, generation = active.generation;
    const bool open = active.isOpen, occupied = (active.occupiedSeats & (1u << index)) != 0u;
    unsigned blueprint = active.heroBlueprints[index];
    const unsigned initialBlueprint = blueprint;
    auto card = active.cards[index];
    ReleaseSRWLockShared(&partyLock);

    NativeLocalScenarioInfo current;
    const bool localHost = !open && index == 0u;
    if (open) {
        if (!occupied || !ReadCurrentAnyScenarioInfo(image, &current) ||
            strcmp(current.key, scenario.key) != 0 ||
            (gameInfo && gameInfo != current.gameInfo)) return false;
        const unsigned seat = ReadOpenLoadingSeat(current.gameInfo, index, card.presentation.companionName);
        if (!seat || (nativeSlot && nativeSlot != seat)) return false;
    } else {
        if (!card.seat || (nativeSlot && nativeSlot != card.seat) ||
            (gameInfo && gameInfo != scenario.gameInfo) || !ReadCurrentLocalScenarioInfo(image, &current) ||
            current.gameInfo != scenario.gameInfo || strcmp(current.key, scenario.key) != 0) return false;
        if (localHost) {
            if (!blueprint || request == dow2::LoadingCardRead::Seat ||
                ReadLocalHostLoadingSeat(current.gameInfo) != card.seat) return false;
        } else if (ReadNamedLocalCompanionSeat(current.gameInfo, index, card.presentation.companionName) != card.seat) {
            return false;
        }
    }

    if (request != dow2::LoadingCardRead::Seat) {
        ResolveLoadingPortrait(image, card.squad, &blueprint, &card.presentation);
        AcquireSRWLockExclusive(&partyLock);
        auto& savedCard = active.cards[index];
        const bool sameParty = active.isOpen == open && active.image == image && active.generation == generation &&
            strcmp(active.scenario.key, scenario.key) == 0 && strcmp(savedCard.squad, card.squad) == 0 &&
            (open || (active.scenario.gameInfo == current.gameInfo && savedCard.seat == card.seat)) &&
            (!localHost || active.heroBlueprints[index] == initialBlueprint);
        if (sameParty) {
            active.heroBlueprints[index] = blueprint;
            savedCard.presentation = card.presentation;
            savedCard.attemptedRetry = retry;
            // A progress callback requests a redraw. The detail draw completes it.
            if (retry) savedCard.lastRetry = GetTickCount();
            else savedCard.needsPortraitDraw = (localHost || card.squad[0]) && !card.presentation.hasHeroId;
        }
        ReleaseSRWLockExclusive(&partyLock);
        if (!sameParty || ((localHost || retry) && !card.presentation.hasHeroId)) return false;
    }
    *out = card.presentation;
    return true;
}

unsigned FindCompanionBlueprint(const lss::ui::HeroSelectionCopiedRow* rows, unsigned count, const char* squad) {
    unsigned pbg = 0u;
    for (unsigned row = 0u; row < count; ++row) {
        if (!SameBlueprint(rows[row].filename, squad)) continue;
        if (pbg || !rows[row].pbg) return 0u;
        pbg = rows[row].pbg;
    }
    return pbg;
}

void PrepareLoadingPortraits(LoadingParty& party, const char* const (&squads)[dow2::kLastStandDebriefSeats]) {
    lss::ui::HeroSelectionCopiedRow rows[dow2::kNativeHeroSelectorCapacity];
    unsigned count = 0u;
    if (!dow2::CopyNativeHeroRoster(party.image, rows, ARRAYSIZE(rows), &count)) count = 0u;
    for (unsigned i = 0; i < ARRAYSIZE(squads); ++i) {
        auto& card = party.cards[i];
        if (!squads[i]) continue;
        const size_t length = strnlen(squads[i], sizeof(card.squad));
        if (!length || length >= sizeof(card.squad)) continue;
        memcpy(card.squad, squads[i], length + 1u);
        card.needsPortraitDraw = true;
        const unsigned pbg = FindCompanionBlueprint(rows, count, card.squad);
        party.heroBlueprints[i] = pbg;
        unsigned pageCount = 0u;
        card.presentation.hasHeroId = pbg &&
            dow2::ResolveNativeType7HeroId(party.image, pbg, &card.presentation.heroId, &pageCount);
    }
}

bool PrepareLoadingCards(LoadingParty& party, const LocalCompanionPlan& plan, LocalGameInfoDraft& draft) {
    const char* squads[dow2::kLastStandDebriefSeats] = {};
    for (unsigned i = 0u; i < kCompanionPartySlots; ++i)
        squads[i + 1u] = plan.companions[i].loadout.squadBlueprint;
    PrepareLoadingPortraits(party, squads);
    if (!dow2::StartLocalLoadingCompanionRows(&ReadLoadingParticipant)) return false;

    for (unsigned i = 0u; i < kCompanionPartySlots; ++i) {
        auto& card = party.cards[i + 1u];
        if (!squads[i + 1u]) continue;
        card.presentation.companionName = lss::ui::kSlotKindCaptions[i];
        card.seat = draft.ConfigureCompanionName(i + 1u, card.presentation.companionName);
        if (!card.seat) return false;
    }
    return true;
}

} // namespace

void ClearLocalLoadingParty() {
    AcquireSRWLockExclusive(&partyLock);
    active = {};
    ReleaseSRWLockExclusive(&partyLock);
}

void CopyLocalDebriefHeroBlueprints(unsigned gameInfo, unsigned generation,
                                   unsigned (&blueprints)[dow2::kLastStandDebriefSeats]) {
    AcquireSRWLockShared(&partyLock);
    if (active.scenario.gameInfo == gameInfo && active.generation == generation)
        memcpy(blueprints, active.heroBlueprints, sizeof(blueprints));
    ReleaseSRWLockShared(&partyLock);
}

void CopyOpenDebriefHeroBlueprints(const char* scenarioKey, unsigned generation,
                                  unsigned (&blueprints)[dow2::kLastStandDebriefSeats]) {
    AcquireSRWLockShared(&partyLock);
    if (active.isOpen && active.generation == generation && strcmp(active.scenario.key, scenarioKey) == 0) {
        for (unsigned i = 0u; i < dow2::kLastStandDebriefSeats; ++i)
            if (active.heroBlueprints[i]) blueprints[i] = active.heroBlueprints[i];
    }
    ReleaseSRWLockShared(&partyLock);
}

void PrepareLocalLoadingParty(unsigned imageBase, const NativeLocalScenarioInfo& scenario,
                             unsigned freezeGeneration, LocalGameInfoDraft& draft) {
    ClearLocalLoadingParty();
    LocalCompanionPlan plan;
    if (!CopyPendingLocalCompanionPlan(scenario.key, freezeGeneration, &plan)) return;

    bool occupied = false;
    for (const auto& companion : plan.companions)
        occupied = occupied || companion.loadout.squadBlueprint;

    LoadingParty candidate = {imageBase, scenario, freezeGeneration, false, 0u, {}, {}};
    dow2::NativeLastStandHostLoadout host;
    if (dow2::ReadNativeLastStandHostLoadout(imageBase, &host))
        candidate.heroBlueprints[0] = host.heroPbg;
    if (occupied && !PrepareLoadingCards(candidate, plan, draft))
        for (auto& card : candidate.cards) card = {};
    if (candidate.heroBlueprints[0] && dow2::StartLocalLoadingCompanionRows(&ReadLoadingParticipant)) {
        candidate.cards[0].seat = ReadLocalHostLoadingSeat(scenario.gameInfo);
        candidate.cards[0].needsPortraitDraw = candidate.cards[0].seat != 0u;
    }
    AcquireSRWLockExclusive(&partyLock);
    active = candidate;
    ReleaseSRWLockExclusive(&partyLock);
}

void PrepareOpenLoadingParty(unsigned imageBase, const char* scenarioKey,
                             unsigned freezeGeneration, const OpenMissionPlan& plan) {
    ClearLocalLoadingParty();
    if (!imageBase || !scenarioKey || !*scenarioKey || !freezeGeneration ||
        (plan.humanCount != 2u && plan.humanCount != 3u)) return;
    LoadingParty candidate = {};
    candidate.image = imageBase;
    candidate.generation = freezeGeneration;
    candidate.isOpen = true;
    const size_t keyLen = strnlen(scenarioKey, sizeof(candidate.scenario.key));
    if (!keyLen || keyLen >= sizeof(candidate.scenario.key)) return;
    memcpy(candidate.scenario.key, scenarioKey, keyLen + 1u);
    candidate.occupiedSeats = (1u << plan.humanCount) - 1u;
    const char* squads[dow2::kLastStandDebriefSeats] = {};
    for (unsigned seat = 0u; seat < plan.humanCount; ++seat) squads[seat] = plan.humans[seat].squad;

    const auto& third = plan.companions[1];
    if (plan.humanCount == 2u && plan.origAiSlot < kCompanionPartySlots &&
        (third.kind == LSS_SLOT_AI_CUSTOM || third.kind == LSS_SLOT_AI_RANDOM) &&
        third.loadout.squadBlueprint) {
        candidate.occupiedSeats |= 1u << 2u;
        candidate.cards[2].presentation.companionName = lss::ui::kSlotKindCaptions[plan.origAiSlot];
        squads[2] = third.loadout.squadBlueprint;
    }

    PrepareLoadingPortraits(candidate, squads);
    dow2::StartLocalLoadingCompanionRows(&ReadLoadingParticipant);
    AcquireSRWLockExclusive(&partyLock);
    active = candidate;
    ReleaseSRWLockExclusive(&partyLock);
}

} // namespace lss::final_stand
