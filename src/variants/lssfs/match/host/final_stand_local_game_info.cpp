#include "final_stand_local_game_info.h"

#include "../../../../adapters/dow2/runtime/game_image/native_memory_guard.h"
#include "../../../../core/match/match_runtime.h"
#include <limits.h>
#include <string.h>
#include <wchar.h>

namespace lss::final_stand {
namespace {

using namespace dow2::native_memory;

constexpr unsigned kGameStateRva = 0x00F35A78u;
constexpr unsigned kGameActiveOffset = 0x114u;
constexpr unsigned kGameInfoOffset = 0x118u;
constexpr unsigned kStartRequestedOffset = 0xF90u;
constexpr unsigned kGameInfoScenarioKeyOffset = 0x2E4u;
constexpr unsigned kSlotTableOffset = 0x810u;
constexpr unsigned kGameInfoExtent = 0xE60u;
constexpr unsigned kLocalGameType = 0x20u;
constexpr unsigned kSlotBytes = 0xA8u;
constexpr unsigned kSlotDisplayNameOffset = 0x04u;
constexpr unsigned kRaceNameOffset = 0x10u;
constexpr unsigned kHeroChoiceOffset = 0x1Cu;
constexpr unsigned kRaceIdOffset = 0x28u;
constexpr unsigned kRaceDefaultsOffset = 0x30u;
constexpr unsigned kTeamOffset = 0x58u;
constexpr unsigned kSeatIndexOffset = 0x98u;
constexpr unsigned kPlayerIdOffset = 0x9Cu;
constexpr unsigned kReadyOffset = 0xA0u;
constexpr unsigned kLocalHumanType = 0u;
constexpr unsigned kLocalComputerType = 1u;
constexpr unsigned kDefenderSeats = 3u;
constexpr unsigned kUnknownRace = 0xFFu;

constexpr unsigned kCopyScenarioRva = 0x007A2AD0u;
constexpr unsigned kSetLocalScenarioRva = 0x0004CDCFu;
constexpr unsigned kSetLocalSeatsRva = 0x0004CC8Fu;
constexpr unsigned kClearGameInfoRva = 0x0001A84Du;
constexpr unsigned kFindRaceRva = 0x003A0210u;
constexpr unsigned kRaceRegistryRva = 0x00F35690u;
constexpr unsigned kReadRaceDefinitionRva = 0x00405A70u;
constexpr unsigned kCopyRaceNameRva = 0x00010078u;
constexpr unsigned kSetRaceDefaultsRva = 0x00412540u;
constexpr unsigned kReadLocalDisplayNameRva = 0x00141B30u;
constexpr unsigned kFreeLocalDisplayNameRva = 0x00137830u;
constexpr unsigned kAssignSeatDisplayNameRva = 0x00019E80u;
constexpr unsigned kValidateGameInfoRva = 0x0001A25Bu;
constexpr unsigned kValidateLocalSettingsRva = 0x0001B9DCu;
constexpr unsigned kFrontEndStartGameRva = 0x0005B9EBu;
constexpr unsigned kFrontEndStartRequestRva = 0x0005BA99u;

struct alignas(unsigned) ScenarioArgument {
    unsigned char storage[dow2::kNativeLastStandScenarioBytes];
};
static_assert(sizeof(ScenarioArgument) == dow2::kNativeLastStandScenarioBytes);

struct NativeSlotTable {
    unsigned begin;
    unsigned count;
    unsigned capacity;
};

struct NativeLocalDisplayName {
    const wchar_t* text;
    unsigned capacity;
    unsigned length;
};
static_assert(sizeof(NativeLocalDisplayName) == 0x0Cu);

template <unsigned Size>
bool MatchesRoutine(unsigned image, unsigned rva, const unsigned char (&bytes)[Size]) {
    if (!image || image > UINT_MAX - rva) return false;
    const unsigned address = image + rva;
    return PageExecutableInImage(address, image) && RangeReadable(address, Size) &&
        memcmp(reinterpret_cast<const void*>(address), bytes, Size) == 0;
}

bool LocalSetupAvailable(unsigned image) {
    constexpr unsigned char copy[] = {0x64, 0xA1, 0, 0, 0, 0, 0x6A, 0xFF};
    constexpr unsigned char setup[] = {0xE8, 0xFB, 0xE0, 0x95, 0, 0x83, 0xEC, 0x0C, 0x53, 0x56};
    constexpr unsigned char seats[] = {0x53, 0x55, 0x56, 0x57, 0x8B, 0xF8, 0x33, 0xF6};
    constexpr unsigned char clear[] = {0x55, 0x8B, 0xEC, 0x51, 0x53, 0x33, 0xDB, 0x8D, 0x4F, 0x04};
    return MatchesRoutine(image, kCopyScenarioRva, copy) && MatchesRoutine(image, kSetLocalScenarioRva + 5u, setup) &&
        MatchesRoutine(image, kSetLocalSeatsRva, seats) && MatchesRoutine(image, kClearGameInfoRva, clear);
}

unsigned CurrentGameState(unsigned image) {
    unsigned state = 0u;
    if (!image || image > UINT_MAX - kGameStateRva || !ReadU32(image + kGameStateRva, &state) || !state ||
        state > UINT_MAX - kStartRequestedOffset - sizeof(unsigned)) return 0u;
    return state;
}

unsigned CurrentGameInfo(unsigned image) {
    const unsigned state = CurrentGameState(image);
    unsigned startRequested = 0u;
    if (!state || !ReadU32(state + kStartRequestedOffset, &startRequested) ||
        startRequested || !PageWritable(state + kGameInfoOffset, kGameInfoExtent)) return 0u;
    return state + kGameInfoOffset;
}

const NativeSlotTable& SlotTable(unsigned info) {
    return *reinterpret_cast<const NativeSlotTable*>(info + kSlotTableOffset);
}

unsigned GameType(unsigned info) { return *reinterpret_cast<const unsigned*>(info); }

bool ReadLocalSlotTable(unsigned info, NativeSlotTable* table) {
    if (!RangeReadable(info, kSlotTableOffset + sizeof(NativeSlotTable)) ||
        GameType(info) != kLocalGameType) return false;
    *table = SlotTable(info);
    return table->count == kLocalLastStandSeats && table->capacity >= table->count &&
        RangeReadable(table->begin, table->count * kSlotBytes);
}

unsigned LocalCompanionSeat(unsigned info, unsigned index) {
    NativeSlotTable table;
    if (index == 0u || index >= kDefenderSeats || !ReadLocalSlotTable(info, &table)) return 0u;
    const unsigned address = table.begin + index * kSlotBytes;
    const auto* slot = reinterpret_cast<const unsigned*>(address);
    return slot[0] == kLocalComputerType && slot[kSeatIndexOffset / sizeof(unsigned)] == index &&
        slot[kTeamOffset / sizeof(unsigned)] == 0u ? address : 0u;
}

void SetLocalSeats(unsigned routine, unsigned info) {
    // The game takes GameInfo in EAX and the seat count on the stack, then pops the count.
    asm volatile("push %[count]\n\tcall *%[routine]"
        : "+a"(info) : [routine] "r"(routine), [count] "i"(kLocalLastStandSeats)
        : "ecx", "edx", "cc", "memory");
}

void ClearGameInfo(unsigned routine, unsigned info) {
    // The game's clear routine borrows the GameInfo in EDI.
    asm volatile("call *%[routine]"
        : : "D"(info), [routine] "r"(routine) : "eax", "ecx", "edx", "cc", "memory");
}

struct RetainedLocalGameInfo {
    unsigned image;
    DWORD thread;
    NativeLocalScenarioInfo scenario;
    unsigned firstSeat;
    bool observedDebrief;
};

RetainedLocalGameInfo retainedLocalGame = {};

bool MatchesRetainedLocalGame(unsigned image, unsigned info) {
    const auto& retained = retainedLocalGame;
    NativeSlotTable seats;
    if (retained.image != image || retained.thread != GetCurrentThreadId() ||
        retained.scenario.gameInfo != info ||
        !ReadLocalSlotTable(info, &seats) || seats.begin != retained.firstSeat) return false;

    // Native teardown clears the scenario key before releasing the slot table.
    // A populated key must still name the retained local session.
    const unsigned keyAddress = info + kGameInfoScenarioKeyOffset;
    if (!RangeReadable(keyAddress, sizeof(retained.scenario.key))) return false;
    const auto* key = reinterpret_cast<const char*>(keyAddress);
    return !key[0] || strncmp(key, retained.scenario.key, sizeof(retained.scenario.key)) == 0;
}

bool ClearRetainedLocalGame(unsigned image, unsigned info) {
    if (!MatchesRetainedLocalGame(image, info)) return false;
    ClearGameInfo(image + kClearGameInfoRva, info);
    return !GameType(info) && !SlotTable(info).count;
}

bool LocalRaceAvailable(unsigned image) {
    constexpr unsigned char find[] = {0x55, 0x8B, 0x6C, 0x24, 0x0C, 0x56, 0x57, 0x6A, 0x04};
    constexpr unsigned char definition[] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8, 0x6A, 0xFF};
    constexpr unsigned char name[] = {0x8B, 0xC1, 0x56, 0x8D, 0x70, 0x01};
    constexpr unsigned char defaults[] = {0x53, 0x8B, 0x5C, 0x24, 0x08, 0x56, 0x8B, 0xF0};
    return MatchesRoutine(image, kFindRaceRva + 7u, find) &&
        MatchesRoutine(image, kReadRaceDefinitionRva, definition) &&
        MatchesRoutine(image, kCopyRaceNameRva, name) && MatchesRoutine(image, kSetRaceDefaultsRva, defaults);
}

void SetRaceDefaults(unsigned routine, unsigned definition, unsigned settings) {
    // SetPlayerRace passes the race definition in EAX and the slot's settings on the stack.
    asm volatile("push %[settings]\n\tcall *%[routine]"
        : "+a"(definition) : [routine] "r"(routine), [settings] "r"(settings)
        : "ecx", "edx", "cc", "memory");
}

bool AssignLocalSeatDisplayName(unsigned image, unsigned seat, const wchar_t* text) {
    constexpr unsigned char assign[] = {
        0x8B, 0x4C, 0x24, 0x04, 0x8D, 0x04, 0x46, 0x50, 0x8B, 0xC6,
        0xE8, 0x03, 0x00, 0x00, 0x00, 0xC2, 0x04, 0x00
    };
    const unsigned destination = seat + kSlotDisplayNameOffset;
    if (!PageWritable(destination, sizeof(NativeLocalDisplayName)) ||
        !MatchesRoutine(image, kAssignSeatDisplayNameRva + 7u, assign)) return false;

    // The native seat copy takes its source in ESI and owns the new string.
    const unsigned copy = image + kAssignSeatDisplayNameRva;
    asm volatile("push %[destination]\n\tcall *%[copy]"
        : : "S"(text), [destination] "r"(destination), [copy] "r"(copy)
        : "eax", "ecx", "edx", "cc", "memory");
    return true;
}

void ApplyLocalHostDisplayName(unsigned image, unsigned seat) {
    // The native local player reads the Steam persona as UTF-16 (caller
    // 0x0055F083) and frees the temporary when its capacity is nonzero.
    constexpr unsigned char read[] = {0x83, 0xEC, 0x1C, 0x53, 0x55, 0x8B, 0x6C, 0x24, 0x34};
    constexpr unsigned char release[] = {0x51, 0x85, 0xF6, 0x74, 0x63};
    if (!MatchesRoutine(image, kReadLocalDisplayNameRva + 0x15u, read) ||
        !MatchesRoutine(image, kFreeLocalDisplayNameRva + 0x15u, release)) return;

    using ReadName = NativeLocalDisplayName* (__stdcall *)(NativeLocalDisplayName*);
    NativeLocalDisplayName name{};
    const auto* result = reinterpret_cast<ReadName>(image + kReadLocalDisplayNameRva)(&name);
    if (result == &name && name.length && name.length < name.capacity &&
        name.length < UINT_MAX / sizeof(wchar_t) &&
        RangeReadable(reinterpret_cast<unsigned>(name.text), (name.length + 1u) * sizeof(wchar_t)) &&
        name.text[0] && name.text[name.length] == L'\0') {
        AssignLocalSeatDisplayName(image, seat, name.text);
    }
    if (name.capacity) {
        const unsigned freeName = image + kFreeLocalDisplayNameRva;
        asm volatile("call *%[freeName]" : : "S"(name.text), [freeName] "r"(freeName)
            : "eax", "ecx", "edx", "cc", "memory");
    }
}

} // namespace

