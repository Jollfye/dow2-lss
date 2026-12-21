#include "hero_gear_edit.h"

#include "../model/wargear/gear_catalog.h"
#include "../model/rules/last_stand_settings.h"

namespace lss::ui {
namespace {

constexpr unsigned kRequiredArmourCell = 3u;
constexpr unsigned kMainWeaponCell = 5u;
constexpr unsigned kOffhandCell = 6u;

unsigned CellMaskForClass(unsigned cellClass) {
    switch (cellClass) {
    case NATIVE_GEAR_ACCESSORY: return 0x07u;
    case NATIVE_GEAR_ARMOR: return 1u << kRequiredArmourCell;
    case NATIVE_GEAR_COMMANDER: return 1u << 4u;
    case NATIVE_GEAR_MAIN:
    case NATIVE_GEAR_OFFHAND: return (1u << kMainWeaponCell) | (1u << kOffhandCell);
    default: return 0u;
    }
}

lss::HeroGear FromCells(const lss::HeroGear& source, const unsigned (&byCell)[kHeroGearCells]) {
    lss::HeroGear result = source;
    result.present = true;
    result.has_cells = true;
    result.count = 0u;
    for (unsigned cell = 0u; cell < kHeroGearCells; ++cell) {
        if (byCell[cell] == kHeroGearEmptyCell) continue;
        result.ordinal[result.count] = byCell[cell];
        result.cells[result.count++] = cell;
    }
    for (unsigned index = result.count; index < lss::kHeroGearMax; ++index)
        result.ordinal[index] = result.cells[index] = 0u;
    return result;
}

bool Accept(unsigned hero, unsigned level, const lss::HeroGear& current, const unsigned (&byCell)[kHeroGearCells],
            const HeroGearEditPorts& ports, lss::HeroGear* gear) {
    const lss::HeroGear candidate = FromCells(current, byCell);
    if (!NativeAiGearCellsMatchRules(hero, candidate.ordinal, candidate.count, candidate.cells) ||
        !StandaloneGearProfileValid(hero, level, candidate.ordinal, candidate.cells, candidate.count) ||
        !ports.valid(ports.context, hero, level, candidate)) return false;
    *gear = candidate;
    return true;
}

}  // namespace

unsigned HeroGearCellMask(unsigned ordinal) {
    const NativeGearRule* rule = NativeGearRuleFor(ordinal);
    return rule ? CellMaskForClass(rule->cellClass) : 0u;
}

bool HeroGearByCell(const lss::HeroGear& gear, unsigned (&byCell)[kHeroGearCells]) {
    for (auto& cell : byCell) cell = kHeroGearEmptyCell;
    if (!gear.present || !gear.has_cells || gear.count > lss::kHeroGearMax) return false;
    for (unsigned index = 0u; index < gear.count; ++index) {
        const unsigned cell = gear.cells[index];
        if (cell >= kHeroGearCells || byCell[cell] != kHeroGearEmptyCell) return false;
        byCell[cell] = gear.ordinal[index];
    }
    return true;
}

bool ApplyHeroGearCommand(unsigned hero, unsigned level, const lss::HeroGear& starter, unsigned command,
                          const HeroGearEditPorts& ports, lss::HeroGear* gear) {
    unsigned current[kHeroGearCells], defaults[kHeroGearCells];
    if (!command || !gear || !ports.valid || !HeroGearByCell(*gear, current) ||
        !HeroGearByCell(starter, defaults)) return false;

    if (command >= kHeroGearClearCommand) {
        const unsigned cell = command - kHeroGearClearCommand;
        if (cell >= kHeroGearCells || current[cell] == kHeroGearEmptyCell) return false;
        unsigned next[kHeroGearCells];
        for (unsigned index = 0u; index < kHeroGearCells; ++index) next[index] = current[index];
        const bool required = cell == kRequiredArmourCell || cell == kMainWeaponCell;
        next[cell] = required ? defaults[cell] : kHeroGearEmptyCell;
        if (next[cell] == current[cell]) return false;
        if (Accept(hero, level, *gear, next, ports, gear)) return true;
        // Restoring a two-handed starter weapon leaves no room for the off-hand item.
        if (cell == kMainWeaponCell && next[kOffhandCell] != kHeroGearEmptyCell) {
            next[kOffhandCell] = kHeroGearEmptyCell;
            if (Accept(hero, level, *gear, next, ports, gear)) return true;
        }
        // Restoring a one-handed starter weapon after a two-handed one restores the starter off-hand.
        if (cell == kMainWeaponCell && next[kOffhandCell] == kHeroGearEmptyCell &&
            defaults[kOffhandCell] != kHeroGearEmptyCell) {
            next[kOffhandCell] = defaults[kOffhandCell];
            if (Accept(hero, level, *gear, next, ports, gear)) return true;
        }
        // Removing a non-starter off-hand item falls back to the starter off-hand when required.
        if (cell == kOffhandCell && defaults[kOffhandCell] != kHeroGearEmptyCell &&
            current[kOffhandCell] != defaults[kOffhandCell]) {
            next[kOffhandCell] = defaults[kOffhandCell];
            if (Accept(hero, level, *gear, next, ports, gear)) return true;
        }
        return false;
    }

    const unsigned ordinal = (command - 1u) / (kHeroGearCells + 1u);
    const unsigned requested = (command - 1u) % (kHeroGearCells + 1u);
    const NativeGearRule* rule = NativeGearRuleFor(ordinal);
    if (!rule || rule->hero != hero || rule->minLevel > level) return false;
    const unsigned mask = CellMaskForClass(rule->cellClass);
    for (const unsigned equipped : current)
        if (equipped == ordinal) return false;

    unsigned order[kHeroGearCells];
    unsigned count = 0u;
    if (requested != kHeroGearAutomaticCell) {
        if (requested >= kHeroGearCells || !(mask & (1u << requested))) return false;
        order[count++] = requested;
    } else {
        for (unsigned cell = 0u; cell < kHeroGearCells; ++cell)
            if ((mask & (1u << cell)) && current[cell] == kHeroGearEmptyCell) order[count++] = cell;
        for (unsigned cell = 0u; cell < kHeroGearCells; ++cell)
            if ((mask & (1u << cell)) && current[cell] != kHeroGearEmptyCell) order[count++] = cell;
    }

    for (unsigned attempt = 0u; attempt < count; ++attempt) {
        const unsigned cell = order[attempt];
        unsigned next[kHeroGearCells];
        for (unsigned index = 0u; index < kHeroGearCells; ++index) next[index] = current[index];
        next[cell] = ordinal;
        if (Accept(hero, level, *gear, next, ports, gear)) return true;
        // A two-handed main weapon leaves no room for the off-hand item.
        if (cell == kMainWeaponCell && next[kOffhandCell] != kHeroGearEmptyCell) {
            next[kOffhandCell] = kHeroGearEmptyCell;
            if (Accept(hero, level, *gear, next, ports, gear)) return true;
        }
        // Equipping a one-handed main weapon after a two-handed one restores the starter off-hand.
        if (cell == kMainWeaponCell && next[kOffhandCell] == kHeroGearEmptyCell &&
            defaults[kOffhandCell] != kHeroGearEmptyCell) {
            next[kOffhandCell] = defaults[kOffhandCell];
            if (Accept(hero, level, *gear, next, ports, gear)) return true;
        }
        // Equipping an off-hand item swaps a conflicting main weapon back to starter.
        if (cell == kOffhandCell && next[kMainWeaponCell] != defaults[kMainWeaponCell]) {
            next[kMainWeaponCell] = defaults[kMainWeaponCell];
            if (Accept(hero, level, *gear, next, ports, gear)) return true;
        }
    }
    return false;
}

}  // namespace lss::ui
