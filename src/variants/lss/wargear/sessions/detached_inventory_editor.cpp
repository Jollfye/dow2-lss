#include "detached_inventory_editor.h"

#include <windows.h>

#include "../../../../core/editor/hero_gear_edit.h"
#include "../../../../core/model/wargear/gear_catalog.h"
#include "../../../../core/model/heroes/hero_identity.h"
#include "../../../../core/model/rules/last_stand_settings.h"
#include "../../runtime/game_image/native_runtime_access.h"
#include "../catalog/native_wargear_catalogue.h"
#include "../presentation/native_wargear_operations.h"
#include "../presentation/native_wargear_presentation.h"
#include "../catalog/native_wargear_record.h"

namespace lss::ui {
namespace {

using lss::dow2::NativeLastStandInventoryRecord;

bool IsStarterOrdinal(const lss::HeroGear& starter, unsigned ordinal) {
    if (!starter.present) return false;
    for (unsigned i = 0u; i < starter.count; ++i)
        if (starter.ordinal[i] == ordinal) return true;
    return false;
}

unsigned TauDefaultShieldItem(unsigned heroIndex, const NativeLastStandInventoryRecord& defaultsRecord) {
    if (heroIndex != lss::HERO_SHAS_O_COMMANDER) return 0u;
    const unsigned item = defaultsRecord.gear[6].nativeItem;
    return item && NativeAiTauDefaultShieldItemIdentity(item) ? item : 0u;
}

bool StageMovieItem(const DetachedInventoryEditor& editor, unsigned blueprint, unsigned mask,
                    const NativeWargearPresentation& pres, bool isDefault) {
    lss::dow2::DetachedInventoryItem item = {};
    item.blueprint = blueprint;
    item.cellMask = mask;
    item.nativeType = pres.nativeType;
    item.movieSlot = pres.movieSlot;
    item.nameW = pres.name;
    item.levelText = pres.levelText;
    item.basicTextW = pres.basicText;
    item.iconPath = pres.iconPath;
    item.quality = pres.quality;
    item.isDefault = isDefault;
    item.positiveText = pres.positiveText;
    item.negativeText = pres.negativeText;
    item.requirementText = pres.requirementText;
    item.includeDetailText = true;
    return lss::dow2::AddDetachedInventoryItem(editor.image, editor.thread, editor.movie, editor.owner, item);
}

DetachedInventoryPresentation PresentDraft(const DetachedInventoryEditor& editor,
                                           unsigned heroPbg, unsigned level,
                                           const lss::HeroGear& gear,
                                           const NativeLastStandInventoryRecord& projected,
                                           unsigned tauShieldItem, unsigned acceptedEdit = 0u) {
    unsigned byCell[kHeroGearCells] = {};
    if (!HeroGearByCell(gear, byCell)) return DetachedInventoryPresentation::EquipmentUnavailable;

    unsigned slotValues[kHeroGearCells] = {};
    for (unsigned cell = 0u; cell < kHeroGearCells; ++cell) {
        if (byCell[cell] != kHeroGearEmptyCell) {
            slotValues[cell] = byCell[cell] + 1u;
        } else if (cell == 6u && tauShieldItem && projected.gear[6].nativeItem == tauShieldItem) {
            slotValues[cell] = kNativeGearRuleCount + 1u;
        }
    }

    wchar_t levelText[16] = {};
    wchar_t xpText[256] = {};
    unsigned full = 0u;
    (void)FormatNativeInventoryProgress(editor.image, heroPbg, level,
                                        levelText, ARRAYSIZE(levelText),
                                        xpText, ARRAYSIZE(xpText), &full);
    bool mainTwoHanded = false;
    if (byCell[5] != kHeroGearEmptyCell && projected.gear[5].nativeItem) {
        unsigned mappedCell = 0u, mappedCategory = 0u, twoHand = 0u;
        if (ReadNativeAiSavedGearCell(projected.gear[5].nativeItem, byCell[5], heroPbg,
                                      &mappedCell, &mappedCategory, &twoHand, nullptr, 0xFFFFFFFFu, false))
            mainTwoHanded = (twoHand == 1u);
    }
    return lss::dow2::PresentDetachedInventory(editor.image, editor.thread, editor.movie, editor.owner,
                                               slotValues, levelText, xpText, full, mainTwoHanded, acceptedEdit);
}

unsigned ResolveInventoryOrdinalItem(unsigned heroIndex,
                                     const NativeLastStandInventoryRecord& defaultsRecord,
                                     unsigned ordinal) {
    if (ordinal == kNativeGearRuleCount) return TauDefaultShieldItem(heroIndex, defaultsRecord);
    static_assert(kNativeGearRuleCount <= 32767u, "native wargear ordinal fits in signed 16-bit lookup");
    if (ordinal > kNativeGearRuleCount) return 0u;
    NativeHeroCatalogueView env = {};
    const unsigned lookupVa = NativeRuntimeVa(kNativeAiGearOrdinalLookupVa);
    if (!NativeDefaultPreflight(heroIndex, &env, nullptr) || !ExecutableRange(lookupVa, 1u)) return 0u;
    using LookupFn = unsigned (__stdcall*)(unsigned, short);
    return reinterpret_cast<LookupFn>(static_cast<ULONG_PTR>(lookupVa))(
        env.catalogue, static_cast<short>(ordinal));
}

void SyncHoverTooltip(const DetachedInventoryEditor& editor, unsigned heroIndex, unsigned level,
                      const NativeLastStandInventoryRecord& defaultsRecord,
                      const lss::HeroGear& gear, bool forceRefresh) {
    unsigned hoverCode = 0u;
    if (!lss::dow2::PollDetachedInventoryHover(editor.image, editor.thread, editor.movie,
                                               editor.owner, &hoverCode))
        return;
    if (!forceRefresh && hoverCode == editor.lastHoverCode) return;

    lss::dow2::HideNativeLastStandWargearTooltip(editor.image, &editor.tooltip);
    editor.lastHoverCode = hoverCode;
    const unsigned low = hoverCode & 0xFFFFFu;
    if (!hoverCode || !low) return;

    const unsigned tag = hoverCode & 0xF0000000u;
    const unsigned meta = (hoverCode >> 20) & 0xFFu;
    const unsigned ordinal = low - 1u;
    const unsigned itemPbg = ResolveInventoryOrdinalItem(heroIndex, defaultsRecord, ordinal);
    if (!itemPbg) return;

    if (tag == 0x10000000u) {
        (void)lss::dow2::ShowNativeLastStandInventoryWargearTooltip(
            editor.image, itemPbg, true, 0u, &editor.tooltip);
        return;
    }
    if (tag != 0x20000000u ||
        !lss::dow2::ShowNativeLastStandInventoryWargearTooltip(
            editor.image, itemPbg, false, 0u, &editor.tooltip))
        return;

    NativeLastStandInventoryRecord projected = {};
    if (!BuildNativeProjectedInventoryRecord(heroIndex, level, gear, &projected, nullptr, editor.localHost)) return;
    unsigned compSlot = 1u;
    for (unsigned cell = 0u; cell < kHeroGearCells && compSlot <= 3u; ++cell) {
        if ((meta & (1u << cell)) && projected.gear[cell].nativeItem != 0u) {
            (void)lss::dow2::ShowNativeLastStandInventoryWargearTooltip(
                editor.image, projected.gear[cell].nativeItem, true, compSlot++, &editor.tooltip);
        }
    }
}

}  // namespace

unsigned NextDetachedInventoryOwner() {
    return lss::dow2::NextDetachedInventoryOwner();
}

bool SetDetachedInventoryStockInput(unsigned image, DWORD thread,
                                    const lss::dow2::NativeLastStandInventoryMovie& movie,
                                    bool stock) {
    return lss::dow2::SetDetachedInventoryStockInput(image, thread, movie, stock);
}

DetachedInventoryPresentation DetachedInventoryEditor::Begin(
    unsigned heroIndex, unsigned heroPbg, unsigned level,
    const lss::HeroGear& gear, const lss::HeroGear& starter,
    const NativeLastStandInventoryRecord& defaultsRecord) const {
    NativeHeroCatalogueView env = {};
    NativeLastStandInventoryRecord projected = {};
    if (!owner || !NativeDefaultPreflight(heroIndex, &env, nullptr) || env.heroPbg != heroPbg ||
        !BuildNativeProjectedInventoryRecord(heroIndex, level, gear, &projected, nullptr, localHost))
        return DetachedInventoryPresentation::EquipmentUnavailable;

    lss::dow2::HideNativeLastStandWargearTooltip(image, &tooltip);
    lastHoverCode = 0u;
    if (!lss::dow2::BeginDetachedInventorySession(image, thread, movie, owner, true))
        return DetachedInventoryPresentation::MovieOwnershipUnavailable;

    const unsigned earnedRank = localHost ? lss::dow2::ReadNativeLastStandHeroPrestige(image, heroPbg) : 0u;
    NativeWargearPresentation pres = {};
    for (unsigned ordinal = 0u; ordinal < kNativeGearRuleCount; ++ordinal) {
        const NativeGearRule* rule = NativeGearRuleFor(ordinal);
        if (!rule || rule->hero != heroIndex || rule->minLevel > level || StandalonePrestigeWargearRank(ordinal) > earnedRank) continue;
        const unsigned mask = HeroGearCellMask(ordinal);
        if (!mask) continue;
        const bool isDefault = IsStarterOrdinal(starter, ordinal);
        if (!ReadNativeWargearPresentation(image, env.catalogue, ordinal, &pres) ||
            !StageMovieItem(*this, ordinal, isDefault ? 0u : mask, pres, isDefault))
            return DetachedInventoryPresentation::OptionUnavailable;
    }

    const unsigned tauShieldItem = TauDefaultShieldItem(heroIndex, defaultsRecord);
    if (tauShieldItem) {
        if (!ReadNativeWargearPresentationByItem(image, tauShieldItem, 0xFFFFFFFFu, true, &pres) ||
            !StageMovieItem(*this, kNativeGearRuleCount, 0u, pres, true))
            return DetachedInventoryPresentation::OptionUnavailable;
    }

    return PresentDraft(*this, heroPbg, level, gear, projected, tauShieldItem);
}

bool DetachedInventoryEditor::ReadEdits(unsigned heroIndex, unsigned heroPbg, unsigned level,
                                        const lss::HeroGear& starter,
                                        const NativeLastStandInventoryRecord& defaultsRecord,
                                        lss::HeroGear* gear, bool* changed) const {
    if (!owner || !gear || !changed) return false;
    const HeroGearEditPorts ports = { nullptr, localHost ? &ValidateNativeDetachedHostLoadout : &ValidateNativeDetachedLoadout };
    const unsigned tauShieldItem = TauDefaultShieldItem(heroIndex, defaultsRecord);

    constexpr unsigned kBatchLimit = 32u;
    bool batchEdited = false;
    for (unsigned n = 0u; n < kBatchLimit; ++n) {
        unsigned command = 0u;
        if (!lss::dow2::PollDetachedInventoryCommand(image, thread, movie, owner, &command))
            return false;
        if (!command) {
            SyncHoverTooltip(*this, heroIndex, level, defaultsRecord, *gear, batchEdited);
            return true;
        }

        lss::HeroGear draft = *gear;
        if (!ApplyHeroGearCommand(heroIndex, level, starter, command, ports, &draft)) continue;

        NativeLastStandInventoryRecord projected = {};
        if (!BuildNativeProjectedInventoryRecord(heroIndex, level, draft, &projected, nullptr, localHost) ||
            PresentDraft(*this, heroPbg, level, draft, projected, tauShieldItem, command) !=
                DetachedInventoryPresentation::Visible)
            return false;

        *gear = draft;
        *changed = true;
        batchEdited = true;
    }
    return false;
}

void DetachedInventoryEditor::End() const {
    if (!owner) return;
    lss::dow2::HideNativeLastStandWargearTooltip(image, &tooltip);
    lastHoverCode = 0u;
    lss::dow2::EndDetachedInventorySession(image, thread, movie, owner);
}

}  // namespace lss::ui
