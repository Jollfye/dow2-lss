#ifndef LSS_DOW2_NATIVE_LAST_STAND_PREVIEW_PAINT_H
#define LSS_DOW2_NATIVE_LAST_STAND_PREVIEW_PAINT_H

#include "../callbacks/native_hero_movie_callbacks.h"
#include "../../../../../core/session/profiles/frozen_paint.h"
#include "../../../../../core/model/rules/last_stand_settings.h"
#include "../../wargear/native_last_stand_loadout.h"

#include <windows.h>

namespace lss::dow2 {

// Borrow the current hero's stock paint for synchronous use on its UI thread.
// The engine owns the registry object. Use it before any UI or registry change.
bool ReadNativeLastStandHeroPreviewPaint(unsigned image, DWORD uiThread,
                                         const NativeHeroMovieView& view, const void** paint);
bool ReadNativeLastStandHeroPreviewPaintIdentity(unsigned image, DWORD uiThread,
                                                 const NativeHeroMovieView& view,
                                                 HeroPaint* identity, const void** paint);

// Capture the chapter while the host's native Ready still owns the hero movie.
bool CaptureNativeLastStandHostPaint(unsigned image, DWORD uiThread, const void* panel);

// Copy the Ready chapter for the current lobby's committed host hero at Start.
bool ReadNativeLastStandHostPaintChapter(unsigned image, DWORD uiThread,
                                        const NativeLastStandLobbyMovie& lobby,
                                        const NativeLastStandHostLoadout& host,
                                        char (&key)[LSS_FROZEN_AI_PAINT_KEY_CAP],
                                        LssArmyPainterPalette* palette = nullptr);

// Resolve the filtered native ordinal for a verified roster item. Borrow the
// resulting definition only for a synchronous renderer call on the UI thread.
bool ReadNativeCompanionPaint(unsigned image, DWORD uiThread, unsigned nativeItem, unsigned heroPbg,
                              unsigned ordinal, HeroPaint* identity, const void** definition);

enum class NativePaintResolution { Resolved, Missing, Unavailable };
// Resolve a saved choice in the current Army Painter list. Missing means the
// registry was readable and the choice is gone. Unavailable permits a retry.
NativePaintResolution ResolveNativeCompanionPaint(unsigned image, DWORD uiThread, unsigned nativeItem,
                                                  unsigned heroPbg, const HeroPaint& saved,
                                                  HeroPaint* current, const void** definition);

// Absent paint selects native ordinal zero. Return the current indices when
// the caller also freezes the selected appearance.
bool ResolveFinalStandCompanionPaintChapter(unsigned image, DWORD uiThread, unsigned nativeItem,
                                            unsigned heroPbg, const HeroPaint& saved,
                                            char (&key)[LSS_FROZEN_AI_PAINT_KEY_CAP],
                                            LssArmyPainterPalette* palette = nullptr,
                                            HeroPaint* current = nullptr,
                                            NativePaintResolution* status = nullptr);

// Draw from the hero race's accepted stock paints on the UI thread.
bool ResolveNativeRandomCompanionPaintChapter(unsigned image, DWORD uiThread, unsigned nativeItem,
                                              unsigned heroPbg, unsigned seed, unsigned paintDraw,
                                              char (&key)[LSS_FROZEN_AI_PAINT_KEY_CAP],
                                              HeroPaint* identity = nullptr);

using NativeCompanionPaintSelection = void (*)(void*, unsigned ordinal);
bool BindNativeCompanionPaintDropdown(unsigned image, const NativeCompanionHeroOwner& owner,
                                      const NativeHeroMovieView& view, void* context,
                                      NativeCompanionPaintSelection select);
bool UnbindNativeCompanionPaintDropdown(unsigned image, const NativeCompanionHeroOwner& owner);
bool ShowNativeCompanionPaintDropdown(unsigned image, const NativeCompanionHeroOwner& owner,
                                      const NativeHeroMovieView& view, const HeroPaint& paint);

// Restore the native history choice to the preview and control before the
// companion owner releases the shared hero panel.
bool RestoreNativeCompanionPaintPreview(unsigned image, const NativeCompanionHeroOwner& owner,
                                        const NativeHeroMovieView& view);

// Assign the paint to one verified preview renderer and finish its materials.
bool ApplyNativeLastStandRendererPreviewPaint(unsigned image, DWORD uiThread,
                                              unsigned renderer, const void* paint);

} // namespace lss::dow2

#endif
