#include "native_host_loadout.h"

#include <string.h>
#include <windows.h>

#include "../../../../ui/controls/level_control_labels.h"
#include "../../hero_selection/host/host_native_editor.h"
#include "../../hero_selection/host/native_host_stock_snapshot.h"
#include "../../runtime/game_image/native_runtime_access.h"
#include "../catalog/native_wargear_catalogue.h"
#include "../catalog/native_wargear_level.h"
#include "../presentation/native_wargear_operations.h"
#include "../catalog/native_wargear_record.h"

namespace lss::ui {

NativeHostProfileContext g_nativeHostProfileContext = {};

namespace {

#if defined(LSS_UNIFIED_RUNTIME)
struct NativeHostLevelContext {
    const NativeHostProfileContext* owner;
    HostNativeEditorIdentity identity;
    NativeHostStockSnapshot stock;
};

bool NativeHostIdentityAndThreadOk(const HostNativeEditorIdentity& identity) {
    const auto& native = HostLoadoutPorts();
    return native.editor.active() && native.editor.phase() == HOST_NATIVE_HERO &&
        SameHostNativeEditorIdentity(native.editor.identity(), identity) &&
        native.engineThread && GetCurrentThreadId() == native.engineThread &&
        native.verifiedImage && native.verifiedImage() &&
        (!native.companionIngressBusy || !native.companionIngressBusy());
}

bool NativeHostNormalizationStable(void* opaque) {
    const auto* c = static_cast<const NativeHostLevelContext*>(opaque);
    NativeHostStockSnapshot now = {};
    return c && c->owner && SameHostNativeEditorIdentity(c->identity, c->owner->identity) &&
        NativeHostIdentityAndThreadOk(c->identity) &&
        CaptureNativeHostStockSnapshot(c->identity, &now, nullptr) &&
        SameNativeHostStockSnapshot(c->stock, now);
}

bool NormalizeNativeHostLevel(void* opaque, unsigned hero, unsigned sourceLevel,
                              unsigned targetLevel, const lss::HeroGear& source,
                              lss::HeroGear* out, const char** why) {
    const auto* owner = static_cast<const NativeHostProfileContext*>(opaque);
    const auto refuse = [&](const char* reason) -> bool { if (why) *why = reason; return false; };
    if (!owner || !out || hero != owner->identity.draft.hero ||
        !NativeHostIdentityAndThreadOk(owner->identity))
        return refuse("host_downlevel_owner");
    NativeHostLevelContext c = {};
    c.owner = owner;
    c.identity = owner->identity;
    if (!CaptureNativeHostStockSnapshot(c.identity, &c.stock, why) ||
        !NativeHostNormalizationStable(&c))
        return refuse("host_downlevel_context_changed");
    lss::HeroGear normalized = {};
    if (!NormalizeNativeLevelGear(&c, &NativeHostNormalizationStable, hero, sourceLevel,
                                  targetLevel, source, &normalized, why, &c.identity) ||
        !NativeHostNormalizationStable(&c))
        return false;
    *out = normalized;
    return true;
}
#endif

bool NativeHostStockBaseline(void* opaque, const HostEditorContext& context,
                             lss::HostHeroProfile* out, const char** why) {
    const auto& native = WargearLoadoutAccess();
    const auto* owner = static_cast<const NativeHostProfileContext*>(opaque);
    if (!owner || !out || context.mode != owner->identity.draft.mode ||
        context.generation != owner->identity.draft.generation ||
        context.hero != owner->identity.draft.hero) {
        if (why) *why = "host_baseline_context";
        return false;
    }
    NativeHostStockSnapshot before = {}, after = {};
    NativeHeroCatalogueView env = {};
    if (!CaptureNativeHostStockSnapshot(owner->identity, &before, why) ||
        !native.preflight(context.hero, &env, why) || env.heroPbg != before.record.heroPbg)
        return false;
    if ((before.record.reserved[0] & 0x80000000u) ||
        (before.record.reserved[0] & 0x7F800000u) == 0x7F800000u) {
        if (why) *why = "host_baseline_xp_not_finite_nonnegative";
        return false;
    }
    const unsigned getterVa = NativeRuntimeVa(kNativeWargearLevelGetterVa);
    if (!ExecutableRange(getterVa, 1u)) {
        if (why) *why = "host_baseline_level_getter";
        return false;
    }
    typedef unsigned (__stdcall* NativeLevelFn)(const lss::dow2::NativeLastStandInventoryRecord*);
    const unsigned level = ((NativeLevelFn)(ULONG_PTR)getterVa)(&before.record);
    lss::HeroGear gear = {};
    if (level < 1u || level > kSlotLevelMax) {
        if (why) *why = "host_baseline_level_invalid";
        return false;
    }
    if (!ReadNativeRecordGearValues(context.hero, level, env.catalogue, before.record,
                                    false, &gear, why) ||
        !CaptureNativeHostStockSnapshot(owner->identity, &after, why))
        return false;
    if (!SameNativeHostStockSnapshot(before, after)) {
        if (why) *why = "host_baseline_changed";
        return false;
    }
    lss::HostHeroProfile result = {};
    result.has_loadout = true;
    result.level = level;
    result.gear = gear;
    *out = result;
    return true;
}

}  // namespace

HostEditorPorts NativeHostDraftPorts(NativeHostProfileContext* context) {
    const auto& native = HostLoadoutPorts();
    HostEditorPorts ports = { context, native.copySettings, native.commitSettings,
        &NativeHostStockBaseline, native.gearValid, nullptr };
#if defined(LSS_UNIFIED_RUNTIME)
    ports.normalizeDownlevel = &NormalizeNativeHostLevel;
#endif
    return ports;
}

bool BuildNativeHostOwnedCurrentRecord(const HostNativeEditorIdentity& identity,
                                       const lss::HostHeroProfile& profile,
                                       lss::dow2::NativeLastStandInventoryRecord* out,
                                       const char** why) {
    const auto& native = HostLoadoutPorts();
    const auto draftMatches = [&]() -> bool {
        lss::HostHeroProfile current = {};
        return native.editor.active() && native.editor.phase() != HOST_NATIVE_RECOVERY &&
            SameHostNativeEditorIdentity(native.editor.identity(), identity) &&
            native.draft.CopyCurrent(identity.draft, &current) &&
            lss::SameHostProfileValues(current, profile) &&
            current.gear.validation == profile.gear.validation;
    };
    if (!out || !profile.has_loadout || profile.level < 1u || profile.level > kSlotLevelMax ||
        !profile.gear.present || !profile.gear.has_cells ||
        profile.gear.validation != lss::CONFIG_VALID ||
        !draftMatches() || !native.gearValid(0, identity.draft.hero, profile.level, profile.gear, why))
        return false;
    NativeHostStockSnapshot before = {}, after = {};
    if (!CaptureNativeHostStockSnapshot(identity, &before, why) ||
        before.record.heroPbg != identity.heroPbg)
        return false;
    lss::dow2::NativeLastStandInventoryRecord projected = {};
    if (!BuildNativeProjectedInventoryRecord(identity.draft.hero, profile.level, profile.gear,
                                             &projected, why, true) ||
        projected.heroPbg != identity.heroPbg ||
        !CaptureNativeHostStockSnapshot(identity, &after, why) ||
        !SameNativeHostStockSnapshot(before, after) || !draftMatches())
        return false;
    *out = projected;
    return true;
}

}  // namespace lss::ui
