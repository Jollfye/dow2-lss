#include "tests/support/allure_test_helpers.h"
#include "tests/support/session_state_helpers.h"
#include "tests/support/trace_assertions.h"
#include "../../src/adapters/dow2/ui/lobby/start/local_match_map_selection.h"

#include <cstring>
#include <initializer_list>
#include <ostream>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

namespace {

using namespace lss::ui;
using lss::test::AttachJson;
using lss::test::CheckEq;
using lss::test::CheckFalse;
using lss::test::CheckTrace;
using lss::test::CheckTrue;
using lss::test::JsonEscape;
using lss::test::MakeFrozenSession;
using lss::test::TraceToJsonArray;

static_assert(sizeof(void*) == 4u, "the native map fixture targets i686");
static_assert(sizeof(wchar_t) == 2u, "the native map descriptor uses UTF-16 units");
static_assert(sizeof(LocalMatchMapWideDescriptor) == 12u, "native descriptor ABI");
static_assert(!std::is_copy_constructible<LocalMatchMapSelection>::value, "owner is immovable");
static_assert(!std::is_copy_assignable<LocalMatchMapSelection>::value, "owner is not assigned");
static_assert(!std::is_move_constructible<LocalMatchMapSelection>::value, "owner is immovable");
static_assert(!std::is_move_assignable<LocalMatchMapSelection>::value, "owner is not moved");
using SetterPort = void (*)(void*, unsigned, unsigned, unsigned,
                            const LocalMatchMapWideDescriptor*);
static_assert(std::is_same<decltype(LocalMatchMapPorts::callSetter), SetterPort>::value,
              "the setter port has no return value to interpret");

const unsigned kForm = 0x1100u;
const unsigned kGeneration = 42u;
const unsigned kThread = 0x123u;
const unsigned kUidLo = 0x134679ABu;
const unsigned kUidHi = 0x2468ACE0u;
const unsigned kService = 0x2200u;
const unsigned kRecord = 0x3300u;
const unsigned kWideToken = 0x4400u;

struct SeenEvent {
    LocalMatchMapEvent value;
    std::string reason;
    LocalMatchMapState state;
};

enum class StoredFault {
    None,
    FieldsUnreadable,
    NullPointer,
    WrongCount,
    SmallCapacity,
    BorrowUnreadable,
    WrongText,
    MissingNul
};

// Native addresses below are identity tokens. Only key and saved are actual borrowed buffers.
// These callbacks return staged native observations; the production owner makes all decisions.
struct Fixture {
    LocalMatchMapSelection* owner = nullptr;
    LocalMatchMapKeyStatus keyStatus = LocalMatchMapKeyStatus::Ready;
    char key[257] = {};
    unsigned keyBytes = 5u;
    unsigned keyIndex = 3u;
    unsigned selectedLo = kUidLo;
    unsigned selectedHi = kUidHi;
    bool selectedReadable = true;
    bool mutateBorrowedOnEncode = false;
    int encodedLengthAdjustment = 0;
    unsigned thread = kThread;
    unsigned now = 100u;
    std::vector<unsigned> times;
    size_t timeIndex = 0u;
    bool sessionReadable = true;
    LssSessionStateV1 session = MakeFrozenSession(kGeneration, LSS_MODE_AI, LSS_START_LOCAL);
    bool formLive = true;
    LocalMatchMapMatch match = {};
    LocalMatchMapRoster roster = {};
    bool recordLive = true;
    bool abiNative = true;
    StoredFault fault = StoredFault::None;
    wchar_t saved[kLocalMatchMapKeyCapacity] = {};
    unsigned savedUnits = 0u;
    unsigned savedCapacity = 0u;
    unsigned extraStoredCapacity = 0u;
    unsigned setterCalls = 0u;
    unsigned fieldsCalls = 0u;
    unsigned borrowCalls = 0u;
    unsigned fieldsRecord = 0u;
    unsigned borrowedToken = 0u;
    unsigned borrowedUnits = 0u;
    unsigned setterService = 0u;
    unsigned setterLo = 0u;
    unsigned setterHi = 0u;
    unsigned descriptorCapacity = 0u;
    unsigned descriptorUnits = 0u;
    const wchar_t* descriptorData = nullptr;
    bool applyingInSetter = false;
    bool verifyReset = false;
    bool sawReset = false;
    bool decodeBorrowed = false;
    bool decodeCapacity = false;
    bool encodeOwned = false;
    bool copiedBeforeUid = false;
    bool nested = false;
    bool mutateRosterAfterSetter = false;
    bool mutateSessionAfterSetter = false;
    LocalMatchMapAttempt nestedResult = LocalMatchMapAttempt::Inactive;
    unsigned eaxHint = 0u;
    std::vector<unsigned> attemptsAtClock;
    std::vector<unsigned> attemptsAtSession;
    std::vector<std::string> trace;
    std::vector<SeenEvent> events;

    Fixture() {
        std::memcpy(key, "map_a", 6u);
        match.status = LocalMatchMapMatchStatus::Ready;
        match.uidLo = kUidLo;
        match.uidHi = kUidHi;
        match.service = kService;
        roster.status = LocalMatchMapRosterStatus::Ready;
        roster.serviceVtable = 0x5500u;
        roster.setterTarget = 0x6600u;
        roster.record = kRecord;
        roster.recordState = 7u;
        roster.recordLink = 0x7700u;
        roster.uidLo = kUidLo;
        roster.uidHi = kUidHi;
    }
};

LocalMatchMapPorts Ports(Fixture& fixture);

bool ResetVisible(const LocalMatchMapSelection& owner) {
    bool empty = owner.State() == LocalMatchMapState::Idle && !owner.IsPending() &&
                 owner.Generation() == 0u && owner.Form() == 0u && owner.StartThread() == 0u &&
                 owner.StartTick() == 0u && owner.MapIndex() == 0u &&
                 owner.UidLo() == 0xFFFFFFFFu && owner.UidHi() == 0xFFFFFFFFu &&
                 owner.Utf8Bytes() == 0u && owner.Utf16Units() == 0u &&
                 owner.Attempts() == 0u && owner.ReentrantTicks() == 0u;
    for (unsigned i = 0u; i < kLocalMatchMapKeyCapacity; ++i)
        empty = empty && owner.Utf8()[i] == '\0' && owner.Wide()[i] == L'\0';
    return empty;
}

void BorrowKey(void* context, unsigned form, LocalMatchMapBorrowedKey* out) {
    Fixture& f = *static_cast<Fixture*>(context);
    f.trace.push_back("key");
    if (f.verifyReset) f.sawReset = ResetVisible(*f.owner);
    EXPECT_EQ(form, kForm);
    out->status = f.keyStatus;
    out->begin = 0x8000u;
    out->end = 0x8100u;
    out->index = f.keyIndex;
    out->count = 8u;
    out->entry = 0x8080u;
    out->bytes = f.keyBytes;
    out->key = f.key;
}

int Decode(void* context, const char* key, unsigned bytes, wchar_t* out, unsigned capacity) {
    Fixture& f = *static_cast<Fixture*>(context);
    f.trace.push_back("decode");
    f.decodeBorrowed = key == f.key && bytes == f.keyBytes;
    f.decodeCapacity = capacity == kLocalMatchMapKeyCapacity && out == f.owner->Wide();
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, key, static_cast<int>(bytes),
                               out, static_cast<int>(capacity));
}

int Encode(void* context, const wchar_t* wide, unsigned units, char* out, unsigned capacity) {
    Fixture& f = *static_cast<Fixture*>(context);
    f.trace.push_back("encode");
    f.encodeOwned = wide == f.owner->Wide() && capacity == kLocalMatchMapKeyCapacity;
    const int result = WideCharToMultiByte(CP_UTF8, 0, wide, static_cast<int>(units), out,
                                           static_cast<int>(capacity), nullptr, nullptr);
    if (f.mutateBorrowedOnEncode) f.key[0] = f.key[0] == 'x' ? 'y' : 'x';
    return result + f.encodedLengthAdjustment;
}

bool SelectedUid(void* context, unsigned* lo, unsigned* hi) {
    Fixture& f = *static_cast<Fixture*>(context);
    f.trace.push_back("selected_uid");
    f.copiedBeforeUid = std::memcmp(f.owner->Utf8(), f.key, f.keyBytes) == 0 &&
                        f.owner->Utf8()[f.keyBytes] == '\0';
    *lo = f.selectedLo;
    *hi = f.selectedHi;
    return f.selectedReadable;
}

unsigned CurrentThread(void* context) {
    Fixture& f = *static_cast<Fixture*>(context);
    f.trace.push_back("thread");
    return f.thread;
}

unsigned Clock(void* context) {
    Fixture& f = *static_cast<Fixture*>(context);
    f.trace.push_back("clock");
    f.attemptsAtClock.push_back(f.owner->Attempts());
    if (f.timeIndex < f.times.size()) return f.times[f.timeIndex++];
    return f.now;
}

bool Session(void* context, LssSessionStateV1* out) {
    Fixture& f = *static_cast<Fixture*>(context);
    f.trace.push_back("session");
    f.attemptsAtSession.push_back(f.owner->Attempts());
    *out = f.session;
    return f.sessionReadable;
}

bool FormLive(void* context, unsigned form) {
    Fixture& f = *static_cast<Fixture*>(context);
    f.trace.push_back("form");
    EXPECT_EQ(form, kForm);
    return f.formLive;
}

void Match(void* context, LocalMatchMapMatch* out) {
    Fixture& f = *static_cast<Fixture*>(context);
    f.trace.push_back("match");
    *out = f.match;
}

void Roster(void* context, unsigned service, LocalMatchMapRoster* out) {
    Fixture& f = *static_cast<Fixture*>(context);
    f.trace.push_back("roster");
    EXPECT_EQ(service, kService);
    *out = f.roster;
}

bool RecordLive(void* context, unsigned state, unsigned link) {
    Fixture& f = *static_cast<Fixture*>(context);
    f.trace.push_back("live");
    EXPECT_EQ(state, f.roster.recordState);
    EXPECT_EQ(link, f.roster.recordLink);
    return f.recordLive;
}

bool Abi(void* context) {
    Fixture& f = *static_cast<Fixture*>(context);
    f.trace.push_back("abi");
    return f.abiNative;
}

