#ifndef LSS_HOST_EDITOR_DRAFT_H
#define LSS_HOST_EDITOR_DRAFT_H

#include "../model/wargear/level_gear_normalization.h"

namespace lss::ui {

// Each call carries the caller's currently observed context. Native UI code must
// independently prove the panel, thread, selected hero and current mode.
struct HostEditorContext {
    LssGlobalModeV1 mode;
    unsigned generation;
    unsigned hero;
};

// Borrowed through the editor lifetime; all calls are synchronous. A baseline is
// an independently verified native value for this exact context, never a write.
struct HostEditorPorts {
    void* context;
    bool (*copy)(void*, lss::LastStandSettings*, unsigned*, lss::LastStandSettingsOrigins*);
    bool (*commit)(void*, const lss::LastStandSettings&, unsigned, const char**);
    bool (*baseline)(void*, const HostEditorContext&, lss::HostHeroProfile*, const char**);
    LevelGearCheck gear;
    LevelGearNormalize normalizeDownlevel;
};

enum HostEditorStage { HOST_EDITOR_NONE, HOST_EDITOR_HERO, HOST_EDITOR_GEAR };

class HostEditorDraft {
public:
    HostEditorDraft();
    bool Begin(const HostEditorContext& context, const HostEditorPorts& ports, const char** why);
    // The new context names the actual hero after stock selection has succeeded.
    bool SelectHero(const HostEditorContext& context, const char** why);
    bool SetLevel(const HostEditorContext& context, unsigned level, const char** why);
    bool EnterGear(const HostEditorContext& context, const char** why);
    bool BackToHero(const HostEditorContext& context, const char** why);
    bool SetHeroGear(const HostEditorContext& context, const lss::HeroGear& gear, const char** why);
    bool SetGear(const HostEditorContext& context, const lss::HeroGear& gear, const char** why);
    bool Ready(const HostEditorContext& context, const char** why);
    bool Cancel(const HostEditorContext& context, const char** why);
    bool CopyCurrent(const HostEditorContext& context, lss::HostHeroProfile* out) const;
    bool active() const { return active_; }
    bool blocked() const { return blocked_; }
    HostEditorStage stage() const { return stage_; }

    // In-memory retirement only, after the native owner has been retired. It
    // does not assert that an unverified commit was rolled back.
    void Abandon();

private:
    HostEditorDraft(const HostEditorDraft&) = delete;
    HostEditorDraft& operator=(const HostEditorDraft&) = delete;
    struct HeroStage {
        bool loaded, dirty;
        lss::HostHeroProfile source, value;
    };
    bool Matches(const HostEditorContext& context, bool requireCurrentHero) const;
    bool SnapshotStable() const;
    bool Hydrate(const HostEditorContext& context, HeroStage* out, const char** why) const;
    bool Validate(unsigned hero, const lss::HostHeroProfile& profile, const char** why) const;
    bool UpdateHeroStageGear(const HostEditorContext& context, HostEditorStage requiredStage,
                             const lss::HeroGear& gear, const char** why);
    void UpdateDirty(HeroStage* stage);
    void ClearOwner();

    bool active_, blocked_, busy_;
    HostEditorStage stage_;
    HostEditorContext context_;
    HostEditorPorts ports_;
    unsigned revision_;
    lss::LastStandSettings settings_;
    lss::LastStandSettingsOrigins origins_;
    HeroStage heroes_[lss::kHeroCount];
};

}  // namespace lss::ui
#endif
