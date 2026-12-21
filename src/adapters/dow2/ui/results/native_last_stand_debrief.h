#ifndef LSS_NATIVE_LAST_STAND_DEBRIEF_H
#define LSS_NATIVE_LAST_STAND_DEBRIEF_H

namespace lss::dow2 {

inline constexpr unsigned kLastStandDebriefSeats = 3u;

struct LocalLastStandDebriefParty {
    unsigned occupiedSeats;
    unsigned gameInfo;
    unsigned playerIds[kLastStandDebriefSeats];
    unsigned heroBlueprints[kLastStandDebriefSeats];
    bool useSeatHeroChoices;
    // An OPEN party supplies its world player IDs and native seat roles.
    unsigned humanSeats;
    const wchar_t* companionNames[kLastStandDebriefSeats];
    unsigned generation;
    // Optional portraits from the game's hero catalogue, with runtime lifetime.
    const char* rosterPortraits[kLastStandDebriefSeats];
};

struct LastStandDebriefRow {
    unsigned playerId;
    bool hasStats;
    int kills;
    int deaths;
    int earliestDeath;
    wchar_t name[64];
    char portrait[256];
};

struct LastStandDebriefResult {
    unsigned occupiedSeats;
    unsigned observedSeats;
    LastStandDebriefRow rows[kLastStandDebriefSeats];
    unsigned generation;
};

// The caller owns a validated local match. Capture before native activation
// while the completed simulation's transient results still belong to it.
LastStandDebriefResult CaptureLocalLastStandDebrief(
    unsigned image, void* binding, const LocalLastStandDebriefParty& party);

// The mission owner validates the world and its generation before capture.
unsigned CurrentLastStandDebriefGameInfo(unsigned image);
LastStandDebriefResult CaptureLocalLastStandMatchRows(unsigned image, const LocalLastStandDebriefParty& party);

// The caller supplies results from the same completed match. Preserve fresh
// native observations and fill missing cards or counters by player identity.
void CompleteLastStandDebriefRows(const LastStandDebriefResult& retained, LastStandDebriefResult* current);

// Native activation binds the cards. Use their native controls on that same
// UI thread after the original call and preserve its team header and actions.
unsigned ShowLocalLastStandDebrief(unsigned image, void* binding, const LastStandDebriefResult& result);

using ReadLocalLastStandDebriefParty = bool (*)(unsigned image, LocalLastStandDebriefParty* party,
                                               LastStandDebriefResult* completed);

// For a runtime without an existing debrief activation wrapper. Install on
// the UI thread before local Start. The reader and runtime have process lifetime.
bool InstallLocalLastStandDebrief(unsigned image, ReadLocalLastStandDebriefParty readParty);

} // namespace lss::dow2

#endif
