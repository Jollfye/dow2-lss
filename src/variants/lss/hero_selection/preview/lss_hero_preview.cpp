#include "lss_hero_preview.h"

#include <cstring>
#include <windows.h>

#include "../../../../adapters/dow2/runtime/services/diagnostics_sink.h"
#include "../../../../adapters/dow2/ui/hero_selection/roster/hero_selection_roster_identity.h"
#include "../../../../adapters/dow2/ui/hero_selection/callbacks/native_hero_movie_callbacks.h"
#include "../../../../adapters/dow2/ui/hero_selection/roster/native_hero_roster.h"
#include "../../../../adapters/dow2/ui/hero_selection/preview/native_last_stand_equipment_preview.h"
#include "../../../../adapters/dow2/ui/hero_selection/preview/native_last_stand_preview_paint.h"
#include "../../../../adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"
#include "../../../../core/editor/editor_draft.h"
#include "../../../../core/editor/host_editor_draft.h"
#include "../../../../core/model/heroes/companion_profile.h"
#include "../../../../core/model/wargear/gear_catalog.h"
#include "../../../../core/model/heroes/hero_identity.h"
#include "../../../../core/session/profiles/host_profile_projection.h"
#include "../../../../core/session/session_coordinator.h"
#include "../../../../storage/config/config_service.h"
#include "../../../../ui/lobby/lobby_mode_selection.h"
#include "../../../../utils/windows_thread_status_scope.h"
#include "../../lobby/controls/lss_lobby_callbacks.h"
#include "../../lobby/party/native_lobby_preview.h"
#include "../../lobby/party/native_lobby_loadout.h"
#include "../../runtime/game_image/native_game_image.h"
#include "../../runtime/game_image/native_runtime_access.h"
#include "../../runtime/native_settings.h"
#include "../../wargear/sessions/native_companion_inventory_session.h"
#include "../../wargear/sessions/native_host_inventory_session.h"
#include "../../wargear/sessions/native_host_loadout.h"
#include "../../wargear/catalog/native_wargear_catalogue.h"
#include "../../wargear/catalog/native_wargear_level.h"
#include "../../wargear/presentation/native_wargear_operations.h"
#include "../../wargear/catalog/native_wargear_record.h"
#include "../companion/lss_companion_hero_editor.h"
#include "../companion/native_companion_draft.h"
#include "../host/host_native_editor.h"
#include "../host/lss_host_hero_editor.h"
#include "../host/native_host_stock_snapshot.h"
#include "../roster/lss_hero_roster.h"

