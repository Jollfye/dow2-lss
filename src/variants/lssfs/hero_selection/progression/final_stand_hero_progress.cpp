#include "final_stand_hero_progress.h"

#include <string.h>
#include "../../../../core/session/session_state.h"
#include "../../runtime/final_stand_host.h"
#include "../roster/final_stand_roster.h"

namespace lss {
namespace final_stand {
namespace {

struct AuthoredLevel {
    unsigned titleUcs;
    unsigned firstRewardIndex;
};

struct AuthoredHero {
    const char* blueprint;
    const char* portrait;
    const char* smallPortrait;
    unsigned firstWargear;
    unsigned wargearCount;
};

#include "final_stand_roster.generated.h"

static_assert(ARRAYSIZE(kHeroes) == ARRAYSIZE(kHeroLevels), "Final Stand catalogue extent");
constexpr unsigned kMaximumLevel = ARRAYSIZE(kExperienceByLevel) - 1u;

struct CopiedRoster {
    const lss::ui::HeroSelectionCopiedRow* rows;
};

lss::ui::HeroSelectionRowRead ReadCopiedHero(void* context, unsigned row, lss::ui::HeroSelectionCopiedRow* out) {
    *out = static_cast<const CopiedRoster*>(context)->rows[row];
    return lss::ui::HeroSelectionRowRead::Copied;
}

int SelectedHero(const HeroProgressRequest& request) {
    if ((request.mode != LSS_MODE_SOLO && request.mode != LSS_MODE_AI) ||
        !request.owner || !request.heroPbg || !request.level || request.level > kMaximumLevel || !request.roster)
        return -1;

    CopiedRoster input = {request.roster};
    const lss::ui::HeroSelectionRosterPorts ports = {&input, &ReadCopiedHero, nullptr};
    lss::ui::HeroSelectionRowDiagnostic rows[ARRAYSIZE(kHeroes)];
    if (lss::ui::ReadHeroSelectionRosterRows(ports, request.rosterCount, rows, ARRAYSIZE(rows), &FindAuthoredHero))
        return -1;
    const auto* selected = lss::ui::FindNativeHeroSelectionRow(rows, request.rosterCount, request.nativeItem);
    if (!selected || selected->pbg != request.heroPbg) return -1;
    for (unsigned index = 0; index < request.rosterCount; ++index)
        if (index != request.nativeItem && rows[index].copied.pbg == request.heroPbg) return -1;
    return rows[request.nativeItem].canonical;
}

bool WargearMatchesEditor(const HeroProgressRequest& editor, unsigned owner, unsigned heroPbg, unsigned itemId,
                          const char (&blueprint)[lss::ui::kHeroSelectionFilenameCapacity]) {
    return owner == editor.owner && heroPbg == editor.heroPbg &&
        itemId && memchr(blueprint, '\0', sizeof(blueprint));
}

const AuthoredWargear* SelectedHeroWargear(const HeroProgressRequest& editor, const NativeHeroWargear& item) {
    if (!WargearMatchesEditor(editor, item.owner, item.heroPbg, item.itemId, item.blueprint)) return nullptr;
    const int hero = SelectedHero(editor);
    return hero >= 0 ? FindAuthoredHeroWargear(static_cast<unsigned>(hero), item.blueprint) : nullptr;
}

const AuthoredLevel* NextHeroLevel(unsigned hero, unsigned level) {
    return level && level < kMaximumLevel ? &kHeroLevels[hero][level] : nullptr;
}

} // namespace

int FindAuthoredHero(const char* blueprint) {
    for (unsigned hero = 0; hero < ARRAYSIZE(kHeroes); ++hero)
        if (SameBlueprint(kHeroes[hero].blueprint, blueprint)) return static_cast<int>(hero);
    return -1;
}

unsigned AuthoredHeroCount() {
    return ARRAYSIZE(kHeroes);
}

const char* AuthoredHeroBlueprint(unsigned hero) {
    return hero < ARRAYSIZE(kHeroes) ? kHeroes[hero].blueprint : nullptr;
}

const char* AuthoredHeroPortrait(unsigned hero) {
    return hero < ARRAYSIZE(kHeroes) ? kHeroes[hero].portrait : nullptr;
}

const char* AuthoredSmallHeroPortrait(unsigned hero) {
    return hero < ARRAYSIZE(kHeroes) ? kHeroes[hero].smallPortrait : nullptr;
}

unsigned AuthoredMaximumLevel() {
    return kMaximumLevel;
}

unsigned AuthoredWargearCount() {
    return ARRAYSIZE(kWargearBlueprints);
}

bool ReadAuthoredHeroExperience(unsigned level, AuthoredHeroExperience* out) {
    if (!out) return false;
    *out = {};
    if (!level || level > kMaximumLevel) return false;
    const unsigned next = level == kMaximumLevel ? level : level + 1u;
    *out = {kExperienceByLevel[level], kExperienceByLevel[next]};
    return true;
}

const AuthoredWargear* AuthoredHeroWargear(unsigned hero, unsigned& count) {
    count = 0u;
    if (hero >= ARRAYSIZE(kHeroes)) return nullptr;
    const auto& catalogue = kHeroes[hero];
    count = catalogue.wargearCount;
    return kHeroWargear + catalogue.firstWargear;
}

const AuthoredWargear* FindAuthoredHeroWargear(unsigned hero, const char* blueprint) {
    unsigned count = 0u;
    const auto* wargear = AuthoredHeroWargear(hero, count);
    for (unsigned index = 0; index < count; ++index) {
        const auto& gear = wargear[index];
        if (SameBlueprint(kWargearBlueprints[gear.blueprintIndex], blueprint)) return &gear;
    }
    return nullptr;
}

const char* AuthoredWargearBlueprint(unsigned blueprintIndex) {
    if (blueprintIndex >= ARRAYSIZE(kWargearBlueprints)) return nullptr;
    return kWargearBlueprints[blueprintIndex];
}

const char* FindAuthoredNextWargear(const char* blueprint, unsigned level) {
    const int hero = FindAuthoredHero(blueprint);
    const auto* next = hero >= 0 ? NextHeroLevel(static_cast<unsigned>(hero), level) : nullptr;
    return next ? AuthoredWargearBlueprint(next->firstRewardIndex) : nullptr;
}

bool ResolveHeroProgress(const HeroProgressRequest& request, HeroProgress* out) {
    if (!out) return false;
    *out = {};
    const int hero = SelectedHero(request);
    AuthoredHeroExperience experience;
    if (hero < 0 || !ReadAuthoredHeroExperience(request.level, &experience)) return false;
    const auto& current = kHeroLevels[hero][request.level - 1u];
    out->mode = request.mode;
    out->owner = request.owner;
    out->nativeItem = request.nativeItem;
    out->heroPbg = request.heroPbg;
    out->level = request.level;
    out->maximumLevel = kMaximumLevel;
    out->heroBlueprint = kHeroes[hero].blueprint;
    out->currentXp = experience.currentXp;
    out->requiredXp = experience.requiredXp;
    out->titleUcs = current.titleUcs;
    const auto* next = NextHeroLevel(static_cast<unsigned>(hero), request.level);
    if (!next) return true;
    out->nextTitleUcs = next->titleUcs;
    out->nextRewardBlueprint = AuthoredWargearBlueprint(next->firstRewardIndex);
    if (!out->nextRewardBlueprint) return true;
    const auto* reward = request.reward;
    if (reward && WargearMatchesEditor(request, reward->owner, reward->heroPbg, reward->itemId, reward->blueprint) &&
        reward->rewardLevel == request.level + 1u &&
        SameBlueprint(out->nextRewardBlueprint, reward->blueprint))
        out->nextRewardId = reward->itemId;
    return true;
}

bool ResolveHeroWargearLevel(const HeroProgressRequest& editor, const NativeHeroWargear& item,
                            HeroWargearLevel* out, const char** authoredBlueprint) {
    if (authoredBlueprint) *authoredBlueprint = nullptr;
    if (!out) return false;
    *out = {};
    const auto* gear = SelectedHeroWargear(editor, item);
    if (!gear) return false;
    auto access = HeroWargearAccess::RequiresNativeUnlock;
    if (gear->minimumLevel)
        access = gear->minimumLevel <= editor.level ? HeroWargearAccess::AvailableAtLevel :
                                                     HeroWargearAccess::RequiresHigherLevel;
    *out = {item.itemId, gear->minimumLevel, access};
    if (authoredBlueprint) *authoredBlueprint = kWargearBlueprints[gear->blueprintIndex];
    return true;
}

bool IsDefaultHeroWargear(const HeroProgressRequest& editor, const NativeHeroWargear& item) {
    const auto* gear = SelectedHeroWargear(editor, item);
    return gear && gear->isDefault;
}

} // namespace final_stand
} // namespace lss

extern "C" __declspec(dllexport) BOOL WINAPI LssFsResolveHeroProgressV1(
    const lss::final_stand::HeroProgressRequest* request, lss::final_stand::HeroProgress* result) {
    if (!result) return FALSE;
    *result = {};
    const DWORD host = static_cast<DWORD>(lss::final_stand::HostStatus::FinalStandHostObserved);
    return request && LssFsQueryHostStatusV1() == host && lss::final_stand::ResolveHeroProgress(*request, result);
}

extern "C" __declspec(dllexport) BOOL WINAPI LssFsResolveHeroWargearLevelV1(
    const lss::final_stand::HeroProgressRequest* editor, const lss::final_stand::NativeHeroWargear* item,
    lss::final_stand::HeroWargearLevel* result) {
    if (!result) return FALSE;
    *result = {};
    const DWORD host = static_cast<DWORD>(lss::final_stand::HostStatus::FinalStandHostObserved);
    return editor && item && LssFsQueryHostStatusV1() == host &&
        lss::final_stand::ResolveHeroWargearLevel(*editor, *item, result);
}