bool ReadCurrentLocalScenarioInfo(unsigned imageBase, NativeLocalScenarioInfo* scenario) {
    if (!scenario) return false;
    *scenario = {};
    const unsigned state = CurrentGameState(imageBase);
    const unsigned info = state + kGameInfoOffset;
    unsigned type = 0u;
    if (!state || !ReadU32(info, &type) || type != kLocalGameType ||
        !RangeReadable(info + kGameInfoScenarioKeyOffset, sizeof(scenario->key))) return false;
    const auto* key = reinterpret_cast<const char*>(info + kGameInfoScenarioKeyOffset);
    const auto* end = static_cast<const char*>(memchr(key, '\0', sizeof(scenario->key)));
    if (!end || end == key) return false;
    memcpy(scenario->key, key, end - key + 1u);
    scenario->gameInfo = info;
    return true;
}

bool ReadCurrentAnyScenarioInfo(unsigned imageBase, NativeLocalScenarioInfo* scenario) {
    if (!scenario) return false;
    *scenario = {};
    const unsigned state = CurrentGameState(imageBase);
    const unsigned info = state + kGameInfoOffset;
    unsigned type = 0u;
    if (!state || !ReadU32(info, &type) || type == 0u ||
        !RangeReadable(info + kGameInfoScenarioKeyOffset, sizeof(scenario->key))) return false;
    const auto* key = reinterpret_cast<const char*>(info + kGameInfoScenarioKeyOffset);
    const auto* end = static_cast<const char*>(memchr(key, '\0', sizeof(scenario->key)));
    if (!end || end == key) return false;
    memcpy(scenario->key, key, end - key + 1u);
    scenario->gameInfo = info;
    return true;
}