void Setter(void* context, unsigned service, unsigned lo, unsigned hi,
            const LocalMatchMapWideDescriptor* descriptor) {
    Fixture& f = *static_cast<Fixture*>(context);
    f.trace.push_back("setter");
    ++f.setterCalls;
    f.applyingInSetter = f.owner->State() == LocalMatchMapState::Applying;
    f.setterService = service;
    f.setterLo = lo;
    f.setterHi = hi;
    f.descriptorData = descriptor->data;
    f.descriptorCapacity = descriptor->capacity;
    f.descriptorUnits = descriptor->units;
    f.savedUnits = descriptor->units;
    f.savedCapacity = descriptor->capacity;
    if (descriptor->units < kLocalMatchMapKeyCapacity)
        std::memcpy(f.saved, descriptor->data, (descriptor->units + 1u) * sizeof(wchar_t));
    if (f.fault == StoredFault::WrongText && f.savedUnits) f.saved[0] ^= 1;
    if (f.fault == StoredFault::MissingNul && f.savedUnits < kLocalMatchMapKeyCapacity)
        f.saved[f.savedUnits] = L'!';
    if (f.mutateRosterAfterSetter) f.roster.record = 0xDEADu;
    if (f.mutateSessionAfterSetter) f.session.generation = 0u;
    if (f.nested) {
        f.trace.push_back("nested_try");
        f.nestedResult = f.owner->TryApply("nested", Ports(f));
        f.trace.push_back("nested_tick");
        if (f.owner->SuppressReentrantTick()) {
            f.trace.push_back("tick_suppressed");
        } else {
            f.trace.push_back("tick_enable");
            f.trace.push_back("tick_generic_reentry");
            f.trace.push_back("tick_persistence");
        }
        f.trace.push_back("setter_continues");
    }
#if defined(__GNUC__) && defined(__i386__)
    // The callback is void; these differing register hints cannot authorize a result.
    __asm__ __volatile__("movl %0, %%eax" : : "r"(f.eaxHint) : "eax");
#endif
}

bool StoredFields(void* context, unsigned record, unsigned* wide, unsigned* capacity,
                  unsigned* units) {
    Fixture& f = *static_cast<Fixture*>(context);
    f.trace.push_back("stored_fields");
    ++f.fieldsCalls;
    f.fieldsRecord = record;
    *wide = f.fault == StoredFault::NullPointer ? 0u : kWideToken;
    *capacity = f.fault == StoredFault::SmallCapacity
                    ? f.savedUnits : f.savedCapacity + f.extraStoredCapacity;
    *units = f.fault == StoredFault::WrongCount ? f.savedUnits + 1u : f.savedUnits;
    return f.fault != StoredFault::FieldsUnreadable;
}

const wchar_t* StoredWide(void* context, unsigned wide, unsigned unitsWithNul) {
    Fixture& f = *static_cast<Fixture*>(context);
    f.trace.push_back("stored_text");
    ++f.borrowCalls;
    f.borrowedToken = wide;
    f.borrowedUnits = unitsWithNul;
    return f.fault == StoredFault::BorrowUnreadable ? nullptr : f.saved;
}

void Event(void* context, const LocalMatchMapEvent* event) {
    Fixture& f = *static_cast<Fixture*>(context);
    const char* name = event->reason;
    if (!name) name = event->kind == LocalMatchMapEventKind::Captured ? "captured" : "applied";
    f.trace.push_back(std::string("event:") + name);
    SeenEvent seen = {*event, event->reason ? event->reason : "", f.owner->State()};
    f.events.push_back(seen);
}

LocalMatchMapPorts Ports(Fixture& f) {
    const LocalMatchMapPorts ports = {
        &f, BorrowKey, Decode, Encode, SelectedUid, CurrentThread,
        Clock, Session, FormLive, Match, Roster, RecordLive, Abi,
        Setter, StoredFields, StoredWide, Event
    };
    return ports;
}

void Times(Fixture& f, std::initializer_list<unsigned> values) {
    f.times.assign(values.begin(), values.end());
    f.timeIndex = 0u;
}

bool Capture(LocalMatchMapSelection& owner, Fixture& f, unsigned start = 100u,
             unsigned generation = kGeneration) {
    f.owner = &owner;
    f.now = start;
    f.times.clear();
    f.timeIndex = 0u;
    return owner.Capture(kForm, generation, Ports(f));
}

void ClearObservations(Fixture& f) {
    f.trace.clear();
    f.events.clear();
    f.attemptsAtClock.clear();
    f.attemptsAtSession.clear();
}

void CheckNoRetry(LocalMatchMapSelection& owner, Fixture& f, const char* label) {
    const size_t traceSize = f.trace.size();
    const unsigned attempts = owner.Attempts();
    const LocalMatchMapAttempt again = owner.TryApply("again", Ports(f));
    const bool suppressed = owner.SuppressReentrantTick();
    allure::step(label, [&]() {
        CheckEq("Retry TryApply returns Inactive",
                static_cast<unsigned>(again), static_cast<unsigned>(LocalMatchMapAttempt::Inactive));
        CheckFalse("SuppressReentrantTick returns false when inactive", suppressed);
        CheckEq("Trace size unchanged on inactive retry", f.trace.size(), traceSize);
        CheckEq("Attempt counter unchanged on inactive retry", owner.Attempts(), attempts);
        CheckTrue("Setter called at most once", f.setterCalls <= 1u);
    });
}

std::string FormatMapStateJson(const LocalMatchMapSelection& owner, const Fixture& f) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"state\": " << static_cast<unsigned>(owner.State()) << ",\n"
        << "  \"generation\": " << owner.Generation() << ",\n"
        << "  \"attempts\": " << owner.Attempts() << ",\n"
        << "  \"reentrant_ticks\": " << owner.ReentrantTicks() << ",\n"
        << "  \"setter_calls\": " << f.setterCalls << ",\n"
        << "  \"utf8\": \"" << JsonEscape(owner.Utf8()) << "\",\n"
        << "  \"trace\": " << TraceToJsonArray(f.trace) << "\n"
        << "}";
    return oss.str();
}

struct LocalMapCaseParamName {
    template <typename T>
    std::string operator()(const ::testing::TestParamInfo<T>& info) const {
        return info.param.caseId;
    }
};

// -----------------------------------------------------------------------------
// 1. Parameterized capture refusal key statuses (6 rows)
// -----------------------------------------------------------------------------

struct KeyCase {
    const char* caseId;
    LocalMatchMapKeyStatus status;
    const char* reason;
};

