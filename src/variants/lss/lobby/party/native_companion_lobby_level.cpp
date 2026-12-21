#include "native_companion_lobby_level.h"
#include "../controls/lss_lobby_callbacks.h"

#include <string.h>

#include "../../../../adapters/dow2/ui/controls/level_control_bridge.h"
#include "../../../../adapters/dow2/ui/hero_selection/roster/hero_selection_roster_identity.h"
#include "../../../../adapters/dow2/ui/lobby/controls/companion_slot_controls.h"
#include "../../../../core/editor/editor_draft.h"
#include "../../../../core/model/heroes/companion_profile.h"
#include "../../../../core/model/heroes/hero_identity.h"
#include "../../../../ui/controls/level_control_labels.h"
#include "../../../../ui/lobby/lobby_mode_selection.h"
#include "../../hero_selection/companion/lss_companion_hero_editor.h"
#include "../../hero_selection/roster/lss_hero_roster.h"
#include "../../runtime/game_image/native_runtime_access.h"
#include "../../wargear/sessions/native_companion_inventory_session.h"
#include "../../wargear/sessions/native_host_inventory_session.h"
#include "../../wargear/catalog/native_wargear_level.h"
#include "../../wargear/catalog/native_wargear_record.h"
#include "native_lobby_preview.h"