void RememberLocalDebriefGameInfo(unsigned image, const NativeLocalScenarioInfo& scenario) {
    NativeSlotTable seats;
    if (ReadLocalSlotTable(scenario.gameInfo, &seats))
        retainedLocalGame = {image, GetCurrentThreadId(), scenario, seats.begin, true};
}

bool IsRetainedLocalDebriefGameInfo(unsigned image, const NativeLocalScenarioInfo& scenario) {
    const unsigned info = CurrentGameInfo(image);
    return retainedLocalGame.observedDebrief && info && info == scenario.gameInfo &&
        MatchesRetainedLocalGame(image, info) && strcmp(retainedLocalGame.scenario.key, scenario.key) == 0;
}

unsigned ReadLocalHostLoadingSeat(unsigned gameInfo) {
    NativeSlotTable table;
    if (!ReadLocalSlotTable(gameInfo, &table)) return 0u;
    const auto* slot = reinterpret_cast<const unsigned*>(table.begin);
    return slot[0] == kLocalHumanType && slot[kSeatIndexOffset / sizeof(unsigned)] == 0u &&
        slot[kTeamOffset / sizeof(unsigned)] == 0u ? table.begin : 0u;
}

unsigned ReadNamedLocalCompanionSeat(unsigned gameInfo, unsigned index, const wchar_t* name) {
    const unsigned address = LocalCompanionSeat(gameInfo, index);
    if (!address || !name || !name[0]) return 0u;
    const unsigned bytes = static_cast<unsigned>((wcslen(name) + 1u) * sizeof(wchar_t));
    unsigned text = 0u;
    return ReadU32(address + kSlotDisplayNameOffset, &text) && RangeReadable(text, bytes) &&
        memcmp(reinterpret_cast<const void*>(text), name, bytes) == 0 ? address : 0u;
}

