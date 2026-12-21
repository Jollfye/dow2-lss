#ifndef LSS_FINAL_STAND_COMPANION_HERO_EDITOR_H
#define LSS_FINAL_STAND_COMPANION_HERO_EDITOR_H

namespace lss::dow2 {
struct NativeHeroMovieView;
struct NativeLastStandInventoryRecord;
struct NativeLastStandLobbyMovie;
}

namespace lss::final_stand {

struct FinalStandSettings;
struct FinalStandCompanionSettings;
struct FinalStandCompanionLoadout;

struct CompanionEditorPorts {
    void* context;
    bool (*commit)(void*, unsigned slot, unsigned generation, const FinalStandCompanionSettings& edits,
                   const FinalStandCompanionLoadout&);
    bool (*canSave)(void*);
    bool (*ownsSlot)(void*, unsigned slot) = nullptr;
};

bool OpenLocalCompanionHeroEditor(unsigned image, const dow2::NativeLastStandLobbyMovie& lobby,
                                  unsigned generation, unsigned slot, const FinalStandSettings& settings,
                                  const CompanionEditorPorts& ports);
bool LocalCompanionHeroEditorActive();
void RefreshLocalCompanionHeroEditor(bool editable, unsigned lobbyGeneration);
// The owned draft is available to lobby presentation until Cancel or commit.
bool ReadLocalCompanionLobbyDraft(unsigned image, const dow2::NativeLastStandLobbyMovie& lobby,
                                  unsigned generation, unsigned slot, FinalStandCompanionLoadout* out);
bool BuildLocalCompanionHeroPreviewRecord(unsigned image, const dow2::NativeHeroMovieView& view,
                                          unsigned heroPbg, const char* hero,
                                          dow2::NativeLastStandInventoryRecord* record);

} // namespace lss::final_stand

#endif
