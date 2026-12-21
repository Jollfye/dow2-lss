#include "native_last_stand_lobby.h"

#include "../../../runtime/game_image/native_memory_guard.h"
#include "../../../runtime/game_image/native_last_stand_manager.h"
#include "../start/local_match_map_selection.h"
#include "../../hero_selection/callbacks/native_hero_movie_callbacks.h"
#include <limits.h>
#include <string.h>

namespace lss::dow2 {
namespace {

using native_memory::ReadNativeWord;

constexpr unsigned kMapSelectionIndexOffset = 0x58u;
constexpr unsigned kMapVectorBeginOffset = 0xB8u;
constexpr unsigned kMapEntryStride = kNativeLastStandScenarioBytes;
constexpr unsigned kMapKeyOffset = 0x280u;
constexpr unsigned kScenarioCatalogueRva = 0x00F357A0u;
constexpr unsigned kLastStandScenarioVectorOffset = 0x30u;
constexpr unsigned kFrontEndRegistryRva = 0x00F35088u;
constexpr unsigned kFrontEndRootKeyRva = 0x00EBB7CCu;
constexpr unsigned kGetFrontEndRootRva = 0x0005A3FEu;
constexpr unsigned kFrontEndRootVtableRva = 0x00C90FE4u;
constexpr unsigned kFrontEndVisibilityMethodRva = 0x00053203u;
constexpr unsigned kSetFormVisibleRva = 0x00282730u;
constexpr unsigned kFormVisibilityOffset = 0x1Cu;

unsigned MapSelectionAddress(unsigned image) {
    unsigned manager = 0u;
    if (!image || image > UINT_MAX - kLastStandManagerRva - sizeof(unsigned) ||
        !ReadNativeWord(image + kLastStandManagerRva, &manager) || !manager ||
        manager > UINT_MAX - kMapSelectionIndexOffset - sizeof(unsigned)) return 0u;
    return manager + kMapSelectionIndexOffset;
}

template <size_t Size>
bool LobbyNativeCodeMatches(unsigned image, unsigned entry, const unsigned char (&bytes)[Size]) {
    return native_memory::PageExecutableInImage(entry, image) &&
        native_memory::RangeReadable(entry, Size) &&
        memcmp(reinterpret_cast<const void*>(entry), bytes, Size) == 0;
}

bool CanSetCompanionLobbyVisibility(unsigned image, unsigned root) {
    const unsigned registrySlot = image + kFrontEndRegistryRva;
    const unsigned keySlot = image + kFrontEndRootKeyRva;
    const unsigned lookup = image + kGetFrontEndRootRva;
    const unsigned vtable = image + kFrontEndRootVtableRva;
    unsigned registry = 0u, key = 0u, rootKey = 0u, rootVtable = 0u, method = 0u;
    if (!root || root > UINT_MAX - kFormVisibilityOffset - 1u ||
        !ReadNativeWord(registrySlot, &registry) || !registry || registry > UINT_MAX - 0x46u ||
        !native_memory::PageWritable(registry + 0x44u, 1u) ||
        !ReadNativeWord(keySlot, &key) || key > 0x10000u ||
        !ReadNativeWord(root + 8u, &rootKey) || rootKey != key ||
        !ReadNativeWord(root, &rootVtable) || rootVtable != vtable ||
        !ReadNativeWord(vtable + 0x20u, &method) || method != image + kFrontEndVisibilityMethodRva ||
        !native_memory::PageWritable(root + kFormVisibilityOffset, 1u)) return false;

    unsigned char rootLookup[] = {
        0x8B, 0x0D, 0, 0, 0, 0, 0x57, 0x8B, 0x3D, 0, 0, 0, 0,
        0xE8, 0x10, 0x5D, 0x22, 0, 0x5F, 0xC3
    };
    memcpy(rootLookup + 2u, &registrySlot, sizeof(registrySlot));
    memcpy(rootLookup + 9u, &keySlot, sizeof(keySlot));
    unsigned char setter[] = {
        0x38, 0x46, 0x1C, 0x74, 0x20, 0x84, 0xC0, 0x88, 0x46, 0x1C, 0x74, 0x10, 0x8B, 0xCE,
        0xE8, 0x2D, 0xF9, 0xFF, 0xFF, 0xA1, 0, 0, 0, 0, 0xC6, 0x40, 0x44, 0x01,
        0x8B, 0x16, 0x8B, 0x42, 0x20, 0x8B, 0xCE, 0xFF, 0xE0, 0xC3
    };
    memcpy(setter + 20u, &registrySlot, sizeof(registrySlot));
    constexpr unsigned char notify[] = {
        0x53, 0x56, 0x57, 0x8B, 0xF9, 0x8B, 0x77, 0x34, 0x8B, 0x5F, 0x38, 0xEB, 0x0F,
        0x0F, 0xB6, 0x57, 0x1C, 0x8B, 0x0E, 0x8B, 0x01, 0x52, 0xFF, 0x50, 0x10, 0x83, 0xC6,
        0x04, 0x3B, 0xF3, 0x75, 0xED, 0x5F, 0x5E, 0x5B, 0xC3
    };
    if (!LobbyNativeCodeMatches(image, lookup, rootLookup) ||
        !LobbyNativeCodeMatches(image, image + kSetFormVisibleRva, setter) ||
        !LobbyNativeCodeMatches(image, method, notify)) return false;
    using ReadRoot = unsigned (__cdecl *)();
    return reinterpret_cast<ReadRoot>(lookup)() == root;
}

bool InvokeMovie(unsigned imageBase, void* form, const char* receiver, NativeLastStandMovieValue* result,
                 const NativeLastStandMovieValue* args, unsigned count) {
    constexpr unsigned rva = 0x0005DB6Cu;
    constexpr unsigned char prologue[] = {0xB8, 0x59, 0x70, 0xEF, 0x00, 0xE8, 0x5E, 0xD3, 0x94, 0x00};
    if (!imageBase || imageBase > UINT_MAX - rva - sizeof(prologue)) return false;
    const unsigned entry = imageBase + rva;
    if (!native_memory::PageExecutableInImage(entry, imageBase) ||
        !native_memory::PageCovers(entry, sizeof(prologue)) ||
        memcmp(reinterpret_cast<const void*>(entry), prologue, sizeof(prologue)) != 0) return false;
    using Invoke = unsigned char (__thiscall *)(void*, const char*, NativeLastStandMovieValue*,
                                                 const NativeLastStandMovieValue*, unsigned);
    return reinterpret_cast<Invoke>(entry)(form, receiver, result, args, count) != 0;
}

} // namespace

NativeLastStandMovieValue NativeLastStandMovieValue::Number(double number) {
    NativeLastStandMovieValue result = {Type::Number, 0u, {}};
    result.value.number = number;
    return result;
}

NativeLastStandMovieValue NativeLastStandMovieValue::Text(const char* text) {
    NativeLastStandMovieValue result = {Type::String, 0u, {}};
    result.value.text = text;
    return result;
}

NativeLastStandMovieValue NativeLastStandMovieValue::Text(const wchar_t* text) {
    NativeLastStandMovieValue result = {Type::WideString, 0u, {}};
    result.value.wideText = text;
    return result;
}

NativeLastStandMovieValue NativeLastStandMovieValue::Boolean(bool enabled) {
    NativeLastStandMovieValue result = {Type::Boolean, 0u, {}};
    result.value.bits = enabled;
    return result;
}

bool InvokeNativeLastStandLobbyMovie(unsigned imageBase, const NativeLastStandLobbyMovie& view,
                                    const char* receiver, const NativeLastStandMovieValue* args, unsigned count) {
    NativeLastStandLobbyMovie current = {};
    return ReadCurrentNativeLastStandLobbyMovie(imageBase, &current) && current == view &&
        InvokeMovie(imageBase, current.form, receiver, nullptr, args, count);
}

bool InvokeNativeLastStandLobbyMovieResult(unsigned imageBase, const NativeLastStandLobbyMovie& view,
                                          const char* receiver, const NativeLastStandMovieValue* args,
                                          unsigned count, NativeLastStandMovieValue* result) {
    NativeLastStandLobbyMovie current = {};
    if (!ReadCurrentNativeLastStandLobbyMovie(imageBase, &current) || current != view) return false;
    if (result) *result = {};
    return InvokeMovie(imageBase, current.form, receiver, result, args, count);
}

bool InvokeNativeLastStandPartyMovie(unsigned imageBase, unsigned form, const char* receiver,
                                    const NativeLastStandMovieValue* args, unsigned count) {
    if (!form || ReadCurrentNativeLastStandPartyForm(imageBase) != form) return false;
    NativeLastStandMovieValue result = {};
    return InvokeMovie(imageBase, reinterpret_cast<void*>(form), receiver, &result, args, count) &&
        result.type == NativeLastStandMovieValue::Type::Boolean && result.value.bits != 0u;
}

bool InvokeNativeLastStandPartyMovieVoid(unsigned imageBase, unsigned form, const char* receiver,
                                       const NativeLastStandMovieValue* args, unsigned count) {
    if (!form || ReadCurrentNativeLastStandPartyForm(imageBase) != form) return false;
    return InvokeMovie(imageBase, reinterpret_cast<void*>(form), receiver, nullptr, args, count);
}

bool ReadNativeLastStandLobbyDropDownSelection(unsigned imageBase, const NativeLastStandLobbyMovie& view,
                                               unsigned controlIndex, int* selection) {
    if (!selection) return false;
    *selection = -1;
    const NativeLastStandMovieValue args[] = {NativeLastStandMovieValue::Number(controlIndex)};
    NativeLastStandMovieValue result = {};
    if (!InvokeNativeLastStandLobbyMovieResult(imageBase, view, "Receive_GetDropDownSelection",
                                               args, 1u, &result))
        return false;
    if (result.type != NativeLastStandMovieValue::Type::Number) return false;
    const double value = result.value.number;
    if (!(value >= -1.0 && value <= 1024.0)) return false;
    const int rounded = static_cast<int>(value);
    if (static_cast<double>(rounded) != value) return false;
    *selection = rounded;
    return true;
}

bool SetNativeLastStandCompanionLobbyVisible(unsigned image, DWORD uiThread,
                                            const NativeLastStandLobbyMovie& owner, bool visible) {
    static bool changing = false;
    NativeLastStandLobbyMovie current = {};
    if (!image || image > UINT_MAX - kFrontEndRegistryRva - sizeof(unsigned) ||
        image != reinterpret_cast<unsigned>(GetModuleHandleW(nullptr)) ||
        !uiThread || uiThread != GetCurrentThreadId() || changing ||
        !ReadCurrentNativeLastStandLobbyMovie(image, &current) || current != owner ||
        !CanSetCompanionLobbyVisibility(image, owner.movie)) return false;

    // Stock Change Wargear passes the lobby's root in ESI. Stock inventory
    // Ready and Back resolve that same registered root before showing it.
    const unsigned visibility = owner.movie + kFormVisibilityOffset;
    const unsigned char desired = visible ? 1u : 0u;
    unsigned char before = 0u;
    if (!native_memory::ReadU8(visibility, &before) || before > 1u) return false;
    if (before == desired) return true;

    const unsigned entry = image + kSetFormVisibleRva;
    unsigned argument = desired;
    unsigned root = owner.movie;
    changing = true;
    __asm__ __volatile__("call *%[entry]" : "+a"(argument), "+S"(root)
        : [entry] "m"(entry) : "ecx", "edx", "memory", "cc");
    changing = false;

    unsigned char after = 0u;
    return ReadCurrentNativeLastStandLobbyMovie(image, &current) && current == owner &&
        native_memory::ReadU8(visibility, &after) && after == desired;
}

bool InvokeNativeHeroMovie(unsigned imageBase, const NativeHeroMovieView& view,
                           const char* receiver, const NativeLastStandMovieValue* args, unsigned count) {
    NativeHeroMovieView current;
    if (!ReadCurrentNativeHeroSelection(imageBase, &current) || !(current == view)) return false;
    NativeLastStandMovieValue result = {};
    return InvokeMovie(imageBase, current.panel, receiver, &result, args, count) &&
        result.type == NativeLastStandMovieValue::Type::Boolean && result.value.bits != 0u &&
        ReadCurrentNativeHeroSelection(imageBase, &current) && current == view;
}

bool IsNativeLastStandMapForm(unsigned form, unsigned expectedVtable) {
    constexpr unsigned bytes = kLastStandMapVectorEndOffset + sizeof(unsigned);
    return expectedVtable && native_memory::RangeReadable(form, bytes) &&
        *reinterpret_cast<const unsigned*>(form) == expectedVtable;
}

namespace {

bool ReadNativeWordAtOffset(unsigned base, unsigned offset, unsigned* value) {
    return value && base && offset <= UINT_MAX - sizeof(unsigned) &&
        base <= UINT_MAX - offset - sizeof(unsigned) && ReadNativeWord(base + offset, value);
}

void ReadPartyMatchAttributesScenarioKey(unsigned record, char (&out)[kPartyRecordScenarioKeyCapacity]) {
    out[0] = '\0';
    unsigned ptr = 0u, cap = 0u, len = 0u;
    if (!ReadNativeWordAtOffset(record, kPartyRecordMatchAttrsPtrOffset, &ptr) ||
        !ReadNativeWordAtOffset(record, kPartyRecordMatchAttrsCapOffset, &cap) ||
        !ReadNativeWordAtOffset(record, kPartyRecordMatchAttrsLenOffset, &len) ||
        !ptr || len == 0u || len >= 1024u || cap < len ||
        !native_memory::RangeReadable(ptr, len + 1u)) {
        return;
    }

    char buffer[1024];
    memcpy(buffer, reinterpret_cast<const void*>(ptr), len);
    buffer[len] = '\0';

    const char* p = buffer;
    bool nextIsScenario = false;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
        if (!*p) break;
        const char* start = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') ++p;
        const size_t tokenLen = static_cast<size_t>(p - start);
        if (nextIsScenario) {
            if (tokenLen == 0u || tokenLen >= kPartyRecordScenarioKeyCapacity) return;
            for (size_t i = 0u; i < tokenLen; ++i) {
                const unsigned char ch = static_cast<unsigned char>(start[i]);
                if (ch < 0x21u || ch > 0x7Eu) return;
            }
            memcpy(out, start, tokenLen);
            out[tokenLen] = '\0';
            return;
        }
        // DOW2.exe 0x4479bc encodes 'SCNA' (0x53434E41) as decimal "1396919873".
        if ((tokenLen == 10u && memcmp(start, "1396919873", 10u) == 0) ||
            (tokenLen == 4u && (memcmp(start, "SCNA", 4u) == 0 || memcmp(start, "ANCS", 4u) == 0))) {
            nextIsScenario = true;
        }
    }
}

void ReadPartyMembers(unsigned record, NativeLastStandPartySnapshot* out) {
    unsigned groupsBegin = 0u, groupsCount = 0u;
    if (!ReadNativeWordAtOffset(record, kPartyGroupsBeginOffset, &groupsBegin) ||
        !ReadNativeWordAtOffset(record, kPartyGroupsCountOffset, &groupsCount) ||
        !groupsBegin || groupsCount == 0u || groupsCount > 16u) {
        return;
    }
    for (unsigned g = 0u; g < groupsCount; ++g) {
        const unsigned groupOffset = g * kPartyGroupStride;
        if (groupsBegin > UINT_MAX - groupOffset - kGroupMembersCountOffset - sizeof(unsigned)) break;
        const unsigned group = groupsBegin + groupOffset;
        unsigned membersBegin = 0u, membersCount = 0u;
        if (!ReadNativeWordAtOffset(group, kGroupMembersBeginOffset, &membersBegin) ||
            !ReadNativeWordAtOffset(group, kGroupMembersCountOffset, &membersCount) ||
            !membersBegin || membersCount == 0u || membersCount > 16u) {
            continue;
        }
        for (unsigned m = 0u; m < membersCount; ++m) {
            const unsigned memberOffset = m * kGroupMemberStride;
            if (membersBegin > UINT_MAX - memberOffset - kGroupMemberReadyOffset - 1u) break;
            const unsigned member = membersBegin + memberOffset;
            unsigned uidLo = 0u, uidHi = 0u;
            unsigned char readyByte = 0u;
            if (!ReadNativeWordAtOffset(member, kGroupMemberUidLoOffset, &uidLo) ||
                !ReadNativeWordAtOffset(member, kGroupMemberUidHiOffset, &uidHi) ||
                !native_memory::ReadU8(member + kGroupMemberReadyOffset, &readyByte)) {
                continue;
            }
            if (out->memberCount < 3u) {
                out->members[out->memberCount].uidLo = uidLo;
                out->members[out->memberCount].uidHi = uidHi;
                out->members[out->memberCount].ready = readyByte != 0u;
            }
            ++out->memberCount;
        }
    }
}

} // namespace

