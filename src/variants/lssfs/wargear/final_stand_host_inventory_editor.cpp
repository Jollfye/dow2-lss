#include "final_stand_host_inventory_editor.h"

#include "final_stand_gear_presentation.h"
#include "../hero_selection/progression/final_stand_hero_progress.h"
#include "final_stand_host_equipment.h"
#include "../lobby/start/final_stand_local_start.h"
#include "../hero_selection/roster/final_stand_roster.h"
#include "../../../core/model/heroes/blueprint_identity.h"
#include "../../../ui/controls/level_control_labels.h"
#include <limits.h>
#include <stdio.h>
#include <vector>

namespace lss::final_stand {
namespace {

constexpr unsigned kAutomaticCell = kFinalStandHostGearCells;
constexpr unsigned kPrimaryWeaponCell = 5u;
constexpr unsigned kOffhandCell = 6u;
constexpr unsigned kEditCellCount = kAutomaticCell + 1u;
constexpr unsigned kClearCell = 0x80000000u;
static_assert(kEditCellCount == 8u);

struct InventoryProgressText {
    wchar_t level[16];
    wchar_t experience[256];
    unsigned full;
};

InventoryProgressText FormatInventoryProgress(unsigned image, unsigned level) {
    AuthoredHeroExperience experience;
    if (!ReadAuthoredHeroExperience(level, &experience) || experience.requiredXp > INT_MAX) return {};
    InventoryProgressText progress = {};
    (void)dow2::FormatDetachedInventoryProgress(
        image, level, experience.currentXp, experience.requiredXp, AuthoredMaximumLevel(),
        progress.level, ARRAYSIZE(progress.level),
        progress.experience, ARRAYSIZE(progress.experience), &progress.full);
    return progress;
}

bool AddGear(const HostInventoryEditor& editor, unsigned movieIndex, unsigned level, unsigned cellMask, bool fallback,
             const FinalStandGearPresentation* display = nullptr) {
    if (!display) display = FindFinalStandGearPresentation(movieIndex);
    if (!display || level > lss::ui::kSlotLevelItemCount) return false;
    char name[16] = {}, description[16] = {};
    if (display->nameUcs) snprintf(name, sizeof(name), "$%u", display->nameUcs);
    for (const unsigned id : display->descriptionUcs) {
        if (!id) continue;
        snprintf(description, sizeof(description), "$%u", id);
        break;
    }
    dow2::DetachedInventoryItem item = {};
    item.blueprint = movieIndex;
    item.cellMask = cellMask;
    item.nativeType = display->type;
    item.movieSlot = static_cast<int>(display->slot) - 1;
    item.nameA = name;
    item.levelText = level ? lss::ui::kSlotLevelLabels[level - 1u] : L"";
    item.basicTextA = description;
    item.iconPath = display->iconPath;
    item.quality = display->quality;
    item.isDefault = fallback;
    return dow2::AddDetachedInventoryItem(editor.image, editor.thread, editor.movie, editor.owner, item);
}

HostInventoryPresentation Present(const HostInventoryEditor& editor, unsigned hero, unsigned level,
                                  const LocalHostMissionLoadout& equipment, unsigned acceptedEdit = 0u) {
    unsigned slotValues[kFinalStandHostGearCells] = {};
    for (unsigned cell = 0; cell < kFinalStandHostGearCells; ++cell) {
        const char* path = equipment.equipped[cell];
        const auto* gear = *path ? FindAuthoredHeroWargear(hero, path) : nullptr;
        if (*path && !gear) return HostInventoryPresentation::EquipmentUnavailable;
        slotValues[cell] = gear ? gear->blueprintIndex + 1u : 0u;
    }
    const auto progress = FormatInventoryProgress(editor.image, level);
    const unsigned primary = slotValues[kPrimaryWeaponCell];
    const bool twoHanded = primary && IsFinalStandTwoHandedWeapon(primary - 1u);
    // The extra movie row represents the entity's own hardpoint when there
    // is no explicit offhand in the loadout sent to the game.
    if (!twoHanded && !slotValues[kOffhandCell] && FindFinalStandEntityOffhand(hero))
        slotValues[kOffhandCell] = AuthoredWargearCount() + 1u;
    return dow2::PresentDetachedInventory(editor.image, editor.thread, editor.movie, editor.owner,
                                          slotValues, progress.level, progress.experience,
                                          progress.full, twoHanded, acceptedEdit);
}

bool ApplyEdit(unsigned command, const FinalStandHostProfile& profile, const LocalHostMissionLoadout& native,
               const LocalHostMissionLoadout& equipment, FinalStandHostProfile* draft) {
    if (command >= kClearCell) return ClearLocalHostGear(profile, native, command - kClearCell, draft);
    const unsigned item = (command - 1u) / kEditCellCount;
    const unsigned cell = (command - 1u) % kEditCellCount;
    const char* blueprint = AuthoredWargearBlueprint(item);
    if (!blueprint) return false;
    for (const auto& equipped : equipment.equipped)
        if (SameBlueprint(equipped, blueprint)) return false;
    if (cell != kAutomaticCell) return EquipLocalHostGear(profile, native, cell, item, draft);

    for (unsigned slot = 0; slot < kFinalStandHostGearCells; ++slot)
        if (!equipment.equipped[slot][0] && EquipLocalHostGear(profile, native, slot, item, draft)) return true;
    for (unsigned slot = 0; slot < kFinalStandHostGearCells; ++slot)
        if (equipment.equipped[slot][0] && EquipLocalHostGear(profile, native, slot, item, draft)) return true;
    return false;
}

unsigned FindHeroBlueprintItem(const HostInventoryEditor& editor, unsigned heroIndex,
                              const LocalHostMissionLoadout& native, const char* blueprint) {
    if (!editor.heroPbg || !blueprint || !*blueprint) return 0u;
    const AuthoredWargear* gear = FindAuthoredHeroWargear(heroIndex, blueprint);
    if (gear && !gear->minimumLevel)
        return FindLocalHostPrestigeItem(editor.image, editor.heroPbg, native, blueprint, &editor.tooltipImage);
    const unsigned hintGroup = gear && !gear->isDefault ? gear->minimumLevel : 0u;
    return dow2::FindNativeLastStandHeroWargear(editor.image, editor.heroPbg, hintGroup, blueprint, nullptr,
                                                &editor.tooltipImage);
}

bool AddEntityOffhand(const HostInventoryEditor& editor, const FinalStandEntityOffhand& offhand) {
    const auto& display = offhand.display;
    wchar_t name[128] = {}, description[1024] = {};
    const unsigned index = AuthoredWargearCount();
    if (!dow2::CopyDetachedInventoryText(editor.image, display.nameUcs, name, ARRAYSIZE(name)) ||
        !dow2::CopyDetachedInventoryText(editor.image, display.descriptionUcs[0], description, ARRAYSIZE(description)))
        return AddGear(editor, index, 0u, 0u, true, &display);
    using Value = dow2::NativeLastStandMovieValue;
    const Value args[] = {Value::Number(editor.owner), Value::Number(index), Value::Number(display.type),
                          Value::Number(static_cast<int>(display.slot) - 1), Value::Text(name), Value::Text(description),
                          Value::Text(display.iconPath), Value::Number(display.quality)};
    Value result = {};
    return dow2::InvokeNativeLastStandInventoryMovie(editor.image, editor.thread, editor.movie,
        "Receive_LssFsAddEntityOffhand", &result, args, ARRAYSIZE(args)) &&
        result.type == Value::Type::Boolean && result.value.bits;
}

void ShowEntityOffhandComparison(const HostInventoryEditor& editor, unsigned hoverCode) {
    using Value = dow2::NativeLastStandMovieValue;
    const Value args[] = {Value::Number(editor.owner), Value::Number(hoverCode)};
    Value result = {};
    (void)dow2::InvokeNativeLastStandInventoryMovie(editor.image, editor.thread, editor.movie,
        "Receive_LssFsEntityOffhandTooltip", &result, args, ARRAYSIZE(args));
}

void SyncHoverTooltip(const HostInventoryEditor& editor, unsigned heroIndex,
                      const FinalStandHostProfile& profile, const LocalHostMissionLoadout& native,
                      bool forceRefresh) {
    unsigned hoverCode = 0u;
    if (!dow2::PollDetachedInventoryHover(editor.image, editor.thread, editor.movie, editor.owner, &hoverCode))
        return;
    if (!forceRefresh && hoverCode == editor.lastHoverCode) return;

    editor.lastHoverCode = hoverCode;
    if (editor.heroPbg && !editor.tooltipImage.Matches(editor.image) &&
        !editor.tooltipImage.Bind(editor.image, editor.thread)) return;
    dow2::HideNativeLastStandWargearTooltip(editor.image, &editor.tooltip, &editor.tooltipImage);
    const unsigned low = hoverCode & 0xFFFFFu;
    if (!hoverCode || !editor.heroPbg || !low) return;

    const unsigned tag = hoverCode & 0xF0000000u;
    const unsigned meta = (hoverCode >> 20) & 0xFFu;
    // The hardpoint's own clip publishes its stock generic hover.
    if (tag == 0x10000000u && meta == kOffhandCell && low == AuthoredWargearCount() + 1u) return;
    const unsigned itemPbg = FindHeroBlueprintItem(editor, heroIndex, native,
                                                  AuthoredWargearBlueprint(low - 1u));
    if (!itemPbg) return;

    if (tag == 0x10000000u) {
        (void)dow2::ShowNativeLastStandInventoryWargearTooltip(
            editor.image, itemPbg, true, 0u, &editor.tooltip, &editor.tooltipImage);
        return;
    }
    if (tag != 0x20000000u ||
        !dow2::ShowNativeLastStandInventoryWargearTooltip(
            editor.image, itemPbg, false, 0u, &editor.tooltip, &editor.tooltipImage))
        return;

    LocalHostMissionLoadout equipment = {};
    if (!ProjectLocalHostEquipment(profile, native, &equipment)) return;
    unsigned compSlot = 1u;
    const auto* primary = FindAuthoredHeroWargear(heroIndex, equipment.equipped[kPrimaryWeaponCell]);
    for (unsigned cell = 0u; cell < kFinalStandHostGearCells && compSlot <= 3u; ++cell) {
        if (meta & (1u << cell)) {
            const bool emptyHardpoint = cell == kOffhandCell && !equipment.equipped[cell][0] &&
                primary && !IsFinalStandTwoHandedWeapon(primary->blueprintIndex);
            if (emptyHardpoint) {
                if (FindFinalStandEntityOffhand(heroIndex)) ShowEntityOffhandComparison(editor, hoverCode);
                continue;
            }
            const unsigned compPbg = FindHeroBlueprintItem(editor, heroIndex, native, equipment.equipped[cell]);
            if (compPbg) {
                (void)dow2::ShowNativeLastStandInventoryWargearTooltip(
                    editor.image, compPbg, true, compSlot++, &editor.tooltip, &editor.tooltipImage);
            }
        }
    }
}

} // namespace

bool SetHostInventoryStockInput(unsigned image, DWORD thread, const dow2::NativeLastStandInventoryMovie& movie,
                                bool stock) {
    return dow2::SetDetachedInventoryStockInput(image, thread, movie, stock);
}

HostInventoryPresentation HostInventoryEditor::Begin(const FinalStandHostProfile& profile,
                                                       const LocalHostMissionLoadout& native) const {
    tooltipImage = {};
    const int hero = FindAuthoredHero(native.squad);
    LocalHostMissionLoadout equipment;
    if (hero < 0 || !ProjectLocalHostEquipment(profile, native, &equipment))
        return HostInventoryPresentation::EquipmentUnavailable;
    const unsigned heroIndex = static_cast<unsigned>(hero);
    const unsigned count = ListLocalHostGearOptions(profile, native, nullptr, 0u);
    std::vector<LocalHostGearOption> options(count);
    if (ListLocalHostGearOptions(profile, native, options.data(), count) != count)
        return HostInventoryPresentation::EquipmentUnavailable;

    dow2::HideNativeLastStandWargearTooltip(image, &tooltip);
    lastHoverCode = 0u;
    if (!dow2::BeginDetachedInventorySession(image, thread, movie, owner, heroPbg != 0u))
        return HostInventoryPresentation::MovieOwnershipUnavailable;
    for (const auto& option : options) {
        const auto* gear = FindAuthoredHeroWargear(heroIndex, option.blueprint);
        if (!gear || !AddGear(*this, gear->blueprintIndex, gear->minimumLevel, option.cellMask, false))
            return HostInventoryPresentation::OptionUnavailable;
    }
    unsigned gearCount = 0u;
    const auto* wargear = AuthoredHeroWargear(heroIndex, gearCount);
    for (unsigned index = 0; index < gearCount; ++index) {
        const auto& gear = wargear[index];
        if (IsLocalHostFallbackGear(heroIndex, native, gear.blueprintIndex) &&
            !AddGear(*this, gear.blueprintIndex, gear.minimumLevel, 0u, true))
            return HostInventoryPresentation::OptionUnavailable;
    }
    if (const auto* offhand = FindFinalStandEntityOffhand(heroIndex)) {
        if (!AddEntityOffhand(*this, *offhand)) return HostInventoryPresentation::OptionUnavailable;
    }
    for (const auto& path : equipment.equipped) {
        if (!path[0]) continue;
        const auto* gear = FindAuthoredHeroWargear(heroIndex, path);
        if (!gear) return HostInventoryPresentation::EquipmentUnavailable;
        if (IsLocalHostFallbackGear(heroIndex, native, gear->blueprintIndex)) continue;
        bool staged = false;
        for (const auto& option : options) {
            if (option.blueprintIndex != gear->blueprintIndex) continue;
            staged = true;
            break;
        }
        if (!staged && !AddGear(*this, gear->blueprintIndex, gear->minimumLevel, 0u, false))
            return HostInventoryPresentation::OptionUnavailable;
    }
    const auto presented = Present(*this, heroIndex, profile.level, equipment);
    if (presented == HostInventoryPresentation::Visible && heroPbg) tooltipImage.Bind(image, thread);
    return presented;
}

bool HostInventoryEditor::ReadEdits(FinalStandHostProfile& profile, const LocalHostMissionLoadout& native,
                                   bool* changed) const {
    const int hero = FindAuthoredHero(native.squad);
    if (hero < 0 || !changed) return false;
    // A batch covers the movie's pending user gestures before returning to the UI.
    constexpr unsigned limit = 32u;
    bool batchEdited = false;
    for (unsigned n = 0u; n < limit; ++n) {
        unsigned command = 0u;
        if (!dow2::PollDetachedInventoryCommand(image, thread, movie, owner, &command)) return false;
        if (!command) {
            SyncHoverTooltip(*this, static_cast<unsigned>(hero), profile, native, batchEdited);
            return true;
        }

        FinalStandHostProfile draft;
        LocalHostMissionLoadout equipment;
        if (!ProjectLocalHostEquipment(profile, native, &equipment)) return false;
        if (!ApplyEdit(command, profile, native, equipment, &draft)) continue;
        if (!ProjectLocalHostEquipment(draft, native, &equipment) ||
            Present(*this, static_cast<unsigned>(hero), draft.level, equipment, command) !=
                HostInventoryPresentation::Visible)
            return false;
        profile = draft;
        *changed = true;
        batchEdited = true;
    }
    return false;
}

void HostInventoryEditor::End() const {
    dow2::HideNativeLastStandWargearTooltip(image, &tooltip, &tooltipImage);
    tooltipImage = {};
    lastHoverCode = 0u;
    dow2::EndDetachedInventorySession(image, thread, movie, owner);
}

} // namespace lss::final_stand