unsigned ReadOpenLoadingSeat(unsigned gameInfo, unsigned index, bool companion) {
    if (index >= kDefenderSeats ||
        !RangeReadable(gameInfo, kSlotTableOffset + sizeof(NativeSlotTable)) ||
        GameType(gameInfo) == 0u) return 0u;
    const NativeSlotTable table = SlotTable(gameInfo);
    if (table.count != kLocalLastStandSeats || table.capacity < table.count ||
        !RangeReadable(table.begin, table.count * kSlotBytes)) return 0u;
    const unsigned address = table.begin + index * kSlotBytes;
    const auto* slot = reinterpret_cast<const unsigned*>(address);
    const unsigned type = slot[0];
    const bool expectedType = companion ? (type == kLocalComputerType || type == 4u)
                                        : (type == kLocalHumanType || type == 2u || type == 3u);
    return expectedType &&
        slot[kSeatIndexOffset / sizeof(unsigned)] == index &&
        slot[kTeamOffset / sizeof(unsigned)] <= 1u ? address : 0u;
}

LocalGameInfoDraft::~LocalGameInfoDraft() { Cancel(); }

bool LocalGameInfoDraft::Prepare(unsigned imageBase, const dow2::NativeLastStandScenario* scenario) {
    if (info_ || !LocalSetupAvailable(imageBase) ||
        !RangeReadable(reinterpret_cast<unsigned>(scenario), sizeof(ScenarioArgument))) return false;
    const unsigned info = CurrentGameInfo(imageBase);
    unsigned gameActive = 0u;
    if (!info || !ReadU32(info - kGameInfoOffset + kGameActiveOffset, &gameActive) || gameActive)
        return false;
    // Local teardown can retain the previous scenario and seats at the same
    // address. Release that exact local game through the native reset.
    if ((GameType(info) || SlotTable(info).count) && !ClearRetainedLocalGame(imageBase, info))
        return false;
    retainedLocalGame = {};

    image_ = imageBase;
    info_ = info;
    ownerThread_ = GetCurrentThreadId();

    using CopyScenario = void* (__stdcall *)(void*, const dow2::NativeLastStandScenario*);
    using SetLocalScenario = void (__thiscall *)(void*, ScenarioArgument, unsigned);
    ScenarioArgument argument;
    reinterpret_cast<CopyScenario>(image_ + kCopyScenarioRva)(&argument, scenario);
    *reinterpret_cast<unsigned*>(info_) = kLocalGameType;
    // The native setter owns the by-value copy and destroys its members.
    reinterpret_cast<SetLocalScenario>(image_ + kSetLocalScenarioRva)(
        reinterpret_cast<void*>(info_), argument, kLocalLastStandSeats);
    if (OwnsCurrentGameInfo() && SlotTable(info_).count == kLocalLastStandSeats) {
        SetLocalSeats(image_ + kSetLocalSeatsRva, info_);
        NativeLocalSeat seats[kLocalLastStandSeats];
        if (ReadSeats(seats)) return true;
    }
    Cancel();
    return false;
}