bool ReadNativeLocalAccountUid(unsigned imageBase, unsigned manager, unsigned* loOut, unsigned* hiOut) {
    if (loOut) *loOut = 0u;
    if (hiOut) *hiOut = 0u;
    if (!imageBase || imageBase > UINT_MAX - kAccountServiceVtableRva - sizeof(unsigned) ||
        !manager || manager > UINT_MAX - kAccountServiceOffset - kAccountRecordPtrOffset - sizeof(unsigned)) {
        return false;
    }
    const unsigned acct = manager + kAccountServiceOffset;
    unsigned acctVtbl = 0u, session = 0u, record = 0u, status = 0u, uidLo = 0u, uidHi = 0u;
    if (!ReadNativeWord(acct, &acctVtbl) || acctVtbl != imageBase + kAccountServiceVtableRva ||
        !ReadNativeWordAtOffset(acct, kAccountSessionPtrOffset, &session) || !session ||
        !ReadNativeWordAtOffset(acct, kAccountRecordPtrOffset, &record) || !record ||
        record > UINT_MAX - kAccountRecordStatusOffset - sizeof(unsigned) ||
        !ReadNativeWordAtOffset(record, kAccountRecordStatusOffset, &status) || status != 0u ||
        !ReadNativeWordAtOffset(record, kAccountRecordUidLoOffset, &uidLo) ||
        !ReadNativeWordAtOffset(record, kAccountRecordUidHiOffset, &uidHi)) {
        return false;
    }
    if ((uidLo == 0u && uidHi == 0u) || (uidLo == UINT_MAX && uidHi == UINT_MAX)) return false;
    if (loOut) *loOut = uidLo;
    if (hiOut) *hiOut = uidHi;
    return true;
}

