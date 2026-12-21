#ifndef LSS_NATIVE_HERO_MOVIE_CALLBACKS_H
#define LSS_NATIVE_HERO_MOVIE_CALLBACKS_H

#include "../../lobby/controls/native_last_stand_lobby.h"

namespace lss::dow2 {

using NativeHeroMovieCallback = NativeLastStandMovieCallback;

bool CopyNativeMoviePayload(const char* native, char* copy, unsigned capacity);

struct NativeHeroMovieView {
    void* lobby;
    void* panel;
    unsigned movie;
    unsigned memberRow;
    unsigned nativeItem;

    bool operator==(const NativeHeroMovieView& other) const {
        return lobby == other.lobby && panel == other.panel && movie == other.movie &&
            memberRow == other.memberRow && nativeItem == other.nativeItem;
    }
};

// The current UI owner supplies the image base of the verified game build and
// a live hero panel. The native registry copies the callback descriptor.
bool IsNativeHeroMoviePanel(unsigned imageBase, const void* panel);
bool IsInitializedNativeHeroMoviePanel(unsigned imageBase, const void* panel);
bool RegisterNativeHeroMovieCallback(unsigned imageBase, void* panel, const char* name,
                                     NativeHeroMovieCallback callback);

// Queries the game's front-end registry on its UI thread. The view is valid
// for the synchronous operation and confers no ownership of the game objects.
bool ReadCurrentNativeHeroMovie(unsigned imageBase, NativeHeroMovieView* view);

// The highlighted selector and published movie item have settled on the same hero.
bool ReadCurrentNativeHeroSelection(unsigned imageBase, NativeHeroMovieView* view);
bool InvokeNativeHeroMovie(unsigned imageBase, const NativeHeroMovieView& view,
                           const char* receiver, const NativeLastStandMovieValue* args, unsigned count);

struct NativeCompanionHeroOwner {
    NativeLastStandLobbyMovie lobby;
    DWORD uiThread;
    unsigned generation;
    unsigned token;
};

// The caller owns the editable CUSTOM slot and consumes stock hero actions
// before opening. These calls lease the exact child of that lobby and use
// only the native selection and presentation paths.
// Invoke the movie's Bind receiver first and its Unbind receiver immediately
// after Close. Both receivers must acknowledge with Boolean true.
bool InvokeRegisteredCompanionHeroMovie(unsigned imageBase, const NativeCompanionHeroOwner& owner,
                                         const char* receiver, const NativeLastStandMovieValue* args, unsigned count);
bool OpenNativeCompanionHeroPanel(unsigned imageBase, const NativeCompanionHeroOwner& owner,
                                  NativeHeroMovieView* view);
bool IsOwnedNativeCompanionHeroSelection(unsigned imageBase, const NativeCompanionHeroOwner& owner,
                                         const NativeHeroMovieView& view);
bool SelectNativeCompanionHero(unsigned imageBase, const NativeCompanionHeroOwner& owner,
                               unsigned nativeItem, unsigned heroPbg, NativeHeroMovieView* view);
// Also use this to recover a show that failed its readback. The owner keeps
// its lease through the matching Unbind or while a close needs to be retried.
bool CloseNativeCompanionHeroPanel(unsigned imageBase, const NativeCompanionHeroOwner& owner);

// Read the profile rank from the native row the current hero panel displayed.
// The caller supplies the PBG from the copied native selector roster.
bool ReadNativeHeroMovieLevel(unsigned imageBase, const NativeHeroMovieView& view,
                              unsigned heroPbg, unsigned* level);

} // namespace lss::dow2

#endif