bool LocalGameInfoDraft::OwnsCurrentGameInfo() const {
    return info_ && ownerThread_ == GetCurrentThreadId() && CurrentGameInfo(image_) == info_ &&
        GameType(info_) == kLocalGameType;
}

bool LocalGameInfoDraft::ReadSeats(NativeLocalSeat (&seats)[kLocalLastStandSeats]) const {
    if (!OwnsCurrentGameInfo()) return false;
    NativeSlotTable table;
    if (!ReadLocalSlotTable(info_, &table)) return false;

    for (unsigned index = 0; index < table.count; ++index) {
        const auto* slot = reinterpret_cast<const unsigned*>(table.begin + index * kSlotBytes);
        if (slot[0] != (index == 0 ? kLocalHumanType : kLocalComputerType) ||
            slot[kSeatIndexOffset / sizeof(unsigned)] != index) return false;
        const auto* bytes = reinterpret_cast<const unsigned char*>(slot);
        seats[index] = {index, slot[kPlayerIdOffset / sizeof(unsigned)], slot[0] == kLocalHumanType,
                        slot[kTeamOffset / sizeof(unsigned)], slot[kRaceIdOffset / sizeof(unsigned)],
                        slot[kHeroChoiceOffset / sizeof(unsigned)], bytes[kReadyOffset] != 0u};
    }
    return true;
}

