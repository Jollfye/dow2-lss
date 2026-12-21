#include "final_stand_hero_editor.h"

#include <string.h>
#include "../../../core/model/wargear/level_gear_normalization.h"
#include "../../../core/session/session_state.h"
#include "../../../adapters/dow2/ui/controls/movie_callback_payload.h"
#include "../runtime/final_stand_host.h"

namespace lss {
namespace final_stand {
namespace {

bool CheckHeroEditorWargear(const HeroProgressRequest& editor, const HeroEditorWargear& gear,
                            const HeroEditorGearPorts& ports, unsigned* locked, const char** why,
                            const char** companionMissionBlueprints = nullptr) {
    *locked = 0u;
    for (unsigned cell = 0; cell < ARRAYSIZE(gear.cells); ++cell) {
        const auto& item = gear.cells[cell].item;
        if (!item.itemId) continue;
        HeroWargearLevel level;
        const char** authored = companionMissionBlueprints ? &companionMissionBlueprints[cell] : nullptr;
        if (!ResolveHeroWargearLevel(editor, item, &level, authored)) {
            if (why) *why = "final_stand_wargear_identity_unproved";
            return false;
        }
        if (level.access == HeroWargearAccess::RequiresHigherLevel ||
            (companionMissionBlueprints && level.access == HeroWargearAccess::RequiresNativeUnlock))
            *locked |= 1u << cell;
    }
    if (*locked) {
        if (why) *why = lss::ui::kGearLevelLocked;
        return false;
    }
    return ports.verify(ports.context, editor, gear);
}

} // namespace

bool PrepareCompanionMissionLoadout(const HeroProgressRequest& editor, const HeroEditorWargear& equipped,
                                    const HeroEditorGearPorts& ports, CompanionMissionLoadout* result) {
    if (!result) return false;
    *result = {};

    HeroProgress progress;
    unsigned locked;
    const char* authoredBlueprints[kHeroGearMax] = {};
    if (editor.mode != LSS_MODE_AI || !ports.verify ||
        !ResolveHeroProgress(editor, &progress) ||
        !CheckHeroEditorWargear(editor, equipped, ports, &locked, nullptr, authoredBlueprints)) return false;

    result->squadBlueprint = progress.heroBlueprint;
    for (const char* blueprint : authoredBlueprints) {
        if (!blueprint) continue;
        lstrcpynA(result->equipped[result->equippedCount], blueprint, lss::ui::kHeroSelectionFilenameCapacity);
        ++result->equippedCount;
    }
    return true;
}

bool DecodeHeroEditorCallback(const HeroProgressRequest& editor, const char* callback,
                              const char* payload, HeroEditorEvent* event) {
    if (!event) return false;
    *event = {};
    if (!callback || !payload) return false;

    const bool levelSelected = strcmp(callback, kHeroEditorLevelCallback) == 0;
    const bool ready = strcmp(callback, kHeroEditorReadyCallback) == 0;
    if (!levelSelected && !ready && strcmp(callback, kHeroEditorRewardCallback) != 0) return false;

    unsigned fields[6] = {};
    const unsigned fieldCount = ready ? 4u : (levelSelected ? 5u : 6u);
    const size_t maximumPayload = fieldCount * 10u + fieldCount - 1u;
    if (strnlen(payload, maximumPayload + 1u) > maximumPayload) return false;
    for (unsigned index = 0; index < fieldCount; ++index) {
        if (!lss::ui::ReadMovieCallbackUnsigned(payload, &fields[index], index + 1u < fieldCount))
            return false;
    }

    const unsigned mode = fields[0];
    const unsigned owner = fields[1];
    const unsigned nativeItem = fields[2];
    const unsigned displayedLevel = fields[3];
    if (mode != editor.mode || owner != editor.owner || nativeItem != editor.nativeItem ||
        displayedLevel != editor.level) return false;

    HeroProgress progress;
    if (!ResolveHeroProgress(editor, &progress)) return false;

    HeroEditorAction action = HeroEditorAction::Ready;
    unsigned level = displayedLevel;
    unsigned rewardId = 0u;
    if (levelSelected) {
        level = fields[4];
        if (!level || level > progress.maximumLevel || level == progress.level) return false;
        action = HeroEditorAction::SelectLevel;
    } else if (!ready) {
        rewardId = fields[4];
        const unsigned show = fields[5];
        if (!rewardId || rewardId != progress.nextRewardId || show > 1u) return false;
        action = show ? HeroEditorAction::ShowNextWargear : HeroEditorAction::HideNextWargear;
    }

    *event = {action, mode, owner, nativeItem, progress.heroPbg, level, rewardId};
    return true;
}

bool PrepareHeroEditorLevelSelection(const HeroProgressRequest& editor, const char* payload,
                                     const HeroEditorWargear& equipped, const HeroEditorWargear* targetDefaults,
                                     const HeroEditorGearPorts& ports, HeroEditorLevelSelection* out) {
    if (!out) return false;
    *out = {};
    HeroEditorEvent event;
    if (!ports.verify || !DecodeHeroEditorCallback(editor, kHeroEditorLevelCallback, payload, &event))
        return false;
    unsigned sourceLocked;
    if (!CheckHeroEditorWargear(editor, equipped, ports, &sourceLocked, nullptr)) return false;

    HeroProgressRequest target = editor;
    target.level = event.level;
    target.reward = nullptr;
    unsigned targetLocked;
    const auto checkTarget = [&](const HeroEditorWargear& gear, const char** reason) {
        return CheckHeroEditorWargear(target, gear, ports, &targetLocked, reason);
    };
    const auto normalize = [&](HeroEditorWargear* gear, const char** reason) {
        if (!targetDefaults) return false;
        HeroEditorWargear candidate = equipped;
        for (unsigned cell = 0; cell < ARRAYSIZE(candidate.cells); ++cell) {
            if (!(targetLocked & (1u << cell))) continue;
            const auto& fallback = targetDefaults->cells[cell];
            if (fallback.item.itemId && !IsDefaultHeroWargear(target, fallback.item)) return false;
            candidate.cells[cell] = fallback;
        }
        unsigned remainingLocked;
        if (!CheckHeroEditorWargear(target, candidate, ports, &remainingLocked, reason)) return false;
        *gear = candidate;
        return true;
    };
    HeroEditorLevelSelection selection = {};
    if (!lss::ui::SelectGearForLevelChange(equipped, editor.level, target.level, checkTarget, normalize,
            &selection.gear, nullptr, "final_stand_target_wargear_unproved") ||
        !ResolveHeroProgress(target, &selection.progress)) return false;
    *out = selection;
    return true;
}

bool ConfirmHeroEditorLevelSelection(const HeroProgressRequest& editor, const char* payload,
                                     const HeroEditorWargear& equipped, const HeroEditorWargear* targetDefaults,
                                     const HeroEditorGearPorts& gear, const HeroEditorMoviePorts& movie,
                                     HeroEditorLevelSelection* out) {
    if (!out) return false;
    *out = {};
    HeroEditorLevelSelection candidate;
    if (!movie.invoke || !PrepareHeroEditorLevelSelection(editor, payload, equipped, targetDefaults, gear, &candidate))
        return false;
    const auto& progress = candidate.progress;
    const unsigned args[] = {progress.mode, progress.owner, progress.nativeItem, editor.level, progress.level};
    if (!movie.invoke(movie.context, "Receive_ConfirmLssHeroLevel", args, ARRAYSIZE(args))) return false;
    *out = candidate;
    return true;
}

} // namespace final_stand
} // namespace lss

