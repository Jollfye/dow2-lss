#ifndef LSS_FINAL_STAND_LOCAL_START_H
#define LSS_FINAL_STAND_LOCAL_START_H

#include "../../../../core/network/party_sync_protocol.h"
#include "../../../../core/session/profiles/army_painter_palette.h"
#include "../../../../core/session/profiles/frozen_paint.h"
#include "../../../../adapters/dow2/ui/lobby/start/local_match_map_selection.h"
#include "../../../../adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"
#include "../../hero_selection/final_stand_hero_editor.h"
#include "../../../../adapters/dow2/ui/wargear/native_last_stand_loadout.h"

namespace lss::final_stand {

inline constexpr unsigned kCompanionPartySlots = ARRAYSIZE(LssSessionStateV1{}.slots);
inline constexpr unsigned kLocalStartPayloadCapacity = 2u * 10u + 1u + 1u;

struct LocalStartSelection {
    unsigned mode;
    unsigned mapIndex;
    char mapKey[lss::ui::kLocalMatchMapKeyCapacity];
};

struct LocalStartRoute {
    const LocalStartSelection& selection;
    const char* scenarioKey;
    const dow2::NativeLastStandScenario* nativeScenario;
    dow2::NativeLastStandHostLoadout hostLoadout;
};

bool ReadLocalStartSelection(unsigned imageBase, unsigned lobby, unsigned confirmedMode,
                             const char* payload, LocalStartSelection* selection);

struct NativeReadyCompanion {
    unsigned playerId;
    const HeroProgressRequest* hero;
    const HeroEditorWargear* equipped;
    const HeroEditorGearPorts* gearPorts;
    const char* paintChapter;
};

struct FinalStandCompanionLoadout;

// The lobby owns these copies until publication consumes the frozen tuple.
struct ReadyCompanionLoadout {
    unsigned image;
    HeroProgressRequest hero;
    HeroEditorWargear equipped;
    HeroEditorGearPorts gearPorts;
    char paintChapter[LSS_FROZEN_AI_PAINT_KEY_CAP];
    LssArmyPainterPalette paintPalette = {};
};

bool ReadLocalCompanionStartPaint(unsigned image, DWORD thread, unsigned nativeItem, unsigned heroPbg,
                                 const HeroPaint& saved, char (&chapter)[LSS_FROZEN_AI_PAINT_KEY_CAP],
                                 LssArmyPainterPalette& palette);

bool ReadReadyCompanionLoadout(unsigned image, unsigned owner, const lss::ui::HeroSelectionCopiedRow* roster,
                              unsigned rosterCount, const FinalStandCompanionLoadout& profile,
                              LssSessionSlotV1* slot, ReadyCompanionLoadout* ready);

// The local Start adapter observes the Ready selections before the engine has
// assigned player IDs. Leave all IDs zero on this route. The editor data is
// borrowed only during publication.
// A Final Stand frozen CUSTOM tuple uses the squad blueprint's basename and
// the native item IDs of the equipped cells in their native order.
struct NativeLocalStartPartyV1 {
    unsigned freezeGeneration;
    unsigned hostId;
    NativeReadyCompanion companions[kCompanionPartySlots];
};

struct NativeLocalStartParty : NativeLocalStartPartyV1 {
    LssArmyPainterPalette paintPalettes[kCompanionPartySlots];
};

// The game adapter freezes the local selection before entering the mission.
// A successful freeze supplies its generation for launch or cancellation.
// The native frontend launches the resolved scenario unless the adapter
// supplies a launch function. The route is borrowed for the call.
struct LocalStartPorts {
    void* context;
    LssQuerySessionStateV1Fn query;
    bool (*freeze)(void*, const LocalStartSelection&, NativeLocalStartParty*);
    bool (*launch)(void*, const LocalStartRoute&, unsigned freezeGeneration, unsigned hostId);
    void (*cancel)(void*, unsigned freezeGeneration);

