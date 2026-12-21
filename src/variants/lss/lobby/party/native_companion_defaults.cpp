#include "native_companion_defaults.h"
#include "native_companion_defaults_state.h"
#include "../../hero_selection/companion/native_companion_draft.h"

#include <cstring>
#include <windows.h>

#include "../../../../adapters/dow2/runtime/services/diagnostics_sink.h"
#include "../../../../adapters/dow2/ui/hero_selection/roster/hero_selection_roster_identity.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_inventory.h"
#include "../../../../core/editor/editor_draft.h"
#include "../../../../core/model/heroes/companion_profile.h"
#include "../../../../core/model/heroes/hero_identity.h"
#include "../../../../core/session/profiles/companion_settings_projection.h"
#include "../../../../core/session/session_coordinator.h"
#include "../../../../ui/lobby/lobby_mode_selection.h"
#include "../../hero_selection/companion/lss_companion_hero_editor.h"
#include "../../hero_selection/roster/lss_hero_roster.h"
#include "../../hero_selection/preview/lss_hero_preview.h"
#include "../../runtime/game_image/native_game_image.h"
#include "../../runtime/game_image/native_runtime_access.h"
#include "../../runtime/native_settings.h"
#include "../../wargear/sessions/native_companion_inventory_session.h"
#include "../../wargear/sessions/native_host_inventory_session.h"
#include "../../wargear/catalog/native_wargear_catalogue.h"
#include "../../wargear/catalog/native_wargear_level.h"
#include "../../wargear/catalog/native_wargear_record.h"
#include "native_lobby_loadout.h"
#include "native_lobby_preview.h"

