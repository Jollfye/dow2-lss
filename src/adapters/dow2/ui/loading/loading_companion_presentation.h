#ifndef LSS_LOADING_COMPANION_PRESENTATION_H
#define LSS_LOADING_COMPANION_PRESENTATION_H

namespace lss::dow2 {

struct NativeLoadingParticipant {
    unsigned heroId;
    bool hasHeroId;
    const wchar_t* companionName;
};

enum class LoadingCardRead { Seat, DrawPortrait, RetryPortrait };

// A draw reads an occupied seat's portrait. A retry reports only a portrait
// that was missed and is now available for a one-time row-detail draw.
// Missing addresses are 0 at the by-value name and native detail sites.
// Companion names have static lifetime. A human seat uses the native name.
// Type-7 page index zero is valid when hasHeroId is set.
using ReadLocalLoadingParticipant = bool (*)(
    unsigned gameInfo, unsigned nativeSlot, unsigned index, NativeLoadingParticipant*, LoadingCardRead);

// Call before the first local loading screen. A repeat with the same reader
// returns the original install result. Keep the runtime and reader loaded for
// the game's lifetime, including after a failed attempt with partial writes.
bool StartLocalLoadingCompanionRows(ReadLocalLoadingParticipant read);

} // namespace lss::dow2

#endif // LSS_LOADING_COMPANION_PRESENTATION_H