    explicit operator bool() const { return query && freeze && cancel; }
};

bool StartLocalMatch(unsigned imageBase, const dow2::NativeLastStandLobbyMovie& lobby, unsigned confirmedMode,
                     const char* payload, const LocalStartPorts& ports);

struct CompanionMissionSlot {
    unsigned playerId;
    LssSlotKindV1 kind;
    unsigned randomLevel;
    // Both AI types freeze their squad, equipment and paint at Start.
    CompanionMissionLoadout loadout;
    char paintChapter[LSS_FROZEN_AI_PAINT_KEY_CAP];
};

struct LocalCompanionPlanV1 {
    unsigned freezeGeneration;
    unsigned hostId;
    CompanionMissionSlot companions[kCompanionPartySlots];
};

struct LocalCompanionPlan : LocalCompanionPlanV1 {
    LssArmyPainterPalette paintPalettes[kCompanionPartySlots];
};

struct LocalCompanionPlayerIds {
    unsigned hostId;
    unsigned companions[kCompanionPartySlots];
};

// Includes the empty cells so the mission sees the native equipment keys.
// A saved local profile also carries its battle display level and UI owner.
struct LocalHostMissionLoadout {
    char squad[lss::ui::kHeroSelectionFilenameCapacity];
    char equipped[dow2::kNativeLastStandGearCells][lss::ui::kHeroSelectionFilenameCapacity];
    unsigned displayLevel;
    DWORD displayThread;
    char paintChapter[LSS_FROZEN_AI_PAINT_KEY_CAP];
    // Detached authorization for host projection only. Never persisted to settings.
    unsigned nativePrestige;
    LssArmyPainterPalette paintPalette;
};

class LocalCompanionPlanPublisher {
public:
    LocalCompanionPlanPublisher() = default;
    LocalCompanionPlanPublisher(const LocalCompanionPlanPublisher&) = delete;
    LocalCompanionPlanPublisher& operator=(const LocalCompanionPlanPublisher&) = delete;
    bool Publish(LssQuerySessionStateV1Fn query, const NativeLocalStartParty& party,
                 const LocalStartRoute* route = nullptr, const LocalHostMissionLoadout* hostLoadout = nullptr,
                 unsigned image = 0u);
    bool HasPending(unsigned freezeGeneration, unsigned hostId, const char* scenarioKey = nullptr);
    bool HasPendingDeferred(const char* scenarioKey, unsigned freezeGeneration);
    bool CopyDeferred(const char* scenarioKey, unsigned freezeGeneration, LocalCompanionPlan* plan);
    bool Take(unsigned freezeGeneration, unsigned hostId, LocalCompanionPlan* plan,
              LocalHostMissionLoadout* hostLoadout = nullptr);
    bool TakeDeferred(unsigned freezeGeneration, const LocalCompanionPlayerIds& playerIds,
                      LocalCompanionPlan* plan, LocalHostMissionLoadout* hostLoadout);
    void Cancel(unsigned freezeGeneration);

private:
    bool MatchesPending(unsigned freezeGeneration, unsigned hostId) const;
    bool MatchesDeferred(unsigned freezeGeneration) const;
    void ConsumePending(LocalCompanionPlan* plan, LocalHostMissionLoadout* hostLoadout);
    void ClearPending();
    SRWLOCK lock_ = SRWLOCK_INIT;
    unsigned lastFreezeGeneration_ = 0;
    LocalCompanionPlan pending_ = {};
    LocalHostMissionLoadout pendingHost_ = {};
    char pendingScenarioKey_[lss::ui::kLocalMatchMapKeyCapacity] = {};
};

bool TakeLocalMissionPlan(unsigned freezeGeneration, unsigned hostId, LocalCompanionPlan* plan,
                          LocalHostMissionLoadout* hostLoadout);
bool TakeDeferredLocalMissionPlan(unsigned freezeGeneration, const LocalCompanionPlayerIds& playerIds,
                                 LocalCompanionPlan* plan, LocalHostMissionLoadout* hostLoadout);

bool HasPendingLocalCompanionPlan(const char* observedScenarioKey, unsigned freezeGeneration);
bool CopyPendingLocalCompanionPlan(const char* observedScenarioKey, unsigned freezeGeneration,
                                   LocalCompanionPlan* plan);
// Bind the deferred plan on the current Scar's owning thread before initialization.
bool BindPendingLocalCompanionScar(void* scar, const char* observedScenarioKey, unsigned freezeGeneration);

struct OpenMissionPlan {
    unsigned freezeGeneration;
    char scenarioKey[lss::ui::kLocalMatchMapKeyCapacity];
    unsigned humanCount;      // 2 or 3
    unsigned localHumanIndex; // 0 = Host, 1 = Guest 0, 2 = Guest 1
    unsigned origAiSlot;      // 0 or 1 when humanCount == 2
    LocalHostMissionLoadout humans[3];
    CompanionMissionSlot companions[kCompanionPartySlots];
    LssArmyPainterPalette customPaintPalette;
};

bool BuildOpenMissionPlanFromV3(unsigned imageBase, DWORD displayThread,
                                const lss::open_sync::SyncSnapshotV3Payload& v3,
                                unsigned localHumanIndex, OpenMissionPlan* out);
bool PublishOpenMissionPlan(const OpenMissionPlan& plan);
bool HasPendingOpenMissionPlan(const char* observedScenarioKey, unsigned freezeGeneration);
bool CopyPendingOpenMissionPlan(const char* observedScenarioKey, unsigned freezeGeneration,
                                OpenMissionPlan* out);
bool TakeDeferredOpenMissionPlan(unsigned freezeGeneration, const LocalCompanionPlayerIds& playerIds,
                                 OpenMissionPlan* out);
void CancelOpenMissionPlan(unsigned freezeGeneration);
bool BindPendingOpenCompanionScar(void* scar, const char* observedScenarioKey, unsigned freezeGeneration);
unsigned AuthoredRandomSquadCount();
const char* AuthoredRandomSquadAt(unsigned index);
int FindAuthoredRandomSquadIndex(const char* blueprint);

} // namespace lss::final_stand

// Use the current lobby on the game's UI thread and a copied, NUL-terminated callback payload.
extern "C" BOOL WINAPI LssFsReadLocalStartSelectionV1(
    void* lobby, unsigned confirmedMode, const char* payload, lss::final_stand::LocalStartSelection* selection);
extern "C" BOOL WINAPI LssFsPublishLocalCompanionPlanV1(
    LssQuerySessionStateV1Fn query, const lss::final_stand::NativeLocalStartPartyV1* party);
extern "C" BOOL WINAPI LssFsTakeLocalCompanionPlanV1(
    unsigned freezeGeneration, unsigned hostId, lss::final_stand::LocalCompanionPlanV1* plan);
extern "C" void WINAPI LssFsCancelLocalCompanionPlanV1(unsigned freezeGeneration);
// Called on the mission's Lua thread before initialization, using that mission's state.
extern "C" BOOL WINAPI LssFsBindLocalCompanionMissionV1(void* missionLua, unsigned freezeGeneration, unsigned hostId);
// The native scenario adapter supplies the current Scar and a copied,
// NUL-terminated scenario key before initialization, on the scenario's owning thread.
extern "C" BOOL WINAPI LssFsBindLocalCompanionScarV1(
    void* scar, const char* scenarioKey, unsigned freezeGeneration, unsigned hostId);

#endif
