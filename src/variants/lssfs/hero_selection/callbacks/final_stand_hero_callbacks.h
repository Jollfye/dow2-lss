#ifndef LSS_FINAL_STAND_HERO_CALLBACKS_H
#define LSS_FINAL_STAND_HERO_CALLBACKS_H

#include "../final_stand_hero_editor.h"

namespace lss::dow2 { struct NativeHeroMovieView; struct NativeLastStandLobbyMovie; struct NativeLastStandReward; }

namespace lss::final_stand {

struct HeroEditorDisplayState {
    unsigned mode;
    unsigned owner;
    unsigned level;
    const NativeHeroReward* reward;
};

struct HeroEditorCallbackPorts {
    void* context;
    // Supply the mod's display state for the confirmed actor and hero.
    // The editor, copied hero and reward are borrowed for this dispatch.
    bool (*observe)(void*, const dow2::NativeHeroMovieView&, const lss::ui::HeroSelectionCopiedRow&,
                    HeroEditorDisplayState*);
    void (*deliver)(void*, void* panel, const HeroProgressRequest&, const HeroEditorEvent&);
};

// Both local editors share one native registry and display-owner sequence.
unsigned NextFinalStandHeroEditorOwner();
unsigned FinalStandHeroRegistryGeneration(const dow2::NativeHeroMovieView& movie);
void ObserveFinalStandHostPaintReady(unsigned image, const dow2::NativeLastStandLobbyMovie& lobby,
                                    unsigned generation);
bool ShowFinalStandHeroLevel(unsigned image, const dow2::NativeHeroMovieView& movie,
                             unsigned mode, unsigned owner, unsigned level,
                             const char* heroBlueprint = nullptr, unsigned actualLevel = 0u);
bool ShowFinalStandHeroNextWargear(unsigned image, const dow2::NativeHeroMovieView& movie,
                                   const lss::ui::HeroSelectionCopiedRow& hero, unsigned mode, unsigned owner,
                                   unsigned level, dow2::NativeLastStandReward* reward);

} // namespace lss::final_stand

// Bind level selection, reward hover and Ready on the initialized editor thread. registryGeneration
// identifies the lifetime of the native callback table, including across opens
// that reuse the same table. Clear the owner before its probe is destroyed.
extern "C" BOOL WINAPI LssFsBindHeroEditorCallbacksV1(
    void* panel, unsigned registryGeneration, const lss::final_stand::HeroEditorCallbackPorts* ports);
extern "C" BOOL WINAPI LssFsClearHeroEditorCallbacksV1(void* panel, unsigned owner);

#endif
