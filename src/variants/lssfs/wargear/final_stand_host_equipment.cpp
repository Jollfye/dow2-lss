#include "final_stand_host_equipment.h"

#include <array>
#include <algorithm>
#include <string.h>
#include "final_stand_gear_presentation.h"
#include "../../../core/model/wargear/stock_prestige_wargear.h"
#include "../../../core/match/match_runtime.h"
#include "../lobby/start/final_stand_local_start.h"
#include "../hero_selection/roster/final_stand_roster.h"
#include "../../../adapters/dow2/ui/hero_selection/roster/native_hero_roster.h"
#include "../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include "../../../adapters/dow2/ui/wargear/native_last_stand_wargear.h"

namespace lss::final_stand {
namespace {

enum Cell : unsigned {
    Accessory1, Accessory2, Accessory3, Armor, CommanderAccessory, PrimaryWeapon, OffhandWeapon, CellCount
};
static_assert(CellCount == kFinalStandHostGearCells && CellCount == dow2::kNativeLastStandGearCells);
static_assert(kBlueprintPathCapacity == lss::ui::kHeroSelectionFilenameCapacity);

enum class Placement : unsigned {
    Accessory, Armor, CommanderAccessory, PrimaryWeapon, OffhandWeapon
};
enum class Requirement : unsigned { Tag, Not, All, Any, False };

struct AuthoredEquipment {
    Placement placement;
    bool exclusive;
    bool unique;
    unsigned tag;
    unsigned firstRequirement;
    unsigned requirementCount;
};

struct EquipmentRequirement {
    Requirement kind;
    unsigned operand; // Tag ID or first child.
    unsigned count;
};

struct StarterEquipment {
    unsigned armor;
    unsigned primary;
    unsigned offhand;
};

#include "final_stand_host_equipment.generated.h"
static_assert(ARRAYSIZE(kGearPresentation) == ARRAYSIZE(kEquipment));

using Equipment = std::array<const AuthoredEquipment*, CellCount>;
using EquipmentPaths = char[CellCount][kBlueprintPathCapacity];

const EquipmentPaths& DesiredEquipment(const FinalStandHostProfile& profile, const LocalHostMissionLoadout& native) {
    return profile.hasGear ? profile.desiredGear : native.equipped;
}

int FindProfileHero(const FinalStandHostProfile& profile, const LocalHostMissionLoadout& native) {
    if ((profile.mode != LSS_MODE_SOLO && profile.mode != LSS_MODE_AI) ||
        !profile.level || profile.level > AuthoredMaximumLevel() ||
        !memchr(profile.hero, '\0', sizeof(profile.hero)) || !memchr(native.squad, '\0', sizeof(native.squad)) ||
        !SameBlueprint(profile.hero, native.squad)) return -1;
    const int hero = FindAuthoredHero(native.squad);
    if (hero < 0 || static_cast<unsigned>(hero) >= ARRAYSIZE(kStarterEquipment)) return -1;

    const auto& desired = DesiredEquipment(profile, native);
    for (unsigned cell = 0; cell < CellCount; ++cell) {
        if (!memchr(desired[cell], '\0', sizeof(desired[cell])) ||
            !memchr(native.equipped[cell], '\0', sizeof(native.equipped[cell]))) return -1;
    }
    return hero;
}

bool FitsCell(Placement placement, Cell cell) {
    switch (placement) {
    case Placement::Accessory: return cell <= Accessory3;
    case Placement::Armor: return cell == Armor;
    case Placement::CommanderAccessory: return cell == CommanderAccessory;
    case Placement::PrimaryWeapon: return cell == PrimaryWeapon;
    case Placement::OffhandWeapon: return cell == OffhandWeapon;
    }
    return false;
}

bool EligibleAtProgress(const AuthoredWargear& item, unsigned hero, unsigned level, unsigned nativePrestige) {
    if (item.minimumLevel) return item.minimumLevel <= level;
    if (!nativePrestige) return false;
    const unsigned rank = StockPrestigeWargearRank(AuthoredHeroBlueprint(hero),
                                                   AuthoredWargearBlueprint(item.blueprintIndex));
    return rank && rank <= nativePrestige;
}

const AuthoredEquipment* AvailableEquipment(const AuthoredWargear& item, Cell cell, bool fromNativeCell) {
    if (item.blueprintIndex >= ARRAYSIZE(kEquipment) ||
        (item.isDefault && !fromNativeCell)) return nullptr;
    const auto& equipment = kEquipment[item.blueprintIndex];
    return FitsCell(equipment.placement, cell) ? &equipment : nullptr;
}

void ReadAvailableEquipment(unsigned hero, unsigned level, const EquipmentPaths& desired,
                            const EquipmentPaths& native, unsigned nativePrestige, Equipment& available) {
    for (unsigned i = 0; i < CellCount; ++i) {
        if (!desired[i][0]) continue;
        const auto* item = FindAuthoredHeroWargear(hero, desired[i]);
        if (item && EligibleAtProgress(*item, hero, level, nativePrestige)) {
            available[i] = AvailableEquipment(*item, static_cast<Cell>(i),
                                               SameBlueprint(desired[i], native[i]));
        }
    }
}

const AuthoredEquipment* AuthoredStarter(unsigned index) {
    return index < ARRAYSIZE(kEquipment) ? &kEquipment[index] : nullptr;
}

const char* Blueprint(const AuthoredEquipment* equipment) {
    return equipment ? AuthoredWargearBlueprint(static_cast<unsigned>(equipment - kEquipment)) : "";
}

bool MatchesNative(const Equipment& chosen, const EquipmentPaths& native) {
    for (unsigned cell = 0; cell < CellCount; ++cell)
        if (!SameBlueprint(Blueprint(chosen[cell]), native[cell])) return false;
    return true;
}

bool MeetsRequirement(const EquipmentRequirement& requirement, const Equipment& chosen) {
    switch (requirement.kind) {
    case Requirement::Tag:
        for (const auto* equipped : chosen)
            if (equipped && requirement.operand && equipped->tag == requirement.operand) return true;
        return false;
    case Requirement::Not:
        for (unsigned i = 0; i < requirement.count; ++i)
            if (!MeetsRequirement(kEquipmentRequirements[requirement.operand + i], chosen)) return true;
        return false;
    case Requirement::All:
        for (unsigned i = 0; i < requirement.count; ++i)
            if (!MeetsRequirement(kEquipmentRequirements[requirement.operand + i], chosen)) return false;
        return true;
    case Requirement::Any:
        for (unsigned i = 0; i < requirement.count; ++i)
            if (MeetsRequirement(kEquipmentRequirements[requirement.operand + i], chosen)) return true;
        return false;
    case Requirement::False:
        return false;
    }
    return false;
}

bool CompatibleEquipment(const Equipment& chosen, const EquipmentPaths& native) {
    if (chosen[OffhandWeapon] && chosen[PrimaryWeapon] && chosen[PrimaryWeapon]->exclusive) return false;
    if (MatchesNative(chosen, native)) return true;
    for (unsigned cell = 0; cell < CellCount; ++cell) {
        const auto* item = chosen[cell];
        if (!item) continue;
        if (item->unique)
            for (unsigned prior = 0; prior < cell; ++prior)
                if (chosen[prior] == item) return false;
        for (unsigned i = 0; i < item->requirementCount; ++i)
            if (!MeetsRequirement(kEquipmentRequirements[item->firstRequirement + i], chosen)) return false;
    }
    return true;
}

bool WriteBlueprint(const char* path, char (&destination)[kBlueprintPathCapacity]) {
    if (!path) return false;
    if (SameBlueprint(path, destination)) return true;
    const size_t length = strlen(path);
    if (length >= sizeof(destination)) return false;
    memset(destination, 0, sizeof(destination));
    for (size_t i = 0; i < length; ++i)
        destination[i] = path[i] == '/' ? '\\' : path[i];
    return true;
}

bool ChooseCompatibleEquipment(unsigned hero, const EquipmentPaths& native,
                               const Equipment& available, Cell mustEquip, Equipment& best) {
    const auto& starters = kStarterEquipment[hero];
    const auto* armor = AuthoredStarter(starters.armor);
    const auto* primary = AuthoredStarter(starters.primary);
    // Heroes with no starter armor can take off a known optional armor even
    // when the host entered the editor already wearing it.
    const bool armorRequired = armor || (native[Armor][0] && !FindAuthoredHeroWargear(hero, native[Armor]));

    // Choose the compatible subset preserving the most cells. Keep required
    // items ahead of optional cells and prefer the earliest cell on a tie.
    constexpr Cell order[] = {Armor, PrimaryWeapon, OffhandWeapon, CommanderAccessory,
                              Accessory1, Accessory2, Accessory3};
    static_assert(ARRAYSIZE(order) == CellCount);
    unsigned mask = 0;
    unsigned requiredBit = 0;
    for (unsigned i = 0; i < CellCount; ++i) {
        const unsigned bit = 1u << (CellCount - i - 1u);
        const Cell cell = order[i];
        if (available[cell]) mask |= bit;
        if (mustEquip != CellCount && cell == mustEquip) requiredBit = bit;
    }
    if (requiredBit && !(mask & requiredBit)) return false;
    const unsigned optionalMask = mask & ~requiredBit;

    int bestScore = -1;
    // Each bit retains one eligible request. Required cells try their starter
    // when omitted. The seven native cells bound this to 128 combinations.
    for (unsigned keep = optionalMask;; keep = (keep - 1u) & optionalMask) {
        Equipment chosen = {};
        chosen[Armor] = armor;
        int score = 0;
        for (unsigned i = 0; i < CellCount; ++i) {
            if (!((keep | requiredBit) & (1u << (CellCount - i - 1u)))) continue;
            const Cell cell = order[i];
            chosen[cell] = available[cell];
            score += cell == Armor || cell == PrimaryWeapon ? static_cast<int>(CellCount) : 1;
        }
        if (!chosen[PrimaryWeapon] && primary && (!chosen[OffhandWeapon] || !primary->exclusive)) {
            chosen[PrimaryWeapon] = primary;
            if (chosen[OffhandWeapon] && !CompatibleEquipment(chosen, native))
                chosen[PrimaryWeapon] = nullptr;
        }
        const bool hasWeapon = chosen[PrimaryWeapon] || chosen[OffhandWeapon];
        if (score > bestScore && hasWeapon && (!armorRequired || chosen[Armor]) &&
            CompatibleEquipment(chosen, native)) {
            best = chosen;
            bestScore = score;
            if (keep == optionalMask) break;
        }
        if (!keep) break;
    }
    // An optional starter can fill the offhand when it can do so without
    // displacing another item. A two-handed primary leaves that cell empty.
    if (bestScore >= 0 && !best[OffhandWeapon]) {
        best[OffhandWeapon] = AuthoredStarter(starters.offhand);
        if (best[OffhandWeapon] && !CompatibleEquipment(best, native)) best[OffhandWeapon] = nullptr;
    }
    return bestScore >= 0;
}

bool WriteEquipment(const Equipment& chosen, EquipmentPaths& out) {
    for (unsigned cell = 0; cell < CellCount; ++cell)
        if (!WriteBlueprint(Blueprint(chosen[cell]), out[cell])) return false;
    return true;
}

bool ProjectEquipment(unsigned hero, unsigned level, const EquipmentPaths& desired,
                      const EquipmentPaths& baseline, unsigned nativePrestige, EquipmentPaths& out) {
    Equipment available = {}, chosen = {};
    ReadAvailableEquipment(hero, level, desired, baseline, nativePrestige, available);
    return ChooseCompatibleEquipment(hero, baseline, available, CellCount, chosen) && WriteEquipment(chosen, out);
}

bool ChangeLocalHostGear(const FinalStandHostProfile& profile, const LocalHostMissionLoadout& native,
                         unsigned cell, const char* blueprint, FinalStandHostProfile* out) {
    if (!out || cell >= CellCount || !blueprint) return false;
    const int hero = FindProfileHero(profile, native);
    if (hero < 0) return false;
    if (*blueprint) {
        const auto* item = FindAuthoredHeroWargear(static_cast<unsigned>(hero), blueprint);
        if (!item || IsLocalHostFallbackGear(static_cast<unsigned>(hero), native, item->blueprintIndex)) return false;
    } else {
        LocalHostMissionLoadout current;
        if (!ProjectLocalHostEquipment(profile, native, &current) || !current.equipped[cell][0]) return false;
        const auto* item = FindAuthoredHeroWargear(static_cast<unsigned>(hero), current.equipped[cell]);
        if (item && IsLocalHostFallbackGear(static_cast<unsigned>(hero), native, item->blueprintIndex)) return false;
    }

    FinalStandHostProfile draft = profile;
    if (!draft.hasGear) {
        memcpy(draft.desiredGear, native.equipped, sizeof(draft.desiredGear));
        draft.hasGear = true;
    }
    if (!WriteBlueprint(blueprint, draft.desiredGear[cell])) return false;

    Equipment available = {}, chosen = {};
    ReadAvailableEquipment(static_cast<unsigned>(hero), draft.level, draft.desiredGear, native.equipped,
                           native.nativePrestige, available);
    const Cell mustEquip = *blueprint ? static_cast<Cell>(cell) : CellCount;
    if (!ChooseCompatibleEquipment(static_cast<unsigned>(hero), native.equipped, available, mustEquip, chosen) ||
        !WriteEquipment(chosen, draft.desiredGear))
        return false;

    LocalHostMissionLoadout projected;
    if (!ProjectLocalHostEquipment(draft, native, &projected) ||
        (*blueprint && !SameBlueprint(blueprint, projected.equipped[cell]))) return false;
    *out = draft;
    return true;
}

} // namespace

const FinalStandGearPresentation* FindFinalStandGearPresentation(unsigned blueprintIndex) {
    return blueprintIndex < ARRAYSIZE(kGearPresentation) ? &kGearPresentation[blueprintIndex] : nullptr;
}

const FinalStandEntityOffhand* FindFinalStandEntityOffhand(unsigned hero) {
    for (const auto& offhand : kEntityOffhands)
        if (offhand.hero == hero) return &offhand;
    return nullptr;
}

bool IsFinalStandTwoHandedWeapon(unsigned blueprintIndex) {
    if (blueprintIndex >= ARRAYSIZE(kEquipment)) return false;
    const auto& item = kEquipment[blueprintIndex];
    return item.placement == Placement::PrimaryWeapon && item.exclusive;
}

bool CopyNativeHostEquipment(unsigned imageBase, const dow2::NativeLastStandHostLoadout& native,
                             LocalHostMissionLoadout* out) {
    if (!out || !native.heroPbg) return false;
    const auto getFilename = dow2::ResolveNativeBlueprintFilename(imageBase);
    if (!getFilename) return false;
    const auto copy = [getFilename](unsigned pbg, char (&path)[kBlueprintPathCapacity], const char* prefix) {
        const auto filename = getFilename(reinterpret_cast<void*>(pbg));
        const auto length = strlen(prefix);
        return dow2::CopyNativeHeroFilename(reinterpret_cast<unsigned>(filename), path, sizeof(path)) &&
            _strnicmp(path, prefix, length) == 0 && path[length];
    };

    LocalHostMissionLoadout result = {};
    if (!copy(native.heroPbg, result.squad, "sbps\\")) return false;
    dow2::NativeLastStandPartySnapshot party = {};
    unsigned partySize = 0u;
    const bool localHost = dow2::ReadNativeLastStandPartySnapshot(imageBase, &party) && party.serviceValid &&
        party.hasParty ? (party.localIsHost && party.memberCount >= 1u && party.memberCount <= 3u) :
        dow2::ReadNativeLastStandPartySize(imageBase, &partySize) && partySize == 1u;
    if (localHost) result.nativePrestige = dow2::ReadNativeLastStandHeroPrestige(imageBase, native.heroPbg);
    for (unsigned cell = 0; cell < dow2::kNativeLastStandGearCells; ++cell) {
        if (native.gear[cell].nativeItem &&
            !copy(native.gear[cell].nativeItem, result.equipped[cell], "wargear\\")) return false;
    }
    *out = result;
    return true;
}

bool ProjectLocalHostEquipment(const FinalStandHostProfile& profile, const LocalHostMissionLoadout& native,
                               LocalHostMissionLoadout* out) {
    if (!out) return false;
    const int hero = FindProfileHero(profile, native);
    if (hero < 0) return false;

    LocalHostMissionLoadout result = native;
    if (!ProjectEquipment(static_cast<unsigned>(hero), profile.level, DesiredEquipment(profile, native),
                          native.equipped, native.nativePrestige, result.equipped)) return false;
    *out = result;
    return true;
}

bool NormalizeLocalHostEquipment(FinalStandHostProfile& profile, const LocalHostMissionLoadout& native) {
    LocalHostMissionLoadout effective;
    if (!ProjectLocalHostEquipment(profile, native, &effective)) return false;
    static_assert(sizeof(profile.desiredGear) == sizeof(effective.equipped));
    memcpy(profile.desiredGear, effective.equipped, sizeof(profile.desiredGear));
    profile.hasGear = true;
    return true;
}

unsigned FindLocalHostPrestigeItem(unsigned image, unsigned heroPbg, const LocalHostMissionLoadout& native,
                                  const char* blueprint, const dow2::InventoryWargearImage* inventory) {
    const unsigned rank = StockPrestigeWargearRank(native.squad, blueprint);
    return rank && rank <= native.nativePrestige ?
        dow2::FindNativeLastStandPrestigeWargear(image, heroPbg, rank, blueprint, inventory) : 0u;
}

bool HasUnearnedLocalHostPrestige(const LocalHostMissionLoadout& native) {
    const int hero = FindAuthoredHero(native.squad);
    if (hero < 0) return false;
    for (const auto& path : native.equipped) {
        if (!path[0]) continue;
        const auto* item = FindAuthoredHeroWargear(static_cast<unsigned>(hero), path);
        if (item && !item->minimumLevel && !EligibleAtProgress(*item, hero, 0u, native.nativePrestige)) return true;
    }
    return false;
}

bool IsLocalHostFallbackGear(unsigned hero, const LocalHostMissionLoadout& native, unsigned blueprintIndex) {
    (void)native;
    if (hero >= ARRAYSIZE(kStarterEquipment) || blueprintIndex >= ARRAYSIZE(kEquipment)) return false;
    const auto& starters = kStarterEquipment[hero];
    const auto* equipment = &kEquipment[blueprintIndex];
    return equipment == AuthoredStarter(starters.armor) ||
           equipment == AuthoredStarter(starters.primary) ||
           equipment == AuthoredStarter(starters.offhand);
}

bool ProjectLocalCompanionEquipment(const FinalStandCompanionLoadout& profile, LocalCompanionEquipment* out) {
    if (!out || !profile.level || profile.level > AuthoredMaximumLevel() ||
        !memchr(profile.hero, '\0', sizeof(profile.hero))) return false;
    const int hero = FindAuthoredHero(profile.hero);
    if (hero < 0 || static_cast<unsigned>(hero) >= ARRAYSIZE(kStarterEquipment)) return false;

    const auto& starter = kStarterEquipment[hero];
    Equipment available = {};
    available[Armor] = AuthoredStarter(starter.armor);
    available[PrimaryWeapon] = AuthoredStarter(starter.primary);
    available[OffhandWeapon] = AuthoredStarter(starter.offhand);
    const EquipmentPaths noNativeGear = {};
    Equipment chosen = {};
    if (!ChooseCompatibleEquipment(hero, noNativeGear, available, CellCount, chosen)) return false;
    EquipmentPaths baseline = {};
    for (unsigned cell = 0; cell < CellCount; ++cell)
        if (!WriteBlueprint(Blueprint(chosen[cell]), baseline[cell])) return false;

    static_assert(sizeof(profile.desiredGear) == sizeof(baseline));
    const auto& desired = profile.hasGear ? profile.desiredGear : baseline;
    for (const auto& cell : desired)
        if (!memchr(cell, '\0', sizeof(cell))) return false;

    LocalCompanionEquipment result = {};
    if (!ProjectEquipment(hero, profile.level, desired, baseline, 0u, result.cells)) return false;
    *out = result;
    return true;
}

bool NormalizeLocalCompanionEquipment(FinalStandCompanionLoadout& profile) {
    LocalCompanionEquipment effective;
    if (!ProjectLocalCompanionEquipment(profile, &effective)) return false;
    if (profile.hasGear)
        memcpy(profile.desiredGear, effective.cells, sizeof(profile.desiredGear));
    return true;
}

bool RollRandomCompanionEquipment(const char* squad, unsigned level, unsigned seed, CompanionMissionLoadout* out) {
    const int hero = FindAuthoredHero(squad);
    if (!out || hero < 0) return false;
    FinalStandCompanionLoadout profile = {};
    profile.level = level;
    if (!WriteBlueprint(squad, profile.hero)) return false;
    LocalCompanionEquipment starter = {};
    if (!ProjectLocalCompanionEquipment(profile, &starter)) return false;
    Equipment equipped = {};
    ReadAvailableEquipment(hero, level, starter.cells, starter.cells, 0u, equipped);

    unsigned count = 0u;
    const auto* items = AuthoredHeroWargear(hero, count);
    constexpr Cell order[] = {PrimaryWeapon, Armor, OffhandWeapon, CommanderAccessory, Accessory1, Accessory2, Accessory3};
    for (const Cell cell : order) {
        Equipment selected = equipped;
        unsigned eligible = 0u;
        for (unsigned index = 0; index < count; ++index) {
            const auto& item = items[index];
            if (!EligibleAtProgress(item, hero, level, 0u)) continue;
            const auto* choice = AvailableEquipment(item, cell,
                SameBlueprint(AuthoredWargearBlueprint(item.blueprintIndex), starter.cells[cell]));
            if (!choice || (choice != equipped[cell] &&
                std::find(equipped.begin(), equipped.end(), choice) != equipped.end())) continue;
            Equipment trial = equipped;
            trial[cell] = choice;
            if (cell == PrimaryWeapon && choice->exclusive) trial[OffhandWeapon] = nullptr;
            if (cell == OffhandWeapon && trial[PrimaryWeapon] &&
                trial[PrimaryWeapon] == AuthoredStarter(kStarterEquipment[hero].primary) &&
                trial[PrimaryWeapon]->exclusive) {
                trial[PrimaryWeapon] = nullptr;
            }
            if (!CompatibleEquipment(trial, starter.cells)) continue;
            // Reservoir sampling gives each legal item for this cell the same chance.
            if (!MatchRuntime::Draw(seed, cell * count + index + 1u, ++eligible)) selected = trial;
        }
        equipped = selected;
    }
    if ((!equipped[PrimaryWeapon] && !equipped[OffhandWeapon]) ||
        !CompatibleEquipment(equipped, starter.cells)) return false;
    CompanionMissionLoadout result = {};
    result.squadBlueprint = AuthoredHeroBlueprint(hero);
    for (const auto* item : equipped) {
        if (item && !WriteBlueprint(Blueprint(item), result.equipped[result.equippedCount++])) return false;
    }
    *out = result;
    return true;
}

unsigned FindNativeCompanionWargear(unsigned image, unsigned heroPbg, unsigned hero, unsigned level,
                                    const char* blueprint, unsigned* itemId) {
    if (itemId) *itemId = 0u;
    const auto* item = FindAuthoredHeroWargear(hero, blueprint);
    if (!item || !item->minimumLevel || item->minimumLevel > level) return 0u;
    return dow2::FindNativeLastStandEquippedWargear(image, heroPbg, item->isDefault ? 0u : item->minimumLevel,
                                                   blueprint, itemId);
}

bool BuildCompanionPreviewRecord(unsigned image, unsigned heroPbg, const FinalStandCompanionLoadout& profile,
                                 dow2::NativeLastStandInventoryRecord* out) {
    LocalCompanionEquipment equipment;
    AuthoredHeroExperience experience;
    if (!out || !heroPbg || !ProjectLocalCompanionEquipment(profile, &equipment) ||
        !ReadAuthoredHeroExperience(profile.level, &experience)) return false;
    const auto hero = static_cast<unsigned>(FindAuthoredHero(profile.hero));
    dow2::NativeLastStandInventoryRecord record = {heroPbg, {}, {}};
    // The native inventory rank reader takes the recorded experience as a float.
    const float xp = static_cast<float>(experience.currentXp);
    static_assert(sizeof(xp) == sizeof(record.reserved[0]));
    memcpy(record.reserved, &xp, sizeof(xp));
    for (unsigned cell = 0u; cell < ARRAYSIZE(equipment.cells); ++cell) {
        const auto* path = equipment.cells[cell];
        if (!*path) continue;
        const unsigned item = FindNativeCompanionWargear(image, heroPbg, hero, profile.level, path);
        if (!item) return false;
        record.gear[cell].nativeItem = item;
    }
    *out = record;
    return true;
}

unsigned ListLocalHostGearOptions(const FinalStandHostProfile& profile, const LocalHostMissionLoadout& native,
                                  LocalHostGearOption* out, unsigned capacity) {
    const int hero = FindProfileHero(profile, native);
    if (hero < 0) return 0u;

    unsigned count = 0u;
    unsigned wargearCount = 0u;
    const auto* wargear = AuthoredHeroWargear(static_cast<unsigned>(hero), wargearCount);
    for (unsigned index = 0; index < wargearCount; ++index) {
        const auto& item = wargear[index];
        if (!EligibleAtProgress(item, static_cast<unsigned>(hero), profile.level, native.nativePrestige)) continue;
        if (IsLocalHostFallbackGear(static_cast<unsigned>(hero), native, item.blueprintIndex)) continue;
        const char* blueprint = AuthoredWargearBlueprint(item.blueprintIndex);
        if (!blueprint) continue;
        unsigned cellMask = 0u;
        for (unsigned cell = 0; cell < CellCount; ++cell) {
            const bool fromNativeCell = SameBlueprint(blueprint, native.equipped[cell]);
            if (AvailableEquipment(item, static_cast<Cell>(cell), fromNativeCell))
                cellMask |= 1u << cell;
        }
        if (!cellMask) continue;
        if (out && count < capacity) out[count] = {item.blueprintIndex, blueprint, item.minimumLevel, cellMask};
        ++count;
    }
    return count;
}

bool EquipLocalHostGear(const FinalStandHostProfile& profile, const LocalHostMissionLoadout& native,
                       unsigned cell, unsigned blueprintIndex, FinalStandHostProfile* out) {
    return ChangeLocalHostGear(profile, native, cell, AuthoredWargearBlueprint(blueprintIndex), out);
}

bool ClearLocalHostGear(const FinalStandHostProfile& profile, const LocalHostMissionLoadout& native,
                       unsigned cell, FinalStandHostProfile* out) {
    return ChangeLocalHostGear(profile, native, cell, "", out);
}

} // namespace lss::final_stand