bool LocalGameInfoDraft::ConfigureHost(const char* raceAlias, unsigned heroChoice) {
    NativeLocalSeat seats[kLocalLastStandSeats];
    if (configured_ || !ReadSeats(seats) || !raceAlias || !raceAlias[0] || heroChoice >= kUnknownRace ||
        !LocalRaceAvailable(image_)) return false;

    unsigned registry = 0u;
    if (image_ > UINT_MAX - kRaceRegistryRva || !ReadU32(image_ + kRaceRegistryRva, &registry) ||
        !RangeReadable(registry, 0x48u)) return false;
    using FindRace = unsigned char (__stdcall *)(const char*);
    using ReadDefinition = unsigned (__thiscall *)(void*, unsigned);
    using CopyName = void (__thiscall *)(const char*, void*);
    const unsigned race = reinterpret_cast<FindRace>(image_ + kFindRaceRva)(raceAlias);
    if (race == kUnknownRace) return false;
    const unsigned definition = reinterpret_cast<ReadDefinition>(image_ + kReadRaceDefinitionRva)(
        reinterpret_cast<void*>(registry), race);
    if (!RangeReadable(definition, 0x118u)) return false;

    const char* const computerRaceAlias = MatchRuntime::ResolveComputerSlotRace(raceAlias);
    unsigned computerRace = race;
    unsigned computerDefinition = definition;
    if (strcmp(computerRaceAlias, raceAlias) != 0) {
        computerRace = reinterpret_cast<FindRace>(image_ + kFindRaceRva)(computerRaceAlias);
        if (computerRace == kUnknownRace) return false;
        computerDefinition = reinterpret_cast<ReadDefinition>(image_ + kReadRaceDefinitionRva)(
            reinterpret_cast<void*>(registry), computerRace);
        if (!RangeReadable(computerDefinition, 0x118u)) return false;
    }

    const auto table = SlotTable(info_);
    if (!PageWritable(table.begin, table.count * kSlotBytes) || seats[0].ready) return false;
    for (unsigned index = 0u; index < table.count; ++index) {
        const unsigned address = table.begin + index * kSlotBytes;
        auto* slot = reinterpret_cast<unsigned*>(address);
        const char* const seatRaceAlias = (index == 0u) ? raceAlias : computerRaceAlias;
        const unsigned seatRace = (index == 0u) ? race : computerRace;
        const unsigned seatDefinition = (index == 0u) ? definition : computerDefinition;
        reinterpret_cast<CopyName>(image_ + kCopyRaceNameRva)(seatRaceAlias,
            reinterpret_cast<void*>(address + kRaceNameOffset));
        slot[kRaceIdOffset / sizeof(unsigned)] = seatRace;
        SetRaceDefaults(image_ + kSetRaceDefaultsRva, seatDefinition, address + kRaceDefaultsOffset);
        slot[kTeamOffset / sizeof(unsigned)] = index < kDefenderSeats ? 0u : 1u;
    }
    auto* host = reinterpret_cast<unsigned char*>(table.begin);
    ApplyLocalHostDisplayName(image_, table.begin);
    *reinterpret_cast<unsigned*>(host + kHeroChoiceOffset) = heroChoice;
    host[kReadyOffset] = 1u;
    configured_ = true;
    return true;
}