namespace lss::ui {

bool DetachedAiDraftStateValid(const LssSessionStateV1*, unsigned slot, unsigned generation);
const char* DetachedAiHeroToken(unsigned hero);

namespace {

inline constexpr unsigned kNativeLobbyHeroRowCount = 8u;
bool g_nativeLobbyLevelNormalizationActive = false;

struct NativeLobbyLevelContext {
    const NativeCompanionLobbyLevelPorts* native;
    unsigned form, slot, hero, targetLevel, pbg, panel, inventory, selection;
    unsigned manager, provider, vector, selected;
    unsigned captureGeneration, draftRevision;
    DWORD thread;
    unsigned char managerMode;
    unsigned providerBytes[4], rows[kNativeLobbyHeroRowCount];
    lss::dow2::NativeLastStandInventoryRecord rowValues[kNativeLobbyHeroRowCount], selectedValue;
    NativeAiHeroEquipmentRecord equipment;
    LssSessionStateV1 session;
};

bool NativeLobbyLevelSelectionStable(const NativeLobbyLevelContext& c) {
    const auto& native = *c.native;
    unsigned level = 0u;
    return native.aiModeSelected(c.form) &&
        native.getSelectionAt(c.form, 2u + c.slot) == 2u &&
        SlotLevelFromItem(native.getSelectionAt(c.form, 4u + c.slot), &level) &&
        level == c.targetLevel;
}

bool NativeLobbyLevelContextStable(const NativeLobbyLevelContext& c) {
    const auto& native = *c.native;
    unsigned panel = 0u, inventory = 0u, manager = 0u, provider = 0u, vector = 0u, selected = 0u;
    unsigned pbg = 0u, selection = 0u;
    LssSessionStateV1 session = {};
    if (!native.pinsOk() || !c.thread || native.engineThread != c.thread ||
        GetCurrentThreadId() != c.thread || !native.normalizationOwnsCallbacks() ||
        LssCompanionHeroEditorActive() ||
        NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive() ||
        native.draft.Current().active ||
        native.draft.Revision() != c.draftRevision ||
        !(native.equipment == c.equipment) ||
        !native.stockWargearIdle() ||
        native.lobbyMode.PopulatedForm() != c.form || native.lobbyMode.PopulateAl() != 1 ||
        !ReadableRange(c.form, 4u) || *(const unsigned*)c.form != FormVtableExpected() ||
        !native.companionSlots.PopulatedFor(c.form, c.slot) ||
        !LevelControlPopulatedFor(c.form, c.slot) ||
        !ReadSessionSnapshot(&session) || memcmp(&session, &c.session, sizeof(session)) != 0 ||
        session.phase != LSS_SESSION_EDITABLE || session.start_kind != LSS_START_NONE ||
        session.global_mode != LSS_MODE_AI ||
        !native.findHeroPanel(c.form, &panel) || panel != c.panel ||
        !ReadableRange(panel + 0x7Eu, 1u) || *(const unsigned char*)(panel + 0x7Eu) != 0u ||
        !(inventory = native.resolveInventoryForm()) || inventory != c.inventory ||
        !native.inventoryFormReadable(inventory) || *(const unsigned char*)(inventory + 0x1Cu) != 0u ||
        !ReadNativeU32(inventory + 0x2B98u, &selection) || selection != c.selection ||
        native.roster.PbgGeneration() != c.captureGeneration ||
        !native.currentHero(c.hero, &pbg, nullptr) || pbg != c.pbg ||
        !native.defaultInventoryContext() ||
        !ReadNativeU32(NativeRuntimeVa(native.inventoryRoot), &manager) ||
        manager != c.manager || !ReadableRange(manager + 0x0Cu, 8u) ||
        *(const unsigned char*)(manager + 0x0Cu) != c.managerMode ||
        !ReadNativeU32(manager + 0x10u, &provider) || provider != c.provider ||
        !ReadableRange(provider, sizeof(c.providerBytes)) ||
        memcmp((const void*)(ULONG_PTR)provider, c.providerBytes, sizeof(c.providerBytes)) != 0 ||
        !ReadNativeU32(provider, &vector) || vector != c.vector ||
        !ReadNativeU32(provider + 0x0Cu, &selected) || selected != c.selected ||
        !ReadableRange(vector, sizeof(c.rows)) ||
        memcmp((const void*)(ULONG_PTR)vector, c.rows, sizeof(c.rows)) != 0)
        return false;
    for (unsigned i = 0u; i < kNativeLobbyHeroRowCount; ++i) {
        if (c.rows[i] && (!ReadableRange(c.rows[i], sizeof(c.rowValues[i])) ||
            memcmp((const void*)(ULONG_PTR)c.rows[i], &c.rowValues[i], sizeof(c.rowValues[i])) != 0))
            return false;
    }
    return !c.selected || (ReadableRange(c.selected, sizeof(c.selectedValue)) &&
        memcmp((const void*)(ULONG_PTR)c.selected, &c.selectedValue, sizeof(c.selectedValue)) == 0);
}

bool CaptureNativeLobbyLevelContext(const NativeCompanionLobbyLevelPorts& native,
                                    unsigned form, unsigned slot, unsigned hero, unsigned targetLevel,
                                    NativeLobbyLevelContext* out) {
    if (!out || slot >= 2u || hero >= lss::kHeroCount || targetLevel < 1u || targetLevel > kSlotLevelMax ||
        !native.pinsOk()) return false;
    NativeLobbyLevelContext c = {};
    c.native = &native;
    c.form = form;
    c.slot = slot;
    c.hero = hero;
    c.targetLevel = targetLevel;
    c.thread = native.engineThread;
    c.captureGeneration = native.roster.PbgGeneration();
    c.draftRevision = native.draft.Revision();
    c.equipment = native.equipment;
    if (!native.currentHero(hero, &c.pbg, nullptr) || !ReadSessionSnapshot(&c.session) ||
        !native.findHeroPanel(form, &c.panel) ||
        !(c.inventory = native.resolveInventoryForm()) ||
        !native.inventoryFormReadable(c.inventory) ||
        !ReadNativeU32(c.inventory + 0x2B98u, &c.selection) || c.selection >= kNativeLobbyHeroRowCount ||
        !native.defaultInventoryContext() ||
        !ReadNativeU32(NativeRuntimeVa(native.inventoryRoot), &c.manager) ||
        !c.manager || !ReadableRange(c.manager + 0x0Cu, 8u) ||
        !ReadNativeU32(c.manager + 0x10u, &c.provider) || !c.provider ||
        !ReadableRange(c.provider, sizeof(c.providerBytes)) ||
        !ReadNativeU32(c.provider, &c.vector) || !c.vector ||
        !ReadableRange(c.vector, sizeof(c.rows)) ||
        !ReadNativeU32(c.provider + 0x0Cu, &c.selected)) return false;
    c.managerMode = *(const unsigned char*)(c.manager + 0x0Cu);
    memcpy(c.providerBytes, (const void*)(ULONG_PTR)c.provider, sizeof(c.providerBytes));
    memcpy(c.rows, (const void*)(ULONG_PTR)c.vector, sizeof(c.rows));
    // Snapshot every row and require the hidden inventory selection to name a readable row.
    if (!c.rows[c.selection]) return false;
    for (unsigned i = 0u; i < kNativeLobbyHeroRowCount; ++i) {
        if (!c.rows[i]) continue;
        if (!ReadableRange(c.rows[i], sizeof(c.rowValues[i]))) return false;
        memcpy(&c.rowValues[i], (const void*)(ULONG_PTR)c.rows[i], sizeof(c.rowValues[i]));
    }
    if (c.selected) {
        if (!ReadableRange(c.selected, sizeof(c.selectedValue))) return false;
        memcpy(&c.selectedValue, (const void*)(ULONG_PTR)c.selected, sizeof(c.selectedValue));
    }
    if (!NativeLobbyLevelContextStable(c) || !NativeLobbyLevelSelectionStable(c) ||
        !NativeLobbyLevelContextStable(c)) return false;
    *out = c;
    return true;
}

bool NativeLobbyNormalizationStable(void* context) {
    const NativeLobbyLevelContext* c = (const NativeLobbyLevelContext*)context;
    return c && NativeLobbyLevelContextStable(*c);
}

bool NormalizeNativeLobbyCompanionLevel(void* context, unsigned hero, unsigned sourceLevel,
                                        unsigned targetLevel, const lss::HeroGear& source,
                                        lss::HeroGear* out, const char** why) {
    const NativeLobbyLevelContext* c = (const NativeLobbyLevelContext*)context;
    if (!c || !out || hero != c->hero || targetLevel != c->targetLevel) {
        if (why) *why = "lobby_downlevel_context";
        return false;
    }
    lss::HeroGear normalized = {};
    if (!NormalizeNativeLevelGear(context, &NativeLobbyNormalizationStable, hero, sourceLevel,
                                  targetLevel, source, &normalized, why, NULL)) return false;
    if (!NativeLobbyLevelSelectionStable(*c) || !NativeLobbyLevelContextStable(*c)) {
        if (why) *why = "lobby_downlevel_target_loadout";
        return false;
    }
    *out = normalized;
    return true;
}

} // namespace

bool NativeLobbyLevelNormalizationActive() {
    return g_nativeLobbyLevelNormalizationActive;
}

bool ApplyNativeCustomLobbyLevel(const NativeCompanionLobbyLevelPorts& native,
                                 unsigned form, unsigned slot, unsigned selected, bool persist) {
    if (native.ingressHeld()) return false;
    // Snapshot the open lobby only when the settings change needs equipment recalculation.
    struct LobbyLevelPortContext {
        const NativeCompanionLobbyLevelPorts& native;
        unsigned form, slot;
    } context = { native, form, slot };
    const CompanionLevelSettingsPorts ports = {
        &context, native.copySettings, native.commitSettings, native.gearValid,
        [](void* opaque, unsigned hero, unsigned sourceLevel, unsigned targetLevel,
           const lss::HeroGear& gear, lss::HeroGear* out, const char** why) -> bool {
            const LobbyLevelPortContext* request = (const LobbyLevelPortContext*)opaque;
            if (!request || request->native.ingressHeld()) {
                if (why) *why = "lobby_downlevel_ingress_busy";
                return false;
            }
            struct NormalizationScope {
                NormalizationScope() { g_nativeLobbyLevelNormalizationActive = true; }
                NormalizationScope(const NormalizationScope&) = delete;
                NormalizationScope& operator=(const NormalizationScope&) = delete;
                ~NormalizationScope() { g_nativeLobbyLevelNormalizationActive = false; }
            } scope;
            NativeLobbyLevelContext captured = {};
            if (!CaptureNativeLobbyLevelContext(request->native, request->form, request->slot,
                                                hero, targetLevel, &captured)) {
                if (why) *why = "lobby_downlevel_context_unavailable";
                return false;
            }
            return NormalizeNativeLobbyCompanionLevel(&captured, hero, sourceLevel, targetLevel,
                                                       gear, out, why);
        }
    };
    unsigned restore = 0u;
    const char* why = 0;
    if (ChangeCustomCompanionLevel(slot, selected, persist, ports, &restore, &why))
        return true;
    unsigned reflected = 0u;
    const bool restored = restore && native.selectLevel(form, slot, restore) > 0 &&
        SlotLevelFromItem(native.getSelectionAt(form, 4u + slot), &reflected) && reflected == restore;
    if (!restored) InvalidateLevelControl(slot);
    native.log("LSS_UI CUSTOM_LEVEL refused=%s slot=%u requested=%u restored=%u verified=%u",
        why ? why : "configuration_refused", slot + 1u, selected, restore, restored ? 1u : 0u);
    return false;
}

bool SyncNativeAiCommittedLevelToLobby(unsigned parent, unsigned slot,
                                      unsigned generation, unsigned hero) {
    const auto& native = NativeLobbyPreviewBindings();
    static bool inHandoff = false;
    if (inHandoff) return false;
    struct HandoffScope {
        bool& active;
        explicit HandoffScope(bool& flag) : active(flag) { active = true; }
        HandoffScope(const HandoffScope&) = delete;
        HandoffScope& operator=(const HandoffScope&) = delete;
        ~HandoffScope() { active = false; }
    } handoffScope(inHandoff);
    LssSessionStateV1 committed;
    const unsigned committedGeneration = generation + 1u;
    const char* expectedHero = DetachedAiHeroToken(hero);
    const char* reason = NULL;
    unsigned level = 0u, readback = 0xFFFFFFFFu;
    const auto sessionIdle = [&]() -> bool {
        return !LssCompanionHeroEditorActive() &&
            !NativeCompanionInventorySessionActive() &&
            !NativeHostInventorySessionActive();
    };
    if (!committedGeneration || !expectedHero || !ReadSessionSnapshot(&committed) ||
        !DetachedAiDraftStateValid(&committed, slot, committedGeneration) ||
        (committed.slots[slot].fields & (LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR)) !=
            (LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR) ||
        !SessionCustomHeroTokenValid(committed.slots[slot].hero) ||
        lstrcmpA(committed.slots[slot].hero, expectedHero) != 0 ||
        committed.slots[slot].gear_count > 7u) {
        reason = "committed_slot_or_generation";
    } else if (!sessionIdle()) {
        reason = "companion_editor_busy";
    } else {
        level = committed.slots[slot].level;
        if (!native.engineThread || GetCurrentThreadId() != native.engineThread ||
            !parent || parent != native.lobbyMode.PopulatedForm() || native.lobbyMode.PopulateAl() != 1 ||
            !ReadableRange(parent, sizeof(unsigned)) ||
            *(const unsigned*)parent != FormVtableExpected() ||
            !native.companionSlots.PopulatedFor(parent, slot)) {
            reason = "parent_or_control";
        } else if (!LevelControlPopulatedFor(parent, slot)) {
            if (CallPopulateSlotLevel(parent, slot) <= 0 ||
                !sessionIdle() || !LevelControlPopulatedFor(parent, slot))
                reason = "control_repopulate_unverified";
        }
        if (!reason && CallSelectSlotLevel(parent, slot, level) <= 0) {
            reason = "select_refused";
        } else if (!reason && !sessionIdle()) {
            reason = "owner_changed_during_select";
        } else if (!reason) {
            unsigned restoredLevel = 0u;
            readback = CallGetSelectionAt(parent, 4u + slot);
            if (!SlotLevelFromItem(readback, &restoredLevel) || restoredLevel != level)
                reason = "readback_mismatch";
        }
        LssSessionStateV1 confirmed;
        if (!reason && (!sessionIdle() || !ReadSessionSnapshot(&confirmed) ||
            memcmp(&committed, &confirmed, sizeof(committed)) != 0))
            reason = "owner_or_snapshot_changed";
    }
    if (reason) {
        if (slot < 2u) {
            InvalidateLevelControl(slot);
        }
        native.log("LSS_UI AI_GEAR_READY_CLEANUP completed=0 committed=1 slot=%u generation=%u "
            "hero=%u reason=lobby_level_handoff_%s parent=0x%08X level=%u readback=%u",
            slot + 1u, generation, hero, reason, parent, level, readback);
        return false;
    }
    native.log("LSS_UI AI_GEAR_READY_LEVEL_HANDOFF slot=%u generation=%u committed_generation=%u "
        "hero=%u parent=0x%08X level=%u readback=%u target_only=1", slot + 1u,
        generation, committedGeneration, hero, parent, level, readback);
    return true;
}

} // namespace lss::ui