namespace lss::ui {

extern EditorDraftOwner& g_editorDraft;

#define Log(...) do { if (lss::runtime::LastStandDiagnostics().ShouldLog()) LogToRuntime(__VA_ARGS__); } while (0)


FreshCustomDefaultIdentityValue g_freshCustomDefaultIdentity = {};
NativeCustomDefaultValue g_nativeCustomDefaults[2] = {};
volatile LONG g_nativeCustomDefaultsSeq = 0;
static bool NativeEffectiveDefaultLoadoutValid(unsigned slot, unsigned hero, unsigned level,
                                        const unsigned* gear, unsigned count, const char** why);

static bool ReadNativeCustomDefaultValue(unsigned slot, NativeCustomDefaultValue* out) {
    if (slot >= 2u || !out) return false;
    const LONG before = InterlockedCompareExchange(&g_nativeCustomDefaultsSeq, 0, 0);
    if (before & 1) return false;
    const NativeCustomDefaultValue copy = g_nativeCustomDefaults[slot];
    MemoryBarrier();
    if (before != InterlockedCompareExchange(&g_nativeCustomDefaultsSeq, 0, 0)) return false;
    *out = copy;
    return copy.valid;
}

static bool ReadNativeCustomDefaultRequest(unsigned slot, NativeCustomDefaultRequest* out) {
    if (!out || slot >= 2u) return false;
    lss::LastStandSettings settings;
    lss::LastStandSettingsOrigins origins;
    if (!CopyUnifiedSettings(&settings, 0, &origins)) return false;
    const lss::CompanionSettings& source = settings.companions[slot];
    const lss::CompanionSettingsOrigins& origin = origins.companions[slot];
    if (origin.active_level != lss::CONFIG_ORIGIN_ABSENT &&
        origin.active_level != lss::CONFIG_ORIGIN_VALID) return false;
    NativeCustomDefaultRequest request = {};
    request.sourceLevel = origin.active_level == lss::CONFIG_ORIGIN_ABSENT
        ? kSessionRandomLevelDefault : source.level;
    if (request.sourceLevel < 1u || request.sourceLevel > 20u) return false;
    if (CompanionProfileWhollyAbsent(origin)) {
        if (!g_freshCustomDefaultIdentity.valid) return false;
        const int first = DetachedAiHeroIndex(g_freshCustomDefaultIdentity.hero);
        if (first < 0) return false;
        request.hero = (unsigned)first;
        request.firstIdentity = true;
        *out = request;
        return true;
    }
    if (origin.hero_identity != lss::CONFIG_ORIGIN_VALID || !source.has_hero || source.hero >= lss::kHeroCount ||
        origin.selected_gear != lss::CONFIG_ORIGIN_ABSENT ||
        origin.hero_profiles[source.hero].loadout != lss::CONFIG_ORIGIN_ABSENT ||
        origin.hero_profiles[source.hero].paint != lss::CONFIG_ORIGIN_ABSENT) return false;
    request.hero = source.hero;
    request.firstIdentity = false;
    *out = request;
    return true;
}

static bool NativeCustomDefaultRequestMatches(const NativeCustomDefaultValue& value,
                                        const NativeCustomDefaultRequest& request) {
    return value.valid && value.request.hero == request.hero &&
        value.request.firstIdentity == request.firstIdentity &&
        request.sourceLevel == value.request.sourceLevel &&
        request.sourceLevel == value.tuple.level;
}

// Unsaved default gear uses the same copied tuple when the hero editor opens.
bool NativeCustomEffectiveDefaultTuple(unsigned slot, const LssSessionSlotV1* tuple) {
    NativeCustomDefaultRequest request;
    NativeCustomDefaultValue value;
    return tuple && ReadNativeCustomDefaultRequest(slot, &request) &&
        ReadNativeCustomDefaultValue(slot, &value) &&
        NativeCustomDefaultRequestMatches(value, request) &&
        memcmp(tuple, &value.tuple, sizeof(*tuple)) == 0;
}

bool FillEffectiveNativeCustomDefault(unsigned slot, LssSessionSlotV1* tuple) {
    NativeCustomDefaultRequest request;
    NativeCustomDefaultValue value;
    if (!tuple || tuple->kind != LSS_SLOT_AI_CUSTOM ||
        !ReadNativeCustomDefaultRequest(slot, &request) ||
        !ReadNativeCustomDefaultValue(slot, &value) ||
        !NativeCustomDefaultRequestMatches(value, request)) return false;
    *tuple = value.tuple;
    CaptureAiCustomGearCells(slot, request.hero, tuple, value.cells);
    return true; // Copied values only; no engine calls at this projection boundary.
}

static bool FreshCustomProfileAbsentForSettings(unsigned slot) {
    if (slot >= 2u) return false;
    lss::LastStandSettings settings;
    lss::LastStandSettingsOrigins origins;
    if (!CopyUnifiedSettings(&settings, 0, &origins)) return false;
    return CompanionProfileWhollyAbsent(origins.companions[slot]);
}

bool FillFreshCustomIdentityOnly(unsigned slot, LssSessionSlotV1* tuple) {
    if (!tuple || tuple->kind != LSS_SLOT_AI_CUSTOM ||
        !g_freshCustomDefaultIdentity.valid ||
        !FreshCustomProfileAbsentForSettings(slot)) return false;
    lstrcpynA(tuple->hero, g_freshCustomDefaultIdentity.hero, sizeof(tuple->hero));
    tuple->fields |= LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_HERO;
    // No HAS_GEAR, generated ordinals, profile write, native call or Ready claim.
    return true;
}

bool FreshCustomIdentityOnlyTuple(unsigned slot, const LssSessionSlotV1* tuple) {
    NativeCustomDefaultRequest request;
    return tuple && tuple->kind == LSS_SLOT_AI_CUSTOM &&
        (tuple->fields & (LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_LEVEL)) ==
            (LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_LEVEL) &&
        ReadNativeCustomDefaultRequest(slot, &request) && request.firstIdentity &&
        tuple->level == request.sourceLevel &&
        g_freshCustomDefaultIdentity.valid &&
        lstrcmpA(tuple->hero, g_freshCustomDefaultIdentity.hero) == 0 &&
        FreshCustomProfileAbsentForSettings(slot);
}

void RefreshFreshCustomDefaultIdentityValue() {
    const auto& roster = LssHeroRosterBinding().roster;
    const DWORD engineThread = NativeEngineThreadId();
    // Preserve the entry value while the accepted staged editor owns its source tuple.
    if (LssCompanionHeroEditorActive() || NativeCompanionInventorySessionActive() ||
        g_editorDraft.Current().active) return;
    FreshCustomDefaultIdentityValue next = {};
    if (!g_installed || !g_gameImage || g_testEngine ||
        lstrcmpiA(g_seenSha256, kExeSha256) != 0 ||
        !engineThread || GetCurrentThreadId() != engineThread) {
        g_freshCustomDefaultIdentity = next;
        return;
    }
    const LssSessionStateV1& current = NativeLobbyPreviewBindings().session.Current();
    (void)SyncLssHeroRosterFromNative(current.generation);
    if (roster.CaptureThread() != engineThread ||
        roster.Generation() != roster.PbgGeneration() ||
        !roster.Ready(roster.Generation())) {
        g_freshCustomDefaultIdentity = next;
        return;
    }
    // This tag identifies the actual capture, possibly generation0. Never relabel it.
    const int first = roster.CanonicalForNativeIndex(0u, roster.Generation());
    const char* token = first >= 0 && first < static_cast<int>(lss::kHeroCount) ? lss::HeroToken((unsigned)first) : 0;
    if (token && (unsigned)lstrlenA(token) < sizeof(next.hero)) {
        lstrcpynA(next.hero, token, sizeof(next.hero));
        next.captureGeneration = roster.Generation();
        next.captureThread = roster.CaptureThread();
        next.valid = true;
    }
    // Only copied token/provenance values survive this guarded poll. No PBG is read or retained.
    g_freshCustomDefaultIdentity = next;
}

static bool NativeDefaultRecordValues(unsigned hero, unsigned level, unsigned catalogue,
                               const NativeLastStandInventoryRecord& record,
                               NativeCustomDefaultValue* value, const char** refusalOut = 0) {
    if (!value) { if (refusalOut) *refusalOut = "record_output"; return false; }
    lss::HeroGear gear = {};
    // Only a record produced by 7E1110 has this native-default identity context.
    if (!ReadNativeRecordGearValues(hero, level, catalogue, record, true, &gear, refusalOut)) return false;
    LssSessionSlotV1 tuple = {};
    tuple.kind = LSS_SLOT_AI_CUSTOM;
    tuple.level = level;
    tuple.fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_GEAR;
    lstrcpynA(tuple.hero, lss::HeroToken(hero), sizeof(tuple.hero));
    tuple.gear_count = gear.count;
    memcpy(tuple.gear, gear.ordinal, sizeof(tuple.gear));
    memcpy(value->cells, gear.cells, sizeof(value->cells));
    value->tuple = tuple;
    return true;
}

static bool NativeEffectiveDefaultLoadoutValid(unsigned slot, unsigned hero, unsigned level,
                                        const unsigned* gear, unsigned count, const char** why) {
    if (why) *why = "effective_native_default_not_current";
    NativeCustomDefaultValue value;
    NativeCustomDefaultRequest request;
    unsigned pbg = 0u;
    if (!gear || !ReadNativeCustomDefaultValue(slot, &value) ||
        !ReadNativeCustomDefaultRequest(slot, &request) ||
        !NativeCustomDefaultRequestMatches(value, request) || request.hero != hero ||
        value.tuple.level != level || value.tuple.gear_count != count ||
        count > 7u || memcmp(value.tuple.gear, gear, count * sizeof(unsigned)) != 0 ||
        !NativeDefaultCurrentHero(hero, &pbg)) return false;
    return NativeCustomLoadoutValid(hero, level, gear, count, why, value.cells);
}

void RefreshNativeCustomDefaultValues(unsigned globalMode, const unsigned kinds[2],
                                       const unsigned levels[2]) {
    const auto& native = NativeLobbyPreviewBindings();
    const auto& roster = LssHeroRosterBinding().roster;
    // The editable lobby poll is the only producer of equipment defaults.
    // Real editor staging/Cancel keep entry values; an actual committed profile wins in parsing.
    if (LssCompanionHeroEditorActive() || NativeCompanionInventorySessionActive() ||
        native.companionDraft.Current().active) return;
    // Record the first refusal for each request and roster generation.
    struct RefusalTrace {
        unsigned slot;
        NativeCustomDefaultRequest request;
        unsigned captureGeneration, stage;
        const char* reason;
    };
    static RefusalTrace refusalTrace[32] = {};
    static unsigned refusalEvents = 0u;
    const auto traceRefusal = [&](unsigned slot, const NativeCustomDefaultRequest& request,
                                   unsigned stage, const char* reason,
                                   unsigned observed, unsigned detail) {
        if (slot >= 2u || request.hero >= lss::kHeroCount || stage >= 16u || refusalEvents >= 32u ||
            !native.engineThread || GetCurrentThreadId() != native.engineThread) return;
        for (unsigned i = 0u; i < refusalEvents; ++i) {
            const RefusalTrace& trace = refusalTrace[i];
            if (trace.slot == slot && trace.request.hero == request.hero &&
                trace.request.sourceLevel == request.sourceLevel &&
                trace.request.firstIdentity == request.firstIdentity && trace.stage == stage &&
                lstrcmpA(trace.reason, reason) == 0 &&
                trace.captureGeneration == roster.PbgGeneration()) return;
        }
        RefusalTrace& trace = refusalTrace[refusalEvents];
        trace.slot = slot;
        trace.request = request;
        trace.captureGeneration = roster.PbgGeneration();
        trace.stage = stage;
        trace.reason = reason;
        ++refusalEvents;
        Log("LSS_UI AI_CUSTOM_DEFAULT_REFUSAL event=%u cap=32 slot=%u hero=%u "
            "source_level=%u first_identity=%u stage_id=%u stage=%s observed=0x%08X detail=0x%08X "
            "session_generation=%u phase=%u start=%u global=%u capture_generation=%u "
            "index_generation=%u join_mask=0x%02X capture_thread=%lu engine_thread=%lu "
            "current_thread=%lu captured_pbg=0x%08X form=0x%08X populated=%u persisted=0",
            refusalEvents, slot + 1u, request.hero, request.sourceLevel,
            request.firstIdentity ? 1u : 0u, stage, reason, observed, detail,
            native.session.Current().generation, native.session.Current().phase, native.session.Current().start_kind, native.session.Current().global_mode,
            roster.PbgGeneration(), roster.Generation(),
            roster.Mask(), (DWORD)roster.CaptureThread(), native.engineThread,
            GetCurrentThreadId(), roster.Pbg(request.hero),
            native.lobbyMode.PopulatedForm(), (unsigned)native.lobbyMode.PopulateAl());
    };
    NativeCustomDefaultValue next[2] = {};
    NativeCustomDefaultRequest requests[2] = {};
    bool needed[2] = { false, false };
    if (globalMode == LSS_MODE_AI && kinds && levels &&
        native.session.Current().phase == LSS_SESSION_EDITABLE && native.session.Current().start_kind == LSS_START_NONE &&
        native.session.Current().global_mode == LSS_MODE_AI && !native.inHandler && !native.startInHandler &&
        native.engineThread && GetCurrentThreadId() == native.engineThread &&
        native.lobbyMode.PopulatedForm() && native.lobbyMode.PopulateAl() == 1 && ReadableRange(native.lobbyMode.PopulatedForm(), 4u) &&
        *(const unsigned*)native.lobbyMode.PopulatedForm() == FormVtableExpected()) {
        for (unsigned slot = 0u; slot < 2u; ++slot)
            needed[slot] = kinds[slot] == 2u && levels[slot] >= 1u && levels[slot] <= 20u &&
                ReadNativeCustomDefaultRequest(slot, &requests[slot]);
        if (needed[0] || needed[1]) {
            unsigned heroPanel = 0u;
            lss::dow2::NativeLastStandInventoryMovie inv = {};
            const unsigned inventory = lss::dow2::ReadRegisteredNativeLastStandInventoryMovie(
                g_base, native.engineThread, &inv) ? inv.form : 0u;
            // Actual native visibility checks cover HOST as well as AI editor transitions.
            unsigned lobbyStage = 1u;
            const char* lobbyRefusal = "hero_panel";
            bool lobbyOnly = false;
            if (FindLssNativeHeroPanel(native.lobbyMode.PopulatedForm(), &heroPanel)) {
                lobbyStage = 2u; lobbyRefusal = "hero_visible";
                if (*(const unsigned char*)(heroPanel + 0x7Eu) == 0u) {
                    lobbyStage = 3u; lobbyRefusal = "inventory_form";
                    if (inventory && ReadableRange(inventory, 0x2B9Cu) &&
                        *(const unsigned*)inventory == NativeRuntimeVa(0x01098DF0u)) {
                        lobbyStage = 4u; lobbyRefusal = "inventory_visible";
                        if (*(const unsigned char*)(inventory + 0x1Cu) == 0u &&
                            !NativeCompanionInventorySessionActive() &&
                            !NativeHostInventorySessionActive()) {
                            lobbyStage = 5u; lobbyRefusal = "host_bypass";
                            lobbyOnly = !g_hostRestoreBypass;
                        }
                    }
                }
            }
            if (!lobbyOnly) {
                for (unsigned slot = 0u; slot < 2u; ++slot)
                    if (needed[slot]) traceRefusal(slot, requests[slot], lobbyStage,
                        lobbyRefusal, heroPanel, inventory);
                return; // HOST/AI native transitions preserve copied entry values.
            }
            for (unsigned slot = 0u; slot < 2u; ++slot) {
                if (!needed[slot]) continue;
                const unsigned level = requests[slot].sourceLevel;
                unsigned pbg = 0u;
                const char* refusal = 0;
                NativeCustomDefaultValue previous;
                if (NativeInstalledGameImageMatches() &&
                    ReadNativeCustomDefaultValue(slot, &previous) &&
                    NativeCustomDefaultRequestMatches(previous, requests[slot]) &&
                    previous.tuple.level == level &&
                    previous.captureGeneration == roster.PbgGeneration() &&
                    previous.captureThread == roster.CaptureThread() &&
                    roster.Pbg(requests[slot].hero) != 0u) {
                    next[slot] = previous;
                    continue;
                }
                if (!NativeDefaultCurrentHero(requests[slot].hero, &pbg, &refusal)) {
                    traceRefusal(slot, requests[slot], 6u, refusal ? refusal : "current_hero", pbg, 0u);
                    continue;
                }
                NativeHeroCatalogueView env;
                NativeLastStandInventoryRecord record = {};
                NativeCustomDefaultValue value = {};
                if (!NativeDefaultPreflight(requests[slot].hero, &env, &refusal)) {
                    traceRefusal(slot, requests[slot], 7u, refusal ? refusal : "preflight", pbg, level);
                    continue;
                }
                if (!NativeDefaultSetLocalLevel(env, level, &record, &refusal)) {
                    traceRefusal(slot, requests[slot], 8u, refusal ? refusal : "level_readback",
                        record.heroPbg, record.reserved[0]);
                    continue;
                }
                const unsigned xp = record.reserved[0];
                // Accepted local-record producer. Transitive native condition writes remain UNKNOWN.
                if (!ProduceNativeAiDefaultCurrentRecord(&record, &refusal)) {
                    traceRefusal(slot, requests[slot], 9u, refusal ? refusal : "producer", record.heroPbg, xp);
                    continue;
                }
                if (record.reserved[0] != xp) {
                    traceRefusal(slot, requests[slot], 10u, "producer_xp_changed",
                        record.reserved[0], xp);
                    continue;
                }
                if (!NativeDefaultCurrentHero(requests[slot].hero, &pbg, &refusal)) {
                    traceRefusal(slot, requests[slot], 11u, refusal ? refusal : "post_current_hero", pbg, record.heroPbg);
                    continue;
                }
                if (pbg != record.heroPbg) {
                    traceRefusal(slot, requests[slot], 12u, "producer_hero_changed", pbg, record.heroPbg);
                    continue;
                }
                if (!NativeDefaultRecordValues(requests[slot].hero, level, env.catalogue, record, &value, &refusal)) {
                    traceRefusal(slot, requests[slot], 13u, refusal ? refusal : "record_values", record.heroPbg, env.catalogue);
                    continue;
                }
                value.request = requests[slot];
                value.captureGeneration = roster.PbgGeneration();
                value.captureThread = roster.CaptureThread();
                value.valid = true;
                next[slot] = value;
                Log("LSS_UI AI_CUSTOM_EFFECTIVE_DEFAULT slot=%u hero=%u level=%u gear_count=%u "
                    "capture_generation=%u persisted=0 producer=7E1110 runtime_acceptance=open",
                    slot + 1u, requests[slot].hero, level, value.tuple.gear_count,
                    value.captureGeneration);
            }
        }
    } else if (globalMode == LSS_MODE_AI && kinds && levels) {
        for (unsigned slot = 0u; slot < 2u; ++slot)
            if (kinds[slot] == 2u && levels[slot] >= 1u && levels[slot] <= 20u &&
                ReadNativeCustomDefaultRequest(slot, &requests[slot]))
                traceRefusal(slot, requests[slot], 0u, "poll_context", 0u, 0u);
    }
    InterlockedIncrement(&g_nativeCustomDefaultsSeq);
    memcpy(g_nativeCustomDefaults, next, sizeof(next));
    MemoryBarrier();
    InterlockedIncrement(&g_nativeCustomDefaultsSeq);
}

bool NativeCustomSavedLoadoutValid(unsigned slot, unsigned hero, unsigned level,
                                   const unsigned* gear, unsigned gearCount, const char** why) {
    if (g_testEngine) return NativeCustomLoadoutValid(hero, level, gear, gearCount, why);
    NativeCustomDefaultRequest request;
    if (ReadNativeCustomDefaultRequest(slot, &request) && request.hero == hero)
        return NativeEffectiveDefaultLoadoutValid(slot, hero, level, gear, gearCount, why);
    StoredAiHeroProfile profile;
    const StoredAiHeroProfileResult result = ReadSettingsHeroProfile(slot, hero, &profile);
    if (result == AI_HERO_PROFILE_INVALID ||
        (result == AI_HERO_PROFILE_VALID && profile.hasGearCells &&
         (profile.gearCount != gearCount || memcmp(profile.gear, gear, sizeof(profile.gear)) != 0))) {
        if (why) *why = "saved_native_cell_map_profile_changed";
        return false;
    }
    return NativeCustomLoadoutValid(hero, level, gear, gearCount, why,
        result == AI_HERO_PROFILE_VALID && profile.hasGearCells ? profile.gearCells : NULL);
}

}  // namespace lss::ui
