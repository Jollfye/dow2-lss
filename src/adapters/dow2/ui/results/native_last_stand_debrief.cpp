#include "native_last_stand_debrief.h"

#include "../../../../bootstrap/verification/supported_game.h"
#include "../loading/native_host_profile_identity.h"
#include "../../runtime/game_image/native_memory_guard.h"
#include "../localization/native_localizer_import.h"
#include "../../runtime/game_image/verified_game_image.h"
#include "last_stand_results_windows.h"
#include <cstring>
#include <cwchar>

namespace lss::dow2 {
namespace {

using namespace native_memory;

constexpr unsigned kDebriefVtable = 0x00D0D524u;
constexpr unsigned kActivateSlot = kDebriefVtable + 0x10u;
constexpr unsigned kActivate = 0x006DA640u;
constexpr unsigned kGameState = 0x00F35A78u;
constexpr unsigned kGameInfoOffset = 0x118u;
constexpr unsigned kSeatOffset = 0x810u;
constexpr unsigned kSeatBytes = 0xA8u;
constexpr unsigned kSeatName = 0x04u;
constexpr unsigned kSeatHero = 0x1Cu;
constexpr unsigned kSeatIndex = 0x98u;
constexpr unsigned kSeatPlayerId = 0x9Cu;

constexpr unsigned kStatsOwner = 0x00F35680u;
constexpr unsigned kStatsLogger = 0x08u;
constexpr unsigned kStatsVtable = 0x00CCCBE4u;
constexpr unsigned kStatsVector = 0x20u;
constexpr unsigned kStatsRecordBytes = 0x2B0u;
constexpr unsigned kStatsName = 0x04u;
constexpr unsigned kStatsKills = 0x16Cu;
constexpr unsigned kStatsDeaths = 0x220u;
constexpr unsigned kStatsEarliestDeath = 0x25Cu;

constexpr unsigned kSquadBagKey = 0x00F01AA4u;
constexpr unsigned kPortraitRoot = 0x47Cu;
constexpr unsigned kPortraitLeaf = 0x278u;

constexpr unsigned kDebriefRows = 0x6Cu;
constexpr unsigned kDebriefRowBytes = 0x44u;
constexpr unsigned kWidgetVtable = 0x00CBB1B0u;
constexpr unsigned kImageVtable = 0x00CBB1ECu;
constexpr unsigned kTextVtable = 0x00CBB2E8u;
constexpr unsigned kVisibilityByte = 0x209u;
constexpr unsigned kVisibilitySlot = 0x34u;
constexpr unsigned kNotifyVisibility = 0x00285660u;
constexpr unsigned kSetText = 0x00288960u;
constexpr unsigned kSetImage = 0x00287B40u;
constexpr unsigned kTextFormatImport = 0x00B87490u;
constexpr int kNoDeathText = 9059841;

static_assert(sizeof(unsigned) == sizeof(void*) && sizeof(wchar_t) == 2u);

template<class Value>
bool Read(unsigned base, unsigned offset, Value* value) {
    if (!base || offset > UINT_MAX - base ||
        !RangeReadable(base + offset, sizeof(*value))) return false;
    std::memcpy(value, reinterpret_cast<const void*>(base + offset), sizeof(*value));
    return true;
}

template<size_t Size>
bool CodeMatches(unsigned image, unsigned rva, const unsigned char (&code)[Size]) {
    const unsigned address = image + rva;
    return PageExecutableInImage(address, image) && RangeReadable(address, Size) &&
        std::memcmp(reinterpret_cast<const void*>(address), code, Size) == 0;
}

bool IsVerifiedImage(unsigned image) {
    runtime::VerifiedGameImage verified = {};
    return image && image <= UINT_MAX - kGameState - sizeof(unsigned) &&
        runtime::GetVerifiedGameImage(&verified) && verified.image_base == image &&
        verified.module == GetModuleHandleW(nullptr) &&
        std::strcmp(verified.sha256, LSS_SUPPORTED_GAME_SHA256) == 0;
}

bool IsDebriefBinding(unsigned image, void* binding) {
    unsigned vtable = 0u;
    return Read(reinterpret_cast<unsigned>(binding), 0u, &vtable) && vtable == image + kDebriefVtable;
}

struct NativeVector {
    unsigned begin;
    unsigned end;
    unsigned capacity;
};

bool ReadStatRecords(unsigned image, NativeVector* records) {
    unsigned owner = 0u, logger = 0u, table = 0u;
    if (!Read(image, kStatsOwner, &owner) || !Read(owner, kStatsLogger, &logger) ||
        !Read(logger, 0u, &table) || table != image + kStatsVtable ||
        !Read(logger, kStatsVector, records)) return false;
    const auto& vector = *records;
    if (!vector.begin || vector.end <= vector.begin || vector.capacity < vector.end) return false;
    const unsigned span = vector.end - vector.begin;
    return span % kStatsRecordBytes == 0u && span / kStatsRecordBytes <= 16u &&
        RangeReadable(vector.begin, span);
}

unsigned FindStatRecord(const NativeVector& records, unsigned playerId) {
    unsigned match = 0u;
    for (unsigned row = records.begin; row < records.end; row += kStatsRecordBytes) {
        unsigned candidate = 0u;
        if (!Read(row, 0u, &candidate)) return 0u;
        if (candidate != playerId) continue;
        if (match) return 0u;
        match = row;
    }
    return match;
}

unsigned CurrentResultGameInfo(unsigned image) {
    unsigned state = 0u;
    if (!Read(image, kGameState, &state) || !state || state > UINT_MAX - kGameInfoOffset) return 0u;
    return state + kGameInfoOffset;
}

unsigned ReadResultSeats(unsigned image, unsigned expectedGameInfo, unsigned* count, bool* matchedGame) {
    struct SeatTable { unsigned first; unsigned count; };
    SeatTable table = {};
    const unsigned info = CurrentResultGameInfo(image);
    if (!info || (expectedGameInfo && info != expectedGameInfo)) return 0u;
    *matchedGame = expectedGameInfo && expectedGameInfo == info;
    if (!Read(info, kSeatOffset, &table) || !table.count || table.count > 8u ||
        !RangeReadable(table.first, table.count * kSeatBytes)) return 0u;
    *count = table.count;
    return table.first;
}

unsigned FindOpenResultSeat(unsigned seats, unsigned count, unsigned playerId, bool human) {
    if (!playerId || playerId == UINT_MAX) return 0u;
    unsigned match = 0u;
    for (unsigned index = 0u; index < count; ++index) {
        const unsigned seat = seats + index * kSeatBytes;
        unsigned id = 0u;
        if (!Read(seat, kSeatPlayerId, &id)) return 0u;
        if (id != playerId) continue;
        unsigned type = 0u, seatIndex = 0u;
        if (match || !Read(seat, 0u, &type) || !Read(seat, kSeatIndex, &seatIndex) || seatIndex != index)
            return 0u;
        const bool expectedType = human ? (type == 0u || type == 2u || type == 3u)
                                        : (type == 1u || type == 4u);
        if (!expectedType) return 0u;
        match = seat;
    }
    return match;
}

bool CopySeatName(unsigned seat, wchar_t (&name)[64]) {
    struct WideString { unsigned begin; unsigned end; unsigned capacity; };
    WideString text = {};
    if (!Read(seat, kSeatName, &text) || !text.begin || text.end <= text.begin ||
        text.capacity < text.end) return false;
    const unsigned bytes = text.end - text.begin;
    if (bytes >= sizeof(name) || bytes % sizeof(wchar_t) || !RangeReadable(text.begin, bytes))
        return false;
    std::memcpy(name, reinterpret_cast<const void*>(text.begin), bytes);
    name[bytes / sizeof(wchar_t)] = L'\0';
    return name[0] && std::wcslen(name) == bytes / sizeof(wchar_t);
}

bool CopyPortrait(unsigned image, unsigned pbg, char (&portrait)[256]) {
    struct BagTable { unsigned first; unsigned count; };
    struct BagEntry { unsigned key; unsigned value; };
    unsigned type = 0u, bag = 0u;
    unsigned char loaded = 0;
    BagTable table = {};
    if (!Read(pbg, 0x4Cu, &type) || type != 1u || !Read(pbg, 0x55u, &loaded) || !loaded ||
        !Read(pbg, 0x0Cu, &table) || !table.count || table.count > 128u ||
        !RangeReadable(table.first, table.count * sizeof(BagEntry))) return false;
    for (unsigned i = 0u; i < table.count; ++i) {
        BagEntry entry = {};
        if (!Read(table.first, i * sizeof(entry), &entry)) return false;
        if (entry.key != image + kSquadBagKey) continue;
        if (bag) return false;
        bag = entry.value;
    }

    char root[256], leaf[256];
    if (!Read(bag, kPortraitRoot, &root) || !Read(bag, kPortraitLeaf, &leaf) ||
        !std::memchr(root, '\0', sizeof(root)) || !std::memchr(leaf, '\0', sizeof(leaf)) ||
        !leaf[0]) return false;
    constexpr char directory[] = "portraits/";
    const size_t rootLength = std::strlen(root), leafLength = std::strlen(leaf);
    if (rootLength + sizeof(directory) + leafLength > sizeof(portrait)) return false;
    std::memcpy(portrait, root, rootLength);
    std::memcpy(portrait + rootLength, directory, sizeof(directory) - 1u);
    std::memcpy(portrait + rootLength + sizeof(directory) - 1u, leaf, leafLength + 1u);
    return true;
}

bool CopyRosterPortrait(const char* art, char (&portrait)[256]) {
    if (!art || !*art) return false;
    constexpr char root[] = "DATA:UI/Textures/";
    const size_t rootLength = sizeof(root) - 1u;
    const size_t artLength = std::strlen(art);
    if (rootLength + artLength >= sizeof(portrait)) return false;
    std::memcpy(portrait, root, rootLength);
    std::memcpy(portrait + rootLength, art, artLength + 1u);
    return true;
}

bool CaptureRow(unsigned image, unsigned seat, unsigned index, const LocalLastStandDebriefParty& party,
                const NativeVector& records, LastStandDebriefRow* row) {
    unsigned seatIndex = 0u, id = 0u, type = 0u;
    if (seat && !party.humanSeats &&
        (!Read(seat, 0u, &type) || (index == 0u ? type != 0u : (type != 1u && type != 3u && type != 4u)) ||
         !Read(seat, kSeatIndex, &seatIndex) || seatIndex != index)) return false;
    id = party.playerIds[index];
    if (seat && (!Read(seat, kSeatPlayerId, &id) ||
        (party.playerIds[index] && party.playerIds[index] != id))) return false;
    if (!id || id == UINT_MAX) return false;
    const unsigned record = FindStatRecord(records, id);
    if (!seat && !record) return false;
    row->playerId = id;
    row->hasStats = record && Read(record, kStatsKills, &row->kills) &&
        Read(record, kStatsDeaths, &row->deaths) && Read(record, kStatsEarliestDeath, &row->earliestDeath) &&
        row->kills >= 0 && row->deaths >= 0 && (!row->deaths || row->earliestDeath >= 0);
    if (!row->hasStats && !party.humanSeats && !party.playerIds[index]) return false;
    if (party.rosterPortraits[index]) {
        CopyRosterPortrait(party.rosterPortraits[index], row->portrait);
    } else {
        unsigned pbg = party.heroBlueprints[index], heroId = 0u;
        if (!pbg && party.useSeatHeroChoices && Read(seat, kSeatHero, &heroId))
            pbg = ReadNativeType7HeroPbg(image, heroId);
        CopyPortrait(image, pbg, row->portrait);
    }
    if (party.companionNames[index]) {
        lstrcpynW(row->name, party.companionNames[index], ARRAYSIZE(row->name));
    } else if (!CopySeatName(seat, row->name)) {
        if (!Read(record, kStatsName, &row->name) || !row->name[0] ||
            !std::wmemchr(row->name, L'\0', ARRAYSIZE(row->name))) return false;
    }
    return true;
}

struct CardWidgets {
    unsigned root;
    unsigned nameContainer;
    unsigned name;
    unsigned portrait;
    unsigned xp;
    unsigned xpText;
    unsigned level;
    unsigned levelUp[3];
    unsigned kills;
    unsigned deaths;
    unsigned earliestDeath;
};
static_assert(sizeof(CardWidgets) == 0x34u);

bool IsWidget(unsigned image, unsigned widget, unsigned expectedVtable) {
    unsigned vtable = 0u, visibility = 0u;
    return Read(widget, 0u, &vtable) && vtable == image + expectedVtable &&
        Read(vtable, kVisibilitySlot, &visibility) && visibility == image + kNotifyVisibility &&
        widget <= UINT_MAX - kVisibilityByte && PageWritable(widget + kVisibilityByte, 1u);
}

void SetVisible(unsigned image, unsigned widget, bool visible, bool force = false) {
    auto* value = reinterpret_cast<unsigned char*>(widget + kVisibilityByte);
    if (!force && *value == visible) return;
    *value = visible;
    using Notify = void (__thiscall *)(void*);
    reinterpret_cast<Notify>(image + kNotifyVisibility)(reinterpret_cast<void*>(widget));
}

void SetText(unsigned image, unsigned widget, const wchar_t* text) {
    const unsigned setter = image + kSetText;
    asm volatile("pushl %[text]\n\t"
                 "pushl %[widget]\n\t"
                 "movb $1, %%al\n\t"
                 "call *%[setter]"
                 : : [text] "r"(text), [widget] "r"(widget), [setter] "r"(setter)
                 : "eax", "ecx", "edx", "cc", "memory");
}

void SetPortrait(unsigned image, unsigned widget, const char* path) {
    const unsigned setter = image + kSetImage;
    asm volatile("pushl %[widget]\n\tcall *%[setter]"
                 : : "D"(path), [widget] "r"(widget), [setter] "r"(setter)
                 : "eax", "ecx", "edx", "cc", "memory");
}

using FormatNumber = NativeLocalizer::FormatNumber;
using FormatText = bool (__cdecl *)(wchar_t*, unsigned, int, ...);

bool ShowRow(unsigned image, const CardWidgets& card, const LastStandDebriefRow& row,
             FormatNumber number, FormatText text) {
    if (!IsWidget(image, card.name, kTextVtable) || !IsWidget(image, card.portrait, kImageVtable) ||
        !IsWidget(image, card.xp, kWidgetVtable) || !IsWidget(image, card.kills, kTextVtable) ||
        !IsWidget(image, card.deaths, kTextVtable) || !IsWidget(image, card.earliestDeath, kTextVtable))
        return false;
    wchar_t kills[32] = L"\u2014", deaths[32] = L"\u2014", first[32] = L"\u2014";
    if (row.hasStats &&
        (!number(kills, ARRAYSIZE(kills), row.kills) || !number(deaths, ARRAYSIZE(deaths), row.deaths) ||
         !(row.deaths ? number(first, ARRAYSIZE(first), row.earliestDeath) :
           text(first, ARRAYSIZE(first), kNoDeathText)))) return false;

    SetText(image, card.name, row.name);
    if (row.portrait[0]) SetPortrait(image, card.portrait, row.portrait);
    SetText(image, card.kills, kills);
    SetText(image, card.deaths, deaths);
    SetText(image, card.earliestDeath, first);
    SetVisible(image, card.xp, false);
    // The level-up art is outside the XP container in the opening frame.
    for (const unsigned effect : card.levelUp) {
        if (IsWidget(image, effect, kWidgetVtable) || IsWidget(image, effect, kTextVtable) ||
            IsWidget(image, effect, kImageVtable))
            SetVisible(image, effect, false, true);
    }
    SetVisible(image, card.root, true);
    return true;
}

unsigned debriefImage = 0u;
DWORD debriefThread = 0u;
ReadLocalLastStandDebriefParty readDebriefParty = nullptr;

unsigned __attribute__((force_align_arg_pointer)) __fastcall ActivateLocalDebrief(void* binding, void*) {
    const DWORD previousError = GetLastError();
    const unsigned image = debriefImage;
    LocalLastStandDebriefParty party = {};
    LastStandDebriefResult result = {}, completed = {};
    if (GetCurrentThreadId() == debriefThread && IsDebriefBinding(image, binding) &&
        readDebriefParty(image, &party, &completed)) {
        result = CaptureLocalLastStandDebrief(image, binding, party);
        CompleteLastStandDebriefRows(completed, &result);
    }
    SetLastError(previousError);
    using Activate = unsigned (__thiscall *)(void*);
    const unsigned reply = reinterpret_cast<Activate>(image + kActivate)(binding);
    const DWORD nativeError = GetLastError();
    if (result.observedSeats) ShowLocalLastStandDebrief(image, binding, result);
    SetLastError(nativeError);
    return reply;
}

} // namespace

unsigned CurrentLastStandDebriefGameInfo(unsigned image) {
    return IsVerifiedImage(image) ? CurrentResultGameInfo(image) : 0u;
}

LastStandDebriefResult CaptureLocalLastStandDebrief(
        unsigned image, void* binding, const LocalLastStandDebriefParty& party) {
    if (!IsDebriefBinding(image, binding)) return {};
    return CaptureLocalLastStandMatchRows(image, party);
}

LastStandDebriefResult CaptureLocalLastStandMatchRows(unsigned image, const LocalLastStandDebriefParty& party) {
    LastStandDebriefResult result = {};
    result.generation = party.generation;
    constexpr unsigned allSeats = (1u << kLastStandDebriefSeats) - 1u;
    if (!(party.occupiedSeats & 1u) || (party.occupiedSeats & ~allSeats) ||
        (party.humanSeats & ~party.occupiedSeats) ||
        !IsVerifiedImage(image)) return result;
    unsigned count = 0u;
    bool matchedGame = false;
    const unsigned seats = ReadResultSeats(image, party.gameInfo, &count, &matchedGame);
    NativeVector records = {};
    if (!seats && !matchedGame) return result;
    if (!ReadStatRecords(image, &records)) {
        if (!party.humanSeats && !party.playerIds[0]) return result;
        records = {};
    }
    result.occupiedSeats = party.occupiedSeats;
    for (unsigned index = 0u; index < kLastStandDebriefSeats; ++index) {
        const unsigned bit = 1u << index;
        if (!(party.occupiedSeats & bit)) continue;
        const unsigned seat = party.humanSeats && seats
            ? FindOpenResultSeat(seats, count, party.playerIds[index], (party.humanSeats & bit) != 0u)
            : (index < count ? seats + index * kSeatBytes : 0u);
        // The mission already bound these IDs to World_GetPlayerAt. A missing
        // OPEN setup seat does not invalidate its unique simulation stat row.
        if ((seat || (matchedGame && party.playerIds[index])) &&
            CaptureRow(image, seat, index, party, records, &result.rows[index]))
            result.observedSeats |= bit;
    }
    return result;
}

void CompleteLastStandDebriefRows(const LastStandDebriefResult& retained, LastStandDebriefResult* current) {
    if (!current || !retained.occupiedSeats || !retained.generation || retained.generation != current->generation)
        return;
    if (!current->occupiedSeats) current->occupiedSeats = retained.occupiedSeats;
    if (retained.occupiedSeats != current->occupiedSeats) return;
    for (unsigned i = 0u; i < kLastStandDebriefSeats; ++i) {
        const unsigned bit = 1u << i;
        if (!(retained.occupiedSeats & bit)) continue;
        const auto& saved = retained.rows[i];
        auto& row = current->rows[i];
        if (!saved.playerId || (row.playerId && row.playerId != saved.playerId)) continue;
        if (!(current->observedSeats & bit) && (retained.observedSeats & bit)) {
            row.playerId = saved.playerId;
            std::memcpy(row.name, saved.name, sizeof(row.name));
            current->observedSeats |= bit;
        }
        if (!row.hasStats && saved.hasStats) {
            row.playerId = saved.playerId;
            row.hasStats = true;
            row.kills = saved.kills;
            row.deaths = saved.deaths;
            row.earliestDeath = saved.earliestDeath;
        }
        if (!row.portrait[0]) std::memcpy(row.portrait, saved.portrait, sizeof(row.portrait));
    }
}

unsigned ShowLocalLastStandDebrief(unsigned image, void* binding, const LastStandDebriefResult& result) {
    if (!result.observedSeats || !IsVerifiedImage(image) || !IsDebriefBinding(image, binding) ||
        !CodeMatches(image, kSetText, kTextEntry) || !CodeMatches(image, kSetImage, kImageEntry) ||
        !CodeMatches(image, kNotifyVisibility, kVisibilityEntry)) return 0u;
    const HMODULE localizer = GetModuleHandleW(L"Localizer.dll");
    const auto number = reinterpret_cast<FormatNumber>(ReadNativeLocalizerImport(
        image, kLocalizerNumberFormatImport, localizer, NativeLocalizer::kNumberFormatExport));
    const auto text = reinterpret_cast<FormatText>(ReadNativeLocalizerImport(
        image, kTextFormatImport, localizer, "?FormatText@Localizer@@SA_NPA_WIHZZ"));
    if (!number || !text) return 0u;

    unsigned shown = 0u;
    for (unsigned index = 0u; index < kLastStandDebriefSeats; ++index) {
        const unsigned bit = 1u << index;
        CardWidgets card = {};
        if (!Read(reinterpret_cast<unsigned>(binding), kDebriefRows + index * kDebriefRowBytes, &card) ||
            !IsWidget(image, card.root, kWidgetVtable)) continue;
        if (!(result.occupiedSeats & bit)) SetVisible(image, card.root, false);
        if ((result.observedSeats & bit) && ShowRow(image, card, result.rows[index], number, text))
            shown |= bit;
    }
    return shown;
}

bool InstallLocalLastStandDebrief(unsigned image, ReadLocalLastStandDebriefParty readParty) {
    if (!readParty || !IsVerifiedImage(image) || !CodeMatches(image, kActivate, kActivateEntry))
        return false;
    unsigned entry = 0u;
    if (!Read(image, kActivateSlot, &entry)) return false;
    const auto bridge = reinterpret_cast<unsigned>(&ActivateLocalDebrief);
    if (entry == bridge) {
        return debriefImage == image && debriefThread == GetCurrentThreadId() && readDebriefParty == readParty;
    }
    if (debriefImage || entry != image + kActivate) return false;

    HMODULE runtime = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(&ActivateLocalDebrief), &runtime)) return false;
    auto* slot = reinterpret_cast<void* volatile*>(image + kActivateSlot);
    auto* location = const_cast<void**>(slot);
    const SIZE_T slotSize = sizeof(void*);
    DWORD protection = 0u, ignored = 0u;
    if (!VirtualProtect(location, slotSize, PAGE_READWRITE, &protection)) return false;
    debriefImage = image;
    debriefThread = GetCurrentThreadId();
    readDebriefParty = readParty;
    void* original = reinterpret_cast<void*>(entry);
    const bool exchanged = InterlockedCompareExchangePointer(slot, reinterpret_cast<void*>(bridge), original) == original;
    bool protectionRestored = VirtualProtect(location, slotSize, protection, &ignored) != 0;
    if (exchanged && protectionRestored) return true;
    if (exchanged) InterlockedCompareExchangePointer(slot, original, reinterpret_cast<void*>(bridge));
    if (!protectionRestored)
        protectionRestored = VirtualProtect(location, slotSize, protection, &ignored) != 0;
    unsigned current = 0u;
    if (protectionRestored && Read(image, kActivateSlot, &current) && current == entry) {
        debriefImage = 0u;
        debriefThread = 0u;
        readDebriefParty = nullptr;
    }
    return false;
}

} // namespace lss::dow2