namespace lss::ui {

extern EditorDraftOwner& g_editorDraft;

bool g_hostRestoreBypass = false;
bool g_syncingCompanionPaintDropdown = false;

namespace {

bool g_hostPreviewBusy = false;

struct CompanionPaintOwnerState {
    bool bound;
    unsigned nextToken;
    unsigned panel;
    lss::dow2::NativeCompanionHeroOwner owner;
};
CompanionPaintOwnerState g_companionPaintOwner = {};

bool OnVerifiedUiThread(DWORD* threadOut = nullptr) {
    const DWORD thread = NativeEngineThreadId();
    if (!g_installed || !VerifiedStandaloneGameImage() || !thread || GetCurrentThreadId() != thread)
        return false;
    if (threadOut) *threadOut = thread;
    return true;
}

bool BuildSparseCompanionEquipmentRecord(unsigned hero, unsigned heroPbg, unsigned level,
                                         const unsigned (&gear)[7], unsigned gearCount,
                                         lss::dow2::NativeLastStandInventoryRecord* projected) {
    if (!projected || hero >= lss::kHeroCount || level < 1u || level > 20u || gearCount != 2u)
        return false;
    const char* reason = nullptr;
    lss::dow2::NativeLastStandInventoryRecord wanted = {};
    unsigned wantedOrdinals[7] = {};
    if (!NativeCustomLoadoutValid(hero, level, gear, gearCount, &reason, nullptr) ||
        !MapNativeGearOrdinals(hero, heroPbg, level, gear, gearCount, nullptr, &reason,
                               wanted, wantedOrdinals) ||
        wanted.heroPbg != heroPbg ||
        !NativeGearRecordCellsValid(wanted, wantedOrdinals, hero, level, &reason, false))
        return false;

    const unsigned catalogueVa = NativeRuntimeVa(kNativeAiGearCatalogueGetterVa);
    const unsigned lookupVa = NativeRuntimeVa(kNativeAiGearOrdinalLookupVa);
    const unsigned checkVa = NativeRuntimeVa(kNativeWargearCanEquipVa);
    const unsigned assignVa = NativeRuntimeVa(kNativeWargearAssignVa);
    const unsigned sanitizeVa = NativeRuntimeVa(kNativeWargearSanitizeVa);
    if (!ExecutableRange(catalogueVa, 1u) || !ExecutableRange(lookupVa, 1u) ||
        !ExecutableRange(checkVa, 1u) || !ExecutableRange(assignVa, 1u) ||
        !ExecutableRange(sanitizeVa, 1u))
        return false;

    using CatalogueFn = unsigned (__cdecl*)();
    using LookupFn = unsigned (__stdcall*)(unsigned, short);
    using CanEquipFn = unsigned char (__stdcall*)(lss::dow2::NativeLastStandInventoryRecord*,
                                                  const lss::dow2::NativeLastStandGearPair*,
                                                  unsigned, void*, unsigned);
    using AssignFn = void (__stdcall*)(lss::dow2::NativeLastStandInventoryRecord*,
                                       unsigned, unsigned, void*, unsigned);
    using SanitizeFn = void (__stdcall*)(lss::dow2::NativeLastStandInventoryRecord*, void*);

    const unsigned catalogue = reinterpret_cast<CatalogueFn>(static_cast<ULONG_PTR>(catalogueVa))();
    if (!catalogue || !ReadableRange(catalogue, sizeof(unsigned))) return false;
    const auto lookup = reinterpret_cast<LookupFn>(static_cast<ULONG_PTR>(lookupVa));

    float xp = 0.0f, required = 0.0f, previous = 0.0f;
    if (!QueryNativeHeroExperienceCore(heroPbg, level, 20u, false, &xp, &required, &previous))
        return false;

    lss::dow2::NativeLastStandInventoryRecord record = {};
    record.heroPbg = heroPbg;
    memcpy(&record.reserved[0], &xp, sizeof(xp));
    const unsigned xpBits = record.reserved[0];
    if (!ProduceNativeAiDefaultCurrentRecord(&record, &reason) ||
        record.heroPbg != heroPbg || record.reserved[0] != xpBits)
        return false;
    const lss::dow2::NativeLastStandInventoryRecord defaults = record;

    constexpr unsigned kCellOrder[7] = {3u, 5u, 6u, 0u, 1u, 2u, 4u};
    for (unsigned i = 0u; i < 7u; ++i) {
        const unsigned cell = kCellOrder[i];
        const unsigned item = wanted.gear[cell].nativeItem;
        if (!item || record.gear[cell].nativeItem == item) continue;
        lss::dow2::NativeLastStandGearPair candidate = {item, 0u};
        if (!reinterpret_cast<CanEquipFn>(static_cast<ULONG_PTR>(checkVa))(&record, &candidate, cell, nullptr, 0u))
            return false;
        reinterpret_cast<AssignFn>(static_cast<ULONG_PTR>(assignVa))(&record, item, cell, nullptr, 0u);
        if (record.gear[cell].nativeItem != item || record.gear[cell].flags != 0u) return false;
    }
    const lss::dow2::NativeLastStandInventoryRecord assigned = record;
    reinterpret_cast<SanitizeFn>(static_cast<ULONG_PTR>(sanitizeVa))(&record, nullptr);
    if (record.heroPbg != heroPbg || record.reserved[0] != xpBits) return false;

    const auto resolveDefaultOrdinal = [&](unsigned item, unsigned* outOrdinal) -> bool {
        unsigned matches = 0u, selected = 0xFFFFFFFFu;
        for (unsigned ordinal = 0u; ordinal <= kCustomGearOrdinalMax; ++ordinal) {
            const NativeGearRule* rule = NativeGearRuleFor(ordinal);
            if (!rule || rule->hero != hero || rule->minLevel > level ||
                lookup(catalogue, static_cast<short>(ordinal)) != item) continue;
            unsigned nativeType = 0u, rawSlot = 0u, category = 0u;
            if (!ReadNativeAiGearItemIdentity(item, ordinal, &nativeType, &rawSlot, nullptr) ||
                !NativeAiGearCategoryForDefinition(nativeType, rawSlot, &category)) continue;
            selected = ordinal;
            ++matches;
        }
        if (matches != 1u) return false;
        *outOrdinal = selected;
        return true;
    };

    unsigned finalOrdinals[7] = {};
    unsigned finalGear[7] = {};
    unsigned finalCount = 0u;
    for (unsigned cell = 0u; cell < 7u; ++cell) {
        finalOrdinals[cell] = 0xFFFFFFFFu;
        const lss::dow2::NativeLastStandGearPair& pair = record.gear[cell];
        if (wanted.gear[cell].nativeItem) {
            if (pair.nativeItem != wanted.gear[cell].nativeItem ||
                memcmp(&pair, &assigned.gear[cell], sizeof(pair)) != 0) return false;
            finalOrdinals[cell] = wantedOrdinals[cell];
        } else if (pair.nativeItem) {
            if (memcmp(&pair, &defaults.gear[cell], sizeof(pair)) != 0) return false;
            const bool tauShield = hero == lss::HERO_SHAS_O_COMMANDER && cell == 6u &&
                pair.flags == 0x100u && NativeAiTauDefaultShieldItemIdentity(pair.nativeItem);
            if (!tauShield && !resolveDefaultOrdinal(pair.nativeItem, &finalOrdinals[cell]))
                return false;
        }
        if (pair.nativeItem && finalOrdinals[cell] != 0xFFFFFFFFu) {
            if (lookup(catalogue, static_cast<short>(finalOrdinals[cell])) != pair.nativeItem ||
                finalCount >= 7u) return false;
            finalGear[finalCount++] = finalOrdinals[cell];
        }
    }
    if (finalCount < gearCount ||
        !NativeGearRecordCellsValid(record, finalOrdinals, hero, level, &reason, true) ||
        !NativeCustomLoadoutValid(hero, level, finalGear, finalCount, &reason, nullptr))
        return false;
    *projected = record;
    return true;
}

bool BuildCompanionEquipmentTuple(unsigned hero, unsigned heroPbg, unsigned level,
                                  bool hasGear, unsigned gearCount, bool hasGearCells,
                                  const unsigned (&gear)[7], const unsigned (&gearCells)[7],
                                  lss::dow2::NativeLastStandInventoryRecord* projected) {
    if (!projected || hero >= lss::kHeroCount || !heroPbg || level < 1u || level > 20u) return false;
    if (!hasGear) {
        float xp = 0.0f, required = 0.0f, previous = 0.0f;
        if (!QueryNativeHeroExperienceCore(heroPbg, level, 20u, false, &xp, &required, &previous))
            return false;
        *projected = {};
        projected->heroPbg = heroPbg;
        memcpy(&projected->reserved[0], &xp, sizeof(xp));
        return ProduceNativeAiDefaultCurrentRecord(projected);
    }
    if (hasGearCells) {
        if (gearCount < 2u || gearCount > lss::kHeroGearMax) return false;
        lss::HeroGear g = {};
        g.present = true;
        g.count = gearCount;
        g.has_cells = true;
        memcpy(g.ordinal, gear, sizeof(g.ordinal));
        memcpy(g.cells, gearCells, sizeof(g.cells));
        return BuildNativeProjectedInventoryRecord(hero, level, g, projected, nullptr) &&
            projected->heroPbg == heroPbg;
    }
    return BuildSparseCompanionEquipmentRecord(hero, heroPbg, level, gear, gearCount, projected);
}

bool BuildCompanionEquipmentForHero(const DetachedAiCustomDraft& draft, unsigned slot,
                                    unsigned hero, unsigned heroPbg,
                                    lss::dow2::NativeLastStandInventoryRecord* projected) {
    if (hero >= lss::kHeroCount) return false;
    if (draft.active && draft.slot == slot && draft.heroIndex == hero) {
        return BuildCompanionEquipmentTuple(hero, heroPbg, draft.level, draft.hasGear,
            draft.gearCount, draft.hasGearCells, draft.gear, draft.gearCells, projected);
    }
    if (draft.active && draft.slot == slot && draft.stagedProfileValid[hero]) {
        return BuildCompanionEquipmentTuple(hero, heroPbg, draft.stagedProfileLevel[hero],
            draft.stagedProfileHasGear[hero], draft.stagedProfileGearCount[hero],
            draft.stagedProfileHasGearCells[hero], draft.stagedProfileGear[hero],
            draft.stagedProfileGearCells[hero], projected);
    }
    StoredAiHeroProfile profile = {};
    const StoredAiHeroProfileResult res = ReadSettingsHeroProfile(slot, hero, &profile);
    if (res == AI_HERO_PROFILE_INVALID) return false;
    if (res == AI_HERO_PROFILE_VALID) {
        return BuildCompanionEquipmentTuple(hero, heroPbg, profile.level, true, profile.gearCount,
            profile.hasGearCells, profile.gear, profile.gearCells, projected);
    }
    const unsigned empty[7] = {};
    return BuildCompanionEquipmentTuple(hero, heroPbg, kSessionRandomLevelDefault, false, 0u, false,
                                        empty, empty, projected);
}

bool ProjectCompanionHeroEquipment(unsigned image, const lss::dow2::NativeHeroMovieView& view,
                                   const lss::dow2::NativeLastStandHostLoadout& stock,
                                   const LssSessionStateV1& session,
                                   lss::dow2::NativeLastStandInventoryRecord* projected) {
    (void)image;
    if (!LssCompanionHeroEditorActive() ||
        static_cast<unsigned>(reinterpret_cast<uintptr_t>(view.panel)) != LssCompanionHeroEditorPanel() ||
        static_cast<unsigned>(reinterpret_cast<uintptr_t>(view.lobby)) != LssCompanionHeroEditorParent() ||
        session.phase != LSS_SESSION_EDITABLE || session.global_mode != LSS_MODE_AI ||
        LssCompanionHeroEditorGeneration() != session.generation)
        return false;
    const int heroInt = NativeCurrentHeroBlueprint(stock.heroPbg, nullptr);
    if (heroInt < 0 || heroInt >= static_cast<int>(lss::kHeroCount)) return false;
    return BuildCompanionEquipmentForHero(g_editorDraft.Current(), LssCompanionHeroEditorSlot(),
        static_cast<unsigned>(heroInt), stock.heroPbg, projected);
}

bool ProjectHostHeroEquipment(unsigned image, const lss::dow2::NativeHeroMovieView& view,
                              const lss::dow2::NativeLastStandHostLoadout& stock,
                              const LssSessionStateV1& session,
                              lss::dow2::NativeLastStandInventoryRecord* projected) {
    const auto& hostEditor = LssHostEditorInstance();
    const auto& hostDraft = HostLoadoutPorts().draft;
    if (g_hostPreviewBusy || g_editorDraft.Current().active ||
        !g_unifiedConfiguration || g_unifiedSettingsBusy || !UnifiedUiInputEnabled())
        return false;

    lss::dow2::NativeLastStandPartySnapshot party = {};
    if (!lss::dow2::IsLocalNativeHeroMemberRow(image, view.memberRow, &party) ||
        !party.hasParty || !party.memberCount) return false;
    const auto mode = !party.localIsHost
        ? static_cast<LssGlobalModeV1>(session.global_mode)
        : GlobalModeFromLegacy(NativeLobbyPreviewBindings().lobbyMode.Mode());
    if (mode != LSS_MODE_AI &&
        !(mode == LSS_MODE_SOLO && party.localIsHost && party.memberCount == 1u)) return false;

    const bool editable = session.phase == LSS_SESSION_EDITABLE &&
        session.start_kind == LSS_START_NONE &&
        (session.validity & LSS_SNAPSHOT_SELECTION_VALID) &&
        session.global_mode == mode;
    if (!editable) return false;

    const int heroInt = NativeCurrentHeroBlueprint(stock.heroPbg, nullptr);
    if (heroInt < 0 || heroInt >= static_cast<int>(lss::kHeroCount)) return false;
    const unsigned hero = static_cast<unsigned>(heroInt);

    const unsigned panel = static_cast<unsigned>(reinterpret_cast<uintptr_t>(view.panel));
    const unsigned parent = static_cast<unsigned>(reinterpret_cast<uintptr_t>(view.lobby));
    lss::HostHeroProfile previewProfile = {};
    const auto& actor = hostEditor.identity();
    const bool actorOnPanel = hostEditor.active() &&
        hostEditor.phase() == HOST_NATIVE_HERO && !hostEditor.ingressHeld() &&
        actor.parent == parent && actor.panel == panel &&
        actor.draft.mode == mode && actor.draft.generation == session.generation;
    if (actorOnPanel) {
        if (actor.selectorIndex != view.nativeItem || actor.heroPbg != stock.heroPbg ||
            actor.draft.hero != hero ||
            !hostDraft.CopyCurrent(actor.draft, &previewProfile) ||
            previewProfile.gear.validation != lss::CONFIG_VALID ||
            !HostProfileGearShapeValid(hero, previewProfile))
            return false;
    } else {
        lss::LastStandSettings settings = {};
        lss::LastStandSettingsOrigins origins = {};
        unsigned revision = 0u;
        if (!g_unifiedConfiguration->CopySnapshotWithOrigins(&settings, &origins, &revision))
            return false;
        const auto* profile = lss::HostProfileForMode(settings, mode, hero);
        if (!profile) return false;
        const auto* origin = lss::HostProfileOriginForMode(origins, mode, hero);
        const bool pendingCells = origin && *origin == lss::CONFIG_ORIGIN_PENDING &&
            profile->gear.validation == lss::CONFIG_PENDING &&
            HostProfileGearShapeValid(hero, *profile);
        if (!pendingCells && !HostStoredProfileValid(hero, profile, origin)) return false;
        previewProfile = *profile;
    }
    if (!previewProfile.gear.has_cells) return false;
    return BuildNativeProjectedInventoryRecord(hero, previewProfile.level, previewProfile.gear, projected, nullptr, true) &&
        projected->heroPbg == stock.heroPbg;
}

bool ProjectLssHeroEquipment(unsigned image, const lss::dow2::NativeHeroMovieView& view,
                             const lss::dow2::NativeLastStandHostLoadout& stock,
                             lss::dow2::NativeLastStandInventoryRecord* projected) {
    const WindowsThreadStatusScope threadStatus;
    if (!projected || g_hostRestoreBypass || !OnVerifiedUiThread() ||
        image != g_base || !view.panel || !view.lobby || !stock.heroPbg ||
        NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive())
        return false;

    LssSessionStateV1 session = {};
    if (!ReadSessionSnapshot(&session)) return false;
    if (LssCompanionHeroEditorActive())
        return ProjectCompanionHeroEquipment(image, view, stock, session, projected);
    return ProjectHostHeroEquipment(image, view, stock, session, projected);
}

void TraceHostHeroPreview(const HostNativeEditorIdentity& id, const char* phase,
                          const char* stage, bool rendered) {
    const auto& diagnostics = lss::runtime::LastStandDiagnostics();
    if (diagnostics.DeveloperProbesEnabled() && diagnostics.ShouldLog()) {
        LogToRuntime("LSS_UI HOST_HERO_EQUIPMENT phase=%s stage=%s mode=%u owner=%u "
            "generation=%u hero=%u rendered=%u",
            phase ? phase : "none", stage ? stage : "none",
            id.draft.mode, id.ownerToken, id.draft.generation, id.draft.hero,
            rendered ? 1u : 0u);
    }
}

bool ResolveCompanionPaintForRender(DWORD thread,
                                    const lss::dow2::NativeHeroMovieView& view,
                                    const lss::dow2::NativeLastStandHostLoadout& stock,
                                    const void** paintOut, bool* syncedOut) {
    *paintOut = nullptr;
    if (syncedOut) *syncedOut = false;
    const auto& draft = g_editorDraft.Current();
    if (!draft.hasPaint) {
        return lss::dow2::ReadNativeLastStandHeroPreviewPaint(g_base, thread, view, paintOut);
    }
    lss::HeroPaint resolved = {};
    const auto status = lss::dow2::ResolveNativeCompanionPaint(
        g_base, thread, view.nativeItem, stock.heroPbg, LssCompanionDraftPaint(draft), &resolved, paintOut);
    if (status == lss::dow2::NativePaintResolution::Missing &&
        draft.paintScheme.kind != lss::HeroPaintKind::Legacy)
        return lss::dow2::ReadNativeLastStandHeroPreviewPaint(g_base, thread, view, paintOut);
    if (status != lss::dow2::NativePaintResolution::Resolved) return false;

    if (g_companionPaintOwner.bound && g_companionPaintOwner.panel == reinterpret_cast<unsigned>(view.panel)) {
        const ScopedLssCompanionPaintSync sync;
        if (!lss::dow2::ShowNativeCompanionPaintDropdown(g_base, g_companionPaintOwner.owner, view, resolved))
            return false;
        if (syncedOut) *syncedOut = true;
    }
    return true;
}

void OnLssCompanionPaintSelected(void* rawContext, unsigned ordinal) {
    if (g_syncingCompanionPaintDropdown || g_hostRestoreBypass) return;
    if (rawContext != &g_companionPaintOwner || !g_companionPaintOwner.bound) return;

    DWORD thread = 0u;
    if (!OnVerifiedUiThread(&thread) || !UnifiedUiInputEnabled() ||
        NativeCompanionInventorySessionActive() || NativeHostInventorySessionActive())
        return;

    const auto& draft = g_editorDraft.Current();
    if (!LssCompanionHeroEditorActive() ||
        LssCompanionHeroEditorPanel() != g_companionPaintOwner.panel ||
        LssCompanionHeroEditorGeneration() != g_companionPaintOwner.owner.generation ||
        LssCompanionHeroEditorParent() != reinterpret_cast<unsigned>(g_companionPaintOwner.owner.lobby.form) ||
        !draft.active || draft.stage != 1u || draft.slot != LssCompanionHeroEditorSlot() ||
        draft.generation != LssCompanionHeroEditorGeneration() || draft.heroIndex >= lss::kHeroCount)
        return;

    LssSessionStateV1 state = {};
    if (!ReadSessionSnapshot(&state) || state.phase != LSS_SESSION_EDITABLE ||
        state.global_mode != LSS_MODE_AI || !DetachedAiDraftMatches(&draft, &state))
        return;

    lss::dow2::NativeHeroMovieView view = {};
    if (!lss::dow2::ReadCurrentNativeHeroSelection(g_base, &view) ||
        reinterpret_cast<unsigned>(view.panel) != LssCompanionHeroEditorPanel() ||
        reinterpret_cast<unsigned>(view.lobby) != LssCompanionHeroEditorParent() ||
        view.memberRow != LssCompanionHeroEditorMemberRow())
        return;

    const auto& roster = LssHeroRosterBinding().roster;
    const unsigned generation = LssCompanionHeroEditorGeneration();
    const unsigned expectedHero = draft.heroIndex;
    const unsigned expectedPbg = roster.Pbg(expectedHero);
    const int canonical = roster.CanonicalForNativeIndex(view.nativeItem, generation);
    lss::dow2::NativeLastStandHostLoadout stock = {};
    if (!roster.Ready(generation) || canonical < 0 ||
        static_cast<unsigned>(canonical) != expectedHero || !expectedPbg ||
        !lss::dow2::ReadNativeLastStandHeroLoadout(g_base, view, expectedPbg, &stock))
        return;

    lss::HeroPaint identity = {};
    const void* definition = nullptr;
    if (!lss::dow2::ReadNativeCompanionPaint(g_base, thread, view.nativeItem, stock.heroPbg,
            ordinal, &identity, &definition))
        return;

    g_editorDraft.CaptureNativePaint(expectedHero, identity.race, identity.ordinal,
        identity.definition, definition, true, identity.scheme);

    const unsigned slot = LssCompanionHeroEditorSlot();
    lss::dow2::NativeLastStandInventoryRecord projected = {};
    const bool built = BuildCompanionEquipmentForHero(g_editorDraft.Current(), slot,
        expectedHero, stock.heroPbg, &projected);
    const bool rendered = built &&
        lss::dow2::RenderNativeLastStandHeroEquipmentPreview(g_base, thread, view, stock,
            projected, definition);
    if (lss::runtime::LastStandDiagnostics().ShouldLog()) {
        LogToRuntime("LSS_UI AI_PAINT action=select slot=%u generation=%u hero=%u race=%u "
            "ordinal=%u color_def=%u rendered=%u", slot + 1u, generation,
            expectedHero, identity.race, identity.ordinal, identity.definition,
            rendered ? 1u : 0u);
    }
}

}  // namespace

lss::HeroPaint LssCompanionDraftPaint(const DetachedAiCustomDraft& draft) {
    return {draft.hasPaint, draft.paintRace, draft.paintOrdinal, draft.paintDefinition,
            lss::CONFIG_VALID, draft.paintScheme};
}

bool EnsureLssHeroEquipmentProbe() {
    DWORD thread = 0u;
    if (!OnVerifiedUiThread(&thread)) return false;
    static unsigned boundBase = 0u;
    static DWORD boundThread = 0u;
    if (boundBase == g_base && boundThread == thread) return true;
    if (!lss::dow2::ObserveNativeLastStandHeroEquipment(g_base, thread, &ProjectLssHeroEquipment))
        return false;
    boundBase = g_base;
    boundThread = thread;
    return true;
}

bool LssHeroPreviewHostBusy() {
    return g_hostPreviewBusy;
}

bool RefreshLssHostHeroEquipmentPreview(const HostNativeEditorIdentity& id, const char* phase) {
    if (g_hostPreviewBusy || !EnsureLssHeroEquipmentProbe()) {
        TraceHostHeroPreview(id, phase, "probe_or_busy", false);
        return false;
    }
    const lss::ScopedBoolFlag busyScope(g_hostPreviewBusy);
    const auto& hostEditor = LssHostEditorInstance();
    const auto& hostDraft = HostLoadoutPorts().draft;
    const DWORD thread = NativeEngineThreadId();
    if (!UnifiedUiInputEnabled() || !NativeHostIdentityMatches(id) ||
        hostEditor.phase() != HOST_NATIVE_HERO ||
        NativeHostInventorySessionActive() || NativeCompanionInventorySessionActive() ||
        LssCompanionHeroEditorActive() ||
        g_hostRestoreBypass) {
        TraceHostHeroPreview(id, phase, "custody", false);
        return false;
    }

    lss::HostHeroProfile profile = {};
    lss::dow2::NativeLastStandInventoryRecord projected = {};
    if (!hostDraft.CopyCurrent(id.draft, &profile) ||
        !BuildNativeHostOwnedCurrentRecord(id, profile, &projected, nullptr)) {
        TraceHostHeroPreview(id, phase, "record", false);
        return false;
    }

    lss::dow2::NativeHeroMovieView view = {};
    lss::dow2::NativeLastStandHostLoadout stock = {};
    const void* paint = nullptr;
    if (!lss::dow2::ReadCurrentNativeHeroSelection(g_base, &view) ||
        reinterpret_cast<unsigned>(view.panel) != id.panel ||
        reinterpret_cast<unsigned>(view.lobby) != id.parent ||
        !lss::dow2::IsLocalNativeHeroMemberRow(g_base, view.memberRow) || view.nativeItem != id.selectorIndex ||
        !lss::dow2::ReadNativeLastStandHeroLoadout(g_base, view, id.heroPbg, &stock) ||
        !lss::dow2::ReadNativeLastStandHeroPreviewPaint(g_base, thread, view, &paint)) {
        TraceHostHeroPreview(id, phase, "native_view_or_paint", false);
        return false;
    }

    const bool rendered = lss::dow2::RenderNativeLastStandHeroEquipmentPreview(
        g_base, thread, view, stock, projected, paint);
    TraceHostHeroPreview(id, phase, rendered ? "rendered" : "render_failed", rendered);
    return rendered;
}

bool BindLssCompanionPaint(unsigned panel, unsigned generation) {
    DWORD thread = 0u;
    if (!OnVerifiedUiThread(&thread) || !LssCompanionHeroEditorActive() ||
        LssCompanionHeroEditorPanel() != panel ||
        LssCompanionHeroEditorGeneration() != generation)
        return false;

    const unsigned parent = LssCompanionHeroEditorParent();
    lss::dow2::NativeLastStandLobbyMovie lobby = {};
    lss::dow2::NativeHeroMovieView view = {};
    if (!lss::dow2::ReadCurrentNativeLastStandLobbyMovie(g_base, &lobby) ||
        reinterpret_cast<unsigned>(lobby.form) != parent ||
        !lss::dow2::ReadCurrentNativeHeroMovie(g_base, &view) ||
        reinterpret_cast<unsigned>(view.panel) != panel ||
        view.lobby != lobby.form)
        return false;

    if (g_companionPaintOwner.bound) {
        if (g_companionPaintOwner.panel == panel &&
            g_companionPaintOwner.owner.generation == generation &&
            g_companionPaintOwner.owner.lobby == lobby)
            return true;
        if (!UnbindLssCompanionPaint()) return false;
    }

    unsigned token = ++g_companionPaintOwner.nextToken;
    if (!token) token = ++g_companionPaintOwner.nextToken;
    const lss::dow2::NativeCompanionHeroOwner nextOwner = {lobby, thread, generation, token};
    if (!lss::dow2::BindNativeCompanionPaintDropdown(g_base, nextOwner, view,
            &g_companionPaintOwner, &OnLssCompanionPaintSelected))
        return false;
    g_companionPaintOwner.bound = true;
    g_companionPaintOwner.panel = panel;
    g_companionPaintOwner.owner = nextOwner;
    return true;
}

bool UnbindLssCompanionPaint() {
    if (!g_companionPaintOwner.bound) return true;
    const bool unbound = lss::dow2::UnbindNativeCompanionPaintDropdown(g_base, g_companionPaintOwner.owner);
    if (unbound) {
        g_companionPaintOwner.bound = false;
        g_companionPaintOwner.panel = 0u;
        g_companionPaintOwner.owner = {};
    }
    return unbound;
}

bool PresentLssCompanionHeroPreview(unsigned panel, const char* phase) {
    DWORD thread = 0u;
    const auto& draft = g_editorDraft.Current();
    const unsigned slot = LssCompanionHeroEditorSlot();
    const unsigned generation = LssCompanionHeroEditorGeneration();
    if (!OnVerifiedUiThread(&thread) || !LssCompanionHeroEditorActive() ||
        LssCompanionHeroEditorPanel() != panel ||
        !draft.active || draft.slot != slot || draft.generation != generation ||
        draft.heroIndex >= lss::kHeroCount)
        return false;

    const auto& roster = LssHeroRosterBinding().roster;
    const unsigned hero = draft.heroIndex;
    const unsigned expectedPbg = roster.Pbg(hero);
    const unsigned nativeItem = LssCompanionHeroEditorNativeSelection();
    lss::dow2::NativeHeroMovieView view = {};
    lss::dow2::NativeLastStandHostLoadout stock = {};
    if (!roster.Ready(generation) ||
        roster.CanonicalForNativeIndex(nativeItem, generation) !=
            static_cast<int>(hero) ||
        !expectedPbg ||
        !lss::dow2::ReadCurrentNativeHeroSelection(g_base, &view) ||
        reinterpret_cast<unsigned>(view.panel) != panel ||
        reinterpret_cast<unsigned>(view.lobby) != LssCompanionHeroEditorParent() ||
        view.memberRow != LssCompanionHeroEditorMemberRow() ||
        view.nativeItem != nativeItem ||
        !lss::dow2::ReadNativeLastStandHeroLoadout(g_base, view, expectedPbg, &stock))
        return false;

    lss::dow2::NativeLastStandInventoryRecord projected = {};
    const void* paint = nullptr;
    bool synced = false;
    if (!BuildCompanionEquipmentForHero(draft, slot, hero, stock.heroPbg, &projected) ||
        !ResolveCompanionPaintForRender(thread, view, stock, &paint, &synced))
        return false;

    const bool rendered = lss::dow2::RenderNativeLastStandHeroEquipmentPreview(
        g_base, thread, view, stock, projected, paint);
    if (lss::runtime::LastStandDiagnostics().DeveloperProbesEnabled() &&
        lss::runtime::LastStandDiagnostics().ShouldLog()) {
        LogToRuntime("LSS_UI AI_HERO_PREVIEW phase=%s panel=0x%08X hero=%u has_paint=%u "
            "dropdown_synced=%u rendered=%u",
            phase ? phase : "none", panel, hero, draft.hasPaint ? 1u : 0u,
            synced ? 1u : 0u, rendered ? 1u : 0u);
    }
    return rendered;
}

bool CaptureLssCompanionCurrentPaint(unsigned panel, lss::HeroPaint* out) {
    if (out) *out = {};
    DWORD thread = 0u;
    const auto& draft = g_editorDraft.Current();
    const unsigned slot = LssCompanionHeroEditorSlot();
    const unsigned generation = LssCompanionHeroEditorGeneration();
    if (!OnVerifiedUiThread(&thread) || !LssCompanionHeroEditorActive() ||
        LssCompanionHeroEditorPanel() != panel ||
        !draft.active || draft.slot != slot || draft.generation != generation ||
        draft.heroIndex >= lss::kHeroCount)
        return false;
    if (draft.hasPaint) {
        if (out) *out = LssCompanionDraftPaint(draft);
        return true;
    }

    const auto& roster = LssHeroRosterBinding().roster;
    const unsigned hero = draft.heroIndex;
    const unsigned expectedPbg = roster.Pbg(hero);
    const unsigned nativeItem = LssCompanionHeroEditorNativeSelection();
    lss::dow2::NativeHeroMovieView view = {};
    lss::dow2::NativeLastStandHostLoadout stock = {};
    if (!roster.Ready(generation) ||
        roster.CanonicalForNativeIndex(nativeItem, generation) !=
            static_cast<int>(hero) ||
        !expectedPbg ||
        !lss::dow2::ReadCurrentNativeHeroSelection(g_base, &view) ||
        reinterpret_cast<unsigned>(view.panel) != panel ||
        reinterpret_cast<unsigned>(view.lobby) != LssCompanionHeroEditorParent() ||
        view.memberRow != LssCompanionHeroEditorMemberRow() ||
        view.nativeItem != nativeItem ||
        !lss::dow2::ReadNativeLastStandHeroLoadout(g_base, view, expectedPbg, &stock))
        return false;

    lss::HeroPaint identity = {};
    lss::HeroPaint verified = {};
    const void* paint = nullptr;
    const void* checkedPaint = nullptr;
    if (!lss::dow2::ReadNativeLastStandHeroPreviewPaintIdentity(g_base, thread, view, &identity, &paint) ||
        !identity.present ||
        !lss::dow2::ReadNativeCompanionPaint(g_base, thread, view.nativeItem, stock.heroPbg,
            identity.ordinal, &verified, &checkedPaint) ||
        verified.race != identity.race || verified.definition != identity.definition ||
        checkedPaint != paint)
        return false;

    g_editorDraft.CaptureNativePaint(hero, verified.race, verified.ordinal, verified.definition,
        checkedPaint, false, verified.scheme);
    if (out) *out = verified;
    return true;
}

bool RestoreLssAiHostSelection(unsigned panel, bool restorePaint) {
    const ScopedLssHostRestoreBypass bypass;
    const ScopedLssCompanionPaintSync sync;
    if (!LssCompanionHeroEditorActive() || panel != LssCompanionHeroEditorPanel() ||
        !OnVerifiedUiThread()) {
        (void)UnbindLssCompanionPaint();
        return false;
    }

    const unsigned originalNative = LssCompanionHeroEditorOriginalHostNativeSelection();
    const unsigned originalPbg = LssCompanionHeroEditorOriginalHostPbg();
    const auto& owner = LssCompanionHeroEditorOwner();
    lss::dow2::NativeHeroMovieView view = {};
    if (originalNative > 7u || !originalPbg || !owner.token ||
        !lss::dow2::ReadCurrentNativeHeroSelection(g_base, &view) ||
        reinterpret_cast<unsigned>(view.panel) != panel) {
        (void)UnbindLssCompanionPaint();
        return false;
    }

    bool nativeRestored = (view.nativeItem == originalNative);
    if (!nativeRestored) {
        nativeRestored = lss::dow2::SelectNativeCompanionHero(
            g_base, owner, originalNative, originalPbg, &view) &&
            view.nativeItem == originalNative;
    }

    bool paintRestored = nativeRestored;
    if (nativeRestored && restorePaint && g_companionPaintOwner.bound &&
        g_companionPaintOwner.panel == panel) {
        paintRestored = lss::dow2::RestoreNativeCompanionPaintPreview(
            g_base, g_companionPaintOwner.owner, view);
    }
    const bool unbound = UnbindLssCompanionPaint();
    if (lss::runtime::LastStandDiagnostics().ShouldLog()) {
        LogToRuntime("LSS_UI AI_HERO_HOST_RESTORE slot=%u generation=%u native_saved=%u "
            "native_after=%u native_restored=%u paint_restored=%u unbound=%u",
            LssCompanionHeroEditorSlot() + 1u, LssCompanionHeroEditorGeneration(),
            originalNative, view.nativeItem, nativeRestored ? 1u : 0u,
            paintRestored ? 1u : 0u, unbound ? 1u : 0u);
    }
    return nativeRestored && paintRestored && unbound;
}

const void* ResolveLssCompanionDraftPaintDefinition(const DetachedAiCustomDraft& draft,
                                                    lss::HeroPaint* current) {
    if (current) *current = {};
    if (!draft.hasPaint) return nullptr;
    DWORD thread = 0u;
    unsigned nativeItem = 0u, heroPbg = 0u;
    if (!OnVerifiedUiThread(&thread) ||
        !ResolveLssHeroRosterEntry(draft.heroIndex, &nativeItem, &heroPbg))
        return nullptr;
    lss::HeroPaint identity = {};
    const void* definition = nullptr;
    if (lss::dow2::ResolveNativeCompanionPaint(g_base, thread, nativeItem, heroPbg,
            LssCompanionDraftPaint(draft), &identity, &definition) != lss::dow2::NativePaintResolution::Resolved)
        return nullptr;
    if (current) *current = identity;
    return definition;
}

bool ResolveLssHeroRosterEntry(unsigned hero, unsigned* nativeItemOut, unsigned* heroPbgOut) {
    if (!nativeItemOut || !heroPbgOut || hero >= lss::kHeroCount || !OnVerifiedUiThread())
        return false;
    *nativeItemOut = 0u;
    *heroPbgOut = 0u;
    HeroSelectionCopiedRow rows[lss::dow2::kNativeHeroSelectorCapacity] = {};
    unsigned count = 0u;
    if (!lss::dow2::CopyNativeHeroRoster(g_base, rows, ARRAYSIZE(rows), &count) || !count)
        return false;
    unsigned matches = 0u, matchedItem = 0u, matchedPbg = 0u;
    for (unsigned i = 0u; i < count; ++i) {
        if (HeroSelectionRosterIdentity::CanonicalFromToken(rows[i].filename) !=
            static_cast<int>(hero)) continue;
        if (!rows[i].pbg) return false;
        matchedItem = i;
        matchedPbg = rows[i].pbg;
        ++matches;
    }
    if (matches != 1u) return false;
    *nativeItemOut = matchedItem;
    *heroPbgOut = matchedPbg;
    return true;
}

bool ValidateLssCompanionPaint(unsigned hero, const lss::HeroPaint& paint) {
    DWORD thread = 0u;
    unsigned nativeItem = 0u, heroPbg = 0u;
    if (!paint.present || !OnVerifiedUiThread(&thread) ||
        !ResolveLssHeroRosterEntry(hero, &nativeItem, &heroPbg))
        return false;
    lss::HeroPaint resolved = {};
    const void* definition = nullptr;
    const auto status = lss::dow2::ResolveNativeCompanionPaint(
        g_base, thread, nativeItem, heroPbg, paint, &resolved, &definition);
    return status == lss::dow2::NativePaintResolution::Resolved ||
        (status == lss::dow2::NativePaintResolution::Missing && paint.scheme.kind != lss::HeroPaintKind::Legacy);
}

bool ResolveLssCompanionStartPaint(unsigned hero, const lss::HeroPaint& saved, lss::HeroPaint& current,
                                   char (&key)[LSS_FROZEN_AI_PAINT_KEY_CAP], LssArmyPainterPalette* palette) {
    key[0] = '\0';
    current = {};
    DWORD thread = 0u;
    unsigned nativeItem = 0u, heroPbg = 0u;
    if (!saved.present || !OnVerifiedUiThread(&thread) ||
        !ResolveLssHeroRosterEntry(hero, &nativeItem, &heroPbg))
        return false;
    auto status = lss::dow2::NativePaintResolution::Unavailable;
    if (lss::dow2::ResolveFinalStandCompanionPaintChapter(
            g_base, thread, nativeItem, heroPbg, saved, key, palette, &current, &status)) return true;
    // A deleted scheme uses the companion's normal paint for this match.
    return status == lss::dow2::NativePaintResolution::Missing && saved.scheme.kind != lss::HeroPaintKind::Legacy;
}

bool ResolveLssCompanionRandomPaint(unsigned hero, unsigned seed, unsigned drawIndex,
                                    char (&key)[LSS_FROZEN_AI_PAINT_KEY_CAP],
                                    lss::HeroPaint* identityOut) {
    key[0] = '\0';
    if (identityOut) *identityOut = {};
    DWORD thread = 0u;
    unsigned nativeItem = 0u, heroPbg = 0u;
    if (!OnVerifiedUiThread(&thread) ||
        !ResolveLssHeroRosterEntry(hero, &nativeItem, &heroPbg))
        return false;
    return lss::dow2::ResolveNativeRandomCompanionPaintChapter(
        g_base, thread, nativeItem, heroPbg, seed, drawIndex, key, identityOut);
}

}  // namespace lss::ui