inline void PrintTo(const KeyCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

const KeyCase kKeyCases[] = {
    {"start_form_not_live", LocalMatchMapKeyStatus::StartFormNotLive, "start_form_not_live"},
    {"map_vector_invalid", LocalMatchMapKeyStatus::MapVectorInvalid, "map_vector_invalid"},
    {"selected_index_unreadable", LocalMatchMapKeyStatus::SelectedIndexUnreadable, "selected_index_unreadable"},
    {"selected_index_out_of_range", LocalMatchMapKeyStatus::SelectedIndexOutOfRange, "selected_index_out_of_range"},
    {"selected_entry_unreadable", LocalMatchMapKeyStatus::SelectedEntryUnreadable, "selected_entry_unreadable"},
    {"selected_key_empty_or_unterminated", LocalMatchMapKeyStatus::SelectedKeyEmptyOrUnterminated, "selected_key_empty_or_unterminated"},
};

class CaptureRefusalKeyStatusSuite : public ::testing::TestWithParam<KeyCase> {};

TEST_P(CaptureRefusalKeyStatusSuite, RefusesCaptureWithExactDiagnosticFields) {
    const KeyCase& tc = GetParam();
    allure::test()
        .name(std::string("Capture refuses invalid borrowed key status: ") + tc.reason)
        .description(
            "When launching a local Last Stand match, the host's selected map name is captured from the lobby start form before the map list is destroyed.\n\n"
            "This test verifies that:\n\n"
            "1. when the borrowed key adapter reports an unreadable, out-of-range, or empty map entry, `Capture` refuses admission immediately;\n"
            "2. the `CaptureRefused` diagnostic event preserves the form, generation, vector bounds, index, and entry address while transitioning the owner to `Terminal` with zero setter calls.\n\n"
            "**Technical terms:**\n\n"
            "1. `LocalMatchMapKeyStatus` — enum describing native map-vector and selected-entry admission errors.\n"
            "2. `LocalMatchMapEventKind::CaptureRefused` — diagnostic event emitted while `owner.State()` is still `Idle` before transitioning to `Terminal`.")
        .epic("Lobby & Session Rules")
        .feature("Local Match Map Persistence & Hook State")
        .story("Map-key borrow validation and capture refusal diagnostics")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("normal")
        .tag("cpp")
        .parameter("key_status", tc.reason)
        .hiddenParameter("value", tc.caseId);

    LocalMatchMapSelection subject;
    Fixture input;
    input.keyStatus = tc.status;

    allure::step("Attempt capture with failing key borrow status", [&]() {
        const bool ok = Capture(subject, input);
        AttachJson("Capture refusal diagnostics", FormatMapStateJson(subject, input));

        allure::step("Verify refusal outcome and diagnostic payload fields", [&]() {
            CheckFalse("Capture returns false", ok);
            CheckEq("Exactly one event emitted", input.events.size(), 1u);
            if (!input.events.empty()) {
                CheckEq("Event reason matches key status", input.events[0].reason, std::string(tc.reason));
                CheckEq("Event kind is CaptureRefused",
                        static_cast<unsigned>(input.events[0].value.kind),
                        static_cast<unsigned>(LocalMatchMapEventKind::CaptureRefused));
                CheckEq("Event observed Idle state before Terminal transition",
                        static_cast<unsigned>(input.events[0].state),
                        static_cast<unsigned>(LocalMatchMapState::Idle));
                CheckEq("Event form matches kForm", input.events[0].value.form, kForm);
                CheckEq("Event generation matches kGeneration", input.events[0].value.generation, kGeneration);
                CheckEq("Event vector begin preserved", input.events[0].value.begin, 0x8000u);
                CheckEq("Event vector end preserved", input.events[0].value.end, 0x8100u);
                CheckEq("Event mapIndex preserved", input.events[0].value.mapIndex, 3u);
                CheckEq("Event count preserved", input.events[0].value.count, 8u);
                CheckEq("Event entry preserved", input.events[0].value.entry, 0x8080u);
            }
            CheckEq("Owner transitions to Terminal",
                    static_cast<unsigned>(subject.State()),
                    static_cast<unsigned>(LocalMatchMapState::Terminal));
            CheckEq("Trace contains only key borrow and event", input.trace.size(), 2u);
            CheckEq("Zero setter calls occurred", input.setterCalls, 0u);
        });
    });
}

INSTANTIATE_TEST_SUITE_P(
    KeyStatuses,
    CaptureRefusalKeyStatusSuite,
    ::testing::ValuesIn(kKeyCases),
    LocalMapCaseParamName{});

// -----------------------------------------------------------------------------
// 2. Parameterized session and identity failure gates (12 rows)
// -----------------------------------------------------------------------------

struct SessionInvalidCase {
    const char* caseId;
    unsigned which;
    const char* description;
};

inline void PrintTo(const SessionInvalidCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

const SessionInvalidCase kSessionInvalidCases[] = {
    {"00_session_unreadable", 0u, "session unreadable"},
    {"01_abi_version", 1u, "ABI version mismatch"},
    {"02_short_structure", 2u, "short structure size"},
    {"03_phase_editable", 3u, "phase reverted to editable"},
    {"04_selection_validity", 4u, "selection validity flag cleared"},
    {"05_tuple_validity", 5u, "tuple validity flag cleared"},
    {"06_zero_generation", 6u, "zero generation"},
    {"07_freeze_generation_mismatch", 7u, "freeze generation mismatch"},
    {"08_changed_generation", 8u, "generation incremented past capture"},
    {"09_start_kind_none", 9u, "start kind cleared to none"},
    {"10_global_mode_invalid", 10u, "invalid global mode"},
    {"11_valid_vanilla_not_local", 11u, "valid vanilla snapshot is not local"},
};

class SessionAndIdentityFailureSuite : public ::testing::TestWithParam<SessionInvalidCase> {};

TEST_P(SessionAndIdentityFailureSuite, TerminatesBeforeThreadOrNativeStages) {
    const SessionInvalidCase& tc = GetParam();
    allure::test()
        .name(std::string("TryApply terminates on invalid session snapshot: ") + tc.description)
        .description(
            "While waiting to apply the captured map selection, `TryApply` re-reads the frozen session snapshot before touching any native game objects.\n\n"
            "This test verifies that:\n\n"
            "1. even with competing downstream failures (wrong thread, dead form, overflowed match manager), session validation fails first;\n"
            "2. `TryApply` returns `Terminal` with reason `frozen_generation_changed`, records 1 attempt, calls zero setters, and refuses subsequent retries.\n\n"
            "**Technical terms:**\n\n"
            "1. `frozen_generation_changed` — terminal refusal reason for any invalid, mismatched, or non-local session snapshot.\n"
            "2. `IsCompleteFrozenSession` — shared frozen session authority checked before local mode and generation matching.")
        .epic("Lobby & Session Rules")
        .feature("Local Match Map Persistence & Hook State")
        .story("Session snapshot validation precedes thread, form, and native stages")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp")
        .parameter("fault", tc.description)
        .hiddenParameter("value", tc.caseId);

    LocalMatchMapSelection owner;
    Fixture f;
    ASSERT_TRUE(Capture(owner, f));
    ClearObservations(f);

    // Competing failures make the first-failure ordering observable.
    f.thread = kThread + 1u;
    f.formLive = false;
    f.match.status = LocalMatchMapMatchStatus::ManagerAddressOverflow;
    switch (tc.which) {
    case 0: f.sessionReadable = false; break;
    case 1: f.session.abi_version = 0u; break;
    case 2: f.session.struct_size = sizeof(f.session) - 1u; break;
    case 3: f.session.phase = LSS_SESSION_EDITABLE; break;
    case 4: f.session.validity &= ~LSS_SNAPSHOT_SELECTION_VALID; break;
    case 5: f.session.validity &= ~LSS_SNAPSHOT_TUPLE_VALID; break;
    case 6: f.session.generation = f.session.freeze_generation = 0u; break;
    case 7: f.session.freeze_generation = kGeneration + 1u; break;
    case 8: f.session.generation = f.session.freeze_generation = kGeneration + 1u; break;
    case 9: f.session.start_kind = LSS_START_NONE; break;
    case 10: f.session.global_mode = 99u; break;
    case 11:
        f.session.start_kind = LSS_START_VANILLA_SEARCH;
        f.session.global_mode = LSS_MODE_VANILLA;
        break;
    default: break;
    }
    Times(f, {101u, 102u});

    allure::step("Run TryApply with mutated session snapshot and competing failures", [&]() {
        const LocalMatchMapAttempt res = owner.TryApply("session", Ports(f));
        AttachJson("Session refusal state", FormatMapStateJson(owner, f));

        allure::step("Verify Terminal refusal and short-circuited trace", [&]() {
            CheckEq("TryApply returns Terminal",
                    static_cast<unsigned>(res), static_cast<unsigned>(LocalMatchMapAttempt::Terminal));
            CheckEq("Exactly one event emitted", f.events.size(), 1u);
            if (!f.events.empty()) {
                CheckEq("Reason is frozen_generation_changed",
                        f.events[0].reason, std::string("frozen_generation_changed"));
                CheckEq("Event observed Pending before Terminal",
                        static_cast<unsigned>(f.events[0].state),
                        static_cast<unsigned>(LocalMatchMapState::Pending));
                CheckEq("Event recorded attempt 1", f.events[0].value.attempts, 1u);
            }
            CheckEq("Two clock samples recorded", f.attemptsAtClock.size(), 2u);
            if (!f.attemptsAtClock.empty()) {
                CheckEq("First clock read occurred during attempt 1", f.attemptsAtClock[0], 1u);
            }
            CheckEq("One session read occurred", f.attemptsAtSession.size(), 1u);
            if (!f.attemptsAtSession.empty()) {
                CheckEq("Session read occurred during attempt 1", f.attemptsAtSession[0], 1u);
            }
            CheckEq("Zero setter calls occurred", f.setterCalls, 0u);
            CheckTrace("Session gate stops before thread, form, and match",
                       f.trace, {"clock", "session", "clock", "event:frozen_generation_changed"});
        });
    });

    CheckNoRetry(owner, f, "Verify terminal session refusal does not retry");
}

INSTANTIATE_TEST_SUITE_P(
    SessionFaults,
    SessionAndIdentityFailureSuite,
    ::testing::ValuesIn(kSessionInvalidCases),
    LocalMapCaseParamName{});

// -----------------------------------------------------------------------------
// 3. Parameterized match readiness statuses (5 rows)
// -----------------------------------------------------------------------------

struct MatchCase {
    const char* caseId;
    LocalMatchMapMatchStatus status;
    const char* reason;
    bool wait;
};

inline void PrintTo(const MatchCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

const MatchCase kMatchCases[] = {
    {"manager_not_ready", LocalMatchMapMatchStatus::ManagerNotReady, "manager_not_ready", true},
    {"manager_address_overflow", LocalMatchMapMatchStatus::ManagerAddressOverflow, "manager_address_overflow", false},
    {"matchinternal_not_ready", LocalMatchMapMatchStatus::MatchInternalNotReady, "matchinternal_not_ready", true},
    {"matchinternal_vtable", LocalMatchMapMatchStatus::MatchInternalVtable, "matchinternal_vtable", false},
    {"matchinternal_uid_not_ready", LocalMatchMapMatchStatus::MatchInternalUidNotReady, "matchinternal_uid_not_ready", true},
};

class MatchReadinessFailureSuite : public ::testing::TestWithParam<MatchCase> {};

TEST_P(MatchReadinessFailureSuite, ClassifiesWaitingVsTerminalMatchStatus) {
    const MatchCase& tc = GetParam();
    allure::test()
        .name(std::string("Match readiness status classifies as ") +
              (tc.wait ? "Waiting" : "Terminal") + ": " + tc.reason)
        .description(
            "After verifying session, thread, and form liveness, `TryApply` inspects the native match manager and `MatchInternal` pointer.\n\n"
            "This test verifies that:\n\n"
            "1. transient match initialization states return `Waiting` while staying `Pending`;\n"
            "2. structural errors (`ManagerAddressOverflow`, `MatchInternalVtable`) return `Terminal` and refuse further retries.\n\n"
            "**Technical terms:**\n\n"
            "1. `LocalMatchMapMatchStatus` — staged match-object readiness status reported by the native adapter.")
        .epic("Lobby & Session Rules")
        .feature("Local Match Map Persistence & Hook State")
        .story("Match-stage readiness classification (Waiting vs Terminal)")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("normal")
        .tag("cpp")
        .parameter("match_status", tc.reason)
        .parameter("expected_outcome", tc.wait ? "Waiting" : "Terminal")
        .hiddenParameter("value", tc.caseId);

    LocalMatchMapSelection owner;
    Fixture f;
    ASSERT_TRUE(Capture(owner, f));
    ClearObservations(f);
    f.match.status = tc.status;
    Times(f, {101u, 102u});

    allure::step("Evaluate match readiness stage", [&]() {
        const LocalMatchMapAttempt result = owner.TryApply("match", Ports(f));
        AttachJson("Match stage diagnostics", FormatMapStateJson(owner, f));

        const LocalMatchMapAttempt expectedAttempt =
            tc.wait ? LocalMatchMapAttempt::Waiting : LocalMatchMapAttempt::Terminal;
        CheckEq("TryApply returns expected Waiting/Terminal classification",
                static_cast<unsigned>(result), static_cast<unsigned>(expectedAttempt));
        CheckEq("Exactly one event emitted", f.events.size(), 1u);
        if (!f.events.empty()) {
            CheckEq("Event reason matches match status", f.events[0].reason, std::string(tc.reason));
            CheckEq("Event captured while state was Pending",
                    static_cast<unsigned>(f.events[0].state),
                    static_cast<unsigned>(LocalMatchMapState::Pending));
        }
        CheckEq("Zero setter calls occurred", f.setterCalls, 0u);
        CheckEq("Trace length matches Waiting (6) vs Terminal (7)", f.trace.size(), tc.wait ? 6u : 7u);
        if (f.trace.size() >= 6u) {
            CheckEq("Stage 5 trace entry is match", f.trace[4], std::string("match"));
            CheckEq("Final trace entry is expected event",
                    f.trace.back(), std::string("event:") + tc.reason);
        }
    });

    if (!tc.wait) {
        CheckNoRetry(owner, f, "Verify terminal match refusal is not retried");
    }
}

INSTANTIATE_TEST_SUITE_P(
    MatchStatuses,
    MatchReadinessFailureSuite,
    ::testing::ValuesIn(kMatchCases),
    LocalMapCaseParamName{});

// -----------------------------------------------------------------------------
// 4. Parameterized roster readiness statuses (6 rows)
// -----------------------------------------------------------------------------

struct RosterCase {
    const char* caseId;
    LocalMatchMapRosterStatus status;
    const char* reason;
    bool wait;
};

inline void PrintTo(const RosterCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

const RosterCase kRosterCases[] = {
    {"party_service_vtable", LocalMatchMapRosterStatus::PartyServiceVtable, "party_service_vtable", false},
    {"party_service_wide_setter", LocalMatchMapRosterStatus::PartyServiceWideSetter, "party_service_wide_setter", false},
    {"roster_not_ready", LocalMatchMapRosterStatus::RosterNotReady, "roster_not_ready", true},
    {"roster_not_exact_local_record", LocalMatchMapRosterStatus::RosterNotExactLocalRecord, "roster_not_exact_local_record", false},
    {"roster_record_unreadable", LocalMatchMapRosterStatus::RosterRecordUnreadable, "roster_record_unreadable", false},
    {"roster_record_fields_unreadable", LocalMatchMapRosterStatus::RosterRecordFieldsUnreadable, "roster_record_fields_unreadable", false},
};

class RosterReadinessFailureSuite : public ::testing::TestWithParam<RosterCase> {};

TEST_P(RosterReadinessFailureSuite, ClassifiesWaitingVsTerminalRosterStatus) {
    const RosterCase& tc = GetParam();
    allure::test()
        .name(std::string("Roster readiness status classifies as ") +
              (tc.wait ? "Waiting" : "Terminal") + ": " + tc.reason)
        .description(
            "Once `MatchInternal` reports the party service and matching UID, `TryApply` inspects the party-service vtable, wide setter target, and local roster record.\n\n"
            "This test verifies that:\n\n"
            "1. `RosterNotReady` returns `Waiting` so polling continues;\n"
            "2. vtable, wide-setter, exact-record, and readability errors return `Terminal` before the live-link check or setter.\n\n"
            "**Technical terms:**\n\n"
            "1. `LocalMatchMapRosterStatus` — staged party-service and roster-record readiness enum.")
        .epic("Lobby & Session Rules")
        .feature("Local Match Map Persistence & Hook State")
        .story("Roster-stage readiness classification (Waiting vs Terminal)")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("normal")
        .tag("cpp")
        .parameter("roster_status", tc.reason)
        .parameter("expected_outcome", tc.wait ? "Waiting" : "Terminal")
        .hiddenParameter("value", tc.caseId);

    LocalMatchMapSelection owner;
    Fixture f;
    ASSERT_TRUE(Capture(owner, f));
    ClearObservations(f);
    f.roster.status = tc.status;
    f.recordLive = false;
    Times(f, {101u, 102u, 103u});

    allure::step("Evaluate roster readiness stage", [&]() {
        const LocalMatchMapAttempt result = owner.TryApply("roster", Ports(f));
        AttachJson("Roster stage diagnostics", FormatMapStateJson(owner, f));

        const LocalMatchMapAttempt expectedAttempt =
            tc.wait ? LocalMatchMapAttempt::Waiting : LocalMatchMapAttempt::Terminal;
        CheckEq("TryApply returns expected Waiting/Terminal classification",
                static_cast<unsigned>(result), static_cast<unsigned>(expectedAttempt));
        CheckEq("Exactly one event emitted", f.events.size(), 1u);
        if (!f.events.empty()) {
            CheckEq("Event reason matches roster status", f.events[0].reason, std::string(tc.reason));
        }
        CheckEq("Trace length matches Waiting (8) vs Terminal (9)", f.trace.size(), tc.wait ? 8u : 9u);
        if (f.trace.size() >= 8u) {
            CheckEq("Trace entry 6 is clock", f.trace[5], std::string("clock"));
            CheckEq("Trace entry 7 is roster", f.trace[6], std::string("roster"));
            CheckEq("Final trace entry is expected event",
                    f.trace.back(), std::string("event:") + tc.reason);
        }
        CheckEq("Zero setter calls occurred", f.setterCalls, 0u);
    });
}

INSTANTIATE_TEST_SUITE_P(
    RosterStatuses,
    RosterReadinessFailureSuite,
    ::testing::ValuesIn(kRosterCases),
    LocalMapCaseParamName{});

// -----------------------------------------------------------------------------
// 5. Parameterized setter readback fault cases (7 rows)
// -----------------------------------------------------------------------------

struct ReadbackCase {
    const char* caseId;
    StoredFault fault;
    const char* label;
    bool borrowed;
};

inline void PrintTo(const ReadbackCase& tc, std::ostream* os) {
    *os << tc.caseId;
}

const ReadbackCase kReadbackCases[] = {
    {"unreadable_readback_fields", StoredFault::FieldsUnreadable, "unreadable readback fields", false},
    {"null_readback_pointer", StoredFault::NullPointer, "null readback pointer", false},
    {"wrong_readback_count", StoredFault::WrongCount, "wrong readback count", false},
    {"insufficient_readback_capacity", StoredFault::SmallCapacity, "insufficient readback capacity", false},
    {"unreadable_saved_text", StoredFault::BorrowUnreadable, "unreadable saved text", true},
    {"different_saved_text", StoredFault::WrongText, "different saved text", true},
    {"missing_saved_terminator", StoredFault::MissingNul, "missing saved terminator", true},
};

class SetterReadbackFailureSuite : public ::testing::TestWithParam<ReadbackCase> {};

TEST_P(SetterReadbackFailureSuite, FailsTerminalOnReadbackMismatchDespiteEaxHint) {
    const ReadbackCase& tc = GetParam();
    allure::test()
        .name(std::string("Setter readback verification rejects fault: ") + tc.label)
        .description(
            "Because the native wide-string setter returns `void`, `LocalMatchMapSelection` never trusts register hints and always reads back the stored wide string from the exact roster record.\n\n"
            "This test verifies that:\n\n"
            "1. even when `eax` contains a non-zero hint (`eaxHint = 1`), any metadata or stored-string readback fault transitions the owner to `Terminal`;\n"
            "2. the `Applied` diagnostic event reports `readback = 0` and `reason = \"setter_readback_mismatch\"`, and no retry is allowed.\n\n"
            "**Technical terms:**\n\n"
            "1. `readStoredWideFields` — port inspecting stored wide pointer, capacity, and unit count on the roster record.\n"
            "2. `borrowStoredWide` — port reading the stored UTF-16 buffer back for byte-exact comparison.\n"
            "3. `setter_readback_mismatch` — terminal reason when post-setter verification fails.")
        .epic("Lobby & Session Rules")
        .feature("Local Match Map Persistence & Hook State")
        .story("Post-setter wide-string readback verification")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp")
        .parameter("readback_fault", tc.label)
        .parameter("expects_text_borrow", tc.borrowed ? "true" : "false")
        .hiddenParameter("value", tc.caseId);

    LocalMatchMapSelection owner;
    Fixture f;
    ASSERT_TRUE(Capture(owner, f));
    ClearObservations(f);
    f.fault = tc.fault;
    f.eaxHint = 1u;

    allure::step("Invoke TryApply with injected readback fault", [&]() {
        const LocalMatchMapAttempt res = owner.TryApply("bad readback", Ports(f));
        AttachJson("Readback failure diagnostics", FormatMapStateJson(owner, f));

        allure::step("Verify Terminal state and readback=0 diagnostic event", [&]() {
            CheckEq("TryApply returns Terminal",
                    static_cast<unsigned>(res), static_cast<unsigned>(LocalMatchMapAttempt::Terminal));
            CheckEq("Owner state becomes Terminal",
                    static_cast<unsigned>(owner.State()), static_cast<unsigned>(LocalMatchMapState::Terminal));
            CheckEq("Setter invoked once", f.setterCalls, 1u);
            CheckEq("Readback inspected exact kRecord", f.fieldsRecord, kRecord);
            CheckEq("borrowStoredWide called iff metadata checks passed",
                    f.borrowCalls, tc.borrowed ? 1u : 0u);
            CheckEq("Exactly one event emitted", f.events.size(), 1u);
            if (!f.events.empty()) {
                CheckEq("Reason is setter_readback_mismatch",
                        f.events[0].reason, std::string("setter_readback_mismatch"));
                CheckEq("Event kind is Applied",
                        static_cast<unsigned>(f.events[0].value.kind),
                        static_cast<unsigned>(LocalMatchMapEventKind::Applied));
                CheckEq("Event readback flag is 0", f.events[0].value.readback, 0u);
                CheckEq("Event captured Terminal state",
                        static_cast<unsigned>(f.events[0].state),
                        static_cast<unsigned>(LocalMatchMapState::Terminal));
            }
        });
    });

    CheckNoRetry(owner, f, "Verify failed setter readback is terminal and never retried");
}

INSTANTIATE_TEST_SUITE_P(
    ReadbackFaults,
    SetterReadbackFailureSuite,
    ::testing::ValuesIn(kReadbackCases),
    LocalMapCaseParamName{});

// -----------------------------------------------------------------------------
// 6. Core lifecycle, UTF-8/UID, predicate, gates, deadlines, and reentry tests
// -----------------------------------------------------------------------------

TEST(LocalMatchMapSelectionTest, CaptureSuccessRecaptureAndTerminalReset) {
    allure::test()
        .name("Capture resets state, borrows and commits fields, and cleanly replaces terminal or waiting state")
        .description(
            "When a local match starts, `Capture` snapshots the selected map key and host UID into stable owner buffers so later UI teardown cannot corrupt them.\n\n"
            "This test verifies that:\n\n"
            "1. construction leaves all fields and both UTF-8/UTF-16 buffers zeroed (`Idle`);\n"
            "2. a valid capture runs `key -> decode -> encode -> selected_uid -> thread -> clock -> event:captured` and sets `Pending`;\n"
            "3. a failing recapture resets all fields and buffers before the first admission check while keeping buffer addresses stable;\n"
            "4. a subsequent valid recapture replaces `Terminal` state and clears prior wait reasons and attempt counters.\n\n"
            "**Technical terms:**\n\n"
            "1. `LocalMatchMapSelection::Capture` — synchronous capture transaction resetting prior state before reading ports.\n"
            "2. `LocalMatchMapState::Pending` — active state awaiting `TryApply` readiness.")
        .epic("Lobby & Session Rules")
        .feature("Local Match Map Persistence & Hook State")
        .story("Capture state reset, buffer ownership, and recapture lifecycle")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp");

    LocalMatchMapSelection owner;
    Fixture f;

    allure::step("Verify constructor defaults and perform initial valid capture", [&]() {
        CheckTrue("Constructor resets all observable fields and both buffers", ResetVisible(owner));
        f.verifyReset = true;
        const bool ok = Capture(owner, f);
        AttachJson("Initial capture state", FormatMapStateJson(owner, f));

        CheckTrue("Valid capture succeeds", ok);
        CheckTrace("Capture port invocation order",
                   f.trace, {"key", "decode", "encode", "selected_uid", "thread", "clock", "event:captured"});
        CheckTrue("Borrow observed reset owner before capture", f.sawReset);
        CheckTrue("Decode used borrowed key buffer", f.decodeBorrowed);
        CheckTrue("Decode targeted owner's Wide buffer with full capacity", f.decodeCapacity);
        CheckTrue("Encode read from owner's Wide buffer with full capacity", f.encodeOwned);
        CheckTrue("UTF-8 copy completed before selected UID read", f.copiedBeforeUid);
        CheckEq("Owner state is Pending",
                static_cast<unsigned>(owner.State()), static_cast<unsigned>(LocalMatchMapState::Pending));
        CheckTrue("IsPending returns true", owner.IsPending());
        CheckEq("Form matches kForm", owner.Form(), kForm);
        CheckEq("Generation matches kGeneration", owner.Generation(), kGeneration);
        CheckEq("StartThread matches kThread", owner.StartThread(), kThread);
        CheckEq("StartTick matches 100", owner.StartTick(), 100u);
        CheckEq("MapIndex matches 3", owner.MapIndex(), 3u);
        CheckEq("UidLo matches kUidLo", owner.UidLo(), kUidLo);
        CheckEq("UidHi matches kUidHi", owner.UidHi(), kUidHi);
        CheckEq("Utf8Bytes matches 5", owner.Utf8Bytes(), 5u);
        CheckEq("Utf16Units matches 5", owner.Utf16Units(), 5u);
        CheckEq("Utf8 buffer holds map_a", std::string(owner.Utf8()), std::string("map_a"));
        CheckEq("Wide buffer is NUL-terminated at index 5", static_cast<unsigned>(owner.Wide()[5]), 0u);
        CheckEq("One captured event emitted", f.events.size(), 1u);
        if (!f.events.empty()) {
            CheckEq("Captured event observed Pending state",
                    static_cast<unsigned>(f.events[0].state),
                    static_cast<unsigned>(LocalMatchMapState::Pending));
        }
    });

    const char* stableUtf8 = owner.Utf8();
    const wchar_t* stableWide = owner.Wide();

    allure::step("Failing recapture resets prior waiting state and stays Terminal", [&]() {
        ClearObservations(f);
        f.match.status = LocalMatchMapMatchStatus::ManagerNotReady;
        CheckEq("Pending attempt returns Waiting",
                static_cast<unsigned>(owner.TryApply("wait", Ports(f))),
                static_cast<unsigned>(LocalMatchMapAttempt::Waiting));
        CheckEq("Attempt count incremented to 1", owner.Attempts(), 1u);

        f.keyStatus = LocalMatchMapKeyStatus::MapVectorInvalid;
        ClearObservations(f);
        const bool ok = Capture(owner, f, 222u, 99u);
        AttachJson("Failed recapture state", FormatMapStateJson(owner, f));

        CheckFalse("Recapture with MapVectorInvalid fails", ok);
        CheckTrue("Recapture reset every field and buffer before borrow", f.sawReset);
        CheckEq("Owner becomes Terminal",
                static_cast<unsigned>(owner.State()), static_cast<unsigned>(LocalMatchMapState::Terminal));
        CheckTrue("Utf8 buffer pointer remains stable", owner.Utf8() == stableUtf8);
        CheckTrue("Wide buffer pointer remains stable", owner.Wide() == stableWide);
        CheckEq("One refusal event emitted", f.events.size(), 1u);
        if (!f.events.empty()) {
            CheckEq("Refusal event observed Idle state",
                    static_cast<unsigned>(f.events[0].state),
                    static_cast<unsigned>(LocalMatchMapState::Idle));
        }
        CheckTrace("First capture failure stops later reads", f.trace, {"key", "event:map_vector_invalid"});
        CheckNoRetry(owner, f, "Capture refusal is terminal until another capture");
    });

    allure::step("Valid recapture replaces Terminal state and clears prior wait memory", [&]() {
        f.keyStatus = LocalMatchMapKeyStatus::Ready;
        f.keyIndex = 6u;
        f.thread = 999u;
        std::memcpy(f.key, "other", 6u);
        ClearObservations(f);

        const bool ok = Capture(owner, f, 333u, 43u);
        CheckTrue("New capture succeeds", ok);
        CheckEq("Generation updated to 43", owner.Generation(), 43u);
        CheckEq("MapIndex updated to 6", owner.MapIndex(), 6u);
        CheckEq("StartThread updated to 999", owner.StartThread(), 999u);
        CheckEq("StartTick updated to 333", owner.StartTick(), 333u);
        CheckEq("Attempts cleared to 0", owner.Attempts(), 0u);
        CheckEq("ReentrantTicks cleared to 0", owner.ReentrantTicks(), 0u);
        CheckEq("Utf8 holds other", std::string(owner.Utf8()), std::string("other"));
        CheckTrue("Owned Utf8 pointer unchanged", owner.Utf8() == stableUtf8);
        CheckTrue("Owned Wide pointer unchanged", owner.Wide() == stableWide);

        f.session.generation = f.session.freeze_generation = 43u;
        ClearObservations(f);
        const LocalMatchMapAttempt waitAfter = owner.TryApply("recaptured wait", Ports(f));
        AttachJson("Recaptured wait state", FormatMapStateJson(owner, f));

        CheckEq("TryApply returns Waiting after recapture",
                static_cast<unsigned>(waitAfter), static_cast<unsigned>(LocalMatchMapAttempt::Waiting));
        CheckEq("Remembered wait reason was cleared so new wait emits", f.events.size(), 1u);
        if (!f.events.empty()) {
            CheckEq("Wait event reason is manager_not_ready",
                    f.events[0].reason, std::string("manager_not_ready"));
            CheckEq("Wait event attempt count restarted at 1", f.events[0].value.attempts, 1u);
        }
    });
}

TEST(LocalMatchMapSelectionTest, Utf8RoundtripLimitsAndUidCaptureValidation) {
    allure::test()
        .name("UTF-8/UTF-16 roundtrip preserves multibyte keys, enforces 255-unit cap, and validates host UID")
        .description(
            "Map identifiers pass through Win32 UTF-8 to UTF-16 conversion and a strict reverse roundtrip check before capture commits.\n\n"
            "This test verifies that:\n\n"
            "1. multibyte characters (Euro sign + supplementary emoji) and 255-byte keys convert and roundtrip cleanly;\n"
            "2. 256-unit keys, invalid overlong UTF-8 sequences, borrowed-buffer mutation during encode, and length mismatches fail capture;\n"
            "3. partial-`0xFFFFFFFF` and zero UID pairs are accepted and apply, whereas unreadable or full-`0xFFFFFFFF` UIDs fail before reading thread or clock.\n\n"
            "**Technical terms:**\n\n"
            "1. `kLocalMatchMapKeyCapacity` — 256-unit buffer capacity (max 255 code units + NUL).\n"
            "2. `utf8_roundtrip_mismatch` — refusal when re-encoded UTF-8 differs from borrowed input.")
        .epic("Lobby & Session Rules")
        .feature("Local Match Map Persistence & Hook State")
        .story("UTF-8/UTF-16 roundtrip limits and host UID capture validation")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("normal")
        .tag("cpp");

    allure::step("Accept multibyte UTF-8 key and 255-unit boundary", [&]() {
        LocalMatchMapSelection multiOwner;
        Fixture multi;
        // Euro sign plus a supplementary-plane character: four UTF-16 units total with 'm'.
        const char key[] = {
            'm', char(0xE2), char(0x82), char(0xAC),
            char(0xF0), char(0x9F), char(0x98), char(0x80), '\0'
        };
        std::memcpy(multi.key, key, sizeof(key));
        multi.keyBytes = 8u;
        CheckTrue("Multibyte key capture succeeds", Capture(multiOwner, multi));
        CheckEq("Multibyte Utf8Bytes is 8", multiOwner.Utf8Bytes(), 8u);
        CheckEq("Multibyte Utf16Units is 4", multiOwner.Utf16Units(), 4u);
        CheckEq("Wide[0] is 'm'", static_cast<unsigned>(multiOwner.Wide()[0]), static_cast<unsigned>(L'm'));
        CheckEq("Wide[1] is Euro U+20AC", static_cast<unsigned>(multiOwner.Wide()[1]), 0x20ACu);
        CheckEq("Wide[2] is high surrogate 0xD83D", static_cast<unsigned>(multiOwner.Wide()[2]), 0xD83Du);
        CheckEq("Wide[3] is low surrogate 0xDE00", static_cast<unsigned>(multiOwner.Wide()[3]), 0xDE00u);
        CheckEq("Wide[4] is NUL", static_cast<unsigned>(multiOwner.Wide()[4]), 0u);
        CheckTrue("Decode used borrowed buffer", multi.decodeBorrowed);
        CheckTrue("Encode used owned buffer", multi.encodeOwned);

        LocalMatchMapSelection maxOwner;
        Fixture maxF;
        std::memset(maxF.key, 'a', 255u);
        maxF.key[255] = '\0';
        maxF.keyBytes = 255u;
        CheckTrue("255-unit key capture succeeds", Capture(maxOwner, maxF));
        CheckEq("255-unit Utf8Bytes is 255", maxOwner.Utf8Bytes(), 255u);
        CheckEq("255-unit Utf16Units is 255", maxOwner.Utf16Units(), 255u);
        CheckEq("Utf8[255] is NUL", static_cast<unsigned>(maxOwner.Utf8()[255]), 0u);
        CheckEq("Wide[255] is NUL", static_cast<unsigned>(maxOwner.Wide()[255]), 0u);
    });

    allure::step("Reject 256-unit overlong key, invalid UTF-8, and roundtrip mismatches", [&]() {
        LocalMatchMapSelection longOwner;
        Fixture longF;
        std::memset(longF.key, 'a', 256u);
        longF.key[256] = '\0';
        longF.keyBytes = 256u;
        CheckFalse("256-unit key is refused", Capture(longOwner, longF));
        CheckEq("256-unit refusal emits 1 event", longF.events.size(), 1u);
        if (!longF.events.empty()) {
            CheckEq("256-unit refusal reason", longF.events[0].reason, std::string("utf8_to_utf16_failed"));
        }
        CheckEq("256-unit refusal stops after decode", longF.trace.size(), 3u);
        CheckEq("Zero setter calls", longF.setterCalls, 0u);

        LocalMatchMapSelection badUtf8Owner;
        Fixture badUtf8;
        badUtf8.key[0] = char(0xC0);
        badUtf8.key[1] = char(0xAF);
        badUtf8.key[2] = '\0';
        badUtf8.keyBytes = 2u;
        CheckFalse("Overlong UTF-8 is refused", Capture(badUtf8Owner, badUtf8));
        if (!badUtf8.events.empty()) {
            CheckEq("Overlong UTF-8 reason", badUtf8.events[0].reason, std::string("utf8_to_utf16_failed"));
        }
        CheckEq("Overlong UTF-8 stops after decode", badUtf8.trace.size(), 3u);
        CheckEq("Overlong UTF-8 leaves owner Terminal",
                static_cast<unsigned>(badUtf8Owner.State()),
                static_cast<unsigned>(LocalMatchMapState::Terminal));

        LocalMatchMapSelection mutateOwner;
        Fixture mutateF;
        mutateF.mutateBorrowedOnEncode = true;
        CheckFalse("Borrowed mutation during encode fails roundtrip", Capture(mutateOwner, mutateF));
        if (!mutateF.events.empty()) {
            CheckEq("Roundtrip mismatch reason",
                    mutateF.events[0].reason, std::string("utf8_roundtrip_mismatch"));
            CheckEq("Roundtrip byte count reported as 5", mutateF.events[0].value.roundTripBytes, 5);
        }
        CheckEq("Utf8 buffer stays empty on roundtrip failure",
                static_cast<unsigned>(mutateOwner.Utf8()[0]), 0u);
        CheckTrace("Borrow mutation stops before UID, thread, and clock",
                   mutateF.trace, {"key", "decode", "encode", "event:utf8_roundtrip_mismatch"});

        LocalMatchMapSelection lenOwner;
        Fixture lenF;
        lenF.encodedLengthAdjustment = -1;
        CheckFalse("Roundtrip length mismatch fails", Capture(lenOwner, lenF));
        if (!lenF.events.empty()) {
            CheckEq("Length mismatch reason", lenF.events[0].reason, std::string("utf8_roundtrip_mismatch"));
            CheckEq("Adjusted roundTripBytes is 4", lenF.events[0].value.roundTripBytes, 4);
        }
    });

    allure::step("Verify UID sentinel handling at capture and apply", [&]() {
        const unsigned uidPairs[][2] = {{0xFFFFFFFFu, 0u}, {0u, 0xFFFFFFFFu}, {0u, 0u}};
        for (const auto& uid : uidPairs) {
            LocalMatchMapSelection owner;
            Fixture f;
            f.selectedLo = uid[0];
            f.selectedHi = uid[1];
            f.match.uidLo = f.roster.uidLo = uid[0];
            f.match.uidHi = f.roster.uidHi = uid[1];
            CheckTrue("Partial-FFFFFFFF or zero UID pair captures", Capture(owner, f));
            CheckEq("UidLo preserved", owner.UidLo(), uid[0]);
            CheckEq("UidHi preserved", owner.UidHi(), uid[1]);
            ClearObservations(f);
            CheckEq("Partial-FFFFFFFF or zero UID pair applies",
                    static_cast<unsigned>(owner.TryApply("uid", Ports(f))),
                    static_cast<unsigned>(LocalMatchMapAttempt::Applied));
        }

        for (unsigned variant = 0u; variant != 2u; ++variant) {
            LocalMatchMapSelection owner;
            Fixture f;
            if (variant == 0u) f.selectedReadable = false;
            else f.selectedLo = f.selectedHi = 0xFFFFFFFFu;
            CheckFalse("Unreadable or full-FFFFFFFF UID refuses capture", Capture(owner, f));
            CheckTrue("UTF-8 copied before UID check", f.copiedBeforeUid);
            if (!f.events.empty()) {
                CheckEq("UID refusal reason",
                        f.events[0].reason, std::string("selected_uid_unreadable_or_unset"));
            }
            CheckEq("UID refusal stops before thread/clock", f.trace.size(), 5u);
            CheckEq("StartThread remains 0", owner.StartThread(), 0u);
        }
    });
}

TEST(LocalMatchMapSelectionTest, SharedSessionPredicateThreadAndFormGates) {
    allure::test()
        .name("Shared frozen-session predicate admits local AI/SOLO snapshots and gates thread and form before match")
        .description(
            "Before touching native match objects, `LocalMatchMapSelection` verifies the shared frozen-session predicate, the originating engine thread ID, and start-form liveness.\n\n"
            "This test verifies that:\n\n"
            "1. `IsCompleteFrozenSession` accepts valid local and vanilla snapshots and rejects null;\n"
            "2. local AI and SOLO sessions with forward-compatible `struct_size` and extra `validity` bits apply cleanly;\n"
            "3. matching zero generations are still refused by the real shared predicate, and thread or form failures short-circuit in exact order.\n\n"
            "**Technical terms:**\n\n"
            "1. `IsCompleteFrozenSession` — shared predicate in `local_match_map_selection.cpp`.\n"
            "2. `engine_thread_changed` — terminal refusal when `TryApply` runs off the capture thread.")
        .epic("Lobby & Session Rules")
        .feature("Local Match Map Persistence & Hook State")
        .story("Shared session predicate, thread affinity, and form liveness gates")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp");

    allure::step("Verify shared IsCompleteFrozenSession predicate for local, null, and vanilla", [&]() {
        Fixture valid;
        CheckTrue("Accepts complete local frozen snapshot", IsCompleteFrozenSession(&valid.session));
        CheckFalse("Rejects nullptr", IsCompleteFrozenSession(nullptr));
        valid.session.start_kind = LSS_START_VANILLA_SEARCH;
        valid.session.global_mode = LSS_MODE_VANILLA;
        CheckTrue("Admits valid vanilla-search snapshot", IsCompleteFrozenSession(&valid.session));
    });

    allure::step("Verify AI and SOLO modes with forward-compatible struct_size and validity apply", [&]() {
        for (unsigned mode : {unsigned(LSS_MODE_AI), unsigned(LSS_MODE_SOLO)}) {
            LocalMatchMapSelection owner;
            Fixture f;
            f.session.global_mode = mode;
            f.session.struct_size += 4u;
            f.session.validity |= 0x80000000u;
            CheckTrue("AI/SOLO capture succeeds", Capture(owner, f));
            ClearObservations(f);
            CheckEq("AI/SOLO session applies cleanly",
                    static_cast<unsigned>(owner.TryApply("valid local", Ports(f))),
                    static_cast<unsigned>(LocalMatchMapAttempt::Applied));
            CheckEq("One session sample read", f.attemptsAtSession.size(), 1u);
        }
    });

    allure::step("Reject matching zero generations via shared predicate", [&]() {
        LocalMatchMapSelection owner;
        Fixture f;
        f.session.generation = f.session.freeze_generation = 0u;
        CheckTrue("Zero generation is retained by capture", Capture(owner, f, 100u, 0u));
        ClearObservations(f);
        CheckFalse("IsCompleteFrozenSession rejects zero generation", IsCompleteFrozenSession(&f.session));
        CheckEq("TryApply returns Terminal on zero generation",
                static_cast<unsigned>(owner.TryApply("zero generation", Ports(f))),
                static_cast<unsigned>(LocalMatchMapAttempt::Terminal));
        if (!f.events.empty()) {
            CheckEq("Zero generation reason is frozen_generation_changed",
                    f.events[0].reason, std::string("frozen_generation_changed"));
        }
        CheckEq("Zero setter calls", f.setterCalls, 0u);
    });

    allure::step("Verify engine thread check precedes form liveness and match", [&]() {
        LocalMatchMapSelection owner;
        Fixture f;
        CheckTrue("Capture succeeds", Capture(owner, f));
        ClearObservations(f);
        f.thread = kThread + 1u;
        f.formLive = false;
        const LocalMatchMapAttempt res = owner.TryApply("thread", Ports(f));
        AttachJson("Thread mismatch state", FormatMapStateJson(owner, f));
        CheckEq("Thread mismatch returns Terminal",
                static_cast<unsigned>(res), static_cast<unsigned>(LocalMatchMapAttempt::Terminal));
        if (!f.events.empty()) {
            CheckEq("Reason is engine_thread_changed",
                    f.events[0].reason, std::string("engine_thread_changed"));
        }
        CheckTrace("Thread mismatch short-circuits form and native stages",
                   f.trace, {"clock", "session", "thread", "clock", "event:engine_thread_changed"});
    });

    allure::step("Verify form liveness check precedes match", [&]() {
        LocalMatchMapSelection owner;
        Fixture f;
        CheckTrue("Capture succeeds", Capture(owner, f));
        ClearObservations(f);
        f.formLive = false;
        const LocalMatchMapAttempt res = owner.TryApply("form", Ports(f));
        AttachJson("Dead form state", FormatMapStateJson(owner, f));
        CheckEq("Dead form returns Terminal",
                static_cast<unsigned>(res), static_cast<unsigned>(LocalMatchMapAttempt::Terminal));
        if (!f.events.empty()) {
            CheckEq("Reason is start_form_no_longer_live",
                    f.events[0].reason, std::string("start_form_no_longer_live"));
        }
        CheckTrace("Form failure stops before match",
                   f.trace, {"clock", "session", "thread", "form", "clock", "event:start_form_no_longer_live"});
    });
}

TEST(LocalMatchMapSelectionTest, MatchUidLiveLinkAndAbiGates) {
    allure::test()
        .name("Match UID sentinel, roster UID mismatch, record live-link, and descriptor ABI gates order correctly")
        .description(
            "Between staged readiness checks and calling the native setter, `TryApply` enforces UID consistency, record liveness, and native descriptor ABI compatibility.\n\n"
            "This test verifies that:\n\n"
            "1. a fully unset `MatchInternal` UID (`0xFFFFFFFF:0xFFFFFFFF`) waits without reading the roster, whereas a partial-`0xFFFFFFFF` UID is a terminal mismatch;\n"
            "2. a roster record UID mismatch stops before checking record liveness;\n"
            "3. a non-live roster record stops before checking the descriptor ABI, and an invalid ABI stops before calling the setter.\n\n"
            "**Technical terms:**\n\n"
            "1. `matchinternal_uid_unset` — wait reason when `MatchInternal` UID is still `0xFFFFFFFF:0xFFFFFFFF`.\n"
            "2. `roster_record_uid_mismatch` — terminal refusal when roster record UID differs from captured host UID.\n"
            "3. `native_descriptor_abi` — terminal refusal when `descriptorAbiIsNative` returns `false`.")
        .epic("Lobby & Session Rules")
        .feature("Local Match Map Persistence & Hook State")
        .story("UID consistency, record liveness, and native descriptor ABI gates")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("normal")
        .tag("cpp");

    allure::step("Distinguish fully unset match UID (Waiting) from partial-FFFFFFFF mismatch (Terminal)", [&]() {
        LocalMatchMapSelection owner;
        Fixture f;
        CheckTrue("Capture succeeds", Capture(owner, f));
        ClearObservations(f);
        f.match.uidLo = f.match.uidHi = 0xFFFFFFFFu;
        CheckEq("Unset match UID returns Waiting",
                static_cast<unsigned>(owner.TryApply("unset", Ports(f))),
                static_cast<unsigned>(LocalMatchMapAttempt::Waiting));
        if (!f.events.empty()) {
            CheckEq("Unset match UID reason", f.events[0].reason, std::string("matchinternal_uid_unset"));
        }
        CheckEq("Unset match UID skips roster read (trace size 6)", f.trace.size(), 6u);

        f.match.uidLo = 0xFFFFFFFFu;
        f.match.uidHi = kUidHi;
        ClearObservations(f);
        CheckEq("Partial-FFFFFFFF match UID returns Terminal",
                static_cast<unsigned>(owner.TryApply("partial", Ports(f))),
                static_cast<unsigned>(LocalMatchMapAttempt::Terminal));
        if (!f.events.empty()) {
            CheckEq("Partial match UID reason",
                    f.events[0].reason, std::string("matchinternal_uid_mismatch"));
        }
    });

    allure::step("Verify roster UID mismatch precedes live-link check", [&]() {
        LocalMatchMapSelection owner;
        Fixture f;
        CheckTrue("Capture succeeds", Capture(owner, f));
        ClearObservations(f);
        f.roster.uidHi ^= 1u;
        f.recordLive = false;
        CheckEq("Record UID mismatch returns Terminal",
                static_cast<unsigned>(owner.TryApply("uid", Ports(f))),
                static_cast<unsigned>(LocalMatchMapAttempt::Terminal));
        if (!f.events.empty()) {
            CheckEq("Record UID mismatch reason",
                    f.events[0].reason, std::string("roster_record_uid_mismatch"));
        }
        CheckTrue("Trace recorded roster then clock before live check",
                  f.trace.size() > 7u && f.trace[6] == "roster" && f.trace[7] == "clock");
    });

    allure::step("Verify non-live roster record stops before descriptor ABI", [&]() {
        LocalMatchMapSelection owner;
        Fixture f;
        CheckTrue("Capture succeeds", Capture(owner, f));
        ClearObservations(f);
        f.recordLive = false;
        CheckEq("Non-live record returns Terminal",
                static_cast<unsigned>(owner.TryApply("live", Ports(f))),
                static_cast<unsigned>(LocalMatchMapAttempt::Terminal));
        if (!f.events.empty()) {
            CheckEq("Non-live record reason", f.events[0].reason, std::string("roster_record_not_live"));
        }
        CheckTrue("Trace recorded live then clock before ABI check",
                  f.trace.size() > 8u && f.trace[7] == "live" && f.trace[8] == "clock");
    });

    allure::step("Verify descriptor ABI failure stops before setter", [&]() {
        LocalMatchMapSelection owner;
        Fixture f;
        CheckTrue("Capture succeeds", Capture(owner, f));
        ClearObservations(f);
        f.abiNative = false;
        const LocalMatchMapAttempt res = owner.TryApply("abi", Ports(f));
        AttachJson("ABI gate failure state", FormatMapStateJson(owner, f));
        CheckEq("ABI failure returns Terminal",
                static_cast<unsigned>(res), static_cast<unsigned>(LocalMatchMapAttempt::Terminal));
        if (!f.events.empty()) {
            CheckEq("ABI failure reason", f.events[0].reason, std::string("native_descriptor_abi"));
        }
        CheckEq("Zero setter calls", f.setterCalls, 0u);
        CheckTrace("ABI gate follows staged readiness and final deadline check",
                   f.trace, {"clock", "session", "thread", "form", "match", "clock", "roster",
                             "live", "clock", "abi", "clock", "event:native_descriptor_abi"});
    });
}

TEST(LocalMatchMapSelectionTest, ReadinessDeadlineWrapAndWaitDeduplication) {
    allure::test()
        .name("Readiness deadline handles 10000ms boundary, DWORD wraparound, zero start tick, and wait deduplication")
        .description(
            "Polling for party-service readiness is bounded by a 10,000 ms deadline computed with unsigned 32-bit `GetTickCount()` wraparound arithmetic.\n\n"
            "This test verifies that:\n\n"
            "1. `9999 ms` remains `Waiting`, while `>= 10000 ms` terminates with `readiness_deadline` at entry, post-match, and post-live checkpoints;\n"
            "2. 32-bit wraparound across `0xFFFFFFFF` preserves exact `9999 ms` wait and `10001 ms` deadline elapsed values;\n"
            "3. a zero `startTick` reports `elapsed == 0` on immediate terminal refusal without an extra clock read;\n"
            "4. repeated identical wait reasons deduplicate diagnostic events while a changed reason re-emits with the live attempt count.\n\n"
            "**Technical terms:**\n\n"
            "1. `kLocalMatchMapDeadlineMs` — 10,000 ms readiness timeout.\n"
            "2. `readiness_deadline` — terminal timeout reason after elapsed exceeds 10,000 ms.\n"
            "3. `lastWait_` — cached wait reason used to suppress duplicate wait event spam.")
        .epic("Lobby & Session Rules")
        .feature("Local Match Map Persistence & Hook State")
        .story("Readiness timeout, DWORD tick wraparound, and wait event deduplication")
        .label("layer", "module")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("normal")
        .tag("cpp");

    allure::step("Verify 9999ms wait vs 10000ms deadline boundary", [&]() {
        LocalMatchMapSelection owner;
        Fixture f;
        CheckTrue("Capture succeeds", Capture(owner, f));
        ClearObservations(f);
        f.match.status = LocalMatchMapMatchStatus::ManagerNotReady;
        Times(f, {10099u});
        CheckEq("9999ms sample returns Waiting",
                static_cast<unsigned>(owner.TryApply("below", Ports(f))),
                static_cast<unsigned>(LocalMatchMapAttempt::Waiting));
        if (!f.events.empty()) {
            CheckEq("Wait event elapsed is 9999ms", f.events[0].value.elapsed, 9999u);
        }
        CheckEq("Consumed 1 clock sample", f.timeIndex, 1u);

        ClearObservations(f);
        Times(f, {10100u, 10147u});
        CheckEq("10000ms sample returns Terminal",
                static_cast<unsigned>(owner.TryApply("boundary", Ports(f))),
                static_cast<unsigned>(LocalMatchMapAttempt::Terminal));
        if (!f.events.empty()) {
            CheckEq("Reason is readiness_deadline",
                    f.events[0].reason, std::string("readiness_deadline"));
            CheckEq("Diagnostic elapsed uses second clock sample (10047ms)",
                    f.events[0].value.elapsed, 10047u);
            CheckEq("Event observed Pending before Terminal",
                    static_cast<unsigned>(f.events[0].state),
                    static_cast<unsigned>(LocalMatchMapState::Pending));
        }
        CheckEq("Consumed 2 clock samples", f.timeIndex, 2u);
        CheckNoRetry(owner, f, "Deadline terminal is not retried");
    });

    allure::step("Verify 32-bit DWORD tick wraparound across 0xFFFFFFFF", [&]() {
        LocalMatchMapSelection owner;
        Fixture f;
        CheckTrue("Capture at 0xFFFFFFF0 succeeds", Capture(owner, f, 0xFFFFFFF0u));
        ClearObservations(f);
        f.match.status = LocalMatchMapMatchStatus::ManagerNotReady;
        Times(f, {0x26FFu});
        CheckEq("Wrapped 9999ms returns Waiting",
                static_cast<unsigned>(owner.TryApply("wrap below", Ports(f))),
                static_cast<unsigned>(LocalMatchMapAttempt::Waiting));
        if (!f.events.empty()) {
            CheckEq("Wrapped wait elapsed is 9999ms", f.events[0].value.elapsed, 9999u);
        }
        ClearObservations(f);
        Times(f, {0x2700u, 0x2701u});
        CheckEq("Wrapped 10000ms returns Terminal",
                static_cast<unsigned>(owner.TryApply("wrap boundary", Ports(f))),
                static_cast<unsigned>(LocalMatchMapAttempt::Terminal));
        if (!f.events.empty()) {
            CheckEq("Wrapped terminal elapsed is 10001ms", f.events[0].value.elapsed, 10001u);
            CheckEq("Wrapped terminal reason is readiness_deadline",
                    f.events[0].reason, std::string("readiness_deadline"));
        }
    });

    allure::step("Verify zero start tick diagnostic exception and intermediate deadline checkpoints", [&]() {
        LocalMatchMapSelection zeroOwner;
        Fixture zeroF;
        CheckTrue("Zero-start capture succeeds", Capture(zeroOwner, zeroF, 0u));
        ClearObservations(zeroF);
        zeroF.sessionReadable = false;
        Times(zeroF, {5u, 77u});
        CheckEq("Zero-start terminal returns Terminal",
                static_cast<unsigned>(zeroOwner.TryApply("zero", Ports(zeroF))),
                static_cast<unsigned>(LocalMatchMapAttempt::Terminal));
        if (!zeroF.events.empty()) {
            CheckEq("Zero-start terminal reports elapsed 0", zeroF.events[0].value.elapsed, 0u);
        }
        CheckEq("Zero-start consumes only 1 clock sample", zeroF.timeIndex, 1u);
        CheckTrace("Zero-start skips post-failure clock read",
                   zeroF.trace, {"clock", "session", "event:frozen_generation_changed"});

        LocalMatchMapSelection rosterWaitOwner;
        Fixture rosterWaitF;
        CheckTrue("Roster wait capture succeeds", Capture(rosterWaitOwner, rosterWaitF));
        ClearObservations(rosterWaitF);
        rosterWaitF.roster.status = LocalMatchMapRosterStatus::RosterNotReady;
        Times(rosterWaitF, {101u, 10099u, 50000u});
        CheckEq("Roster wait returns Waiting",
                static_cast<unsigned>(rosterWaitOwner.TryApply("roster wait", Ports(rosterWaitF))),
                static_cast<unsigned>(LocalMatchMapAttempt::Waiting));
        if (!rosterWaitF.events.empty()) {
            CheckEq("Roster wait uses second sample (9999ms)", rosterWaitF.events[0].value.elapsed, 9999u);
        }
        CheckEq("Roster wait consumes 2 samples", rosterWaitF.timeIndex, 2u);
        CheckTrace("Roster wait sampling order",
                   rosterWaitF.trace, {"clock", "session", "thread", "form", "match", "clock",
                                       "roster", "event:roster_not_ready"});

        LocalMatchMapSelection matchDeadlineOwner;
        Fixture matchDeadlineF;
        CheckTrue("Match deadline capture succeeds", Capture(matchDeadlineOwner, matchDeadlineF));
        ClearObservations(matchDeadlineF);
        Times(matchDeadlineF, {101u, 10100u, 10102u});
        CheckEq("Deadline after matching UID returns Terminal",
                static_cast<unsigned>(matchDeadlineOwner.TryApply("match deadline", Ports(matchDeadlineF))),
                static_cast<unsigned>(LocalMatchMapAttempt::Terminal));
        if (!matchDeadlineF.events.empty()) {
            CheckEq("Match deadline reason is readiness_deadline",
                    matchDeadlineF.events[0].reason, std::string("readiness_deadline"));
            CheckEq("Match deadline service is 0 before roster",
                    matchDeadlineF.events[0].value.service, 0u);
        }
        CheckEq("Match deadline trace length is 8", matchDeadlineF.trace.size(), 8u);
        if (matchDeadlineF.trace.size() >= 7u) {
            CheckEq("Match deadline entry 6 is clock", matchDeadlineF.trace[5], std::string("clock"));
            CheckEq("Match deadline entry 7 is clock", matchDeadlineF.trace[6], std::string("clock"));
        }

        LocalMatchMapSelection liveDeadlineOwner;
        Fixture liveDeadlineF;
        CheckTrue("Live deadline capture succeeds", Capture(liveDeadlineOwner, liveDeadlineF));
        ClearObservations(liveDeadlineF);
        Times(liveDeadlineF, {101u, 102u, 10100u, 10103u});
        CheckEq("Deadline after live check returns Terminal",
                static_cast<unsigned>(liveDeadlineOwner.TryApply("live deadline", Ports(liveDeadlineF))),
                static_cast<unsigned>(LocalMatchMapAttempt::Terminal));
        if (!liveDeadlineF.events.empty()) {
            CheckEq("Live deadline reason is readiness_deadline",
                    liveDeadlineF.events[0].reason, std::string("readiness_deadline"));
            CheckEq("Live deadline preserves service",
                    liveDeadlineF.events[0].value.service, kService);
            CheckEq("Live deadline preserves record",
                    liveDeadlineF.events[0].value.record, kRecord);
        }
        CheckEq("Live deadline trace length is 11", liveDeadlineF.trace.size(), 11u);
        if (liveDeadlineF.trace.size() >= 10u) {
            CheckEq("Live deadline entry 8 is live", liveDeadlineF.trace[7], std::string("live"));
            CheckEq("Live deadline entry 9 is clock", liveDeadlineF.trace[8], std::string("clock"));
            CheckEq("Live deadline entry 10 is clock", liveDeadlineF.trace[9], std::string("clock"));
        }
        CheckEq("Zero setter calls on live deadline", liveDeadlineF.setterCalls, 0u);
    });

    allure::step("Verify wait event deduplication and eventual ready application", [&]() {
        LocalMatchMapSelection owner;
        Fixture f;
        CheckTrue("Dedup capture succeeds", Capture(owner, f));
        ClearObservations(f);

        f.match.status = LocalMatchMapMatchStatus::ManagerNotReady;
        CheckEq("First wait returns Waiting",
                static_cast<unsigned>(owner.TryApply("first", Ports(f))),
                static_cast<unsigned>(LocalMatchMapAttempt::Waiting));
        CheckEq("Duplicate wait returns Waiting",
                static_cast<unsigned>(owner.TryApply("same", Ports(f))),
                static_cast<unsigned>(LocalMatchMapAttempt::Waiting));
        CheckEq("Identical wait deduplicated to 1 event", f.events.size(), 1u);
        if (!f.events.empty()) {
            CheckEq("First wait event attempts is 1", f.events[0].value.attempts, 1u);
        }

        f.match.status = LocalMatchMapMatchStatus::MatchInternalNotReady;
        CheckEq("Different wait reason returns Waiting",
                static_cast<unsigned>(owner.TryApply("different", Ports(f))),
                static_cast<unsigned>(LocalMatchMapAttempt::Waiting));
        CheckEq("Changed reason emits 2nd event", f.events.size(), 2u);
        if (f.events.size() >= 2u) {
            CheckEq("Second event reason is matchinternal_not_ready",
                    f.events[1].reason, std::string("matchinternal_not_ready"));
            CheckEq("Second event attempts is 3", f.events[1].value.attempts, 3u);
        }

        f.match.status = LocalMatchMapMatchStatus::ManagerNotReady;
        CheckEq("Returning to earlier wait reason returns Waiting",
                static_cast<unsigned>(owner.TryApply("again", Ports(f))),
                static_cast<unsigned>(LocalMatchMapAttempt::Waiting));
        CheckEq("Returning to earlier reason emits 3rd event", f.events.size(), 3u);
        if (f.events.size() >= 3u) {
            CheckEq("Third event reason is manager_not_ready",
                    f.events[2].reason, std::string("manager_not_ready"));
            CheckEq("Third event attempts is 4", f.events[2].value.attempts, 4u);
        }
        CheckEq("Total attempts is 4", owner.Attempts(), 4u);
        CheckEq("Each attempt sampled session once",
                f.attemptsAtSession, std::vector<unsigned>({1u, 2u, 3u, 4u}));

        f.match.status = LocalMatchMapMatchStatus::Ready;
        const LocalMatchMapAttempt applied = owner.TryApply("ready", Ports(f));
        AttachJson("Dedup to applied state", FormatMapStateJson(owner, f));
        CheckEq("Readiness after waits returns Applied",
                static_cast<unsigned>(applied), static_cast<unsigned>(LocalMatchMapAttempt::Applied));
        CheckEq("Setter called once", f.setterCalls, 1u);
        CheckEq("Total attempts is 5", owner.Attempts(), 5u);
    });
}

TEST(LocalMatchMapSelectionTest, SetterExecutionNestedReentrySuppressionAndRecapture) {
    allure::test()
        .name("Owned descriptor commits once, readback verifies original record, and reentrant ticks are suppressed")
        .description(
            "When all readiness gates pass, `TryApply` passes its stable owned UTF-16 descriptor to the native wide setter, verifies readback on the original roster record, and suppresses reentrant ticks while the setter is on the stack.\n\n"
            "This test verifies that:\n\n"
            "1. mutating the old borrowed key or mutating session/roster during the setter does not affect descriptor ownership or readback on the original record;\n"
            "2. the `Applied` event carries exact service, vtable, setter target, record, UID, capacity, and `readback == 1` fields;\n"
            "3. nested `TryApply` returns `Reentrant` and `SuppressReentrantTick()` suppresses ticks only while inside `Applying`, incrementing `ReentrantTicks()` to `2`;\n"
            "4. a fresh `Capture` resets `Applied` state, attempts, and reentrant tick counters.\n\n"
            "**Technical terms:**\n\n"
            "1. `LocalMatchMapState::Applying` — transient reentrancy-guard state active across `callSetter`.\n"
            "2. `SuppressReentrantTick` — guard queried by UI tick hooks to skip reentrant processing during `Applying`.")
        .epic("Lobby & Session Rules")
        .feature("Local Match Map Persistence & Hook State")
        .story("End-to-end setter execution, readback confirmation, and reentrancy suppression")
        .label("layer", "integration")
        .label("language", "cpp")
        .owner("lss-lobby")
        .severity("critical")
        .tag("cpp");

    allure::step("Execute setter with owned buffer and verify readback diagnostics", [&]() {
        LocalMatchMapSelection owner;
        Fixture capture;
        CheckTrue("Owned-buffer capture succeeds", Capture(owner, capture));
        const char* utf8 = owner.Utf8();
        const wchar_t* wide = owner.Wide();
        std::memcpy(capture.key, "xxxxx", 5u);

        Fixture apply;
        apply.owner = &owner;
        apply.mutateRosterAfterSetter = true;
        apply.mutateSessionAfterSetter = true;
        apply.eaxHint = 0u;
        apply.extraStoredCapacity = 3u;
        Times(apply, {101u, 102u, 103u, 104u});

        const LocalMatchMapAttempt res = owner.TryApply("ready", Ports(apply));
        AttachJson("Applied setter and readback state", FormatMapStateJson(owner, apply));

        CheckEq("TryApply returns Applied",
                static_cast<unsigned>(res), static_cast<unsigned>(LocalMatchMapAttempt::Applied));
        CheckEq("Owner state becomes Applied",
                static_cast<unsigned>(owner.State()), static_cast<unsigned>(LocalMatchMapState::Applied));
        CheckEq("Setter called once", apply.setterCalls, 1u);
        CheckTrue("Owner state was Applying inside setter", apply.applyingInSetter);
        CheckEq("Setter received kService", apply.setterService, kService);
        CheckEq("Setter received kUidLo", apply.setterLo, kUidLo);
        CheckEq("Setter received kUidHi", apply.setterHi, kUidHi);
        CheckTrue("Descriptor data points to owner's Wide buffer", apply.descriptorData == wide);
        CheckEq("Descriptor units is 5", apply.descriptorUnits, 5u);
        CheckEq("Descriptor capacity is 6", apply.descriptorCapacity, 6u);
        CheckTrue("Owner Utf8 pointer unchanged", owner.Utf8() == utf8);
        CheckTrue("Owner Wide pointer unchanged", owner.Wide() == wide);
        CheckEq("Owner Utf8 still holds map_a", std::string(owner.Utf8()), std::string("map_a"));
        CheckEq("Saved buffer NUL-terminated at 5", static_cast<unsigned>(apply.saved[5]), 0u);
        CheckEq("Readback fields called once", apply.fieldsCalls, 1u);
        CheckEq("Readback targeted original kRecord", apply.fieldsRecord, kRecord);
        CheckEq("Readback wide borrow called once", apply.borrowCalls, 1u);
        CheckEq("Readback borrowed kWideToken", apply.borrowedToken, kWideToken);
        CheckEq("Readback borrowed 6 units with NUL", apply.borrowedUnits, 6u);
        CheckEq("One applied event emitted", apply.events.size(), 1u);
        if (!apply.events.empty()) {
            const SeenEvent& ev = apply.events[0];
            CheckEq("Applied event observed Applied state",
                    static_cast<unsigned>(ev.state), static_cast<unsigned>(LocalMatchMapState::Applied));
            CheckEq("Event readback is 1", ev.value.readback, 1u);
            CheckEq("Event storedUnits is 5", ev.value.storedUnits, 5u);
            CheckEq("Event storedCapacity is 9", ev.value.storedCapacity, 9u);
            CheckEq("Event elapsed is 4", ev.value.elapsed, 4u);
            CheckEq("Event service is kService", ev.value.service, kService);
            CheckEq("Event record is kRecord", ev.value.record, kRecord);
            CheckEq("Event serviceVtable is 0x5500", ev.value.serviceVtable, 0x5500u);
            CheckEq("Event setterTarget is 0x6600", ev.value.setterTarget, 0x6600u);
            CheckEq("Event recordState is 7", ev.value.recordState, 7u);
            CheckEq("Event recordUidLo is kUidLo", ev.value.recordUidLo, kUidLo);
            CheckEq("Event recordUidHi is kUidHi", ev.value.recordUidHi, kUidHi);
        }
        CheckTrace("Setter executes once without post-call session or record lookup",
                   apply.trace, {"clock", "session", "thread", "form", "match", "clock", "roster",
                                 "live", "clock", "abi", "setter", "stored_fields", "stored_text",
                                 "clock", "event:applied"});
        CheckNoRetry(owner, apply, "Applied selection is not retried");
    });

    allure::step("Verify nested reentry suppression during setter and reset on recapture", [&]() {
        LocalMatchMapSelection owner;
        Fixture f;
        CheckTrue("Nested capture succeeds", Capture(owner, f));
        ClearObservations(f);
        f.nested = true;
        const LocalMatchMapAttempt outerRes = owner.TryApply("outer", Ports(f));
        CheckEq("Outer TryApply returns Applied",
                static_cast<unsigned>(outerRes), static_cast<unsigned>(LocalMatchMapAttempt::Applied));
        CheckEq("Nested TryApply returned Reentrant",
                static_cast<unsigned>(f.nestedResult), static_cast<unsigned>(LocalMatchMapAttempt::Reentrant));
        CheckEq("Setter called once", f.setterCalls, 1u);
        CheckEq("Attempts remained 1", owner.Attempts(), 1u);
        CheckEq("ReentrantTicks counted 2", owner.ReentrantTicks(), 2u);
        if (!f.events.empty()) {
            CheckEq("Applied event reports reentrantTicks 2", f.events[0].value.reentrantTicks, 2u);
        }
        f.trace.push_back("outer_continuation");
        if (!owner.SuppressReentrantTick()) {
            f.trace.push_back("tick_enable");
            f.trace.push_back("tick_generic_reentry");
            f.trace.push_back("tick_persistence");
        }
        AttachJson("Nested reentry trace", FormatMapStateJson(owner, f));
        CheckTrace("Nested tick suppresses enable/reentry/persistence until outer continuation",
                   f.trace, {"clock", "session", "thread", "form", "match", "clock", "roster",
                             "live", "clock", "abi", "setter", "nested_try", "nested_tick",
                             "tick_suppressed", "setter_continues", "stored_fields", "stored_text",
                             "clock", "event:applied", "outer_continuation", "tick_enable",
                             "tick_generic_reentry", "tick_persistence"});

        f.verifyReset = true;
        f.nested = false;
        ClearObservations(f);
        CheckTrue("Recapture after Applied succeeds", Capture(owner, f, 200u));
        CheckTrue("Recapture reset all fields and buffers", f.sawReset);
        CheckEq("Attempts reset to 0", owner.Attempts(), 0u);
        CheckEq("ReentrantTicks reset to 0", owner.ReentrantTicks(), 0u);
        CheckEq("StartTick updated to 200", owner.StartTick(), 200u);
    });
}

} // namespace
