#ifndef LSS_FINAL_STAND_HOST_LEVEL_EDITOR_H
#define LSS_FINAL_STAND_HOST_LEVEL_EDITOR_H

#include "../../../../core/session/session_state.h"

namespace lss::dow2 { struct NativeHeroMovieView; }

namespace lss::final_stand {

struct FinalStandHostProfile;

struct HostEditorVisit {
    unsigned lobbyGeneration;
    unsigned localUidLo, localUidHi;
    unsigned partyUidLo, partyUidHi;
    bool guest;

    bool operator==(const HostEditorVisit& other) const {
        return lobbyGeneration == other.lobbyGeneration && localUidLo == other.localUidLo &&
            localUidHi == other.localUidHi && partyUidLo == other.partyUidLo && partyUidHi == other.partyUidHi &&
            guest == other.guest;
    }
};

enum class HostProfileCommit { Saved, Rejected, StorageFailure };

struct HostLevelEditorPorts {
    void* context;
    const FinalStandHostProfile* (*profile)(void*, LssGlobalModeV1, const char* hero);
    HostProfileCommit (*commit)(void*, const HostEditorVisit&, const FinalStandHostProfile* profiles, unsigned count);
    bool previewsAtNativeDraw;
    HostEditorVisit visit;
    bool (*canSave)(void*);
    bool (*nativePreviewMatches)(void*, const dow2::NativeHeroMovieView&, LssGlobalModeV1,
                                 unsigned heroPbg, const FinalStandHostProfile&);
};

// Call from the verified game UI thread with the effective local lobby mode.
// The final inventory Ready commits the edited profiles for this visit together.
void RefreshHostLevelEditor(unsigned image, LssGlobalModeV1 mode, const HostLevelEditorPorts& ports);
bool HostLevelEditorActive();
bool CopyHostHeroPreviewDraft(const dow2::NativeHeroMovieView& view, LssGlobalModeV1 mode, unsigned heroPbg,
                              FinalStandHostProfile* profile);
bool CopyActiveHostEditorProfile(LssGlobalModeV1 mode, FinalStandHostProfile* profile);

} // namespace lss::final_stand

#endif
