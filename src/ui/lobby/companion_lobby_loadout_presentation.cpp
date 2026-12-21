#include <windows.h>
#include <string.h>

#include "companion_lobby_loadout_presentation.h"
#include "../../core/model/wargear/gear_catalog.h"
#include "../../core/model/heroes/hero_identity.h"
#include "../../core/model/rules/last_stand_settings.h"
#include "../../core/model/heroes/companion_profile.h"

namespace lss::ui {

int CompanionLobbyHeroIndex(const char* token) {
    if (!token) return -1;
    for (unsigned i = 0u; i < lss::kHeroCount; ++i)
        if (lstrcmpiA(token, lss::HeroToken(i)) == 0) return (int)i;
    return -1;
}

void CompanionLobbyLoadoutPresentation::Retire() {
    memset(cells_, 0, sizeof(cells_));
}

void CompanionLobbyLoadoutPresentation::Capture(unsigned slot, unsigned hero,
        const LssSessionSlotV1* tuple, const unsigned* cells) {
    if (slot >= 2u) return;
    AiCustomGearCellPresentation* view = &cells_[slot];
    memset(view, 0, sizeof(*view));
    const unsigned required = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL |
                              LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR;
    if (!tuple || tuple->kind != LSS_SLOT_AI_CUSTOM ||
        (tuple->fields & required) != required || tuple->level < 1u || tuple->level > 20u ||
        !NativeAiGearCellsMatchRules(hero, tuple->gear, tuple->gear_count, cells)) return;
    view->hero = hero;
    view->tuple = *tuple;
    if (tuple->gear_count) memcpy(view->cells, cells, tuple->gear_count * sizeof(unsigned));
    view->valid = true;
}

void CompanionLobbyLoadoutPresentation::PromoteSlot(unsigned fromSlot, unsigned toSlot) {
    if (fromSlot >= 2u || toSlot >= 2u || fromSlot == toSlot) return;
    cells_[toSlot] = cells_[fromSlot];
    memset(&cells_[fromSlot], 0, sizeof(cells_[fromSlot]));
}

void CompanionLobbyLoadoutPresentation::Bind(const LssSessionStateV1* next) {
    const bool editableAi = next && next->phase == LSS_SESSION_EDITABLE &&
        next->start_kind == LSS_START_NONE;
    const bool frozenLocalAi = next && next->phase == LSS_SESSION_FROZEN &&
        next->start_kind == LSS_START_LOCAL && next->freeze_generation == next->generation;
    if (!next || next->abi_version != LSS_SESSION_STATE_ABI_V1 ||
        next->struct_size < sizeof(*next) || (!editableAi && !frozenLocalAi) ||
        next->global_mode != LSS_MODE_AI || !next->generation ||
        !(next->validity & LSS_SNAPSHOT_SELECTION_VALID)) {
        Retire();
        return;
    }
    for (unsigned slot = 0u; slot < 2u; ++slot) {
        AiCustomGearCellPresentation* view = &cells_[slot];
        if (!view->valid || next->slots[slot].kind != LSS_SLOT_AI_CUSTOM ||
            view->hero >= lss::kHeroCount ||
            lstrcmpiA(next->slots[slot].hero, lss::HeroToken(view->hero)) != 0 ||
            memcmp(&view->tuple, &next->slots[slot], sizeof(view->tuple)) != 0) {
            memset(view, 0, sizeof(*view));
        } else view->generation = next->generation;
    }
}

int CompanionLobbyLoadoutPresentation::Read(unsigned slot1, unsigned generation, unsigned hero,
        const unsigned* ordinals, unsigned count, unsigned* outCells,
        const CompanionLobbyLoadoutReadPorts& ports, const char** refusal) const {
    const char* reason = "arguments";
    do {
        if (slot1 < 1u || slot1 > 2u || !generation || hero >= lss::kHeroCount || count > 7u ||
            !ordinals || !outCells) break;
        reason = "module_or_engine_thread";
        if (!ports.installedOnEngineThread || !ports.installedOnEngineThread(ports.context)) break;
        const unsigned bytes = count * sizeof(unsigned);
        reason = "input_or_output_range";
        if (!ports.readableOrdinals || !ports.writableCells ||
            !ports.readableOrdinals(ports.context, ordinals, bytes) ||
            !ports.writableCells(ports.context, outCells, bytes)) break;
        LssSessionStateV1 current;
        const bool snapshotReadable = ports.snapshot && ports.snapshot(ports.context, &current);
        const bool editableAi = snapshotReadable && current.phase == LSS_SESSION_EDITABLE &&
            current.start_kind == LSS_START_NONE;
        const bool frozenLocalAi = snapshotReadable && current.phase == LSS_SESSION_FROZEN &&
            current.start_kind == LSS_START_LOCAL && current.freeze_generation == generation;
        reason = "current_session";
        if (!snapshotReadable || current.abi_version != LSS_SESSION_STATE_ABI_V1 ||
            current.struct_size < sizeof(current) || current.generation != generation ||
            (!editableAi && !frozenLocalAi) || current.global_mode != LSS_MODE_AI ||
            !(current.validity & LSS_SNAPSHOT_SELECTION_VALID)) break;
        const unsigned slot = slot1 - 1u;
        const AiCustomGearCellPresentation view = cells_[slot];
        reason = "metadata_missing_or_tuple_mismatch";
        if (!view.valid || view.generation != generation || view.hero != hero ||
            lstrcmpiA(current.slots[slot].hero, lss::HeroToken(hero)) != 0 ||
            current.slots[slot].kind != LSS_SLOT_AI_CUSTOM || view.tuple.gear_count != count ||
            memcmp(&view.tuple, &current.slots[slot], sizeof(view.tuple)) != 0) break;
        reason = "ordered_ordinals_mismatch";
        if (bytes && memcmp(view.tuple.gear, ordinals, bytes) != 0) break;
        reason = "physical_cells_invalid";
        if (!NativeAiGearCellsMatchRules(hero, view.tuple.gear, count, view.cells)) break;
        LssSessionStateV1 confirmed;
        reason = "session_changed";
        if (!ports.snapshot(ports.context, &confirmed) ||
            memcmp(&current, &confirmed, sizeof(current)) != 0) break;
        if (bytes) memcpy(outCells, view.cells, bytes);
        if (refusal) *refusal = "none";
        return 1;
    } while (false);
    if (refusal) *refusal = reason;
    return 0;
}

bool NativeLobbyWargearOrdinalForCell(unsigned hero, const unsigned* ordinals,
                                      unsigned count, const unsigned* cells,
                                      unsigned cell, unsigned* ordinalOut) {
    if (ordinalOut) *ordinalOut = 0xFFFFFFFFu;
    if (!ordinalOut || cell >= 7u ||
        !NativeAiGearCellsMatchRules(hero, ordinals, count, cells)) return false;
    for (unsigned i = 0u; i < count; ++i) {
        if (cells[i] == cell) {
            *ordinalOut = ordinals[i];
            return true;
        }
    }
    return false;
}

CompanionLobbyHoverResult CompanionLobbyLoadoutPresentation::ResolveHover(
        unsigned panel, unsigned flatCell, const CompanionLobbyLoadoutHoverPorts& ports,
        unsigned row2SlotOverride) const {
    const unsigned row = flatCell / 7u;
    const unsigned cell = flatCell % 7u;
    CompanionLobbyHoverResult result = { 0u, 0u, 0xFFFFFFFFu, 0u, "native_cell_bounds" };
    LssSessionStateV1 state = {};
    do {
        if (flatCell >= 21u || !ports.readNativeCell ||
            !ports.readNativeCell(ports.context, panel, flatCell, &result.original)) break;
        result.resolved = result.original;
        const bool snapshot = ports.snapshot && ports.snapshot(ports.context, &state) &&
            state.abi_version == LSS_SESSION_STATE_ABI_V1 && state.struct_size >= sizeof(state);
        result.generation = snapshot ? state.generation : 0u;
        if (row == 0u) { result.refusal = "host_native"; break; }
        if (!snapshot) { result.refusal = "snapshot_unavailable_native"; break; }
        if (state.global_mode != LSS_MODE_AI) {
            result.refusal = state.global_mode == LSS_MODE_VANILLA ? "vanilla_native" : "non_ai_native";
            break;
        }
        const unsigned slot = (row == 2u && row2SlotOverride < 2u) ? row2SlotOverride : (row - 1u);
        const LssSessionSlotV1& tuple = state.slots[slot];
        if (tuple.fields == LSS_SLOT_HAS_KIND && tuple.kind == LSS_SLOT_HUMAN) {
            result.refusal = "human_native";
            break;
        }
        if (state.phase == LSS_SESSION_EDITABLE && state.start_kind == LSS_START_NONE &&
            (state.validity & LSS_SNAPSHOT_SELECTION_VALID) &&
            tuple.fields == LSS_SLOT_HAS_KIND && tuple.kind == LSS_SLOT_OPEN) {
            result.refusal = "open_slot_native";
            break;
        }
        result.resolved = 0u; // AI rows never inherit a stale host/native item.
        result.refusal = "ai_kind_missing";
        if (!(tuple.fields & LSS_SLOT_HAS_KIND)) break;
        if (tuple.kind == LSS_SLOT_AI_RANDOM || tuple.kind == LSS_SLOT_EMPTY) {
            result.refusal = "passive_ai";
            break;
        }
        result.refusal = "ai_kind_unsupported";
        if (tuple.kind != LSS_SLOT_AI_CUSTOM) break;
        result.refusal = "module_thread_or_image";
        if (!ports.admitNativeOwner ||
            !ports.admitNativeOwner(ports.context, panel, &result.refusal)) break;
        const unsigned required = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_HERO |
            LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_GEAR;
        result.refusal = "custom_tuple_fields_or_bounds";
        if ((tuple.fields & required) != required || !tuple.gear_count ||
            tuple.gear_count > 7u || tuple.level < 1u || tuple.level > 20u) break;
        const int hero = CompanionLobbyHeroIndex(tuple.hero);
        if (hero < 0 || hero >= static_cast<int>(lss::kHeroCount)) break;
        unsigned cells[7] = {};
        result.refusal = "saved_cells_refused";
        if (!ports.readCells || ports.readCells(ports.context, slot + 1u, result.generation,
                (unsigned)hero, tuple.gear, tuple.gear_count, cells) != 1) break;
        result.refusal = "empty_native_cell";
        if (!NativeLobbyWargearOrdinalForCell((unsigned)hero, tuple.gear,
                tuple.gear_count, cells, cell, &result.ordinal)) break;
        const NativeGearRule* rule = NativeGearRuleFor(result.ordinal);
        result.refusal = "ordinal_hero_or_level";
        if (!rule || result.ordinal > kCustomGearOrdinalMax || rule->hero != (unsigned)hero ||
            rule->minLevel > tuple.level) break;
        result.refusal = "native_catalogue_functions";
        unsigned item = 0u;
        if (!ports.lookupNativeItem ||
            !ports.lookupNativeItem(ports.context, result.ordinal, &item, &result.refusal)) break;
        LssSessionStateV1 confirmed;
        result.refusal = "session_changed";
        if (!ports.snapshot(ports.context, &confirmed) ||
            memcmp(&state, &confirmed, sizeof(state)) != 0) break;
        result.resolved = item; // Borrowed for this hover only.
        result.refusal = "none";
    } while (false);
    return result;
}

}  // namespace lss::ui
