#include "../../src/variants/lssfs/wargear/final_stand_host_inventory_editor.h"
#include "../../src/variants/lssfs/runtime/final_stand_settings.h"
#include "../../src/variants/lssfs/hero_selection/roster/final_stand_roster.h"
#include "../../src/variants/lssfs/lobby/start/final_stand_local_start.h"

#include <cstring>
#include <vector>

namespace {

constexpr unsigned heroPbg = 72u;
constexpr unsigned owner = 91u;
unsigned hover = 0u;
unsigned pendingEdit = 0u;
bool validProofs = true;

struct RenderedItem {
    unsigned pbg;
    bool equipped;
    unsigned slot;

    bool operator==(const RenderedItem& rhs) const {
        return pbg == rhs.pbg && equipped == rhs.equipped && slot == rhs.slot;
    }
};

std::vector<RenderedItem> shown;

bool Admitted(unsigned image, const lss::dow2::InventoryWargearImage* visit) {
    validProofs &= visit && visit->Matches(image);
    return validProofs;
}

} // namespace

namespace lss::dow2 {

bool InvokeNativeLastStandInventoryMovie(unsigned, DWORD thread, const NativeLastStandInventoryMovie&,
                                        const char* receiver, NativeLastStandMovieValue* result,
                                        const NativeLastStandMovieValue* args, unsigned count) {
    using Value = NativeLastStandMovieValue;
    if (!count || args[0].type != Value::Type::Number || args[0].value.number != owner ||
        thread != GetCurrentThreadId()) return false;
    if (std::strcmp(receiver, "Receive_LssFsHostInventoryEdit") == 0) {
        *result = Value::Number(pendingEdit);
        pendingEdit = 0u;
    } else if (std::strcmp(receiver, "Receive_LssFsHostInventoryHover") == 0) {
        *result = Value::Number(hover);
    } else if (std::strcmp(receiver, "Receive_LssFsHostInventoryPresent") == 0) {
        *result = Value::Number(0u);
    } else if (std::strcmp(receiver, "Receive_LssFsHostInventoryBegin") == 0 ||
               std::strcmp(receiver, "Receive_LssFsHostInventoryAdd") == 0 ||
               std::strcmp(receiver, "Receive_LssFsHostInventoryEnd") == 0) {
        *result = Value::Boolean(true);
    } else return false;
    return true;
}

unsigned FindNativeLastStandHeroWargear(unsigned image, unsigned hero, unsigned, const char* path,
                                       unsigned*, const InventoryWargearImage* visit) {
    const auto* gear = final_stand::FindAuthoredHeroWargear(0u, path);
    return hero == heroPbg && Admitted(image, visit) && gear ? gear->blueprintIndex + 1u : 0u;
}

bool ShowNativeLastStandInventoryWargearTooltip(unsigned image, unsigned item, bool equipped, unsigned slot,
                                              NativeLastStandWargearTooltip* tooltip,
                                              const InventoryWargearImage* visit) {
    if (!Admitted(image, visit)) return false;
    *tooltip = {1u, GetCurrentThreadId()};
    shown.push_back({item, equipped, slot});
    return true;
}

void HideNativeLastStandWargearTooltip(unsigned image, NativeLastStandWargearTooltip* tooltip,
                                      const InventoryWargearImage* visit) {
    if (tooltip->manager) (void)Admitted(image, visit);
    *tooltip = {};
}

} // namespace lss::dow2

bool ReplayFinalStandInventoryHover(lss::final_stand::FinalStandHostProfile profile,
                                   const lss::final_stand::LocalHostMissionLoadout& native,
                                   const unsigned& mountChecks) {
    using namespace lss::final_stand;
    const unsigned before = mountChecks;
    const unsigned image = reinterpret_cast<unsigned>(GetModuleHandleW(nullptr));
    HostInventoryEditor editor = {image, GetCurrentThreadId(), {1u, 2u}, owner, heroPbg};
    if (editor.Begin(profile, native) != HostInventoryPresentation::Visible) return false;

    // Marine fixture: primary cell 5, bolter index 1, pistol index 2, meltagun index 4.
    constexpr unsigned equippedBolter = 0x10000000u + (5u << 20) + 2u;
    constexpr unsigned availableMelta = 0x20000000u + (0x20u << 20) + 5u;
    const auto move = [&](unsigned code, const std::vector<RenderedItem>& expected, bool expectEdit = false) {
        shown.clear();
        hover = code;
        bool edited = false;
        return editor.ReadEdits(profile, native, &edited) && edited == expectEdit && shown == expected;
    };
    if (!move(equippedBolter, {{2u, true, 0u}}) || !move(equippedBolter, {}) ||
        !move(availableMelta, {{5u, false, 0u}, {2u, true, 1u}}) ||
        !move(equippedBolter, {{2u, true, 0u}}) ||
        !move(availableMelta, {{5u, false, 0u}, {2u, true, 1u}})) return false;
    pendingEdit = 1u + 2u * 8u + 5u;
    if (!move(availableMelta, {{5u, false, 0u}, {3u, true, 1u}}, true)) return false;
    editor.End();
    return validProofs && mountChecks == before + 1u && !editor.tooltipImage.Matches(image);
}