static bool ReadPartySnapshot(unsigned imageBase, NativeLastStandPartySnapshot* out,
                              unsigned* heroPartyRecord) {
    if (!out) return false;
    *out = {};
    unsigned manager = 0u;
    if (!imageBase || imageBase > UINT_MAX - kPartyManagerRva - sizeof(unsigned) ||
        !ReadNativeWord(imageBase + kPartyManagerRva, &manager) || !manager ||
        manager > UINT_MAX - kPartyServiceOffset - kPartyRosterCountOffset - sizeof(unsigned)) {
        return false;
    }

    const unsigned service = manager + kPartyServiceOffset;
    unsigned vtable = 0u, partyBegin = 0u, partyCount = 0u;
    if (!ReadNativeWord(service, &vtable) || vtable != imageBase + kPartyServiceVtableRva ||
        !ReadNativeWordAtOffset(service, kPartyArrayOffset, &partyBegin) ||
        !ReadNativeWordAtOffset(service, kPartyRosterCountOffset, &partyCount) || partyCount > 32u) {
        return false;
    }

    out->serviceValid = true;
    out->partyRecordCount = partyCount;
    if (partyCount == 0u || !partyBegin) return true;

    unsigned selectedUidLo = 0u, selectedUidHi = 0u;
    const bool hasSelectedUid =
        ReadNativeWordAtOffset(imageBase, kPartySelectedUidLoRva, &selectedUidLo) &&
        ReadNativeWordAtOffset(imageBase, kPartySelectedUidHiRva, &selectedUidHi) &&
        (selectedUidLo != 0u || selectedUidHi != 0u);

    unsigned chosenRecord = 0u, chosenState = 0u, chosenUidLo = 0u, chosenUidHi = 0u;
    for (unsigned i = 0u; i < partyCount; ++i) {
        const unsigned entryOffset = i * kPartyEntryStride;
        if (partyBegin > UINT_MAX - entryOffset - sizeof(unsigned)) break;
        unsigned record = 0u, state = 0u, uidLo = 0u, uidHi = 0u;
        if (!ReadNativeWord(partyBegin + entryOffset, &record) || !record ||
            !ReadNativeWordAtOffset(record, kPartyRecordStateOffset, &state) ||
            state != kPartyRecordStateActive ||
            !ReadNativeWordAtOffset(record, kPartyRecordUidLoOffset, &uidLo) ||
            !ReadNativeWordAtOffset(record, kPartyRecordUidHiOffset, &uidHi)) {
            continue;
        }
        const bool selectedMatch = hasSelectedUid && uidLo == selectedUidLo && uidHi == selectedUidHi;
        if (!chosenRecord || selectedMatch) {
            chosenRecord = record;
            chosenState = state;
            chosenUidLo = uidLo;
            chosenUidHi = uidHi;
            if (selectedMatch) break;
        }
    }
    if (!chosenRecord) return true;

    out->hasParty = true;
    out->state = chosenState;
    out->partyUidLo = chosenUidLo;
    out->partyUidHi = chosenUidHi;
    if (heroPartyRecord && (hasSelectedUid
            ? chosenUidLo == selectedUidLo && chosenUidHi == selectedUidHi
            : partyCount == 1u)) {
        *heroPartyRecord = chosenRecord;
    }

    unsigned link = 0u;
    unsigned char localHostByte = 0u;
    if (ReadNativeWordAtOffset(chosenRecord, kPartyRecordLinkOffset, &link) && link &&
        link <= UINT_MAX - kPartyLinkLocalIsHostOffset - 1u &&
        native_memory::ReadU8(link + kPartyLinkLocalIsHostOffset, &localHostByte)) {
        out->localIsHost = localHostByte != 0u;
    }

    ReadPartyMembers(chosenRecord, out);
    ReadPartyMatchAttributesScenarioKey(chosenRecord, out->partyMapKey);
    if (out->hasParty) {
        (void)ReadNativeLocalAccountUid(imageBase, manager, &out->localUidLo, &out->localUidHi);
    }
    return true;
}

