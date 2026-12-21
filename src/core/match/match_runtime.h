#ifndef LSS_MATCH_RUNTIME_H
#define LSS_MATCH_RUNTIME_H

// The shared ABI header uses the Windows calling-convention spelling even
// though the tuple and these decisions require no Windows APIs.
#if !defined(_WIN32) && !defined(__cdecl)
#define LSS_MATCH_UNDEFINE_CDECL
#define __cdecl
#endif
#include "../session/session_state.h"
#ifdef LSS_MATCH_UNDEFINE_CDECL
#undef __cdecl
#undef LSS_MATCH_UNDEFINE_CDECL
#endif

// Scenario owns one instance. Native reads, guards, writes and diagnostics stay
// in its adapter; this object owns the frozen tuple and per-match decisions.
class MatchRuntime {
public:
    static constexpr unsigned kUnset = 0xFFFFFFFDu;
    enum SnapshotChange { First, Unchanged, DifferentGeneration, Drift };
    enum SelectionSource { Explicit, Reused, Random, Auto };
    struct Selection { unsigned hero; SelectionSource source; };

    MatchRuntime();
    SnapshotChange Classify(const LssSessionStateV1& state) const;
    void Capture(const LssSessionStateV1& state);
    bool Matches(const LssSessionStateV1& state) const;
    bool Captured() const { return captured_; }
    unsigned Generation() const { return generation_; }
    const LssSessionStateV1& Snapshot() const { return snapshot_; }

    void ResetIdentity();
    unsigned Resolved(unsigned row) const { return ids_[row]; }
    unsigned Seed() const { return seed_; }
    bool SeedRead() const { return seedRead_; }
    unsigned Roster() const { return roster_; }
    bool RosterRead() const { return rosterRead_; }
    void MarkSeedRead() { seedRead_ = true; }
    void SetSeed(unsigned seed) { seed_ = seed; }
    void MarkRosterRead() { rosterRead_ = true; }
    void SetRoster(unsigned roster) { roster_ = roster; }
    unsigned TakenByOther(unsigned row, unsigned configuredOther) const;
    Selection Select(unsigned row, unsigned configured, bool declaredRandom, bool automatic,
                     unsigned slotAddress, unsigned taken) const;
    void Commit(unsigned row, unsigned hero) { ids_[row] = hero; }
    static unsigned Draw(unsigned seed, unsigned slotAddress, unsigned count);
    static unsigned DrawExcluding(unsigned seed, unsigned slotAddress, unsigned count, unsigned taken);
    static const char* const kComputerSlotFallbackRace;
    // Dow2 AI scripts require simulation/ai/personality/<race>/*.ai; vanilla/FS omit tau.
    static bool ComputerSlotRaceHasAiPersonality(const char* raceAlias);
    static const char* ResolveComputerSlotRace(const char* sourceRaceAlias);

    // Existing in-DLL synthetic tests can set up individual refusal cases.
    bool& CapturedForTest() { return captured_; }
    unsigned& GenerationForTest() { return generation_; }
    LssSessionStateV1& SnapshotForTest() { return snapshot_; }
    unsigned& ResolvedForTest(unsigned row) { return ids_[row]; }
    unsigned& SeedForTest() { return seed_; }
    bool& SeedReadForTest() { return seedRead_; }
    unsigned& RosterForTest() { return roster_; }
    bool& RosterReadForTest() { return rosterRead_; }

private:
    static unsigned Mix(unsigned seed, unsigned slotAddress);
    bool captured_;
    unsigned generation_;
    LssSessionStateV1 snapshot_;
    unsigned ids_[2];
    unsigned seed_, roster_;
    bool seedRead_, rosterRead_;
};

#endif
