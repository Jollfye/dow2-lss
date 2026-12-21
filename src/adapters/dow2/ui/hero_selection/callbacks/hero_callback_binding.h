#pragma once

#include <windows.h>

namespace lss::dow2 {

inline constexpr char kLssHeroLevelSelectedCallback[] = "OnLssHeroLevelSelected";
inline constexpr char kLssNextWargearHoverCallback[] = "OnLssNextWargearHover";
inline constexpr char kLssHeroReadyCallback[] = "OnLssHeroReady";
inline constexpr char kLssHostPaintReadyCallback[] = "OnLssHostPaintReady";
inline constexpr char kLssCancelCompanionHeroCallback[] = "OnLssCancelCompanionHero";

enum class HeroEditorAction : unsigned {
    LevelSelected = 1u,
    RewardHover = 2u,
    Ready = 3u
};

struct HeroEditorCallbackEvent {
    HeroEditorAction action;
    unsigned mode;
    unsigned owner;
    unsigned nativeItem;
    unsigned previousLevel;
    unsigned level;
    unsigned rewardId;
    bool show;
};

using NativeHeroEditorCallbackSink = void (*)(void* panel, const HeroEditorCallbackEvent& event);
using NativeHeroCancelCallbackSink = void (*)(void* panel, unsigned owner);
using NativeHeroHostPaintReadySink = void (*)(void* panel);

// Strict decimal unsigned payload decoders for the shared ActionScript hero editor.
bool DecodeNativeHeroEditorCallback(HeroEditorAction action, const char* payload,
                                    HeroEditorCallbackEvent* out);
bool DecodeNativeCompanionCancelCallback(const char* payload, unsigned* ownerOut);

// Registers the shared hero editor delegates once per native panel instance and
// binds delivery to the current owner's sink until ClearNativeHeroEditorCallbacks.
bool BindNativeHeroEditorCallbacks(unsigned imageBase, void* panel,
                                   NativeHeroEditorCallbackSink sink,
                                   NativeHeroHostPaintReadySink hostPaintSink = nullptr);
void ClearNativeHeroEditorCallbacks(void* panel = nullptr);

bool BindNativeCompanionCancelCallback(unsigned imageBase, void* panel,
                                       NativeHeroCancelCallbackSink sink);
void ClearNativeCompanionCancelCallback(void* panel = nullptr);

} // namespace lss::dow2
