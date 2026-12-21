#ifndef LSS_FINAL_STAND_LOCAL_GAME_INFO_H
#define LSS_FINAL_STAND_LOCAL_GAME_INFO_H

#include "../../../../adapters/dow2/ui/lobby/controls/native_last_stand_lobby.h"
#include "../../../../adapters/dow2/ui/lobby/start/local_match_map_selection.h"

namespace lss::final_stand {

inline constexpr unsigned kLocalLastStandSeats = 8u;

struct NativeLocalScenarioInfo {
    unsigned gameInfo;
    char key[lss::ui::kLocalMatchMapKeyCapacity];
};

// Read the local scenario that is still owned by the engine at mission start.
bool ReadCurrentLocalScenarioInfo(unsigned imageBase, NativeLocalScenarioInfo* scenario);
// Read any active Last Stand scenario info (local or multiplayer OPEN).
bool ReadCurrentAnyScenarioInfo(unsigned imageBase, NativeLocalScenarioInfo* scenario);
// Retain the local debrief's GameInfo identity until the next local Start.
void RememberLocalDebriefGameInfo(unsigned imageBase, const NativeLocalScenarioInfo& scenario);
bool IsRetainedLocalDebriefGameInfo(unsigned imageBase, const NativeLocalScenarioInfo& scenario);
unsigned ReadLocalHostLoadingSeat(unsigned gameInfo);
// Find the named computer row in the current local GameInfo supplied by the caller.
unsigned ReadNamedLocalCompanionSeat(unsigned gameInfo, unsigned index, const wchar_t* name);
unsigned ReadOpenLoadingSeat(unsigned gameInfo, unsigned index, bool companion);

struct NativeLocalSeat {
    unsigned index;
    unsigned playerId;
    bool human;
    unsigned team;
    unsigned race;
    unsigned heroChoice;
    bool ready;
};

// Owns preparation of the current local GameInfo on the game UI thread.
// Cancel returns it to the engine's empty state before another lobby action.
class LocalGameInfoDraft {
public:
    LocalGameInfoDraft() = default;
    LocalGameInfoDraft(const LocalGameInfoDraft&) = delete;
    LocalGameInfoDraft& operator=(const LocalGameInfoDraft&) = delete;
    ~LocalGameInfoDraft();

    bool Prepare(unsigned imageBase, const dow2::NativeLastStandScenario* scenario);
    // The host choice comes from the current native hero selection. Final Stand
    // supplies the actual companion actors during scenario initialization.
    bool ConfigureHost(const char* raceAlias, unsigned heroChoice);
    unsigned ConfigureCompanionName(unsigned index, const wchar_t* name);
    bool ReadSeats(NativeLocalSeat (&seats)[kLocalLastStandSeats]) const;
    bool Validate() const;
    // Call on the owning UI thread after publishing the mission handoff.
    // Success transfers the GameInfo to the engine for its next start update.
    bool RequestStart();
    bool Cancel();

private:
    bool OwnsCurrentGameInfo() const;

    unsigned image_ = 0u;
    unsigned info_ = 0u;
    DWORD ownerThread_ = 0;
    bool configured_ = false;
};

} // namespace lss::final_stand

#endif