bool ReadNativeLastStandPartySnapshot(unsigned imageBase, NativeLastStandPartySnapshot* out) {
    return ReadPartySnapshot(imageBase, out, nullptr);
}

bool IsLocalNativeHeroMemberRow(unsigned imageBase, unsigned row,
                                NativeLastStandPartySnapshot* currentParty) {
    NativeLastStandPartySnapshot local = {};
    auto& party = currentParty ? *currentParty : local;
    unsigned record = 0u;
    if (!ReadPartySnapshot(imageBase, &party, &record) || row >= 3u) return false;
    if (!party.hasParty) return party.partyRecordCount == 0u && row == 0u;
    if (!record || !party.memberCount || party.memberCount > 3u) return false;

    // Hero Selection numbers its rows in the party-info table. Service group
    // order can differ from the order in which the movie displays the players.
    constexpr unsigned heroRowsOffset = 0x1D8u;
    constexpr unsigned heroRowCountOffset = 0x1E0u;
    constexpr unsigned heroRowSize = 0xC8u;
    constexpr unsigned heroUidOffset = 8u;
    unsigned count = 0u, begin = 0u;
    if (!ReadNativeWordAtOffset(record, heroRowCountOffset, &count) || count > 3u) return false;
    if (count == 0u) {
        return row == 0u && party.memberCount == 1u && party.localIsHost &&
            (party.localUidLo || party.localUidHi) &&
            party.localUidLo == party.members[0].uidLo && party.localUidHi == party.members[0].uidHi;
    }
    if (row >= count || !(party.localUidLo || party.localUidHi) ||
        !ReadNativeWordAtOffset(record, heroRowsOffset, &begin) || !begin) return false;

    for (unsigned index = 0u; index < count; ++index) {
        unsigned lo = 0u, hi = 0u;
        const unsigned offset = index * heroRowSize + heroUidOffset;
        if (!ReadNativeWordAtOffset(begin, offset, &lo) ||
            !ReadNativeWordAtOffset(begin, offset + sizeof(unsigned), &hi)) return false;
        const bool matchesLocal = lo == party.localUidLo && hi == party.localUidHi;
        if (matchesLocal != (index == row)) return false;
    }
    return true;
}

