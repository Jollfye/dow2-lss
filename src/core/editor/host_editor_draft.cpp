#include "host_editor_draft.h"
#include "../model/rules/settings_values.h"
#include <string.h>

namespace lss::ui {
namespace {
bool Refuse(const char** why, const char* reason) {
    if (why) *why = reason;
    return false;
}
struct BusyScope {
    bool& busy;
    explicit BusyScope(bool& value) : busy(value) { busy = true; }
    ~BusyScope() { busy = false; }
    BusyScope(const BusyScope&) = delete;
    BusyScope& operator=(const BusyScope&) = delete;
};
bool SameOrigins(const lss::LastStandSettingsOrigins& a,
                 const lss::LastStandSettingsOrigins& b) {
    for (unsigned s = 0u; s < lss::kCompanionCount; ++s) {
        const lss::CompanionSettingsOrigins& x = a.companions[s];
        const lss::CompanionSettingsOrigins& y = b.companions[s];
        if (x.active_level != y.active_level || x.hero_identity != y.hero_identity ||
            x.selected_gear != y.selected_gear) return false;
        for (unsigned h = 0u; h < lss::kHeroCount; ++h)
            if (x.hero_profiles[h].loadout != y.hero_profiles[h].loadout ||
                x.hero_profiles[h].paint != y.hero_profiles[h].paint) return false;
    }
    for (unsigned h = 0u; h < lss::kHeroCount; ++h)
        if (a.host_profiles.solo[h] != b.host_profiles.solo[h] ||
            a.host_profiles.ai[h] != b.host_profiles.ai[h]) return false;
    return true;
}
bool UnchangedHostOriginPreserved(lss::SettingsOrigin before, lss::SettingsOrigin after) {
    if (before == lss::CONFIG_ORIGIN_VALID || before == lss::CONFIG_ORIGIN_PENDING)
        return after == lss::CONFIG_ORIGIN_VALID || after == lss::CONFIG_ORIGIN_PENDING;
    return before == after;
}
}  // namespace

HostEditorDraft::HostEditorDraft() : busy_(false) { ClearOwner(); }

void HostEditorDraft::Abandon() {
    if (!busy_) ClearOwner();
}

void HostEditorDraft::ClearOwner() {
    active_ = blocked_ = false;
    stage_ = HOST_EDITOR_NONE;
    context_ = HostEditorContext();
    ports_ = HostEditorPorts();
    revision_ = 0u;
    settings_ = lss::LastStandSettings();
    origins_ = lss::LastStandSettingsOrigins();
    memset(heroes_, 0, sizeof(heroes_));
}

bool HostEditorDraft::Matches(const HostEditorContext& context, bool requireCurrentHero) const {
    return active_ && !blocked_ && context.mode == context_.mode &&
        context.generation == context_.generation && context.hero < lss::kHeroCount &&
        (!requireCurrentHero || context.hero == context_.hero);
}

bool HostEditorDraft::SnapshotStable() const {
    lss::LastStandSettings current;
    lss::LastStandSettingsOrigins origins;
    unsigned revision = 0u;
    return ports_.copy && ports_.copy(ports_.context, &current, &revision, &origins) &&
        revision == revision_ && lss::SameSettingsValues(settings_, current) &&
        SameOrigins(origins_, origins);
}

bool HostEditorDraft::Validate(unsigned hero, const lss::HostHeroProfile& profile,
                               const char** why) const {
    if (hero >= lss::kHeroCount || !profile.has_loadout || profile.level < 1u ||
        profile.level > 20u || !profile.gear.present || !profile.gear.count ||
        profile.gear.count > lss::kHeroGearMax || profile.gear.validation != lss::CONFIG_VALID)
        return Refuse(why, "host_profile_invalid_or_pending");
    if (!ports_.gear || !ports_.gear(ports_.context, hero, profile.level, profile.gear, why))
        return false;
    return true;
}

bool HostEditorDraft::Hydrate(const HostEditorContext& context, HeroStage* out,
                              const char** why) const {
    if (!out || !SnapshotStable()) return Refuse(why, "host_settings_changed");
    const lss::HostHeroProfile* saved = lss::HostProfileForMode(settings_, context.mode, context.hero);
    const lss::SettingsOrigin* origin = lss::HostProfileOriginForMode(origins_, context.mode, context.hero);
    if (!saved || !origin) return Refuse(why, "host_context_invalid");
    lss::HostHeroProfile profile = {};
    if (*origin == lss::CONFIG_ORIGIN_ABSENT && !saved->has_loadout && !saved->gear.present) {
        if (!ports_.baseline || !ports_.baseline(ports_.context, context, &profile, why)) return false;
    } else if (*origin == lss::CONFIG_ORIGIN_VALID && saved->has_loadout) {
        profile = *saved;
    } else {
        return Refuse(why, "host_profile_origin_unavailable");
    }
    if (!Validate(context.hero, profile, why)) return false;
    if (!SnapshotStable()) return Refuse(why, "host_settings_changed");
    HeroStage next = {};
    next.loaded = true;
    next.source = next.value = profile;
    *out = next;
    return true;
}

bool HostEditorDraft::Begin(const HostEditorContext& context, const HostEditorPorts& ports,
                            const char** why) {
    if (busy_) return Refuse(why, "host_editor_busy");
    BusyScope scope(busy_);
    if (active_ || (context.mode != LSS_MODE_SOLO && context.mode != LSS_MODE_AI) ||
        !context.generation || context.hero >= lss::kHeroCount || !ports.copy || !ports.commit ||
        !ports.baseline || !ports.gear) return Refuse(why, "host_begin_context_invalid");
    lss::LastStandSettings settings;
    lss::LastStandSettingsOrigins origins;
    unsigned revision = 0u;
    if (!ports.copy(ports.context, &settings, &revision, &origins))
        return Refuse(why, "host_settings_unavailable");
    ports_ = ports; context_ = context; revision_ = revision; settings_ = settings; origins_ = origins;
    HeroStage first = {};
    if (!Hydrate(context, &first, why)) { ClearOwner(); return false; }
    heroes_[context.hero] = first;
    active_ = true;
    stage_ = HOST_EDITOR_HERO;
    if (why) *why = "ready";
    return true;
}

void HostEditorDraft::UpdateDirty(HeroStage* stage) {
    stage->dirty = !lss::SameHostProfileValues(stage->source, stage->value);
}

bool HostEditorDraft::SelectHero(const HostEditorContext& context, const char** why) {
    if (busy_) return Refuse(why, "host_editor_busy");
    BusyScope scope(busy_);
    if (!Matches(context, false) || stage_ != HOST_EDITOR_HERO)
        return Refuse(why, "host_context_or_stage_changed");
    if (!SnapshotStable()) return Refuse(why, "host_settings_changed");
    if (!heroes_[context.hero].loaded) {
        HeroStage next = {};
        if (!Hydrate(context, &next, why)) return false;
        heroes_[context.hero] = next;
    }
    context_.hero = context.hero;
    if (why) *why = "ready";
    return true;
}

bool HostEditorDraft::SetLevel(const HostEditorContext& context, unsigned level, const char** why) {
    if (busy_) return Refuse(why, "host_editor_busy");
    BusyScope scope(busy_);
    if (!Matches(context, true) || stage_ != HOST_EDITOR_HERO || level < 1u || level > 20u)
        return Refuse(why, "host_context_stage_or_level_invalid");
    if (!SnapshotStable()) return Refuse(why, "host_settings_changed");
    HeroStage& stage = heroes_[context.hero];
    lss::HostHeroProfile next = stage.value;
    if (!Validate(context.hero, next, why)) return false;
    const auto checkTarget = [&](const lss::HeroGear& gear, const char** reason) {
        return ports_.gear(ports_.context, context.hero, level, gear, reason);
    };
    const auto normalize = [&](lss::HeroGear* gear, const char** reason) {
        return NormalizeLevelLockedGear(ports_.context, ports_.gear, ports_.normalizeDownlevel,
            context.hero, next.level, level, next.gear, gear, reason);
    };
    lss::HeroGear gear = {};
    if (!SelectGearForLevelChange(next.gear, next.level, level, checkTarget, normalize,
            &gear, why, "host_target_gear_unproved")) return false;
    next.gear = gear;
    next.level = level;
    if (!SnapshotStable()) return Refuse(why, "host_settings_changed");
    stage.value = next;
    UpdateDirty(&stage);
    if (why) *why = "ready";
    return true;
}

bool HostEditorDraft::EnterGear(const HostEditorContext& context, const char** why) {
    if (busy_) return Refuse(why, "host_editor_busy");
    BusyScope scope(busy_);
    if (!Matches(context, true) || stage_ != HOST_EDITOR_HERO)
        return Refuse(why, "host_context_or_stage_changed");
    if (!SnapshotStable()) return Refuse(why, "host_settings_changed");
    if (!Validate(context.hero, heroes_[context.hero].value, why)) return false;
    if (!SnapshotStable()) return Refuse(why, "host_settings_changed");
    stage_ = HOST_EDITOR_GEAR;
    if (why) *why = "ready";
    return true;
}

bool HostEditorDraft::BackToHero(const HostEditorContext& context, const char** why) {
    if (busy_) return Refuse(why, "host_editor_busy");
    BusyScope scope(busy_);
    if (!Matches(context, true) || stage_ != HOST_EDITOR_GEAR)
        return Refuse(why, "host_context_or_stage_changed");
    if (!SnapshotStable()) return Refuse(why, "host_settings_changed");
    stage_ = HOST_EDITOR_HERO;
    if (why) *why = "ready";
    return true;
}

bool HostEditorDraft::UpdateHeroStageGear(const HostEditorContext& context,
                                            HostEditorStage requiredStage,
                                            const lss::HeroGear& gear, const char** why) {
    if (busy_) return Refuse(why, "host_editor_busy");
    BusyScope scope(busy_);
    if (!Matches(context, true) || stage_ != requiredStage)
        return Refuse(why, "host_context_or_stage_changed");
    if (!SnapshotStable()) return Refuse(why, "host_settings_changed");
    HeroStage& stage = heroes_[context.hero];
    lss::HostHeroProfile next = stage.value;
    next.gear = gear;
    if (!Validate(context.hero, next, why)) return false;
    if (!SnapshotStable()) return Refuse(why, "host_settings_changed");
    stage.value = next;
    UpdateDirty(&stage);
    if (why) *why = "ready";
    return true;
}

bool HostEditorDraft::SetHeroGear(const HostEditorContext& context, const lss::HeroGear& gear,
                                  const char** why) {
    return UpdateHeroStageGear(context, HOST_EDITOR_HERO, gear, why);
}

bool HostEditorDraft::SetGear(const HostEditorContext& context, const lss::HeroGear& gear,
                              const char** why) {
    return UpdateHeroStageGear(context, HOST_EDITOR_GEAR, gear, why);
}

bool HostEditorDraft::Ready(const HostEditorContext& context, const char** why) {
    if (busy_) return Refuse(why, "host_editor_busy");
    BusyScope scope(busy_);
    if (!Matches(context, true) || stage_ != HOST_EDITOR_GEAR)
        return Refuse(why, "host_context_or_stage_changed");
    if (!SnapshotStable()) return Refuse(why, "host_settings_changed");
    lss::LastStandSettings candidate = settings_;
    for (unsigned h = 0u; h < lss::kHeroCount; ++h) {
        if (!heroes_[h].loaded || (!heroes_[h].dirty && h != context.hero)) continue;
        if (!Validate(h, heroes_[h].value, why)) return false;
        lss::HostHeroProfile* target = lss::HostProfileForMode(candidate, context.mode, h);
        if (!target) return Refuse(why, "host_context_invalid");
        *target = heroes_[h].value;
    }
    if (!SnapshotStable()) return Refuse(why, "host_settings_changed");
    if (lss::SameSettingsValues(candidate, settings_)) {
        ClearOwner();
        if (why) *why = "unchanged_verified";
        return true;
    }
    const bool committed = ports_.commit(ports_.context, candidate, revision_, why);
    lss::LastStandSettings after;
    lss::LastStandSettingsOrigins afterOrigins;
    unsigned afterRevision = 0u;
    if (!ports_.copy(ports_.context, &after, &afterRevision, &afterOrigins)) {
        blocked_ = true;
        return Refuse(why, "host_commit_readback_unverified");
    }
    if (!committed) {
        if (afterRevision != revision_ || !lss::SameSettingsValues(settings_, after) ||
            !SameOrigins(origins_, afterOrigins)) {
            blocked_ = true;
            return Refuse(why, "host_failed_commit_changed_settings");
        }
        return false;
    }
    if (afterRevision == revision_ || !lss::SameSettingsValues(candidate, after)) {
        blocked_ = true;
        return Refuse(why, "host_commit_readback_unverified");
    }
    for (unsigned h = 0u; h < lss::kHeroCount; ++h) {
        const bool written = heroes_[h].loaded && (heroes_[h].dirty || h == context.hero);
        const lss::SettingsOrigin* origin = lss::HostProfileOriginForMode(afterOrigins, context.mode, h);
        const lss::SettingsOrigin* previous = lss::HostProfileOriginForMode(origins_, context.mode, h);
        const LssGlobalModeV1 otherMode = context.mode == LSS_MODE_SOLO ? LSS_MODE_AI : LSS_MODE_SOLO;
        const lss::SettingsOrigin* other = lss::HostProfileOriginForMode(afterOrigins, otherMode, h);
        const lss::SettingsOrigin* otherPrevious = lss::HostProfileOriginForMode(origins_, otherMode, h);
        if (!origin || !previous || !other || !otherPrevious ||
            (written ? *origin != lss::CONFIG_ORIGIN_VALID :
                !UnchangedHostOriginPreserved(*previous, *origin)) ||
            !UnchangedHostOriginPreserved(*otherPrevious, *other)) {
            blocked_ = true;
            return Refuse(why, "host_commit_origin_unverified");
        }
    }
    ClearOwner();
    if (why) *why = "committed_and_read_back";
    return true;
}

bool HostEditorDraft::Cancel(const HostEditorContext& context, const char** why) {
    if (busy_) return Refuse(why, "host_editor_busy");
    BusyScope scope(busy_);
    if (!Matches(context, true)) return Refuse(why, "host_context_changed");
    ClearOwner();
    if (why) *why = "discarded";
    return true;
}

bool HostEditorDraft::CopyCurrent(const HostEditorContext& context, lss::HostHeroProfile* out) const {
    if (busy_ || !out || !Matches(context, true) || !heroes_[context.hero].loaded) return false;
    *out = heroes_[context.hero].value;
    return true;
}

}  // namespace lss::ui
