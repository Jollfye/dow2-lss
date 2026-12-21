#ifndef LSS_NATIVE_LAST_STAND_LOBBY_H
#define LSS_NATIVE_LAST_STAND_LOBBY_H

#include <windows.h>

namespace lss::ui { struct LocalMatchMapBorrowedKey; }

namespace lss::dow2 {

inline constexpr unsigned kLastStandLobbyVtableRva = 0x00C954ACu;
inline constexpr unsigned kPartyManagerRva = 0x00F35030u;
inline constexpr unsigned kPartyServiceOffset = 0x1AF8u;
inline constexpr unsigned kPartyServiceVtableRva = 0x00CAB324u;
inline constexpr unsigned kAccountServiceOffset = 0x0CB8u;
inline constexpr unsigned kAccountServiceVtableRva = 0x00CA9494u;
inline constexpr unsigned kAccountSessionPtrOffset = 0x08u;
inline constexpr unsigned kAccountRecordPtrOffset = 0x10u;
inline constexpr unsigned kAccountRecordUidLoOffset = 0x20u;
inline constexpr unsigned kAccountRecordUidHiOffset = 0x24u;
inline constexpr unsigned kAccountRecordStatusOffset = 0x78u;
inline constexpr unsigned kPartyArrayOffset = 0x40u;
inline constexpr unsigned kPartyRosterCountOffset = 0x48u;
inline constexpr unsigned kPartyEntryStride = 8u;
inline constexpr unsigned kPartySelectedUidLoRva = 0x00EBD840u;
inline constexpr unsigned kPartySelectedUidHiRva = 0x00EBD844u;
inline constexpr unsigned kPartyRecordLinkOffset = 0x24u;
inline constexpr unsigned kPartyLinkLocalIsHostOffset = 0x22u;
inline constexpr unsigned kPartyRecordStateOffset = 0x78u;
inline constexpr unsigned kPartyRecordStateActive = 3u;
inline constexpr unsigned kPartyRecordUidLoOffset = 0x130u;
inline constexpr unsigned kPartyRecordUidHiOffset = 0x134u;
inline constexpr unsigned kPartyRecordMatchAttrsPtrOffset = 0x1C4u;
inline constexpr unsigned kPartyRecordMatchAttrsCapOffset = 0x1C8u;
inline constexpr unsigned kPartyRecordMatchAttrsLenOffset = 0x1CCu;
inline constexpr unsigned kPartyRecordScenarioKeyCapacity = 128u;
inline constexpr unsigned kPartyGroupsBeginOffset = 0x1F8u;
inline constexpr unsigned kPartyGroupsCountOffset = 0x200u;
inline constexpr unsigned kPartyGroupStride = 0x48u;
inline constexpr unsigned kGroupMembersBeginOffset = 0x24u;
inline constexpr unsigned kGroupMembersCountOffset = 0x2Cu;
inline constexpr unsigned kGroupMemberStride = 0x158u;
inline constexpr unsigned kGroupMemberUidLoOffset = 0x00u;
inline constexpr unsigned kGroupMemberUidHiOffset = 0x04u;
inline constexpr unsigned kGroupMemberReadyOffset = 0x124u;
inline constexpr unsigned kLastStandMapVectorEndOffset = 0xBCu;

struct NativeLastStandPartyMember {
    unsigned uidLo;
    unsigned uidHi;
    bool ready;
};

struct NativeLastStandPartySnapshot {
    bool serviceValid;
    bool hasParty;
    bool localIsHost;
    unsigned state;
    unsigned partyUidLo;
    unsigned partyUidHi;
    unsigned partyRecordCount;
    unsigned memberCount;
    unsigned localUidLo;
    unsigned localUidHi;
    NativeLastStandPartyMember members[3];
    char partyMapKey[kPartyRecordScenarioKeyCapacity];
};
using NativeLastStandMovieCallback = void (__fastcall *)(void*, void*, const char*);

struct NativeLastStandLobbyMovie {
    void* form;
    unsigned movie;