bool ReadNativeLastStandPartySize(unsigned imageBase, unsigned* size) {
    if (!size) return false;
    *size = 0u;
    NativeLastStandPartySnapshot snapshot = {};
    if (!ReadNativeLastStandPartySnapshot(imageBase, &snapshot)) return false;
    *size = snapshot.memberCount;
    return true;
}

void BorrowNativeLastStandSelectedMap(unsigned imageBase, unsigned form, unsigned expectedVtable,
                                     lss::ui::LocalMatchMapBorrowedKey* map) {
    using lss::ui::LocalMatchMapKeyStatus;
    *map = {};
    if (!IsNativeLastStandMapForm(form, expectedVtable)) {
        map->status = LocalMatchMapKeyStatus::StartFormNotLive;
        return;
    }
    if (!ReadNativeWord(form + kMapVectorBeginOffset, &map->begin) ||
        !ReadNativeWord(form + kLastStandMapVectorEndOffset, &map->end) ||
        !map->begin || map->end <= map->begin || (map->end - map->begin) % kMapEntryStride != 0u) {
        map->status = LocalMatchMapKeyStatus::MapVectorInvalid;
        return;
    }
    if (!ReadNativeWord(MapSelectionAddress(imageBase), &map->index)) {
        map->status = LocalMatchMapKeyStatus::SelectedIndexUnreadable;
        return;
    }
    map->count = (map->end - map->begin) / kMapEntryStride;
    if (map->index >= map->count) {
        map->status = LocalMatchMapKeyStatus::SelectedIndexOutOfRange;
        return;
    }
    map->entry = map->begin + map->index * kMapEntryStride;
    const unsigned key = map->entry + kMapKeyOffset;
    if (!native_memory::RangeReadable(map->entry, kMapEntryStride) ||
        !native_memory::RangeReadable(key, lss::ui::kLocalMatchMapKeyCapacity)) {
        map->status = LocalMatchMapKeyStatus::SelectedEntryUnreadable;
        return;
    }
    map->key = reinterpret_cast<const char*>(key);
    while (map->bytes < lss::ui::kLocalMatchMapKeyCapacity && map->key[map->bytes] != '\0') ++map->bytes;
    map->status = map->bytes && map->bytes < lss::ui::kLocalMatchMapKeyCapacity ? LocalMatchMapKeyStatus::Ready :
        LocalMatchMapKeyStatus::SelectedKeyEmptyOrUnterminated;
}

