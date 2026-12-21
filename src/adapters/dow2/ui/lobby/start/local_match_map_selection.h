#ifndef LSS_LOCAL_MATCH_MAP_SELECTION_H
#define LSS_LOCAL_MATCH_MAP_SELECTION_H

#include <windows.h>
#include "../../../../../core/session/session_state.h"

namespace lss::ui {

enum : unsigned { kLocalMatchMapKeyCapacity = 256u, kLocalMatchMapDeadlineMs = 10000u };

enum class LocalMatchMapState { Idle, Pending, Applying, Applied, Terminal };
enum class LocalMatchMapAttempt { Inactive, Reentrant, Waiting, Terminal, Applied };

enum class LocalMatchMapKeyStatus {
    Ready, StartFormNotLive, MapVectorInvalid, SelectedIndexUnreadable,
    SelectedIndexOutOfRange, SelectedEntryUnreadable, SelectedKeyEmptyOrUnterminated
};

// key is a borrowed native view, valid only until Capture returns. bytes excludes NUL.
struct LocalMatchMapBorrowedKey {
    LocalMatchMapKeyStatus status;
    unsigned begin, end, index, count, entry, bytes;
    const char* key;
};

enum class LocalMatchMapMatchStatus {
    Ready, ManagerNotReady, ManagerAddressOverflow, MatchInternalNotReady,
    MatchInternalVtable, MatchInternalUidNotReady
};
struct LocalMatchMapMatch {
    LocalMatchMapMatchStatus status;
    unsigned uidLo, uidHi, service;
};

enum class LocalMatchMapRosterStatus {
    Ready, PartyServiceVtable, PartyServiceWideSetter, RosterNotReady,
    RosterNotExactLocalRecord, RosterRecordUnreadable, RosterRecordFieldsUnreadable
};
struct LocalMatchMapRoster {
    LocalMatchMapRosterStatus status;
    unsigned serviceVtable, setterTarget, record, recordState, recordLink, uidLo, uidHi;
};

// This is the original native descriptor layout, checked before a setter call.
struct LocalMatchMapWideDescriptor {
    const wchar_t* data;
    unsigned capacity;
    unsigned units;
};

enum class LocalMatchMapEventKind { CaptureRefused, Captured, Wait, Terminal, Applied };
struct LocalMatchMapEvent {
    LocalMatchMapEventKind kind;
    const char* reason;   // Static text, or null for success; valid during callback.
    const char* trigger;  // Borrowed only during callback.
    unsigned form, generation, attempts, elapsed, mapIndex;
    unsigned uidLo, uidHi, miLo, miHi, service, record, reentrantTicks;
    unsigned begin, end, count, entry, bytes, utf16Units;
    int roundTripBytes;
    const char* utf8;     // Owner's stable buffer; valid during callback.
    unsigned startThread, serviceVtable, setterTarget, recordState, recordUidLo, recordUidHi;
    unsigned storedUnits, storedCapacity, readback;
};

// All ports and context are borrowed synchronously; none is retained. Native
// addresses are identity tokens and are never dereferenced by the owner. Ports
// are required and perform only the named staged native operation.
struct LocalMatchMapPorts {
    void* context;
    void (*borrowSelectedKey)(void*, unsigned form, LocalMatchMapBorrowedKey*);
    int (*decodeUtf8)(void*, const char*, unsigned bytes, wchar_t*, unsigned capacity);
    int (*encodeUtf16)(void*, const wchar_t*, unsigned units, char*, unsigned capacity);
    bool (*readSelectedUid)(void*, unsigned* lo, unsigned* hi);
    unsigned (*currentThread)(void*);
    unsigned (*clockMs)(void*);
    bool (*readSession)(void*, LssSessionStateV1*);
    bool (*formIsLive)(void*, unsigned form);
    void (*readMatch)(void*, LocalMatchMapMatch*);
    void (*readRoster)(void*, unsigned service, LocalMatchMapRoster*);
    bool (*recordIsLive)(void*, unsigned state, unsigned link);
    bool (*descriptorAbiIsNative)(void*);
    void (*callSetter)(void*, unsigned service, unsigned uidLo, unsigned uidHi,
                       const LocalMatchMapWideDescriptor*);
    bool (*readStoredWideFields)(void*, unsigned record, unsigned* wide,
                                 unsigned* capacity, unsigned* units);
    const wchar_t* (*borrowStoredWide)(void*, unsigned wide, unsigned unitsWithNul);
    void (*event)(void*, const LocalMatchMapEvent*);
};

// Shared original frozen-session authority; the interface and map owner use the
// same predicate and the coordinator remains the only snapshot publisher.
bool IsCompleteFrozenSession(const LssSessionStateV1* state);

// One noncopyable, immovable module-lifetime owner. The retained form is an
// identity token, not a lease. UTF buffers belong to this owner through the
// setter and readback; nothing borrowed from a port survives the operation.
class LocalMatchMapSelection {
public:
    constexpr LocalMatchMapSelection()
        : state_(LocalMatchMapState::Idle), generation_(0u), form_(0u), threadId_(0u),
          mapIndex_(0u), uidLo_(0xFFFFFFFFu), uidHi_(0xFFFFFFFFu), utf8Bytes_(0u),
          utf16Units_(0u), startedAt_(0u), attempts_(0u), reentrantTicks_(0u),
          lastWait_(""), utf8_{}, wide_{} {}
    LocalMatchMapSelection(const LocalMatchMapSelection&) = delete;
    LocalMatchMapSelection& operator=(const LocalMatchMapSelection&) = delete;
    LocalMatchMapSelection(LocalMatchMapSelection&&) = delete;
    LocalMatchMapSelection& operator=(LocalMatchMapSelection&&) = delete;