unsigned LocalGameInfoDraft::ConfigureCompanionName(unsigned index, const wchar_t* name) {
    if (!configured_ || !name || !name[0] || !OwnsCurrentGameInfo()) return 0u;
    const unsigned seat = LocalCompanionSeat(info_, index);
    if (!seat || !AssignLocalSeatDisplayName(image_, seat, name)) return 0u;
    return ReadNamedLocalCompanionSeat(info_, index, name);
}

bool LocalGameInfoDraft::Validate() const {
    constexpr unsigned char validate[] = {0x55, 0x8B, 0xEC, 0x8D, 0x45, 0x0C, 0x50};
    constexpr unsigned char settings[] = {0x55, 0x8B, 0xEC, 0x51, 0x53, 0x8B, 0x5D, 0x08};
    if (!configured_ || !OwnsCurrentGameInfo() ||
        !MatchesRoutine(image_, kValidateGameInfoRva, validate) ||
        !MatchesRoutine(image_, kValidateLocalSettingsRva, settings)) return false;

    using ValidateInfo = unsigned char (__stdcall *)(unsigned, unsigned);
    using ValidateSettings = unsigned char (__stdcall *)(unsigned, unsigned*);
    unsigned error = 0u;
    return reinterpret_cast<ValidateInfo>(image_ + kValidateGameInfoRva)(info_, 1u) &&
        reinterpret_cast<ValidateSettings>(image_ + kValidateLocalSettingsRva)(info_, &error) &&
        OwnsCurrentGameInfo();
}

bool LocalGameInfoDraft::RequestStart() {
    constexpr unsigned char startGame[] = {0x55, 0x8B, 0xEC, 0x51, 0x51, 0x83, 0x7D, 0x08, 0x00};
    constexpr unsigned char startRequest[] = {
        0xC7, 0x80, 0x90, 0x0F, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0xB0, 0x01,
        0x5F, 0x5E, 0x5B, 0xC9, 0xC2, 0x04, 0x00
    };
    NativeLocalSeat seats[kLocalLastStandSeats];
    if (!ReadSeats(seats) || !seats[0].ready ||
        !MatchesRoutine(image_, kFrontEndStartGameRva, startGame) ||
        !MatchesRoutine(image_, kFrontEndStartRequestRva, startRequest) || !Validate()) return false;

    const unsigned request = info_ - kGameInfoOffset + kStartRequestedOffset;
    NativeLocalScenarioInfo scenario;
    NativeSlotTable table;
    if (!PageWritable(request, sizeof(unsigned)) ||
        !ReadCurrentLocalScenarioInfo(image_, &scenario) || scenario.gameInfo != info_ ||
        !ReadLocalSlotTable(info_, &table)) return false;

    // ScaleformFrontEnd::StartGame takes a single optional save path and reads
    // its GameInfo from the current game state. Null starts the prepared scenario.
    using StartGame = unsigned char (__stdcall *)(const char*);
    if (!reinterpret_cast<StartGame>(image_ + kFrontEndStartGameRva)(nullptr)) return false;

    retainedLocalGame = {image_, ownerThread_, scenario, table.begin, false};
    info_ = 0u;
    configured_ = false;
    return true;
}

bool LocalGameInfoDraft::Cancel() {
    if (!info_) return true;
    if (!OwnsCurrentGameInfo()) return false;
    ClearGameInfo(image_ + kClearGameInfoRva, info_);
    if (GameType(info_) || SlotTable(info_).count) return false;
    info_ = 0u;
    configured_ = false;
    return true;
}

} // namespace lss::final_stand