bool ResetNativeLastStandMapForActivation(unsigned imageBase) {
    const unsigned selection = MapSelectionAddress(imageBase);
    unsigned index = 0u;
    if (!ReadNativeWord(selection, &index)) return false;
    if (index > 1u) {
        if (!native_memory::PageWritable(selection, sizeof(index))) return false;
        *reinterpret_cast<unsigned*>(selection) = 0u;
    }
    return true;
}

const NativeLastStandScenario* FindNativeLastStandScenario(unsigned imageBase, const char* scenarioKey) {
    if (!imageBase || imageBase > UINT_MAX - kScenarioCatalogueRva || !scenarioKey || !*scenarioKey)
        return nullptr;

    unsigned owner = 0u, catalogue = 0u, begin = 0u, end = 0u;
    if (!ReadNativeWord(imageBase + kScenarioCatalogueRva, &owner) || !ReadNativeWord(owner, &catalogue) ||
        !catalogue || catalogue > UINT_MAX - kLastStandScenarioVectorOffset - sizeof(unsigned) ||
        !ReadNativeWord(catalogue + kLastStandScenarioVectorOffset, &begin) ||
        !ReadNativeWord(catalogue + kLastStandScenarioVectorOffset + sizeof(unsigned), &end) ||
        end <= begin || (end - begin) % kMapEntryStride || !native_memory::RangeReadable(begin, end - begin))
        return nullptr;

    const NativeLastStandScenario* match = nullptr;
    for (unsigned record = begin; record < end; record += kMapEntryStride) {
        const char* key = reinterpret_cast<const char*>(record + kMapKeyOffset);
        if (strncmp(key, scenarioKey, lss::ui::kLocalMatchMapKeyCapacity) == 0) {
            if (match) return nullptr;
            match = reinterpret_cast<const NativeLastStandScenario*>(record);
        }
    }
    return match;
}

} // namespace lss::dow2