    bool Capture(unsigned form, unsigned generation, const LocalMatchMapPorts& ports);
    LocalMatchMapAttempt TryApply(const char* trigger, const LocalMatchMapPorts& ports);
    bool SuppressReentrantTick();
    bool IsPending() const { return state_ == LocalMatchMapState::Pending; }
    LocalMatchMapState State() const { return state_; }
    unsigned Attempts() const { return attempts_; }
    unsigned ReentrantTicks() const { return reentrantTicks_; }
    unsigned Generation() const { return generation_; }
    unsigned Form() const { return form_; }
    unsigned StartThread() const { return threadId_; }
    unsigned StartTick() const { return startedAt_; }
    unsigned MapIndex() const { return mapIndex_; }
    unsigned UidLo() const { return uidLo_; }
    unsigned UidHi() const { return uidHi_; }
    unsigned Utf8Bytes() const { return utf8Bytes_; }
    unsigned Utf16Units() const { return utf16Units_; }
    const char* Utf8() const { return utf8_; }
    const wchar_t* Wide() const { return wide_; }

private:
    void Reset();
    LocalMatchMapEvent BaseEvent(LocalMatchMapEventKind kind, const char* reason,
                                 const char* trigger) const;
    LocalMatchMapAttempt Terminal(const LocalMatchMapPorts&, const char* reason,
                                  const char* trigger, unsigned miLo, unsigned miHi,
                                  unsigned service, unsigned record);
    LocalMatchMapAttempt Wait(const LocalMatchMapPorts&, const char* reason,
                              const char* trigger, unsigned miLo, unsigned miHi,
                              unsigned service, unsigned record, unsigned elapsed);

    LocalMatchMapState state_;
    unsigned generation_, form_, threadId_, mapIndex_, uidLo_, uidHi_;
    unsigned utf8Bytes_, utf16Units_, startedAt_, attempts_, reentrantTicks_;
    const char* lastWait_;
    char utf8_[kLocalMatchMapKeyCapacity];
    wchar_t wide_[kLocalMatchMapKeyCapacity];
};

}  // namespace lss::ui
#endif