    bool operator==(const NativeLastStandLobbyMovie& other) const {
        return form == other.form && movie == other.movie;
    }
    bool operator!=(const NativeLastStandLobbyMovie& other) const { return !(*this == other); }
};

struct NativeLastStandMovieValue {
    enum class Type : unsigned { Undefined = 0u, Null = 1u, Boolean = 2u, Number = 3u, String = 4u, WideString = 5u };
    Type type;
    unsigned reserved;
    union {
        double number;
        const char* text;
        const wchar_t* wideText;
        unsigned long long bits;
    } value;

    static NativeLastStandMovieValue Number(double number);
    static NativeLastStandMovieValue Text(const char* text);
    static NativeLastStandMovieValue Text(const wchar_t* text);
    static NativeLastStandMovieValue Boolean(bool enabled);
};
static_assert(sizeof(NativeLastStandMovieValue) == 16u);

struct NativeLastStandScenario;
inline constexpr unsigned kNativeLastStandScenarioBytes = 0x7ACu;

// Use the verified game image and its UI thread for the lookup and registration.
bool ReadCurrentNativeLastStandLobbyMovie(unsigned imageBase, NativeLastStandLobbyMovie* view);
bool IsNativeMainMenuVisible(unsigned imageBase);
bool RegisterNativeLastStandLobbyCallback(unsigned imageBase, const NativeLastStandLobbyMovie& view,
                                         const char* name, NativeLastStandMovieCallback callback);
unsigned ReadCurrentNativeLastStandPartyForm(unsigned imageBase);
bool RegisterNativeLastStandPartyCallback(unsigned imageBase, unsigned form, const char* name,
                                         NativeLastStandMovieCallback callback);
bool ReadNativeLocalAccountUid(unsigned imageBase, unsigned manager, unsigned* loOut, unsigned* hiOut);
bool ReadNativeLastStandPartySnapshot(unsigned imageBase, NativeLastStandPartySnapshot* out);
bool IsLocalNativeHeroMemberRow(unsigned imageBase, unsigned row,
                                NativeLastStandPartySnapshot* currentParty = nullptr);
// Returns joined human member count in the active party record (or 0 when no active party exists).
bool ReadNativeLastStandPartySize(unsigned imageBase, unsigned* size);
bool InvokeNativeLastStandLobbyMovie(unsigned imageBase, const NativeLastStandLobbyMovie& view,
                                    const char* receiver, const NativeLastStandMovieValue* args, unsigned count);
bool InvokeNativeLastStandLobbyMovieResult(unsigned imageBase, const NativeLastStandLobbyMovie& view,
                                          const char* receiver, const NativeLastStandMovieValue* args,
                                          unsigned count, NativeLastStandMovieValue* result);
bool InvokeNativeLastStandPartyMovie(unsigned imageBase, unsigned form, const char* receiver,
                                    const NativeLastStandMovieValue* args, unsigned count);
bool InvokeNativeLastStandPartyMovieVoid(unsigned imageBase, unsigned form, const char* receiver,
                                       const NativeLastStandMovieValue* args, unsigned count);
bool ReadNativeLastStandLobbyDropDownSelection(unsigned imageBase, const NativeLastStandLobbyMovie& view,
                                               unsigned controlIndex, int* selection);
// Use the currently owned lobby and UI thread during the local companion
// inventory transition. The native root must still own this lobby movie.
bool SetNativeLastStandCompanionLobbyVisible(unsigned imageBase, DWORD uiThread,
                                            const NativeLastStandLobbyMovie& owner, bool visible);

bool IsNativeLastStandMapForm(unsigned form, unsigned expectedVtable);

// Borrow during the current lobby action on the game's UI thread.
// The caller supplies the verified game image and live form identity.
void BorrowNativeLastStandSelectedMap(unsigned imageBase, unsigned form, unsigned expectedVtable,
                                     lss::ui::LocalMatchMapBorrowedKey* map);

// The main-menu activation lookup accepts only the two base map indices.
bool ResetNativeLastStandMapForActivation(unsigned imageBase);

// The native catalogue also contains scenarios hidden by the lobby's filters.
// Borrow the record only during the current UI action.
const NativeLastStandScenario* FindNativeLastStandScenario(unsigned imageBase, const char* scenarioKey);

} // namespace lss::dow2

#endif