extern "C" __declspec(dllexport) BOOL WINAPI LssFsPrepareCompanionMissionLoadoutV1(
    const lss::final_stand::HeroProgressRequest* editor, const lss::final_stand::HeroEditorWargear* equipped,
    const lss::final_stand::HeroEditorGearPorts* ports, lss::final_stand::CompanionMissionLoadout* result) {
    using namespace lss::final_stand;
    if (!result) return FALSE;
    *result = {};
    return editor && equipped && ports &&
           LssFsQueryHostStatusV1() == static_cast<DWORD>(HostStatus::FinalStandHostObserved) &&
           PrepareCompanionMissionLoadout(*editor, *equipped, *ports, result);
}

extern "C" __declspec(dllexport) BOOL WINAPI LssFsDecodeHeroEditorCallbackV1(
    const lss::final_stand::HeroProgressRequest* editor, const char* callback, const char* payload,
    lss::final_stand::HeroEditorEvent* event) {
    if (!event) return FALSE;
    *event = {};
    const DWORD host = static_cast<DWORD>(lss::final_stand::HostStatus::FinalStandHostObserved);
    return editor && LssFsQueryHostStatusV1() == host &&
        lss::final_stand::DecodeHeroEditorCallback(*editor, callback, payload, event);
}

extern "C" __declspec(dllexport) BOOL WINAPI LssFsPrepareHeroEditorLevelSelectionV1(
    const lss::final_stand::HeroProgressRequest* editor, const char* payload,
    const lss::final_stand::HeroEditorWargear* equipped, const lss::final_stand::HeroEditorWargear* targetDefaults,
    const lss::final_stand::HeroEditorGearPorts* ports, lss::final_stand::HeroEditorLevelSelection* result) {
    if (!result) return FALSE;
    *result = {};
    const DWORD host = static_cast<DWORD>(lss::final_stand::HostStatus::FinalStandHostObserved);
    return editor && equipped && ports && LssFsQueryHostStatusV1() == host &&
        lss::final_stand::PrepareHeroEditorLevelSelection(*editor, payload, *equipped, targetDefaults, *ports, result);
}

extern "C" __declspec(dllexport) BOOL WINAPI LssFsConfirmHeroEditorLevelSelectionV1(
    const lss::final_stand::HeroProgressRequest* editor, const char* payload,
    const lss::final_stand::HeroEditorWargear* equipped, const lss::final_stand::HeroEditorWargear* targetDefaults,
    const lss::final_stand::HeroEditorGearPorts* gear, const lss::final_stand::HeroEditorMoviePorts* movie,
    lss::final_stand::HeroEditorLevelSelection* result) {
    if (!result) return FALSE;
    *result = {};
    const DWORD host = static_cast<DWORD>(lss::final_stand::HostStatus::FinalStandHostObserved);
    return editor && equipped && gear && movie && LssFsQueryHostStatusV1() == host &&
        lss::final_stand::ConfirmHeroEditorLevelSelection(
            *editor, payload, *equipped, targetDefaults, *gear, *movie, result);
}
