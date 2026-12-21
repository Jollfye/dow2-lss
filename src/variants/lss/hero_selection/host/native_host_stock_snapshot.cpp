#include "native_host_stock_snapshot.h"

#include <string.h>
#include <windows.h>

#include "../../../../adapters/dow2/ui/hero_selection/roster/hero_selection_roster_identity.h"
#include "../../../../adapters/dow2/ui/hero_selection/callbacks/native_hero_movie_callbacks.h"
#include "../../runtime/game_image/native_game_image.h"
#include "../../runtime/game_image/native_runtime_access.h"
#include "../../wargear/sessions/native_host_inventory_session.h"
#include "../../wargear/sessions/native_host_loadout.h"
#include "host_native_editor_identity.h"
#include "native_host_hero_access.h"

namespace lss::ui {

bool NativeHostPortProve(void* opaque, const HostNativeEditorIdentity& id,
                         HostNativeEditorPhase phase, const char** why) {
    NativeHostProfileContext* context = (NativeHostProfileContext*)opaque;
    if (!context || !SameHostNativeEditorIdentity(context->identity, id)) {
        if (why) *why = "host_port_identity";
        return false;
    }
    bool proved = false;
    if (phase == HOST_NATIVE_HERO) {
        NativeHostStockSnapshot snapshot = {};
        proved = CaptureNativeHostStockSnapshot(id, &snapshot, why,
                                                NativeHostInventoryTransitionActive());
    }
    if (!proved && why) *why = "host_port_native_witness";
    return proved;
}

bool CaptureNativeHostStockSnapshot(const HostNativeEditorIdentity& identity,
                                    NativeHostStockSnapshot* out, const char** why,
                                    bool allowHiddenPanel) {
    const auto refuse = [&](const char* reason) -> bool { if (why) *why = reason; return false; };
    const auto& access = HostHeroAccessPorts();
    if (!out || !identity.parent || !identity.panel || !identity.ownerToken ||
        identity.draft.hero >= lss::kHeroCount || identity.selectorIndex >= kHeroSelectionRosterCount ||
        (identity.draft.mode != LSS_MODE_SOLO && identity.draft.mode != LSS_MODE_AI) ||
        !identity.draft.generation || !access.gameReady() ||
        !access.engineThread() || GetCurrentThreadId() != access.engineThread() ||
        access.companionIngressBusy() || !access.lobbyReady(identity.parent))
        return refuse("host_stock_owner_or_session");
    const unsigned panel = identity.panel;
    NativeHostStockSnapshot value = {};
    if (!access.heroPanelMatches(identity) ||
        !lss::dow2::IsInitializedNativeHeroMoviePanel(
            g_base, reinterpret_cast<const void*>(static_cast<ULONG_PTR>(panel))) ||
        !ReadableRange(panel + 0x4Cu, 1u) || !ReadableRange(panel + 0x54u, 4u) ||
        !ReadableRange(panel + 0x7Eu, 1u) ||
        !NativeHostPanelSelectionMatches(*(const unsigned char*)(panel + 0x7Eu),
                                         *(const unsigned char*)(panel + 0x4Cu),
                                         *(const unsigned*)(panel + 0x54u),
                                         identity.selectorIndex,
                                         allowHiddenPanel) ||
        !access.rosterJoined(identity.draft.generation) ||
        access.roster.PbgGeneration() != identity.draft.generation ||
        access.roster.CaptureThread() != access.engineThread() ||
        access.canonicalForIndex(identity.selectorIndex, identity.draft.generation) !=
            (int)identity.draft.hero ||
        !access.currentHeroMatches(identity) ||
        !ReadSessionSnapshot(&value.session) ||
        value.session.abi_version != LSS_SESSION_STATE_ABI_V1 ||
        value.session.struct_size < sizeof(value.session) ||
        value.session.phase != LSS_SESSION_EDITABLE || value.session.start_kind != LSS_START_NONE ||
        (value.session.validity & LSS_SNAPSHOT_SELECTION_VALID) == 0u ||
        value.session.generation != identity.draft.generation ||
        value.session.global_mode != identity.draft.mode ||
        !access.lobbyModeMatches(identity))
        return refuse("host_stock_selector_or_roster");
    if (!ReadNativeHostStockRecord(access.inventoryRoot, identity.selectorIndex, identity.heroPbg, value, why)) return false;
    *out = value;
    return true;
}

bool ReadNativeHostStockRecord(unsigned inventoryRoot, unsigned selectorIndex, unsigned heroPbg,
                               NativeHostStockSnapshot& value, const char** why) {
    const auto refuse = [&](const char* reason) -> bool { if (why) *why = reason; return false; };
    unsigned rowEnd = 0u, rowCapacity = 0u;
    if (!ReadNativeU32(NativeRuntimeVa(inventoryRoot), &value.manager) ||
        !value.manager || value.manager > 0xFFFFFFEBu || !ReadableRange(value.manager + 0x0Cu, 8u) ||
        !ReadNativeU32(value.manager + 0x10u, &value.provider) || !value.provider ||
        value.provider > 0xFFFFFFEFu || !ReadableRange(value.provider, 0x10u) ||
        !ReadNativeU32(value.provider, &value.rowVector) || !value.rowVector ||
        !ReadNativeU32(value.provider + 4u, &rowEnd) ||
        !ReadNativeU32(value.provider + 8u, &rowCapacity) ||
        (value.rowVector & 3u) || (rowEnd & 3u) || (rowCapacity & 3u) ||
        rowEnd < value.rowVector || rowCapacity < rowEnd ||
        rowEnd - value.rowVector < kHeroSelectionRosterCount * sizeof(unsigned) ||
        !ReadableRange(value.rowVector, kHeroSelectionRosterCount * sizeof(unsigned)) ||
        !ReadNativeU32(value.rowVector + selectorIndex * sizeof(unsigned), &value.row) ||
        !ReadNativeU32(value.provider + 0x0Cu, &value.selected) || !value.row ||
        !ReadableRange(value.row, sizeof(value.record))) return refuse("host_stock_record_unavailable");
    value.managerMode = *(const unsigned char*)(value.manager + 0x0Cu);
    memcpy(&value.record, (const void*)(ULONG_PTR)value.row, sizeof(value.record));
    if (value.record.heroPbg != heroPbg) return refuse("host_stock_record_hero_mismatch");
    return true;
}

bool NativeHostStockRecordMatches(unsigned inventoryRoot, unsigned selectorIndex,
                                  const NativeHostStockSnapshot& stock) {
    unsigned manager = 0u, provider = 0u, vector = 0u, row = 0u, selected = 0u;
    return ReadNativeU32(NativeRuntimeVa(inventoryRoot), &manager) &&
        manager == stock.manager && manager <= 0xFFFFFFEBu && ReadableRange(manager + 0x0Cu, 8u) &&
        *(const unsigned char*)(manager + 0x0Cu) == stock.managerMode &&
        ReadNativeU32(manager + 0x10u, &provider) && provider == stock.provider &&
        provider <= 0xFFFFFFEFu && ReadableRange(provider, 0x10u) &&
        ReadNativeU32(provider, &vector) && vector == stock.rowVector &&
        vector <= 0xFFFFFFFFu - selectorIndex * sizeof(unsigned) &&
        ReadNativeU32(vector + selectorIndex * sizeof(unsigned), &row) && row == stock.row &&
        ReadNativeU32(provider + 0x0Cu, &selected) && selected == stock.selected &&
        ReadableRange(row, sizeof(stock.record)) &&
        memcmp((const void*)(ULONG_PTR)row, &stock.record, sizeof(stock.record)) == 0;
}

bool SameNativeHostStockSnapshot(const NativeHostStockSnapshot& a,
                                 const NativeHostStockSnapshot& b) {
    return a.manager == b.manager && a.provider == b.provider && a.rowVector == b.rowVector &&
        a.row == b.row && a.selected == b.selected && a.managerMode == b.managerMode &&
        memcmp(&a.record, &b.record, sizeof(a.record)) == 0 &&
        memcmp(&a.session, &b.session, sizeof(a.session)) == 0;
}

}  // namespace lss::ui
