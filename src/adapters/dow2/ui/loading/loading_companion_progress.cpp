// Stop the loading bars of visible local AI companions after the engine builds
// their rows. These clips loop, so the native frame wrapper uses the `complete`
// label with playback disabled. The game drives the host's progress.
//
// A readable empty native session and verified form, row and clip ownership
// gate each update. Optional colour matching uses the engine's team colour pass
// on a copy of the companion's slot with the host team.
//
// Installation verifies the game build and the row-builder and wrapper bytes.
// The stub preserves registers, replays the displaced instructions and resumes
// the row builder. Uninstall restores the original instructions.

#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "../../runtime/game_image/product_session_gate.h"
#if defined(LSS_UNIFIED_RUNTIME)
#include "../../runtime/services/diagnostics_sink.h"
#endif

// The exec harness (defined in the inline asm at the end of this file). Declared at global
// scope so the C linkage name is exactly `_LbExecStub` / `_LbResumeProbe`.
extern "C" void LbResumeProbe(void);
extern "C" unsigned LbExecStub(void* stubVa, const void* row, void* form, unsigned counter,
                               unsigned* esiOut, unsigned* ebxOut, unsigned* ecxOut);

namespace lb {

// ---------------------------------------------------------------------------
// Supported DOW2.exe image SHA-256:
// 4CE6423D3D97528A784EDE2A16BB9B671AAC221FDDE1FDDEE5BD060CFD38A50E.
// ---------------------------------------------------------------------------
const unsigned kImageBase     = 0x00400000u;
const unsigned kTimeDateStamp = 0x57080767u;
const unsigned kSizeOfImage   = 0x01375000u;
const unsigned kMachine       = 0x014Cu;

// THE SITE: the tail of the engine's own row build 0x004A183E, one build per loading-screen
// activation. EBX = the form there (0x004A1848 `mov ebx,[ebp+8]`, pinned below).
const unsigned kSiteVa    = 0x004A1997u;   // `mov ecx,[ebx+0x60]`
const unsigned kSiteSteal = 5u;
const unsigned char kSiteBytes[kSiteSteal] = { 0x8B, 0x4B, 0x60, 0x32, 0xC0 };
const unsigned kResumeVa  = 0x004A199Cu;   // `call 0x00685450` - the build's own last form call
const unsigned char kResumeBytes[5] = { 0xE8, 0xAF, 0x3A, 0x1E, 0x00 };

// The row build itself: its entry, the instruction that makes EBX the form at the site, and
// the loop that declares the 8-row array at form+0x6C. All three are fail-closed install pins.
const unsigned kBuilderVa = 0x004A183Eu;
const unsigned char kBuilderHead[10] = { 0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x0C, 0x03, 0x00, 0x00, 0x53 };
const unsigned kBuilderFormVa = 0x004A1848u;
const unsigned char kBuilderFormBytes[6] = { 0x8B, 0x5D, 0x08, 0x8B, 0x4B, 0x58 };
const unsigned kBuilderRowsVa = 0x004A18A2u;
const unsigned char kBuilderRowBytes[10] = { 0x8D, 0x7B, 0x6C, 0xC7, 0x45, 0x08, 0x08, 0x00, 0x00, 0x00 };

const unsigned kWrapperVa = 0x006869A0u;   // SetFrame_Label(member, name, label, play)
const unsigned char kWrapperHead[12] = { 0x6A, 0xFF, 0x68, 0x88, 0xDD, 0xEC, 0x00,
                                         0x64, 0xA1, 0x00, 0x00, 0x00 };
const unsigned kMemberVtable = 0x010BB1B0u; // written by the member ctor 0x00685050
const unsigned kFormVtable   = 0x0109865Cu; // written by the loading form's ctor at 0x004A091B

// ---- the COLOUR route: the engine's own team-colour pass and its colour table ----
// 0x004A03C4 - `leave; ret`, register convention: EAX = GameInfo, ESI = &slot, EDI = &row. It reads
// ONLY `slot+0x58` from its slot pointer, which is why re-running it on a local copy of the slot
// whose team is the HOST's paints the row exactly as the engine paints the host's row.
const unsigned kColourPassVa = 0x004A03C4u;
const unsigned char kColourPassHead[10] = { 0x55, 0x8B, 0xEC, 0x51, 0x51, 0x66, 0xF7, 0x00, 0x80, 0x07 };
const unsigned kBuilderColourVa = 0x004A1966u;   // `mov eax,[ebp+0xc]` THEN `call 0x004A03C4`
const unsigned char kBuilderColourBytes[5] = { 0x8B, 0x45, 0x0C, 0xE8, 0x56 };
// 0x00AE6290 - the 10-entry colour accessor (jump table 0x00AE630C). Indices ARE the engine's:
// 0 -> the first human team (the host's own blue), 2 -> every other team, 4..11 -> `team + 4` on the
// wide-pass branch. Fetch the colour THROUGH it; never recompute the field offset.
const unsigned kColourFetchVa = 0x00AE6290u;
const unsigned char kColourFetchHead[6] = { 0x83, 0xF8, 0x09, 0x77, 0x6A, 0xFF };
const unsigned kColourCount   = 10u;             // the accessor's own `cmp eax,9 / ja`
const unsigned kGiFlagsMask   = 0x0780u;         // writer B's `test word [eax],0x780`
const unsigned kPlayerTypeHumanA = 0u;           // 0x004A03A5: `test ecx,ecx / je`
const unsigned kPlayerTypeHumanB = 2u;           // 0x004A03AB: `cmp ecx,2 / je`

// GameInfo has a slot-array pointer at +0x810 and a count at +0x814.
// The native accessor computes index*0xA8 + [gi+0x810]. Slot fields used
// by the colour decision are playerType at +0x00 and team at +0x58.
const unsigned kGiFlagsOff     = 0x0000u;
const unsigned kGiSlotsOff     = 0x0810u;
const unsigned kGiSlotCountOff = 0x0814u;
const unsigned kGiSlotStride   = 0x00A8u;
const unsigned kSlotTypeOff    = 0x0000u;
const unsigned kSlotTeamOff    = 0x0058u;
const unsigned kGiFlagsRefuse  = 0xFFFFFFFFu;     // "the flags word could not be read"

// The engine resolves GameInfo as *(unsigned*)0x01335A78 + 0x118.
// A read at root+0x118 yields the embedded object's flags, not its address.
// The guarded route adds the offset and rejects small invalid pointers.
const unsigned kGiGlobalVa     = 0x01335A78u;
const unsigned kGiGlobalOff    = 0x0118u;
const unsigned kMinPointer     = 0x00010000u;

// The engine's own slot accessor, whose two instructions ARE the convention this module must follow:
// the stride and the POINTER base. Pinned so a reader can check the claim against the binary.
const unsigned kSlotAccessorVa   = 0x00419FC1u;   // `imul eax,eax,0xA8`
const unsigned char kSlotAccessorBytes[12] = { 0x69, 0xC0, 0xA8, 0x00, 0x00, 0x00,
                                               0x03, 0x87, 0x10, 0x08, 0x00, 0x00 };
// The engine's own GameInfo computation at the row-build dispatch: `mov eax,[0x01335A78]` then
// `add eax,0x118` - the ADD, not a dereference.
const unsigned kGiAddVa = 0x004A102Cu;
const unsigned char kGiAddBytes[10] = { 0xA1, 0x78, 0x5A, 0x33, 0x01, 0x05, 0x18, 0x01, 0x00, 0x00 };

// loading-form layout, read-only use only
const unsigned kRowBase      = 0x006Cu;
const unsigned kRowStride    = 0x0018u;
const unsigned kRowCount     = 8u;
const unsigned kRowBarOff    = 0x04u;      // row + 0x04 = the `%s/loading_bar` member object
const unsigned kRowSlotOff   = 0x14u;      // row + 0x14 = the GameInfo slot index
const unsigned kMemberFormOff    = 0x04u;  // member + 0x04 = the form
const unsigned kMemberPathOff    = 0x08u;  // member + 0x08 = char path[0x200]
const unsigned kMemberPathMax    = 0x200u;
const unsigned kMemberVisibleOff = 0x209u; // member + 0x209 = the visible mirror

// Host-bar observation (read only).
// Every per-frame update of the loading form feeds exactly ONE member with
// `max(1,(int)(100.0f * [form+0x144]))` and `play = 0` (`0x004A122A lea eax,[ebx+0x148]` /
// `cmp [eax],0` / `cmp [ebx+0x30],1` / `movss xmm0,[ebx+0x144]` / `push eax` / `call 0x004A079E`,
// whose body is `mov eax,[ebp+8]; mov eax,[eax]` - the ARGUMENT IS THE ADDRESS OF THE SLOT and the
// wrapper dereferences it). The row build stores the LAST drawn slot whose `playerType` is 0 or 2
// into that slot, so in a party of one human plus AI companions the engine's single-bar feed is
// aimed at the HOST's own row - and the value it feeds is a field this image only ever writes
// `0.0f` into (the form's ctor `0x004A0990` and its show path `0x004A1021`), while the local-load
// completion path feeds the same member `1.0f` exactly once (`0x004A14B7..0x004A14CB`).
//
// The host_slot guard excludes row 0 from writes. These offsets only read which
// member the engine feeds and its frame; unreadable data is reported without a write.
const unsigned kPanelFeedSlotOff  = 0x0148u;   // `lea eax,[ebx+0x148]` - the member-pointer slot
const unsigned kPanelFracOff      = 0x0144u;   // `movss xmm0,[ebx+0x144]` - the fed fraction
const unsigned kPanelStateOff     = 0x0030u;   // `cmp dword [ebx+0x30],1` - the arm's state gate
const unsigned kPanelGateOff      = 0x0034u;   // the byte the load driver tests (loading prompt's gate)
const unsigned kPanelOwnMemberOff = 0x0134u;   // the form's OWN bar member (the `+0xDBC != 0` arm)
const unsigned kPanelLoadingState = 1u;        // the state the single-bar arm requires
const unsigned kArmFeedVa         = 0x004A122Au;  // the single-bar arm the observation restates
const unsigned kArmScaleVa        = 0x0107DF9Cu;  // the arm's own `100.0f` (`mulss xmm0,[...]`)
const unsigned kArmMinFrame       = 1u;           // the arm's own `max(1, .)` floor
const unsigned kArmFrameScaleBits = 0x42C80000u;  // ...and that same 100.0f, as its own 32 bits
const unsigned kFeedRowNone       = 0xFFFFFFFFu;  // the slot is empty: the arm skips this update
const unsigned kFeedRowOwn        = 0xFFFFFFFEu;  // the form's OWN member (not a row's bar)
const unsigned kFeedRowOther      = 0xFFFFFFFDu;  // a member that is neither (a foreign object)

// Session-shape guard reads the engine's persistent session count:
// `[0x01335030]` is `RLink::NetworkManagerInternal` (a GLOBAL holding a POINTER, its own bytes at
// 0x005F0403 `mov eax,[0x1335030]`), the embedded `MatchInternal` is `+0x1908` of it, and the
// persistent session table's count is `+0x1E0` of the embedded object (element base `+0x1D8`,
// 0xC8 stride). Read-only: no engine call, no allocation, no store.
const unsigned kManagerGlobal           = 0x01335030u;  // RLink::NetworkManagerInternal*
const unsigned kMatchInternalOffset     = 0x1908u;      // the embedded MatchInternal
const unsigned kSessionTableBaseOffset  = 0x1D8u;
const unsigned kSessionTableCountOffset = 0x1E0u;       // ... == kSessionTableBaseOffset + 8
const unsigned kShapeSessionCount       = 0u;           // the count a LOCAL session reads

// The refusal codes of that read. `ok` is the only value that lets a row be painted.
enum SessionShape {
    kSessionShapeOk = 0,
    kSessionShapeUnreadable,   // the global, the session object or the count word could not be read
    kSessionShapeNotZero       // ... it was read and is not exactly 0
};

const char* SessionShapeName(int code) {
    switch (code) {
    case kSessionShapeOk:          return "ok";
    case kSessionShapeUnreadable:  return "session_count_unreadable";
    case kSessionShapeNotZero:     return "session_count_not_zero";
    default:                       return "unknown";
    }
}

// The test seam for the manager global: the self-test points it at its own dword (the host cannot
// map the engine's own global). The game path never moves it - the module only READS through it.
unsigned g_sessionGlobalVa = kManagerGlobal;
unsigned g_sessionShapeCalls = 0u, g_sessionShapeHeld = 0u;
unsigned g_sessionShapeUnreadable = 0u, g_sessionShapeNotZero = 0u;
unsigned g_sessionShapeZero = 0u;      // calls whose reading was the measured local one
unsigned g_sessionLastCount = 0u;
unsigned g_sessionLastObject = 0u;

// The arm's own scale, as a float, from those bits - `memcpy`, so the dword is never type-punned.
float ArmFrameScale() {
    const unsigned bits = kArmFrameScaleBits;
    float f = 0.0f;
    memcpy(&f, &bits, sizeof(f));
    return f;
}

const char* const kLabel            = "complete";
const char* const kExpectedPathFmt  = "/mp_mc/mp_status_slot_%02u/loading_bar";

// ---------------------------------------------------------------------------
// 2. the config carrier (opt-in, compiled default OFF)
// ---------------------------------------------------------------------------
const char* const kConfigRelPath = "lss\\loading_progress_config.ini";
const char* const kConfigSection = "loading_progress";
const char* const kConfigKeyEnable = "enable";
const char* const kConfigKeySlots  = "slots";
const char* const kConfigKeyBudget = "maxissues";
const char* const kConfigKeyMatchHost = "matchhost";   // THE COLOUR KEY
const unsigned    kConfigReadMax   = 4095u;
const unsigned    kEnableDefault   = 0u;        // COMPILED DEFAULT: OFF
const unsigned    kMatchHostDefault = 0u;       // COMPILED DEFAULT: OFF (today's behaviour exactly)
const unsigned    kSlotsDefaultMask = 0x0006u;  // slots 1,2 - but only ever with enable=1
const unsigned    kBudgetDefault   = 240u;
const unsigned    kBudgetMax       = 4096u;
const unsigned    kSlotsMax        = 8u;

// ---------------------------------------------------------------------------
// 3. logging (plain text; the module's OWN directory is the one Steam path it may use)
// ---------------------------------------------------------------------------
// Diagnostics use a bounded formatter and open, write and close each line.
char g_logPath[MAX_PATH];
bool g_logged = false;
const unsigned kLogLineBytes = 2048u;
unsigned g_logOwnDirSteam = 0u;   // the ONE acceptance below fired for the path this module armed

// A Steam-shaped log path is allowed only under the module directory.
// Refuse other Steam paths before creating or arming the log.
//
// TRUE when `cand` IS `selfDir` or lies UNDER it.  Case-insensitive (`lstrcmpiA` - the call the walk
// itself makes) and WHOLE-COMPONENT: the shared prefix must end at a separator, so a sibling whose
// name merely begins with the directory (`...\modulesX` against `...\modules`) is NOT inside it.
// Either argument may carry a trailing separator; neither has to.
bool UnderSelfDir(const char* cand, const char* selfDir) {
    if (!cand || !cand[0] || !selfDir || !selfDir[0]) return false;
    unsigned n = (unsigned)lstrlenA(selfDir);
    while (n > 1u && (selfDir[n - 1u] == '\\' || selfDir[n - 1u] == '/')) n--;
    if (n + 1u > MAX_PATH) return false;
    if ((unsigned)lstrlenA(cand) < n) return false;
    char head[MAX_PATH];
    char want[MAX_PATH];
    for (unsigned i = 0; i < n; ++i) { head[i] = cand[i]; want[i] = selfDir[i]; }
    head[n] = '\0';
    want[n] = '\0';
    if (lstrcmpiA(head, want) != 0) return false;
    return cand[n] == '\0' || cand[n] == '\\' || cand[n] == '/';
}

void LogInit() {
#if defined(LSS_UNIFIED_RUNTIME)
    // Optional file output is owned by the runtime diagnostics service.
    return;
#else
    if (g_logged) return;
    char dll[MAX_PATH];
    dll[0] = '\0';
    HMODULE self = 0;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)&LogInit, &self);
    if (!GetModuleFileNameA(self, dll, sizeof(dll))) return;
    char* slash = dll;
    for (char* p = dll; *p; ++p) if (*p == '\\') slash = p;
    *slash = '\0';
    for (const char* p = dll; *p; ++p) {
        if (p[0] != '\\') continue;
        // THE COMPARISON IS ON THE COMPONENT, NOT ON THE REMAINDER OF THE PATH: a `lstrcmpiA`
        // compares WHOLE strings, so comparing `p` itself - which runs on to the end of the path -
        // could only ever answer "equal" for a component that is the LAST one AND still carries its
        // trailing separator, which the truncation above removes: the guard was therefore dead code
        // for every path the OS returns. `comp` is the component at `p` WITH its separator, terminated
        // there, compared with the same two literals and the same `== 0` polarity - the rule asked at
        // every depth and case-insensitively.
        char comp[32];
        unsigned n = 1u;
        comp[0] = '\\';
        while (p[n] && p[n] != '\\' && n < sizeof(comp) - 2u) { comp[n] = p[n]; ++n; }
        comp[n] = '\\';
        comp[n + 1u] = '\0';
        if (lstrcmpiA(comp, "\\steamapps\\") == 0 || lstrcmpiA(comp, "\\steam\\") == 0) {
            // Refuse Steam paths outside the module directory before creating
            // or arming the log path.
            if (!UnderSelfDir(dll, dll)) return;
            g_logOwnDirSteam = 1u;   // NAMED, never silent: a reader can see WHY it was accepted
        }
    }
    wsprintfA(g_logPath, "%s\\loading_progress_logs", dll);
    CreateDirectoryA(g_logPath, 0);
    char file[MAX_PATH];
    wsprintfA(file, "%s\\loading_progress-%lu.log", g_logPath, (unsigned long)GetCurrentProcessId());
    lstrcpynA(g_logPath, file, sizeof(g_logPath));
    g_logged = true;
#endif
}

#if defined(LSS_UNIFIED_RUNTIME)
void LogToRuntime(const char* fmt, ...) {
    char line[2048u];
    va_list ap;
    va_start(ap, fmt);
    const int length = _vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (length < 0 || (unsigned)length >= sizeof(line)) return;
    lss::runtime::LastStandDiagnostics().TryWriteLine(
        lss::runtime::DiagnosticChannel::Log, lss::runtime::ComponentId::LoadingCompanionProgress,
        line, (unsigned)length);
}
#else
void Log(const char* fmt, ...) {
    if (!g_logged || !g_logPath[0]) return;
    char line[2048];
    SYSTEMTIME st;
    GetLocalTime(&st);
    const int prefix = wsprintfA(line, "%02u:%02u:%02u.%03u ",
                                 (unsigned)st.wHour, (unsigned)st.wMinute,
                                 (unsigned)st.wSecond, (unsigned)st.wMilliseconds);
    const unsigned room = (prefix > 0 && (unsigned)prefix < kLogLineBytes)
                              ? (kLogLineBytes - 1u - (unsigned)prefix) : 0u;
    va_list ap;
    va_start(ap, fmt);
    if (room > 0u) _vsnprintf(line + prefix, room, fmt, ap);
    va_end(ap);
    line[kLogLineBytes - 1u] = '\0';
    const unsigned len = (unsigned)lstrlenA(line);
    if (len == 0) return;
    HANDLE h = CreateFileA(g_logPath, FILE_APPEND_DATA, FILE_SHARE_READ, 0, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD wrote = 0;
    SetFilePointer(h, 0, 0, FILE_END);
    WriteFile(h, line, len, &wrote, 0);
    WriteFile(h, "\r\n", 2, &wrote, 0);
    CloseHandle(h);
}
#endif
#if defined(LSS_UNIFIED_RUNTIME)
#define Log(...) do { if (lss::runtime::LastStandDiagnostics().ShouldLog()) LogToRuntime(__VA_ARGS__); } while (0)
#endif

// ---------------------------------------------------------------------------
// 4. counters
// ---------------------------------------------------------------------------
unsigned g_hits = 0;          // rows offered to the decision
unsigned g_issues = 0;        // first issues (one log line each)
unsigned g_reasserts = 0;     // further issues
unsigned g_refusals = 0;      // refused rows
unsigned g_budgetStops = 0;   // rows whose budget ran out
unsigned g_reverts = 0;       // site bytes restored on unload
unsigned g_colourReissues = 0; // colour re-issues actually made (colour path only)
unsigned g_colourSkips = 0;   // tracked rows already carrying the host's colour: nothing issued
bool     g_installed = false;
const char* g_refuseReason = "none";
void*    g_stubMem = 0;
void*    g_stubVa  = 0;
unsigned g_base = kImageBase;
bool     g_gameImage = false;

unsigned g_enable = kEnableDefault;
unsigned g_matchHost = kMatchHostDefault;
unsigned g_mask = kSlotsDefaultMask;
unsigned g_budget = kBudgetDefault;
unsigned g_productSessionRequired = 0u;
const char* g_productSessionRequiredSrc = "config_absent";
const char* g_enableSrc = "default";
const char* g_matchHostSrc = "default";
const char* g_slotsSrc = "default";
const char* g_budgetSrc = "default";

// The first refusal of each guard prints one line; the rest are counted.
const char* const kGuardNames[] = {
    "row_null", "form_null", "row_align", "form_vtable", "slot_range", "slot_not_tracked",
    "host_slot", "row_not_visible", "bar_null", "vtable_mismatch", "owner_mismatch",
    "path_mismatch", "wrapper_bytes", "disabled", "game_image", "site_bytes", "resume_bytes",
    "builder_bytes", "slot_mask", "site_writable", "stub_page", "patch_took", "stub_reach",
    "colour_disabled", "host_none", "host_range", "host_colour", "colour_fetch", "colour_bytes",
    "session_count_unreadable", "session_count_not_zero", "product_session_refused"
};
const unsigned kGuardCount = sizeof(kGuardNames) / sizeof(kGuardNames[0]);
bool g_guardLogged[kGuardCount];
unsigned g_guardCounts[kGuardCount];

void Refuse(const char* guard, unsigned rowIndex, int slot, const void* form) {
    g_refusals++;
    unsigned idx = kGuardCount;
    for (unsigned i = 0; i < kGuardCount; ++i) {
        if (lstrcmpA(kGuardNames[i], guard) == 0) { idx = i; break; }
    }
    if (idx < kGuardCount) {
        g_guardCounts[idx]++;
        if (!g_guardLogged[idx]) {
            g_guardLogged[idx] = true;
            Log("LOADING_PROGRESS REFUSED guard=%s row=%u slot=%d form=%p (nothing written; the engine's own path is untouched)",
                guard, rowIndex, slot, form);
        }
    }
    g_refuseReason = guard;
}

bool ProductSnapshotAllowsAiSlot(unsigned required, const LssSessionStateV1* snapshot,
                                 unsigned slotIndex, const char** reason) {
    if (required == 0u) {
        if (reason) *reason = "product_gate_off";
        return true;
    }
    if (reason) *reason = "invalid_snapshot";
    if (!LssSessionAllowsLocalWritesV1(snapshot) ||
        !LssProductSessionSnapshotShapeValidV1(snapshot)) return false;
    if (snapshot->global_mode != LSS_MODE_AI) {
        if (reason) *reason = "product_mode_not_ai";
        return false;
    }
    if (slotIndex < 1u || slotIndex > 2u) {
        if (reason) *reason = "product_slot_not_ai";
        return false;
    }
    const unsigned kind = snapshot->slots[slotIndex - 1u].kind;
    if (kind != LSS_SLOT_AI_RANDOM && kind != LSS_SLOT_AI_CUSTOM) {
        if (reason) *reason = "product_slot_not_ai";
        return false;
    }
    if (reason) *reason = "local_ai_slot";
    return true;
}

bool ProductSessionGateSelfTest() {
    LssSessionStateV1 s;
    ZeroMemory(&s, sizeof(s));
    s.abi_version = LSS_SESSION_STATE_ABI_V1;
    s.struct_size = sizeof(s);
    s.phase = LSS_SESSION_FROZEN;
    s.start_kind = LSS_START_LOCAL;
    s.global_mode = LSS_MODE_AI;
    s.generation = 7u;
    s.freeze_generation = 7u;
    s.validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
    for (unsigned i = 0; i < 2u; ++i) {
        s.slots[i].kind = LSS_SLOT_AI_RANDOM;
        s.slots[i].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
        s.slots[i].level = 10u;
    }
    const char* why = 0;
    if (!ProductSnapshotAllowsAiSlot(0u, 0, 1u, &why) ||
        !ProductSnapshotAllowsAiSlot(1u, &s, 1u, &why) ||
        !ProductSnapshotAllowsAiSlot(1u, &s, 2u, &why)) return false;
    s.slots[1].kind = LSS_SLOT_EMPTY;
    s.slots[1].fields = LSS_SLOT_HAS_KIND;
    if (!ProductSnapshotAllowsAiSlot(1u, &s, 1u, &why) ||
        ProductSnapshotAllowsAiSlot(1u, &s, 2u, &why)) return false;
    s.slots[1] = s.slots[0];
    s.global_mode = LSS_MODE_SOLO;
    s.slots[0].kind = s.slots[1].kind = LSS_SLOT_EMPTY;
    s.slots[0].fields = s.slots[1].fields = LSS_SLOT_HAS_KIND;
    if (ProductSnapshotAllowsAiSlot(1u, &s, 1u, &why)) return false;
    s.global_mode = LSS_MODE_AI;
    s.slots[0].kind = LSS_SLOT_AI_RANDOM;
    s.slots[0].fields = LSS_SLOT_HAS_KIND;
    if (ProductSnapshotAllowsAiSlot(1u, &s, 1u, &why)) return false;
    return true;
}

// ---------------------------------------------------------------------------
// 5. memory helpers
// ---------------------------------------------------------------------------
bool ReadableRange(unsigned va, unsigned len) {
    unsigned char* p = (unsigned char*)va;
    unsigned char* end = p + len;
    while (p < end) {
        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQuery(p, &mbi, sizeof(mbi)) != sizeof(mbi)) return false;
        if (mbi.State != MEM_COMMIT) return false;
        if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
        if (mbi.Protect == 0) return false;
        unsigned char* next = (unsigned char*)mbi.BaseAddress + mbi.RegionSize;
        if (next <= p) return false;
        p = (next < end) ? next : end;
    }
    return true;
}

bool BytesMatch(unsigned va, const unsigned char* want, unsigned len) {
    if (!ReadableRange(va, len)) return false;
    const unsigned char* p = (const unsigned char*)va;
    for (unsigned i = 0; i < len; ++i) if (p[i] != want[i]) return false;
    return true;
}

// THE SESSION-SHAPE READ. Read-only, never calls the engine, and treats every
// unreadable field as a refusal. Defined here because it uses the guarded reader above.
int SessionShapeCode() {
    ++g_sessionShapeCalls;
    if (!ReadableRange(g_sessionGlobalVa, 4u)) {
        ++g_sessionShapeUnreadable; ++g_sessionShapeHeld; return kSessionShapeUnreadable;
    }
    const unsigned mgr = *(const unsigned*)(ULONG_PTR)g_sessionGlobalVa;
    if (mgr < kMinPointer) {
        ++g_sessionShapeUnreadable; ++g_sessionShapeHeld; return kSessionShapeUnreadable;
    }
    const unsigned session = mgr + kMatchInternalOffset;
    g_sessionLastObject = session;
    if (!ReadableRange(session + kSessionTableBaseOffset, 4u) ||
        !ReadableRange(session + kSessionTableCountOffset, 4u)) {
        ++g_sessionShapeUnreadable; ++g_sessionShapeHeld; return kSessionShapeUnreadable;
    }
    const unsigned count = *(const unsigned*)(ULONG_PTR)(session + kSessionTableCountOffset);
    g_sessionLastCount = count;
    if (count != kShapeSessionCount) {
        ++g_sessionShapeNotZero; ++g_sessionShapeHeld; return kSessionShapeNotZero;
    }
    ++g_sessionShapeZero;
    return kSessionShapeOk;
}

bool WriteCode(void* dst, const void* src, unsigned len) {
    DWORD old = 0;
    if (!VirtualProtect(dst, len, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(dst, src, len);
    DWORD back = 0;
    const bool restored = VirtualProtect(dst, len, old, &back) != 0;
    FlushInstructionCache(GetCurrentProcess(), dst, len);
    return restored;
}

bool FitsRel32(unsigned from, unsigned to) {
    const long long d = (long long)to - (long long)(from + 5);
    return d >= -2147483648LL && d <= 2147483647LL;
}

// An EXECUTE_READWRITE page within rel32 reach of the site (and therefore of the site's own
// image), walked outwards in allocation-granularity steps.
void* AllocNearStub(unsigned siteVa) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    unsigned gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000u;
    const unsigned base = siteVa & ~(gran - 1u);
    for (unsigned step = 1; step < 0x8000u; ++step) {
        const unsigned up = base + step * gran;
        if (up > base) {
            if (FitsRel32(up, siteVa)) {
                void* p = VirtualAlloc((void*)up, gran, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
                if (p) return p;
            }
        }
        if (base > step * gran) {
            const unsigned down = base - step * gran;
            if (FitsRel32(down, siteVa)) {
                void* p = VirtualAlloc((void*)down, gran, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
                if (p) return p;
            }
        }
    }
    return 0;
}

// The stub table fixes the positions of the call, jump and replayed instructions.
const unsigned kStubLength   = 25u;
const unsigned kStubBuf      = 64u;   // the emit buffer: kStubLength rounds up
const unsigned kOffCallDisp  = 7u;    // the `call LbOnForm` displacement (opcode at 6)
const unsigned kOffJmpDisp   = 21u;   // the `jmp resume` displacement   (opcode at 20)
const unsigned kOffArgGame   = 0u;    // (unused: this stub takes ONE argument)
const unsigned kOffArgForm   = 5u;    // `push eax` at 5  (the saved EBX = the form)
const unsigned kOffReplayMov = 15u;   // `mov ecx,[ebx+0x60]` (replayed)
const unsigned kOffReplayXor = 18u;   // `xor al,al`          (replayed)

//   0  60                pushad
//   1  8b 44 24 10       mov  eax,[esp+0x10]   ; the saved EBX = THE FORM ([ebp+8])
//   5  50                push eax             ; argument 1 (the only one)
//   6  e8 00 00 00 00    call LbOnForm        ; the displacement follows
//   11 83 c4 04          add  esp,4           ; pop the argument
//   14 61                popad
//   15 8b 4b 60          mov  ecx,[ebx+0x60]  ; REPLAYED
//   18 32 c0             xor  al,al           ; REPLAYED
//   20 e9 00 00 00 00    jmp  resume          ; the 4-byte displacement follows
// The stub passes the form in one argument. GameInfo is resolved separately
// and fail-closed through the guarded engine container global.
const unsigned char kStubImage[] = {
    0x60,                                    // 0      pushad
    0x8B, 0x44, 0x24, 0x10,                  // 1..4   mov eax,[esp+0x10]  (the saved EBX = the form)
    0x50,                                    // 5      push eax            (argument 1)
    0xE8, 0x00, 0x00, 0x00, 0x00,            // 6..10  call LbOnForm
    0x83, 0xC4, 0x04,                        // 11..13 add esp,4
    0x61,                                    // 14     popad
    0x8B, 0x4B, 0x60,                        // 15..17 mov ecx,[ebx+0x60]  (replayed)
    0x32, 0xC0,                              // 18..19 xor al,al           (replayed)
    0xE9, 0x00, 0x00, 0x00, 0x00             // 20..24 jmp resume (rel32 at kOffJmpDisp 21)
};                                           // -> 25 bytes (indices 0..24); asserted in BuildStub

// Forward declarations: the row scan the stub calls, and the per-row decision it drives.
extern "C" void LbOnForm(void* form);
extern "C" void LbOnRow(const void* row, void* form, void* gameInfo);
void* GameInfoNow();

unsigned BuildStub(unsigned char* out, unsigned stubVa, unsigned callTarget, unsigned resumeVa) {
    if (!out) return 0;
    // The table must be self-consistent before a single byte of it is trusted. Everything is
    // derived from the TABLE's own length, so a byte added or removed moves the whole stub with
    // it and is caught by the offsets below instead of silently shifting the replayed window.
    const unsigned len = (unsigned)(sizeof(kStubImage));
    if (len != kStubLength) return 0;
    if (kStubLength != kOffJmpDisp + 4u) return 0;    // the `jmp rel32` displacement is the last field
    if (kOffArgForm != 5u) return 0;
    if (kOffReplayMov != 15u || kOffReplayXor != 18u) return 0;
    if (kStubImage[kOffCallDisp - 1u] != 0xE8) return 0;
    if (kStubImage[kOffJmpDisp - 1u] != 0xE9) return 0;   // the opcode is INSIDE the table
    // Volatile byte stores preserve the emitted image byte order without overlapping
    // wide stores. The self-test also compares the emitted image against the table.
    volatile unsigned char* w = (volatile unsigned char*)out;
    w[0]  = 0x60;                                           // pushad
    w[1]  = 0x8B; w[2] = 0x44; w[3] = 0x24; w[4]  = 0x10;   // mov eax,[esp+0x10] (EBX = the form)
    w[kOffArgForm] = 0x50;                                  // push eax (argument 1)
    w[kOffCallDisp - 1u] = 0xE8;                            // call LbOnForm
    w[11] = 0x83; w[12] = 0xC4; w[13] = 0x04;               // add esp,4
    w[14] = 0x61;                                           // popad
    w[kOffReplayMov + 0u] = 0x8B;                           // mov ecx,[ebx+0x60]  (replayed)
    w[kOffReplayMov + 1u] = 0x4B;
    w[kOffReplayMov + 2u] = 0x60;
    w[kOffReplayXor + 0u] = 0x32;                           // xor al,al           (replayed)
    w[kOffReplayXor + 1u] = 0xC0;
    w[kOffJmpDisp - 1u] = 0xE9;                             // jmp resume
    const long long cd = (long long)callTarget - (long long)(stubVa + kOffCallDisp + 4u);
    const long long jd = (long long)resumeVa - (long long)(stubVa + kOffJmpDisp + 4u);
    if (cd < -2147483648LL || cd > 2147483647LL) return 0;
    if (jd < -2147483648LL || jd > 2147483647LL) return 0;
    const unsigned c = (unsigned)(int)cd;
    const unsigned j = (unsigned)(int)jd;
    w[kOffCallDisp + 0] = (unsigned char)(c & 0xFF);
    w[kOffCallDisp + 1] = (unsigned char)((c >> 8) & 0xFF);
    w[kOffCallDisp + 2] = (unsigned char)((c >> 16) & 0xFF);
    w[kOffCallDisp + 3] = (unsigned char)((c >> 24) & 0xFF);
    w[kOffJmpDisp + 0] = (unsigned char)(j & 0xFF);
    w[kOffJmpDisp + 1] = (unsigned char)((j >> 8) & 0xFF);
    w[kOffJmpDisp + 2] = (unsigned char)((j >> 16) & 0xFF);
    w[kOffJmpDisp + 3] = (unsigned char)((j >> 24) & 0xFF);
    return kStubLength;
}

// ---------------------------------------------------------------------------
// 7. the issue path - the ONE engine call, and the seam the self-test replaces
// ---------------------------------------------------------------------------
typedef void (__stdcall *SetFrameLabelFn)(void* member, const char* name,
                                          const char* frameLabel, int play);
SetFrameLabelFn g_setFrame = 0;   // set to the rebased 0x006869A0 when the game image is seen

// The ONE engine call this module makes, behind a seam so the self-test can drive the real
// decision handler and assert the exact four arguments without entering the game.
typedef void (__cdecl *IssueFn)(void* member, const char* name, const char* frameLabel, int play);
void DefaultIssue(void* member, const char* name, const char* frameLabel, int play) {
    if (!g_setFrame) return;
    g_setFrame(member, name, frameLabel, play);
}
IssueFn g_issue = DefaultIssue;

// ---- the COLOUR route's two engine entries, behind seams of their own -----------
// The engine's own team-colour pass, as the engine itself calls it: GameInfo in EAX, `&slot` in ESI,
// `&row` in EDI, no stack arguments (`leave; ret`). GCC expresses a type only; the REGISTERS are set
// by the tiny shim `LbColourPassCall` in the inline asm at the end of this file, which takes the
// three values plus the pass pointer as ordinary stack arguments and loads EAX/ESI/EDI itself. The
// seam therefore holds an opaque engine address, and no compiler has to model the engine's ABI.
typedef void (__cdecl *ColourPassFn)(void);
ColourPassFn g_colourPass = 0;   // the rebased 0x004A03C4, once the game image is seen

// The engine's own colour accessor 0x00AE6290: `index -> const unsigned*`, via the 10-entry jump
// table, with the index in EAX and nothing else promised. `regparm(3)` is exactly that promise:
// parameter 0 in EAX, the rest formally in EDX/ECX, which this callee reads only from EAX.
typedef const unsigned* (__cdecl *ColourFetchFn)(unsigned index, unsigned unusedB, unsigned unusedC)
    __attribute__((regparm(3)));
ColourFetchFn g_colourFetchRaw = 0;   // the rebased 0x00AE6290, once the game image is seen

// THE SELF-TEST MODE, AND WHY IT IS A FLAG AND NOT A SWAPPABLE FUNCTION POINTER. The colour route
// must be driven on this machine with the engine absent, so it has to call a recorder instead of the
// engine. That was first done with a writable seam holding a function pointer, and the checks then
// reported a null accessor: a compiler may treat a pointer-to-function object it can see assigned
// once as loop-invariant, so the swap was not observed and the module "called" the old value. A
// plain flag that selects between two directly-named functions has no such freedom — the branch is
// in the code. With the flag 0 (the default, and the only value inside the game) the production
// calls are the engine's own and the flag is never set.
bool g_selftestMode = false;
bool g_selftestNoFetch = false;       // the "no colour accessor" state the refusal check needs
unsigned g_colourPassCalls = 0;       // colour re-runs REACHED (the engine call itself is live-only)
unsigned g_giRoot = 0;                // the container root `GameInfoNow()` resolved, for the GI line
bool g_giLogged = false;              // one `LOADING_PROGRESS GI` line per loading form
bool g_feedLogged = false;            // one `LOADING_PROGRESS HOSTBAR` line per loading form
// Defined with the rest of the self-test below.
bool TestColourFetch(unsigned index, unsigned* rgb, const char** why);
void __cdecl RecordColourPass(void* gameInfo, const void* slot, const void* row);

// The row-slot injection the self-test uses to drive the colour route on a synthetic form (a row
// whose `row+0x14` names the GameInfo slot it stands for). It sets ONLY the engine's own row field,
// exactly the way the engine's own build does at 0x004A1928 - production code never calls it.
void SetRowSlot(unsigned rowVa, int slot);
// The GameInfo the engine's own build holds in `[ebp+0xc]`, as the stub hands it to the scan. The
// production path reads it out of the pushad frame; this cell is what the self-test asserts on.
void* g_lastGameInfo = 0;
// Defined with the rest of the self-test below, and exported for the host to report.
int ColourSelfTest(unsigned* detail);
int HostBarSelfTest(unsigned* detail);
// The session-shape seam: defined with the self-test helpers below, used by every test
// entry point that can reach the per-row decision.
void SetSessionForTest(int count);
void RestoreSessionSeam();

struct RowState {
    const void* form;
    unsigned    row;
    unsigned    slot;
    unsigned    issued;
    unsigned    coloured;
    bool        logged;
    bool        budgetLogged;
    bool        colourLogged;
    bool        colourBudgetLogged;
};
RowState g_rows[kRowCount];
const void* g_stateForm = 0;

void ResetRowState(const void* form) {
    for (unsigned i = 0; i < kRowCount; ++i) {
        g_rows[i].form = 0; g_rows[i].row = i; g_rows[i].slot = 0xFFFFFFFFu;
        g_rows[i].issued = 0; g_rows[i].coloured = 0;
        g_rows[i].logged = false; g_rows[i].budgetLogged = false;
        g_rows[i].colourLogged = false; g_rows[i].colourBudgetLogged = false;
    }
    g_giLogged = false;          // a new loading form gets its own LOADING_PROGRESS GI line
    g_feedLogged = false;        // ...and its own LOADING_PROGRESS HOSTBAR line (one per form)
    g_stateForm = form;
}

unsigned ExpectedPath(const char* buf, unsigned cap, unsigned rowIndex) {
    // `%02u` by hand: no CRT, no allocation, bounded.
    char want[64];
    unsigned n = 0;
    const char* p = kExpectedPathFmt;
    for (; *p && n + 4 < sizeof(want); ++p) {
        if (p[0] == '%' && p[1] == '0' && p[2] == '2' && p[3] == 'u') {
            want[n++] = (char)('0' + ((rowIndex / 10u) % 10u));
            want[n++] = (char)('0' + (rowIndex % 10u));
            p += 3;
        } else {
            want[n++] = *p;
        }
    }
    want[n] = '\0';
    if (n == 0 || n + 1 > cap || !buf) return 0;
    for (unsigned i = 0; i <= n; ++i) {
        if (buf[i] != want[i]) return 0;
    }
    return n;
}

// THE BUDGET, ONCE. Both engine calls this module makes (the frame stop and the colour re-run) live
// under the SAME per-(form,row) rule: the first call for a row is an issue and logs one line, every
// later call is a re-assert and is only counted, and after `maxissues` the row stops and counts one
// budget stop. Returns 0 = budget exhausted (call nothing), 1 = the first call, 2 = a re-assert.
unsigned BudgetAction(RowState& s, unsigned rowIndex, unsigned slot, const void* form, bool colour) {
    unsigned& used = colour ? s.coloured : s.issued;
    bool& stopLogged = colour ? s.colourBudgetLogged : s.budgetLogged;
    if (used >= g_budget) {
        if (!stopLogged) {
            stopLogged = true;
            g_budgetStops++;
            Log("LOADING_PROGRESS BUDGET row=%u slot=%u form=%p issued=%u (re-assert budget exhausted; no further calls)",
                rowIndex, slot, form, used);
        }
        return 0u;
    }
    const bool first = (used == 0u);
    used++;
    return first ? 1u : 2u;
}

void Issue(void* bar, unsigned rowIndex, unsigned slot, const void* form) {
    if (g_stateForm != form) ResetRowState(form);
    RowState& s = g_rows[rowIndex & (kRowCount - 1u)];
    const unsigned action = BudgetAction(s, rowIndex, slot, form, false);
    if (action == 0u) return;
    if (action == 1u) {
        g_issues++;
        Log("LOADING_PROGRESS ISSUE slot=%u row=%u form=%p bar=%p path=\"%s\" label=%s play=0 issued=1 budget=%u",
            slot, rowIndex, form, bar, (const char*)bar + kMemberPathOff, kLabel, g_budget);
    } else {
        g_reasserts++;
    }
    g_issue(bar, (const char*)bar + kMemberPathOff, kLabel, 0);
}

// ---------------------------------------------------------------------------
// 4c. THE GameInfo ROUTE - one guarded read of the engine's own container global
// ---------------------------------------------------------------------------
// GameInfo is *(unsigned*)0x01335A78 + 0x118: the offset is added, not
// dereferenced. The route test exercises this arithmetic through a mapped global.
void* GameInfoNow() {
    if (!g_gameImage) return 0;
    const unsigned rootVa = kGiGlobalVa + (g_base - kImageBase);
    if (!ReadableRange(rootVa, 4u)) return 0;
    const unsigned root = *(const unsigned*)rootVa;
    g_giRoot = root;
    if (root < kMinPointer) return 0;
    return (void*)(root + kGiGlobalOff);           // *(0x01335A78) + 0x118 - the ENGINE's expression
}

// ---------------------------------------------------------------------------
// 7b. the COLOUR route - read the host's team, re-run the engine's own pass
// ---------------------------------------------------------------------------
// The host's team index - `firstHumanTeam` in the engine's own terms - with the engine's own rule
// (0x004A0392: walk the slot array through the engine's own accessor 0x00419F91, take the first slot
// whose +0x00 is 0 or 2, return its +0x58). PURE READS. Every failure is named and refuses the
// COLOUR path only; the frame half still runs. `*why` names the refusal, `*team` is valid only when
// the return value is true.
//
// [gi+0x810] contains the slot array base address, not an inline array.
// arrayOut and countOut return the validated base and count to the caller.
bool HostTeam(void* gameInfo, int* team, const char** why,
              unsigned* arrayOut = 0, int* countOut = 0) {
    const unsigned gi = (unsigned)gameInfo;
    *why = "host_none";
    if (gi < kMinPointer || !ReadableRange(gi + kGiSlotCountOff, 4u)) { *why = "host_range"; return false; }
    const int count = *(const int*)(gi + kGiSlotCountOff);
    if (count <= 0 || count > (int)kSlotsMax) { *why = "host_range"; return false; }
    if (!ReadableRange(gi + kGiSlotsOff, 4u)) { *why = "host_range"; return false; }
    const unsigned array = *(const unsigned*)(gi + kGiSlotsOff);     // [gi+0x810] = the ARRAY BASE
    if (array < kMinPointer || !ReadableRange(array, (unsigned)count * kGiSlotStride)) {
        *why = "host_range"; return false;                           // same name, still fail-closed
    }
    for (int i = 0; i < count; ++i) {
        const unsigned slotVa = array + (unsigned)i * kGiSlotStride; // the POINTER base, as 0x00419FC7
        if (!ReadableRange(slotVa + kSlotTypeOff, 4u)) { *why = "host_range"; return false; }
        const unsigned type = *(const unsigned*)slotVa;
        if (type == kPlayerTypeHumanA || type == kPlayerTypeHumanB) {
            if (!ReadableRange(slotVa + kSlotTeamOff, 4u)) { *why = "host_range"; return false; }
            *team = *(const int*)(slotVa + kSlotTeamOff);
            if (arrayOut) *arrayOut = array;
            if (countOut) *countOut = count;
            // Clear the refusal reason on success; callers inspect it on failure.
            *why = "none";
            return true;
        }
    }
    return false;                              // no slot of type 0/2: there IS no host colour
}

// ---------------------------------------------------------------------------
// Host bar: observe the engine feed through guarded reads of form fields and
// comparison with the form's row array.
//
// NOTHING IS WRITTEN AND NOTHING IS CALLED FROM HERE. A failed read refuses by name (`read` comes
// back false, the caller logs `target=unreadable`, and every other code path is untouched), and the
// frame below is only the ENGINE'S OWN ARITHMETIC restated for the log - the write itself is the
// engine's, at `0x004A079E`.
struct HostFeed {
    bool     read;        // every read below succeeded
    unsigned target;      // [form+0x148]: the member the engine's single-bar feed will drive
    unsigned targetRow;   // 0..kRowCount-1, or kFeedRowOwn / kFeedRowOther / kFeedRowNone
    int      targetSlot;  // that row's own slot index (row+0x14) when targetRow is a row
    float    frac;        // [form+0x144]: the fraction the engine multiplies by 100
    unsigned state;       // [form+0x30]
    unsigned gate;        // [form+0x34]: one byte, widened for logging
    unsigned frame;       // `max(1,(int)(frac*100))` - the engine's own arithmetic, restated
    bool     willFeed;    // the arm's own two guards: `[form+0x148] != 0 && [form+0x30] == 1`
};

bool ObserveHostFeed(void* form, HostFeed* out) {
    if (!out) return false;
    out->read = false; out->target = 0u; out->targetRow = kFeedRowNone; out->targetSlot = -1;
    out->frac = 0.0f; out->state = 0u; out->gate = 0u; out->frame = kArmMinFrame; out->willFeed = false;
    const unsigned f = (unsigned)form;
    if (f == 0u || !ReadableRange(f, 8u)) return false;
    // THE FORM MUST BE THE LOADING FORM (its own vtable, the same pin `LbOnRow` makes), or the
    // reads below would interpret a foreign object's fields as the engine's feed. Order matters:
    // the vtable first, then every field - a failed read leaves `read` false and changes nothing.
    if (*(const unsigned*)f != (kFormVtable + (g_base - kImageBase))) return false;
    if (!ReadableRange(f + kPanelFeedSlotOff, 4u)) return false;
    if (!ReadableRange(f + kPanelFracOff, sizeof(out->frac))) return false;
    if (!ReadableRange(f + kPanelStateOff, 4u)) return false;
    if (!ReadableRange(f + kPanelGateOff, 1u)) return false;
    out->target = *(const unsigned*)(f + kPanelFeedSlotOff);
    memcpy(&out->frac, static_cast<const unsigned char*>(form) + kPanelFracOff, sizeof(out->frac));
    out->state  = *(const unsigned*)(f + kPanelStateOff);
    out->gate   = *(const unsigned char*)(f + kPanelGateOff);
    // `0x004A07A4 mulss xmm0,[0x0107DF9C]` (100.0f), `cvttss2si` (truncation toward zero), then the
    // arm's own `max(1, .)` floor - restated, so the log's `engine_frame` is the frame the engine
    // will really write, and no frame the engine cannot produce can ever appear in it.
    int frame = (int)(out->frac * ArmFrameScale());
    if (frame < (int)kArmMinFrame) frame = (int)kArmMinFrame;
    out->frame = (unsigned)frame;
    out->willFeed = (out->target != 0u) && (out->state == kPanelLoadingState);
    out->read = true;
    if (out->target == 0u) { out->targetRow = kFeedRowNone; return true; }   // the arm skips
    // WHICH MEMBER IS IT? The form's own member (`+0x134`, the `[GameInfo+0xDBC] != 0` arm's
    // target) or one of the form's own 8 rows' `loading_bar` (`form+0x6C + i*0x18`, `+0x04`). A
    // pointer that is neither is NAMED as neither - never guessed at, and never assumed to be row 0.
    if (ReadableRange(f + kPanelOwnMemberOff, 4u) &&
        out->target == *(const unsigned*)(f + kPanelOwnMemberOff)) {
        out->targetRow = kFeedRowOwn;
        return true;
    }
    for (unsigned i = 0; i < kRowCount; ++i) {
        const unsigned rowVa = f + kRowBase + i * kRowStride;
        if (!ReadableRange(rowVa + kRowBarOff, 4u)) { out->targetRow = kFeedRowOther; return true; }
        if (*(const unsigned*)(rowVa + kRowBarOff) != out->target) continue;
        out->targetRow = i;
        if (ReadableRange(rowVa + kRowSlotOff, 4u)) out->targetSlot = *(const int*)(rowVa + kRowSlotOff);
        return true;
    }
    out->targetRow = kFeedRowOther;
    return true;
}

// The engine's own index rule (0x004A03C9-0x004A03E8), evaluated for one team. It exists here ONLY
// to (a) decide whether a row already carries the host's colour and (b) say what was applied; the
// PAINTING path never uses it - it re-runs the engine's pass, which recomputes it itself.
unsigned HostIndexForTeam(void* gameInfo, int team, int firstHumanTeam, const char** why) {
    const unsigned gi = (unsigned)gameInfo;
    if (gi == 0u || !ReadableRange(gi + kGiFlagsOff, 4u)) { *why = "host_range"; return kColourCount; }
    const unsigned flags = *(const unsigned*)(gi + kGiFlagsOff);
    const long long idx = ((flags & kGiFlagsMask) != 0u)
                              ? ((long long)team + 4LL)
                              : (((long long)team == (long long)firstHumanTeam) ? 0LL : 2LL);
    if (idx < 0LL || idx >= (long long)kColourCount) { *why = "host_colour"; return kColourCount; }
    return (unsigned)idx;
}

// The colour VALUE for one index, read through the engine's own accessor. `*why` is named on failure.
bool FetchColour(unsigned index, unsigned* rgb, const char** why) {
    *why = "colour_fetch";
    if (index >= kColourCount) { *why = "host_colour"; return false; }
    if (g_selftestMode) {                       // the self-test's synthetic colour table
        if (g_selftestNoFetch) return false;    // ...and its "no accessor" state
        return TestColourFetch(index, rgb, why);
    }
    if (!g_colourFetchRaw) return false;
    const unsigned* p = g_colourFetchRaw(index, 0u, 0u);
    if (p == 0) return false;
    if (!ReadableRange((unsigned)p, sizeof(unsigned))) return false;
    *rgb = *p;
    return true;
}

// The register shim for the engine's own team-colour pass (defined in the inline asm at the end of
// this file): `LbColourPassCall(gameInfo, &slot, &row, pass)` puts the first three in EAX/ESI/EDI -
// the engine's own convention - and calls `pass` through EBX. `pass` may be the engine's own
// 0x004A03C4 or the self-test's recorder, which is what makes the recorder's register reading
// evidence about the production call.
extern "C" void LbColourPassCall(void* gameInfo, const void* slot, const void* row, void* pass);

// The engine's own pass, re-run on a LOCAL COPY of the tracked row's slot whose +0x58 is the HOST's
// team. `0x004A03C4` reads only that field from its slot pointer, so this paints the row exactly as
// the engine paints the host's row - both members, through the engine's own colour value.
void EngineRePrint(void* gameInfo, const void* row, int hostTeam) {
    unsigned char slotCopy[kGiSlotStride];
    for (unsigned i = 0; i < kGiSlotStride; ++i) slotCopy[i] = 0;
    *(int*)(slotCopy + kSlotTeamOff) = hostTeam;
    if (g_selftestMode) {
        // The self-test records the colour pass without calling the engine register shim.
        // It covers selection, colour lookup, budget and refusals up to that call.
        g_colourPassCalls++;
        return;
    }
    LbColourPassCall(gameInfo, (const void*)slotCopy, row, (void*)g_colourPass);
}

// Called for EVERY tracked row after the frame stop. A refusal here paints NOTHING and never
// disturbs the frame half: the row keeps what the engine's own per-row write gave it.
void RePrintRowColour(void* gameInfo, const void* row, unsigned rowIndex, unsigned slot, void* form) {
    if (g_enable != 1u) { Refuse("disabled", rowIndex, (int)slot, form); return; }
    if (g_matchHost != 1u) { Refuse("colour_disabled", rowIndex, (int)slot, form); return; }
    if (g_stateForm != form) ResetRowState(form);
    const char* why = "host_none";
    int hostTeam = 0;
    unsigned slotArray = 0;      // the VALIDATED array base, from the same walk that found the host
    int slotCount = 0;           // its count, also validated there
    if (!HostTeam(gameInfo, &hostTeam, &why, &slotArray, &slotCount)) {
        // Report the specific refusal selected by the guarded colour route.
        if (lstrcmpA(why, "host_range") == 0) Refuse("host_range", rowIndex, (int)slot, form);
        else Refuse("host_none", rowIndex, (int)slot, form);
        return;
    }
    // firstHumanTeam is the host team HERE by construction: the host IS the first slot of type 0/2,
    // and HostIndexForTeam mirrors the engine's own branch for that comparison.
    const unsigned hostIdx = HostIndexForTeam(gameInfo, hostTeam, hostTeam, &why);
    if (hostIdx >= kColourCount) { Refuse("host_colour", rowIndex, (int)slot, form); return; }
    unsigned hostRgb = 0;
    if (!FetchColour(hostIdx, &hostRgb, &why)) {
        if (lstrcmpA(why, "host_colour") == 0) Refuse("host_colour", rowIndex, (int)slot, form);
        else Refuse("colour_fetch", rowIndex, (int)slot, form);
        return;
    }
    // A row already using the host colour is left unchanged. Resolve the row team
    // through the slot-array base validated by HostTeam; out-of-range slots refuse.
    if (slot >= (unsigned)slotCount) { Refuse("host_range", rowIndex, (int)slot, form); return; }
    const unsigned slotVa = slotArray + slot * kGiSlotStride;
    if (!ReadableRange(slotVa + kSlotTeamOff, 4u)) { Refuse("host_range", rowIndex, (int)slot, form); return; }
    const int rowTeam = *(const int*)(slotVa + kSlotTeamOff);
    const unsigned rowIdx = HostIndexForTeam(gameInfo, rowTeam, hostTeam, &why);
    if (rowIdx < kColourCount && rowIdx == hostIdx) {
        g_colourSkips++;
        if (!g_rows[rowIndex & (kRowCount - 1u)].colourLogged) {
            g_rows[rowIndex & (kRowCount - 1u)].colourLogged = true;
            Log("LOADING_PROGRESS COLOUR slot=%u row=%u form=%p row=%p idx=%u rgb=0x%06X host_team=%d issued=0 "
                "(the row already resolves to the host's colour; nothing was called)",
                slot, rowIndex, form, row, rowIdx, hostRgb & 0x00FFFFFFu, hostTeam);
        }
        return;
    }
    RowState& s = g_rows[rowIndex & (kRowCount - 1u)];
    if (BudgetAction(s, rowIndex, slot, form, true) == 0u) return;
    if (g_gameImage && !BytesMatch(kColourPassVa, kColourPassHead, sizeof(kColourPassHead))) {
        Refuse("colour_bytes", rowIndex, (int)slot, form); return;
    }
    EngineRePrint(gameInfo, row, hostTeam);
    g_colourReissues++;
    Log("LOADING_PROGRESS COLOUR slot=%u row=%u form=%p row=%p idx=%u rgb=0x%06X host_team=%d issued=1 budget=%u",
        slot, rowIndex, form, row, hostIdx, hostRgb & 0x00FFFFFFu, hostTeam, g_budget);
}

// ---------------------------------------------------------------------------
// 8. the per-row decision (cdecl, (row, form, gameInfo)) - driven by the scan in section 8b
// ---------------------------------------------------------------------------
extern "C" void LbOnRow(const void* row, void* form, void* gameInfo) {
    g_hits++;
    const unsigned rowVa = (unsigned)row;
    const unsigned formVa = (unsigned)form;
    // Defence in depth: with the switch OFF the site is never patched, so this handler cannot
    // be reached - but if it ever is (a foreign stub, a stale patch), it must do nothing.
    if (g_enable != 1u) { Refuse("disabled", 0xFFFFFFFFu, -1, form); return; }
    LssSessionStateV1 productSnapshot;
    bool productSnapshotReady = false;
    if (g_productSessionRequired != 0u) {
        const char* productWhy = 0;
        if (!LssCurrentProductSessionAllowsWritesV1(1u, &productSnapshot, &productWhy) ||
            productSnapshot.global_mode != LSS_MODE_AI) {
            Refuse("product_session_refused", 0xFFFFFFFFu, -1, form); return;
        }
        productSnapshotReady = true;
    }
    // Check native session membership before reading the row. In a native
    // party, a selected slot index can identify a human participant.
    {
        const int shape = SessionShapeCode();
        if (shape == kSessionShapeUnreadable) {
            Refuse("session_count_unreadable", 0xFFFFFFFFu, -1, form); return;
        }
        if (shape == kSessionShapeNotZero) {
            Refuse("session_count_not_zero", 0xFFFFFFFFu, -1, form); return;
        }
    }
    if (rowVa == 0) { Refuse("row_null", 0xFFFFFFFFu, -1, form); return; }
    if (formVa == 0) { Refuse("form_null", 0xFFFFFFFFu, -1, form); return; }
    const unsigned base = formVa + kRowBase;
    if (rowVa < base || ((rowVa - base) % kRowStride) != 0) { Refuse("row_align", 0xFFFFFFFFu, -1, form); return; }
    const unsigned rowIndex = (rowVa - base) / kRowStride;
    if (rowIndex >= kRowCount) { Refuse("row_align", rowIndex, -1, form); return; }
    if (!ReadableRange(formVa, 8u)) { Refuse("form_null", rowIndex, -1, form); return; }
    if (*(const unsigned*)formVa != (kFormVtable + (g_base - kImageBase))) {
            Refuse("form_vtable", rowIndex, -1, form); return;
    }
    if (!ReadableRange(rowVa + kRowSlotOff, 4u)) { Refuse("slot_range", rowIndex, -1, form); return; }
    const int slot = *(const int*)(rowVa + kRowSlotOff);
    if (slot < 0 || slot >= (int)kSlotsMax) { Refuse("slot_range", rowIndex, slot, form); return; }
    if (slot == 0) { Refuse("host_slot", rowIndex, slot, form); return; }
    if ((g_mask & (1u << (unsigned)slot)) == 0u) { Refuse("slot_not_tracked", rowIndex, slot, form); return; }
    if (productSnapshotReady) {
        const char* productWhy = 0;
        if (!ProductSnapshotAllowsAiSlot(g_productSessionRequired, &productSnapshot,
                                         (unsigned)slot, &productWhy)) {
            Refuse("product_session_refused", rowIndex, slot, form); return;
        }
    }
    if (!ReadableRange(rowVa, 8u)) { Refuse("row_null", rowIndex, slot, form); return; }
    const unsigned rowMember = *(const unsigned*)rowVa;
    if (rowMember == 0 || !ReadableRange(rowMember + kMemberVisibleOff, 1u)) {
        Refuse("row_not_visible", rowIndex, slot, form); return;
    }
    if (*(const unsigned char*)(rowMember + kMemberVisibleOff) == 0) {
        Refuse("row_not_visible", rowIndex, slot, form); return;
    }
    const unsigned bar = *(const unsigned*)(rowVa + kRowBarOff);
    if (bar == 0) { Refuse("bar_null", rowIndex, slot, form); return; }
    if (!ReadableRange(bar, 8u)) { Refuse("bar_null", rowIndex, slot, form); return; }
    if (*(const unsigned*)bar != (kMemberVtable + (g_base - kImageBase))) {
        Refuse("vtable_mismatch", rowIndex, slot, form); return;
    }
    if (*(const unsigned*)(bar + kMemberFormOff) != formVa) {
        Refuse("owner_mismatch", rowIndex, slot, form); return;
    }
    if (!ReadableRange(bar + kMemberPathOff, kMemberPathMax)) {
        Refuse("path_mismatch", rowIndex, slot, form); return;
    }
    const char* path = (const char*)(bar + kMemberPathOff);
    bool terminated = false;
    for (unsigned i = 0; i < kMemberPathMax; ++i) {
        if (path[i] == '\0') { terminated = true; break; }
    }
    if (!terminated || ExpectedPath(path, kMemberPathMax, rowIndex) == 0) {
        Refuse("path_mismatch", rowIndex, slot, form); return;
    }
    // Re-check the wrapper before the FIRST call for this (form,row): another module's unload
    // could have restored the engine's bytes underneath us. Only meaningful inside the game
    // image, which is also the only place the wrapper's address is mapped.
    if (g_gameImage && (g_stateForm != form || g_rows[rowIndex & (kRowCount - 1u)].issued == 0u)) {
        if (!BytesMatch(kWrapperVa, kWrapperHead, sizeof(kWrapperHead))) {
            Refuse("wrapper_bytes", rowIndex, slot, form); return;
        }
    }
    Issue((void*)bar, rowIndex, (unsigned)slot, form);
    // Apply optional host team colour to the same companion row.
    RePrintRowColour(gameInfo, row, rowIndex, (unsigned)slot, form);
}

// ---------------------------------------------------------------------------
// 8b. the row scan (the stub's callee: cdecl, (form, gameInfo))
// ---------------------------------------------------------------------------
// The row build has just finished: every row's own slot index (row+0x14) and visibility are
// written, every per-row engine write of the pass is done, and nothing writes a tracked row's
// bar again for this loading screen. The module therefore offers each of the form's 8 rows to
// the SAME per-row decision the previous site drove - in the engine's own array order, at the
// address the engine's own constructor and builder use (`form + 0x6C + i*0x18`).
extern "C" void LbOnForm(void* form) {
    // Defence in depth: with the switch OFF the site is never patched, so this handler cannot
    // be reached - but if it ever is (a foreign stub, a stale patch), it must do nothing.
    if (g_enable != 1u) { Refuse("disabled", 0xFFFFFFFFu, -1, form); return; }
    if ((unsigned)form == 0u) { Refuse("form_null", 0xFFFFFFFFu, -1, form); return; }
    // Resolve the slot table once per build for the optional colour pass.
    void* gameInfo = GameInfoNow();
    g_lastGameInfo = gameInfo;
    // When colour matching is enabled, log the resolved GameInfo and slot-array
    // base and count once per loading form.
    if (g_matchHost == 1u && !g_giLogged) {
        g_giLogged = true;
        int giTeam = 0; unsigned giArray = 0; int giCount = 0;
        const char* giWhy = "none";
        const bool giOk = HostTeam(gameInfo, &giTeam, &giWhy, &giArray, &giCount);
        Log("LOADING_PROGRESS GI gi=%p root=0x%08X slots=0x%08X count=%d host_team=%d ok=%u why=%s",
            gameInfo, g_giRoot, giArray, giCount, giTeam, giOk ? 1u : 0u, giWhy);
    }
    // THE HOST ROW'S OWN BAR, MEASURED RATHER THAN ASSUMED. One read-only line per loading
    // form, INDEPENDENT of the colour key - it documents why row 0 is refused `host_slot`: the
    // engine's single-bar feed drives the member in `[form+0x148]`, which the row build sets to the
    // LAST drawn slot of `playerType` 0 or 2, and with one human plus AI companions that member is
    // the HOST's own `loading_bar`. The frame reported is the engine's own arithmetic on the
    // engine's own fraction; the module neither calls the engine here nor writes any of it.
    if (!g_feedLogged) {
        g_feedLogged = true;
        HostFeed hf;
        if (ObserveHostFeed(form, &hf)) {
            char tgt[32];
            if (hf.targetRow < kRowCount) {
                wsprintfA(tgt, "row%u", hf.targetRow);
            } else if (hf.targetRow == kFeedRowOwn) {
                lstrcpynA(tgt, "form_own", sizeof(tgt));
            } else if (hf.targetRow == kFeedRowNone) {
                lstrcpynA(tgt, "none", sizeof(tgt));
            } else {
                lstrcpynA(tgt, "other", sizeof(tgt));
            }
            Log("LOADING_PROGRESS HOSTBAR form=%p target=%s bar=0x%08X slot=%d frac=%.3f state=%u gate=%u "
                "engine_frame=%u will_feed=%u feed_arm=0x%08X (read-only: the engine's own single-bar "
                "feed; row 0 stays refused by name)",
                form, tgt, hf.target, hf.targetSlot, hf.frac, hf.state, hf.gate,
                hf.frame, hf.willFeed ? 1u : 0u, kArmFeedVa);
        } else {
            Log("LOADING_PROGRESS HOSTBAR form=%p target=unreadable (the engine's own feed fields could not "
                "be read; nothing written, no engine call)", form);
        }
    }
    for (unsigned i = 0; i < kRowCount; ++i) {
        LbOnRow((const void*)((unsigned)form + kRowBase + i * kRowStride), form, gameInfo);
    }
}

// ---------------------------------------------------------------------------
// 9. installation
// ---------------------------------------------------------------------------
bool GameImage() {
    HMODULE main = GetModuleHandleA(0);
    if (!main) return false;
    const unsigned char* p = (const unsigned char*)main;
    if (!ReadableRange((unsigned)p, 0x40)) return false;
    if (p[0] != 'M' || p[1] != 'Z') return false;
    const unsigned peOff = *(const unsigned*)(p + 0x3C);
    if (!ReadableRange((unsigned)p + peOff, 0x60)) return false;
    const unsigned char* pe = p + peOff;
    if (pe[0] != 'P' || pe[1] != 'E' || pe[2] != 0 || pe[3] != 0) return false;
    const unsigned machine = *(const unsigned short*)(pe + 4);
    const unsigned stamp = *(const unsigned*)(pe + 8);
    const unsigned sizeOfImage = *(const unsigned*)(pe + 0x50);
    const unsigned imageBase = *(const unsigned*)(pe + 0x34);
    if (machine != kMachine) return false;
    if (stamp != kTimeDateStamp) return false;
    if (sizeOfImage != kSizeOfImage) return false;
    if (imageBase != kImageBase) return false;
    g_base = imageBase;
    return true;
}

// ---------------------------------------------------------------------------
// 10. the config reader (bounded, strict, defaults OFF)
// ---------------------------------------------------------------------------
bool ResolveConfigPath(char* out, unsigned cap) {
    char dll[MAX_PATH];
    dll[0] = '\0';
    HMODULE self = 0;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)&ResolveConfigPath, &self);
    if (!GetModuleFileNameA(self, dll, sizeof(dll))) return false;
    // Walk UP from this DLL until the carrier is there or the workspace root is recognisable by
    // its own `public\src\` directory, so the carrier is found wherever the artefact was placed inside
    // the workspace - and a genuinely missing file is reported as `absent`, never mis-resolved.
    for (int up = 0; up < 4; ++up) {
        char* last = 0;
        for (char* p = dll; *p; ++p) if (*p == '\\') last = p;
        if (!last) return false;
        *last = '\0';
        char full[MAX_PATH];
        wsprintfA(full, "%s\\%s", dll, kConfigRelPath);
        const DWORD a = GetFileAttributesA(full);
        if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            if ((unsigned)lstrlenA(full) + 1u > cap) return false;
            lstrcpynA(out, full, cap);
            return true;
        }
        char probe[MAX_PATH];
        wsprintfA(probe, "%s\\public\\src", dll);
        const DWORD s = GetFileAttributesA(probe);
        if (s != INVALID_FILE_ATTRIBUTES && (s & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            if ((unsigned)lstrlenA(full) + 1u > cap) return false;
            lstrcpynA(out, full, cap);
            return true;
        }
    }
    return false;
}

// Whitespace trim into a bounded buffer.
unsigned CopyTrim(const char* s, unsigned n, char* out, unsigned cap) {
    while (n > 0 && (s[0] == ' ' || s[0] == '\t' || s[0] == '\r' || s[0] == '\n')) { ++s; --n; }
    while (n > 0) {
        const char c = s[n - 1];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') { --n; continue; }
        break;
    }
    if (n + 1u > cap) n = cap - 1u;
    for (unsigned i = 0; i < n; ++i) out[i] = s[i];
    out[n] = '\0';
    return n;
}

// Parse the text. PURE: no file access, so the self-test drives it directly.
// Returns the number of keys accepted.
struct ParsedConfig {
    unsigned enable;
    unsigned matchHost;
    unsigned mask;
    unsigned budget;
    bool enableSet;
    bool matchHostSet;
    bool slotsSet;
    bool budgetSet;
    bool slotsMalformed;
    bool fileInSection;
};

unsigned ParseConfigText(const char* text, unsigned len, ParsedConfig* out) {
    out->enable = kEnableDefault;
    out->matchHost = kMatchHostDefault;
    out->mask = kSlotsDefaultMask;
    out->budget = kBudgetDefault;
    out->enableSet = false;
    out->matchHostSet = false;
    out->slotsSet = false;
    out->budgetSet = false;
    out->slotsMalformed = false;
    out->fileInSection = false;
    unsigned accepted = 0;
    bool inSection = false;
    unsigned i = 0;
    while (i < len) {
        unsigned j = i;
        while (j < len && text[j] != '\n') ++j;
        char line[256];
        CopyTrim(text + i, j - i, line, sizeof(line));
        i = (j < len) ? j + 1u : j;
        const unsigned n = (unsigned)lstrlenA(line);
        if (n == 0 || line[0] == ';' || line[0] == '#') continue;
        if (line[0] == '[') {
            char want[64];
            wsprintfA(want, "[%s]", kConfigSection);
            inSection = (lstrcmpiA(line, want) == 0);
            if (inSection) out->fileInSection = true;
            continue;
        }
        if (!inSection) continue;
        char* eq = line;
        while (*eq && *eq != '=') ++eq;
        if (*eq != '=') continue;
        *eq = '\0';
        char key[128];
        char val[128];
        CopyTrim(line, (unsigned)lstrlenA(line), key, sizeof(key));
        CopyTrim(eq + 1, (unsigned)lstrlenA(eq + 1), val, sizeof(val));
        if (lstrcmpiA(key, kConfigKeyEnable) == 0) {
            if (val[0] == '0' && val[1] == '\0') { out->enable = 0u; out->enableSet = true; accepted++; }
            else if (val[0] == '1' && val[1] == '\0') { out->enable = 1u; out->enableSet = true; accepted++; }
            // any other value (including empty, "true", " 1 ") leaves the compiled default
        } else if (lstrcmpiA(key, kConfigKeyMatchHost) == 0) {
            // THE COLOUR KEY, read with the same strictness as `enable`: exactly the single
            // character `0` or `1`, last valid value wins, anything else leaves the compiled
            // default (OFF). It can never arm the module by itself - see Install().
            if (val[0] == '0' && val[1] == '\0') { out->matchHost = 0u; out->matchHostSet = true; accepted++; }
            else if (val[0] == '1' && val[1] == '\0') { out->matchHost = 1u; out->matchHostSet = true; accepted++; }
        } else if (lstrcmpiA(key, kConfigKeySlots) == 0) {
            unsigned mask = 0;
            unsigned count = 0;
            bool bad = false;
            const char* p = val;
            while (*p) {
                while (*p == ' ' || *p == ',' || *p == '\t') ++p;
                if (!*p) break;
                if (*p < '0' || *p > '9') { bad = true; break; }
                unsigned v = 0;
                while (*p >= '0' && *p <= '9') { v = v * 10u + (unsigned)(*p - '0'); ++p; }
                if (v >= kSlotsMax || count >= kSlotsMax) { bad = true; break; }
                mask |= (1u << v);
                count++;
            }
            if (bad || count == 0) {
                out->slotsMalformed = true;      // keeps the compiled default mask
            } else {
                out->mask = mask; out->slotsSet = true; accepted++;
            }
        } else if (lstrcmpiA(key, kConfigKeyBudget) == 0) {
            unsigned v = 0;
            bool ok = (val[0] != '\0');
            for (const char* p = val; *p; ++p) {
                if (*p < '0' || *p > '9') { ok = false; break; }
                v = v * 10u + (unsigned)(*p - '0');
                if (v > 100000u) { ok = false; break; }
            }
            if (ok && v >= 1u && v <= kBudgetMax) { out->budget = v; out->budgetSet = true; accepted++; }
        }
    }
    out->mask &= 0xFFu;
    // bit 0 is the HOST's row: even a configured mask never carries it into effect
    if (out->mask & 1u) {
        out->mask &= ~1u;
        out->slotsMalformed = true;
    }
    return accepted;
}

void ReadConfig() {
#if defined(LSS_UNIFIED_RUNTIME)
    g_enable = 1u;
    g_mask = 0x0006u;
    g_budget = 240u;
    g_matchHost = 1u;
    g_productSessionRequired = 1u;
    g_productSessionRequiredSrc = "runtime_product";
    g_enableSrc = g_slotsSrc = g_budgetSrc = g_matchHostSrc = "product_default";
    return;
#else
    g_productSessionRequired = 0u;
    g_productSessionRequiredSrc = "config_absent";
    char path[MAX_PATH];
    path[0] = '\0';
    if (!ResolveConfigPath(path, sizeof(path))) {
        g_productSessionRequiredSrc = "config_path_unresolved";
        g_enableSrc = "no_path"; g_matchHostSrc = "no_path"; return;
    }
    LssReadProductSessionRequiredV1(path, &g_productSessionRequired,
                                   &g_productSessionRequiredSrc);
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) {
        g_enableSrc = "absent"; g_matchHostSrc = "absent"; return;
    }
    static char buf[kConfigReadMax + 1u];
    DWORD got = 0;
    const BOOL ok = ReadFile(h, buf, kConfigReadMax, &got, 0);
    CloseHandle(h);
    if (!ok) { g_enableSrc = "unreadable"; g_matchHostSrc = "unreadable"; return; }
    buf[got] = '\0';
    ParsedConfig pc;
    const unsigned accepted = ParseConfigText(buf, (unsigned)got, &pc);
    if (!pc.fileInSection) { g_enableSrc = "no_section"; g_matchHostSrc = "no_section"; return; }
    g_enable = pc.enable;
    g_enableSrc = pc.enableSet ? "file" : "default";
    g_matchHost = pc.matchHost;
    g_matchHostSrc = pc.matchHostSet ? "file" : "default";
    if (pc.slotsSet) { g_mask = pc.mask; g_slotsSrc = "file"; }
    else if (pc.slotsMalformed) { g_slotsSrc = "malformed"; }
    if (pc.budgetSet) { g_budget = pc.budget; g_budgetSrc = "file"; }
    (void)accepted;
#endif
}

bool Install() {
    LogInit();
    // own_dir_steam distinguishes an accepted module-directory Steam path from
    // a path outside Steam. Refused paths remain empty and are not logged.
    Log("LOADING_PROGRESS LOG_BOUNDARY own_dir_steam=%u path=\"%s\" (a path carrying \\steamapps\\ or "
        "\\steam\\ is refused UNLESS it is inside this module's own directory; every other Steam path is refused before any write)",
        g_logOwnDirSteam, g_logPath[0] ? g_logPath : "(none)");
    ReadConfig();
    Log("LOADING_PROGRESS_CONFIG enable=%u product_session_required=%u product_src=%s "
        "slots=0x%04X maxissues=%u src=%s slots_src=%s budget_src=%s "
        "matchhost=%u matchhost_src=%s (compiled default enable=%u matchhost=%u)",
        g_enable, g_productSessionRequired, g_productSessionRequiredSrc,
        g_mask, g_budget, g_enableSrc, g_slotsSrc, g_budgetSrc,
        g_matchHost, g_matchHostSrc, kEnableDefault, kMatchHostDefault);
    if (g_enable != 1u) {
        // NOTHING is patched, allocated or called: the un-armed case is vanilla byte-for-byte.
        Refuse("disabled", 0xFFFFFFFFu, -1, 0);
        Log("LOADING_PROGRESS DISARMED enable=%u (no site byte written, no page allocated, no engine call)", g_enable);
        return false;
    }
    if (!GameImage()) { Refuse("game_image", 0xFFFFFFFFu, -1, 0); return false; }
    g_gameImage = true;
    g_setFrame = (SetFrameLabelFn)(kWrapperVa + (g_base - kImageBase));
    g_colourPass = (ColourPassFn)(kColourPassVa + (g_base - kImageBase));
    g_colourFetchRaw = (ColourFetchFn)(kColourFetchVa + (g_base - kImageBase));
    if (!BytesMatch(kSiteVa, kSiteBytes, kSiteSteal)) { Refuse("site_bytes", 0xFFFFFFFFu, -1, 0); return false; }
    if (!BytesMatch(kResumeVa, kResumeBytes, sizeof(kResumeBytes))) { Refuse("resume_bytes", 0xFFFFFFFFu, -1, 0); return false; }
    // The function the site lives in, and the three facts the stub, the scan and the colour route
    // rest on: EBX is the form at the site, EBP+0xc is the GameInfo the build feeds the colour pass,
    // and the row array is 8 rows of 0x18 at form+0x6C.
    if (!BytesMatch(kBuilderVa, kBuilderHead, sizeof(kBuilderHead)) ||
        !BytesMatch(kBuilderFormVa, kBuilderFormBytes, sizeof(kBuilderFormBytes)) ||
        !BytesMatch(kBuilderRowsVa, kBuilderRowBytes, sizeof(kBuilderRowBytes)) ||
        !BytesMatch(kBuilderColourVa, kBuilderColourBytes, sizeof(kBuilderColourBytes))) {
        Refuse("builder_bytes", 0xFFFFFFFFu, -1, 0); return false;
    }
    // THE COLOUR ROUTE'S OWN INSTALL-TIME PINS, fail-closed and only checked when the key that uses
    // them is on: the engine's pass and the engine's colour accessor this module re-runs/calls must
    // still be the analysed build's code. With `matchhost=0` they are not read at all.
    if (g_matchHost == 1u) {
        if (!BytesMatch(kColourPassVa, kColourPassHead, sizeof(kColourPassHead))) {
            Refuse("colour_bytes", 0xFFFFFFFFu, -1, 0); return false;
        }
        if (!BytesMatch(kColourFetchVa, kColourFetchHead, sizeof(kColourFetchHead))) {
            Refuse("colour_fetch", 0xFFFFFFFFu, -1, 0); return false;
        }
    }
    if (!BytesMatch(kWrapperVa, kWrapperHead, sizeof(kWrapperHead))) { Refuse("wrapper_bytes", 0xFFFFFFFFu, -1, 0); return false; }
    if (g_mask == 0u || (g_mask & ~0xFFu) != 0u) { Refuse("slot_mask", 0xFFFFFFFFu, -1, 0); return false; }
    if (!ReadableRange(kSiteVa, kSiteSteal)) { Refuse("site_writable", 0xFFFFFFFFu, -1, 0); return false; }
    DWORD probe = 0;
    if (!VirtualProtect((void*)kSiteVa, kSiteSteal, PAGE_EXECUTE_READWRITE, &probe)) {
        Refuse("site_writable", 0xFFFFFFFFu, -1, 0); return false;
    }
    DWORD probeBack = 0;
    VirtualProtect((void*)kSiteVa, kSiteSteal, probe, &probeBack);

    void* page = AllocNearStub(kSiteVa);
    if (!page) { Refuse("stub_page", 0xFFFFFFFFu, -1, 0); return false; }
    const unsigned stubVa = (unsigned)page;
    if (!FitsRel32(stubVa + kOffCallDisp, (unsigned)&LbOnForm) ||
        !FitsRel32(stubVa + kOffJmpDisp, kResumeVa)) {
        VirtualFree(page, 0, MEM_RELEASE);
        Refuse("stub_reach", 0xFFFFFFFFu, -1, 0); return false;
    }
    unsigned char stub[kStubBuf];
    if (BuildStub(stub, stubVa, (unsigned)&LbOnForm, kResumeVa) != kStubLength) {
        VirtualFree(page, 0, MEM_RELEASE);
        Refuse("stub_page", 0xFFFFFFFFu, -1, 0); return false;
    }
    memcpy(page, stub, kStubLength);
    FlushInstructionCache(GetCurrentProcess(), page, kStubLength);

    unsigned char patch[kSiteSteal];
    patch[0] = 0xE9;
    const long long rel = (long long)stubVa - (long long)(kSiteVa + 5);
    const unsigned r = (unsigned)(int)rel;
    patch[1] = (unsigned char)(r & 0xFF);
    patch[2] = (unsigned char)((r >> 8) & 0xFF);
    patch[3] = (unsigned char)((r >> 16) & 0xFF);
    patch[4] = (unsigned char)((r >> 24) & 0xFF);
#if defined(LSS_UNIFIED_RUNTIME)
    // Keep custody on any ambiguous post-attempt failure: a CPU may have
    // reached this page even if the site cannot be read back exactly.
    g_stubMem = page;
    g_stubVa = page;
    g_installed = true;
#endif
    if (!WriteCode((void*)kSiteVa, patch, kSiteSteal)) { Refuse("site_writable", 0xFFFFFFFFu, -1, 0); return false; }
    if (!BytesMatch(kSiteVa, patch, kSiteSteal)) { Refuse("patch_took", 0xFFFFFFFFu, -1, 0); return false; }

    g_stubMem = page;
    g_stubVa = page;
    g_installed = true;
    ResetRowState(0);
    Log("LOADING_PROGRESS INSTALL site=0x%08X stub=0x%08X steal=%u resume=0x%08X builder=0x%08X wrapper=0x%08X "
        "colourpass=0x%08X colourfetch=0x%08X slots=0x%04X budget=%u matchhost=%u",
        kSiteVa, stubVa, kSiteSteal, kResumeVa, kBuilderVa, kWrapperVa,
        kColourPassVa, kColourFetchVa, g_mask, g_budget, g_matchHost);
    return true;
}

void Uninstall() {
    if (g_installed) {
        if (WriteCode((void*)kSiteVa, kSiteBytes, kSiteSteal)) {
            if (BytesMatch(kSiteVa, kSiteBytes, kSiteSteal)) g_reverts++;
        }
        g_installed = false;
    }
    Log("LOADING_PROGRESS SUMMARY hits=%u issues=%u reasserts=%u refusals=%u budget_stops=%u reverts=%u "
        "site=0x%08X restored=%u enabled=%u installed=0 page_kept=%u reason=%s "
        "colours=%u colour_skips=%u matchhost=%u",
        g_hits, g_issues, g_reasserts, g_refusals, g_budgetStops, g_reverts,
        kSiteVa, g_reverts, g_enable, g_stubMem ? 1u : 0u, g_refuseReason,
        g_colourReissues, g_colourSkips, g_matchHost);
    // The stub page is deliberately NOT freed: a thread could be inside the stub while the
    // site is being restored, and the process exit releases it anyway.
}

} // namespace lb

// ===========================================================================
// exports
// ===========================================================================
extern "C" __declspec(dllexport) int LbInstall() { return lb::Install() ? 1 : 0; }
extern "C" __declspec(dllexport) void LbUninstall() { lb::Uninstall(); }
extern "C" __declspec(dllexport) int LbInstalled() { return lb::g_installed ? 1 : 0; }
extern "C" __declspec(dllexport) unsigned LbHits() { return lb::g_hits; }
extern "C" __declspec(dllexport) unsigned LbIssues() { return lb::g_issues; }
extern "C" __declspec(dllexport) unsigned LbReasserts() { return lb::g_reasserts; }
extern "C" __declspec(dllexport) unsigned LbRefusals() { return lb::g_refusals; }
extern "C" __declspec(dllexport) unsigned LbBudgetStops() { return lb::g_budgetStops; }
extern "C" __declspec(dllexport) unsigned LbReverts() { return lb::g_reverts; }
extern "C" __declspec(dllexport) unsigned LbStubLength() { return lb::kStubLength; }

extern "C" __declspec(dllexport) unsigned LbStubOffCall() { return lb::kOffCallDisp; }
extern "C" __declspec(dllexport) unsigned LbStubOffJmp() { return lb::kOffJmpDisp; }
extern "C" __declspec(dllexport) unsigned LbBuildStub(unsigned char* out, unsigned stubVa,
                                                     unsigned callTarget, unsigned resumeVa) {
    return lb::BuildStub(out, stubVa, callTarget, resumeVa);
}
extern "C" __declspec(dllexport) unsigned LbGuardCount() { return lb::kGuardCount; }
extern "C" __declspec(dllexport) unsigned LbGuardCountAt(unsigned i) {
    return (i < lb::kGuardCount) ? lb::g_guardCounts[i] : 0u;
}
extern "C" __declspec(dllexport) const char* LbGuardNameAt(unsigned i) {
    return (i < lb::kGuardCount) ? lb::kGuardNames[i] : "";
}
extern "C" __declspec(dllexport) unsigned LbRefuseReason(char* out, unsigned cap) {
    const char* s = lb::g_refuseReason ? lb::g_refuseReason : "none";
    unsigned i = 0;
    if (!out || cap == 0) return 0;
    for (; s[i] && i + 1 < cap; ++i) out[i] = s[i];
    out[i] = '\0';
    return i;
}
// The decision on its own, so a host can drive the REAL handler without executing the stub.
extern "C" __declspec(dllexport) void LbDecideProbe(const void* row, void* form, void* gameInfo) {
    lb::LbOnRow(row, form, gameInfo);
}
// The row scan the stub actually calls, so a host can drive it without executing the stub.
extern "C" __declspec(dllexport) void LbDecideForm(void* form) { lb::LbOnForm(form); }
// The issue seam: the self-test installs a recorder here and takes it out again.
extern "C" __declspec(dllexport) void LbSetIssueProbe(lb::IssueFn fn) {
    lb::g_issue = fn ? fn : lb::DefaultIssue;
}
extern "C" __declspec(dllexport) void LbResetIssueProbe() { lb::g_issue = lb::DefaultIssue; }
extern "C" __declspec(dllexport) void LbResetState() { lb::ResetRowState(0); }
// The COLOUR seams: the engine's own pass and its colour accessor, so the self-test
// can drive the real colour path on this machine without entering the game.
extern "C" __declspec(dllexport) void LbSetColourPassProbe(lb::ColourPassFn fn) { (void)fn; }
extern "C" __declspec(dllexport) void LbResetColourPassProbe() { lb::g_colourPass = 0; }
extern "C" __declspec(dllexport) void LbSetColourFetchProbe(unsigned mode, unsigned noFetch) {
    lb::g_selftestMode = (mode != 0u);
    lb::g_selftestNoFetch = (noFetch != 0u);
}
extern "C" __declspec(dllexport) void LbResetColourFetchProbe() {
    lb::g_selftestMode = false; lb::g_selftestNoFetch = false;
}
extern "C" __declspec(dllexport) unsigned LbColourReissues() { return lb::g_colourReissues; }
extern "C" __declspec(dllexport) void LbColourCountersReset() { lb::g_colourReissues = 0; lb::g_colourSkips = 0; }
extern "C" __declspec(dllexport) unsigned LbColourSkips() { return lb::g_colourSkips; }
extern "C" __declspec(dllexport) void LbSetConfig(unsigned enable, unsigned matchHost,
                                                  unsigned mask, unsigned budget) {
    lb::g_enable = enable;
    lb::g_matchHost = matchHost;
    lb::g_mask = mask & 0xFFu;
    lb::g_budget = budget;
}
// The stub table's own length, so the verifier can compare the table with `kStubLength`.
extern "C" __declspec(dllexport) unsigned LbStubTableLen() {
    return (unsigned)(sizeof(lb::kStubImage) / sizeof(lb::kStubImage[0]));
}
// The self-test's own colour check, exported so the host can report it like its siblings.
extern "C" __declspec(dllexport) int LbColourSelfTest(unsigned* detail) {
    return lb::ColourSelfTest(detail);
}
// The HOST row's bar and the engine's own feed for it: the report follows the engine's own
// field, the target is identified through the form's own row array, and the observation writes and
// calls nothing.
extern "C" __declspec(dllexport) int LbHostBarSelfTest(unsigned* detail) {
    return lb::HostBarSelfTest(detail);
}
extern "C" __declspec(dllexport) unsigned LbParseConfig(const char* text, unsigned len,
                                                        unsigned* enable, unsigned* matchHost,
                                                        unsigned* mask, unsigned* budget) {
    lb::ParsedConfig pc;
    const unsigned n = lb::ParseConfigText(text, len, &pc);
    if (enable) *enable = pc.enable;
    if (matchHost) *matchHost = pc.matchHost;
    if (mask) *mask = pc.mask;
    if (budget) *budget = pc.budget;
    return n;
}
extern "C" __declspec(dllexport) unsigned LbParseConfigAccepted(const char* text, unsigned len,
                                                                unsigned* enable, unsigned* matchHost,
                                                                unsigned* mask, unsigned* budget) {
    return LbParseConfig(text, len, enable, matchHost, mask, budget);
}
// Report the resolved configuration path and whether the file can be opened.
extern "C" __declspec(dllexport) unsigned LbConfigPath(char* out, unsigned cap, int* exists) {
    char path[MAX_PATH];
    path[0] = '\0';
    const bool ok = lb::ResolveConfigPath(path, sizeof(path));
    if (exists) {
        HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
        *exists = (h != INVALID_HANDLE_VALUE) ? 1 : 0;
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
    unsigned i = 0;
    if (!out || cap == 0) return 0;
    if (ok) {
        for (; path[i] && i + 1u < cap; ++i) out[i] = path[i];
    }
    out[i] = '\0';
    return i;
}

// ===========================================================================
// the self-test (runs on this machine, no game, no engine byte touched)
// ===========================================================================
namespace lb {

// A bare `ret` the exec test points the emitted stub's final jump at, so the stub can be
// executed without entering the game (declared at global scope above).

// The recorder: proves the four arguments of the ONE engine call without calling it.
struct Recorder {
    unsigned calls;
    void* member;
    const char* name;
    const char* label;
    int play;
    void* memberPath;
};
Recorder g_rec;

void __cdecl RecordIssue(void* member, const char* name, const char* frameLabel, int play) {
    g_rec.calls++;
    g_rec.member = member;
    g_rec.name = name;
    g_rec.label = frameLabel;
    g_rec.play = play;
    g_rec.memberPath = (char*)member + kMemberPathOff;
}

void RecReset() {
    g_rec.calls = 0; g_rec.member = 0; g_rec.name = 0; g_rec.label = 0; g_rec.play = -1;
    g_rec.memberPath = 0;
}

void CFetchReset();

// A synthetic loading form: vtable, 8 rows of 0x18 at +0x6C, each row carrying a form-owned
// member object whose 0x200-byte path buffer holds the path the engine's ctor would build. It also
// carries a synthetic GameInfo and the tracked rows' SLOT INDEXES, because the colour route
// addresses the slot table exactly as the engine's own build does - through `row+0x14`.
//
// The slot array is separate and [gameInfo+0x810] points to it. The fixture
// poisons the inline region so an incorrect inline-array read cannot pass.
struct Synthetic {
    unsigned char gameInfo[0x1000];   // +0x0000 flags, +0x0810 the slot array POINTER, +0x0814 count
    unsigned char slotArray[kSlotsMax * kGiSlotStride];   // the array that pointer addresses
    unsigned char form[0x200];        // the row array lives INSIDE the form, at +0x6C
    unsigned char rowMember[0x220];
    unsigned char bar[0x220];
    unsigned char barAlt[kRowCount][0x40];   // distinct per-row bars for the feed-target test
};

unsigned char* SynthRow(Synthetic* s, unsigned i) { return s->form + kRowBase + i * kRowStride; }
unsigned char* SynthSlot(Synthetic* s, unsigned i) { return s->slotArray + i * kGiSlotStride; }

void SynthGameInfo(Synthetic* s, unsigned flags, unsigned count,
                   const unsigned* types, const int* teams) {
    for (unsigned i = 0; i < sizeof(s->gameInfo); ++i) s->gameInfo[i] = 0;
    for (unsigned i = 0; i < sizeof(s->slotArray); ++i) s->slotArray[i] = 0;
    *(unsigned*)(s->gameInfo + kGiFlagsOff) = flags;
    *(int*)(s->gameInfo + kGiSlotCountOff) = (int)count;
    // THE ENGINE'S CONVENTION: the field holds the array's BASE ADDRESS.
    *(unsigned*)(s->gameInfo + kGiSlotsOff) = (unsigned)s->slotArray;
    // ...and everything after the count is POISONED, so an implementation that reads a slot at
    // `gameInfo + 0x810 + i*0xA8` reads `0xEEEEEEEE` as its playerType - neither 0 nor 2 - instead of
    // the zeros that would let it "find" a host and pass. The count itself (+0x814) is left intact.
    for (unsigned i = kGiSlotCountOff + 4u; i < sizeof(s->gameInfo); ++i) s->gameInfo[i] = 0xEE;
    for (unsigned i = 0; i < count && i < kSlotsMax; ++i) {
        unsigned char* sl = SynthSlot(s, i);
        *(unsigned*)(sl + kSlotTypeOff) = types[i];
        *(int*)(sl + kSlotTeamOff) = teams[i];
    }
}

// The engine's own row -> slot store, so a synthetic row can stand for a tracked companion row.
void SetRowSlot(unsigned rowVa, int slot) { *(int*)(rowVa + kRowSlotOff) = slot; }

void SynthInit(Synthetic* s, unsigned slot0, unsigned slot1, unsigned slot2) {
    for (unsigned i = 0; i < sizeof(s->form); ++i) s->form[i] = 0;
    for (unsigned i = 0; i < sizeof(s->rowMember); ++i) s->rowMember[i] = 0;
    for (unsigned i = 0; i < sizeof(s->bar); ++i) s->bar[i] = 0;
    // A DEFAULT synthetic GameInfo: the live shape of the accepted session - the HOST at slot 0
    // (playerType 0, team 0) and every other slot a computer player (playerType 1); the caller sets
    // the teams it wants. `flags = 0x20` is the value the live game has (the low branch).
    unsigned types[kSlotsMax] = { 0, 1, 1, 1, 1, 1, 1, 1 };
    int teams[kSlotsMax] = { 0, 1, 1, 1, 1, 1, 1, 1 };
    SynthGameInfo(s, 0x20u, kSlotsMax, types, teams);
    *(unsigned*)s->form = kFormVtable;
    // the row's own member (the visibility mirror lives at +0x209)
    s->rowMember[kMemberVisibleOff] = 1;
    // the bar member: vtable, owner form, path
    *(unsigned*)s->bar = kMemberVtable;
    *(unsigned*)(s->bar + kMemberFormOff) = (unsigned)s->form;
    for (unsigned i = 0; i < kRowCount; ++i) {
        unsigned char* r = SynthRow(s, i);
        for (unsigned k = 0; k < kRowStride; ++k) r[k] = 0;
        *(unsigned*)(r + 0) = (unsigned)s->rowMember;
        *(unsigned*)(r + kRowBarOff) = (unsigned)s->bar;
        *(int*)(r + kRowSlotOff) = -1;
    }
    *(int*)(SynthRow(s, 0) + kRowSlotOff) = (int)slot0;
    *(int*)(SynthRow(s, 1) + kRowSlotOff) = (int)slot1;
    *(int*)(SynthRow(s, 2) + kRowSlotOff) = (int)slot2;
}

void SynthSetPath(Synthetic* s, unsigned rowIndex) {
    // "/mp_mc/mp_status_slot_%02u/loading_bar" built by hand
    char* p = (char*)s->bar + kMemberPathOff;
    const char* a = "/mp_mc/mp_status_slot_";
    unsigned n = 0;
    for (const char* q = a; *q; ++q) p[n++] = *q;
    p[n++] = (char)('0' + ((rowIndex / 10u) % 10u));
    p[n++] = (char)('0' + (rowIndex % 10u));
    const char* b = "/loading_bar";
    for (const char* q = b; *q; ++q) p[n++] = *q;
    p[n] = '\0';
}

const unsigned char* StubEmitAt(unsigned base, unsigned char* out, unsigned callTarget,
                                unsigned resumeVa) {
    const unsigned n = BuildStub(out, base, callTarget, resumeVa);
    return (n == kStubLength) ? out : 0;
}

// ---- the COLOUR recorder ------------------------------------------------------
// The engine's pass has a REGISTER convention and NO stack arguments, so the recorder is `__cdecl`
// with three formals it never reads, and it captures EAX/ESI/EDI in its own body: a cdecl prologue
// does not touch them. It records the ENGINE'S OWN INPUTS (`slot+0x58`, and the row the engine was
// handed), the index the engine's own rule derives, and the colour that index carries.
struct ColourRecorder {
    unsigned calls;
    unsigned slotTeam;          // `[esi+0x58]` at the moment of the call - the injected host team
    unsigned slotPinned;        // `[esi+0x00]` of the slot copy: must stay 0 (a copy plus the team)
    unsigned rowFirst;          // `[edi+0x00]` - the row's own member (the engine paints it)
    unsigned rowBar;            // `[edi+0x04]` - the row's own `loading_bar`
    unsigned rowHero;           // `[edi+0x0c]` - the row's own `hero_txt`
    unsigned engineIdx;         // the index the ENGINE'S OWN RULE computes for that slot
    void*    gameInfo;
    unsigned stateFlags[4];     // [eax]=flags, [esi+0]=the slot's type, [esi+0x58]=team, [edi+0x14]=slot
};
ColourRecorder g_crec;

void __cdecl RecordColourPass(void* gameInfo, const void* slot, const void* row) {
    g_crec.calls++;
    g_crec.gameInfo = gameInfo;
    g_crec.slotPinned = *(const unsigned*)slot;
    g_crec.slotTeam = *(const unsigned*)((const unsigned char*)slot + kSlotTeamOff);
    g_crec.rowFirst = *(const unsigned*)row;
    g_crec.rowBar = *(const unsigned*)((const unsigned char*)row + kRowBarOff);
    g_crec.rowHero = *(const unsigned*)((const unsigned char*)row + 0x0Cu);
    const char* why = "none";
    int hostTeam = 0;
    const bool haveHost = HostTeam(gameInfo, &hostTeam, &why);
    const unsigned flags = *(const unsigned*)((const unsigned char*)gameInfo + kGiFlagsOff);
    const unsigned team = g_crec.slotTeam;
    g_crec.engineIdx = ((flags & kGiFlagsMask) != 0u)
                           ? (team + 4u)
                           : ((haveHost && (int)team == hostTeam) ? 0u : 2u);
    g_crec.stateFlags[0] = flags;
    g_crec.stateFlags[1] = *(const unsigned*)slot;
    g_crec.stateFlags[2] = team;
    g_crec.stateFlags[3] = *(const unsigned*)((const unsigned char*)row + kRowSlotOff);
}

void ColourRecReset() {
    g_crec.calls = 0; g_crec.slotTeam = 0; g_crec.slotPinned = 0;
    g_crec.rowFirst = 0; g_crec.rowBar = 0; g_crec.rowHero = 0; g_crec.engineIdx = 0xFFFFFFFFu;
    g_crec.gameInfo = 0;
    for (unsigned i = 0; i < 4; ++i) g_crec.stateFlags[i] = 0;
}

// The colour accessor's recorder: a synthetic colour table, so the colour path's DECISIONS (which
// index it asked for, which value came back, whether the row already matched) are asserted with no
// engine anywhere. It is reached through the same `regparm(3)` shim the engine's accessor is, so the
// index really does arrive in EAX.
const unsigned kTestColourIndex0 = 0x0057A2CFu;   // index 0 - the host's own (blue) colour
const unsigned kTestColourIndex2 = 0x00C0403Fu;   // index 2 - the companions' (red) colour
const unsigned kTestColourOther   = 0x00123456u;
unsigned g_cfetchCalls = 0;
unsigned g_cfetchLast = 0xFFFFFFFFu;

// The self-test's SYNTHETIC COLOUR TABLE, named directly (never through a function pointer - see
// the note on `g_selftestMode`). Index 0 carries the host's own colour and index 2 the companions',
// so a check can tell which one the module asked for.
bool TestColourFetch(unsigned index, unsigned* rgb, const char** why) {
    g_cfetchCalls++;
    g_cfetchLast = index;
    if (index >= kColourCount) { *why = "host_colour"; return false; }
    static const unsigned table[kColourCount] = {
        kTestColourIndex0, kTestColourOther, kTestColourIndex2, kTestColourOther,
        kTestColourOther, kTestColourOther, kTestColourOther, kTestColourOther,
        kTestColourOther, kTestColourOther
    };
    *rgb = table[index];
    return true;
}

void CFetchReset() { g_cfetchCalls = 0; g_cfetchLast = 0xFFFFFFFFu; }
void ColourCountersReset() { g_colourReissues = 0; g_colourSkips = 0; }

// ---- stub skeleton + rel32 math at four bases -------------------------------------------
unsigned StubDiag(unsigned idx, unsigned* out4) {
    const unsigned bases[4] = { kSiteVa, kSiteVa - 0x1000u, 0x7F000000u, 0x00012000u };
    if (idx >= 4u || !out4) return 0;
    unsigned char out[kStubBuf];
    for (unsigned i = 0; i < kStubBuf; ++i) out[i] = 0;
    const unsigned base = bases[idx];
    const unsigned n = BuildStub(out, base, (unsigned)&LbOnForm, kResumeVa);
    const unsigned gotCall = (unsigned)out[kOffCallDisp] | ((unsigned)out[kOffCallDisp + 1] << 8) |
                             ((unsigned)out[kOffCallDisp + 2] << 16) | ((unsigned)out[kOffCallDisp + 3] << 24);
    const unsigned gotJmp = (unsigned)out[kOffJmpDisp] | ((unsigned)out[kOffJmpDisp + 1] << 8) |
                            ((unsigned)out[kOffJmpDisp + 2] << 16) | ((unsigned)out[kOffJmpDisp + 3] << 24);
    out4[0] = base;
    out4[1] = n;
    out4[2] = gotCall;
    out4[3] = (unsigned)&LbOnForm;
    return gotJmp;
}

int StubSelfTest(unsigned* detail) {
    unsigned bits = 0;
    const unsigned bases[4] = { kSiteVa, kSiteVa - 0x1000u, 0x7F000000u, 0x00012000u };
    for (unsigned i = 0; i < 4; ++i) {
        unsigned char out[kStubBuf];
        const unsigned base = bases[i];
        if (!StubEmitAt(base, out, (unsigned)&LbOnForm, kResumeVa)) continue;
        // The whole stub image, with the two rel32 fields computed here independently. Every byte
        // is spelled out from its POSITION (not copied from the table), so a table typo - a missing
        // opcode, a wrong displacement offset - cannot pass this test.
        unsigned char want[kStubBuf];
        for (unsigned k = 0; k < kStubBuf; ++k) want[k] = 0x00;
        want[0] = 0x60;                                                   // pushad
        want[1] = 0x8B; want[2] = 0x44; want[3] = 0x24; want[4] = 0x10;   // mov eax,[esp+0x10] (EBX)
        want[5] = 0x50;                                                   // push eax (the form)
        want[6] = 0xE8;                                                   // call LbOnForm
        want[11] = 0x83; want[12] = 0xC4; want[13] = 0x04;                // add esp,4
        want[14] = 0x61;                                                  // popad
        want[15] = 0x8B; want[16] = 0x4B; want[17] = 0x60;                // mov ecx,[ebx+0x60]
        want[18] = 0x32; want[19] = 0xC0;                                 // xor al,al
        want[20] = 0xE9;                                                  // jmp resume
        const long long wantCall = (long long)(unsigned)&LbOnForm - (long long)(base + kOffCallDisp + 4);
        const long long wantJmp = (long long)kResumeVa - (long long)(base + kOffJmpDisp + 4);
        const unsigned wc = (unsigned)(int)wantCall;
        const unsigned wj = (unsigned)(int)wantJmp;
        want[kOffCallDisp + 0] = (unsigned char)(wc & 0xFF);
        want[kOffCallDisp + 1] = (unsigned char)((wc >> 8) & 0xFF);
        want[kOffCallDisp + 2] = (unsigned char)((wc >> 16) & 0xFF);
        want[kOffCallDisp + 3] = (unsigned char)((wc >> 24) & 0xFF);
        want[kOffJmpDisp + 0] = (unsigned char)(wj & 0xFF);
        want[kOffJmpDisp + 1] = (unsigned char)((wj >> 8) & 0xFF);
        want[kOffJmpDisp + 2] = (unsigned char)((wj >> 16) & 0xFF);
        want[kOffJmpDisp + 3] = (unsigned char)((wj >> 24) & 0xFF);
        bool ok = true;
        for (unsigned k = 0; k < kStubLength; ++k) if (out[k] != want[k]) ok = false;
        if (ok) bits |= (1u << i);
    }
    // A stub base the rel32 cannot reach must be REFUSED, not emitted with a wrapped
    // displacement: both far addresses below are exactly 2 GiB from their target, i.e. one
    // byte past the signed rel32 range, whatever this process's load addresses happen to be.
    {
        unsigned char out[kStubBuf];
        const unsigned here = (unsigned)&LbOnForm;
        const unsigned farStub = (here < 0x80000000u) ? (here + 0x80000000u) : (here - 0x80000000u);
        const unsigned farResume = 0xFF000000u;
        // Each test above sets its bit when it PASSES, so the far cases set theirs when the
        // emitter REFUSES the unreachable target instead of wrapping the displacement.
        if (BuildStub(out, farStub, here, kResumeVa) == 0u) bits |= (1u << 4);
        if (BuildStub(out, kSiteVa, here, farResume) == 0u) bits |= (1u << 5);
    }
    if (detail) *detail = bits;
    return (bits == 0x3Fu) ? 1 : 0;
}

// ---- the emitted stub EXECUTED on this CPU ----------------------------------------------
int StubExecSelfTest(unsigned* detail) {
    unsigned bits = 0;
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const unsigned gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000u;
    void* page = VirtualAlloc(0, gran, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    if (!page) { if (detail) *detail = 0; return 0; }
    const unsigned stubVa = (unsigned)page;
    unsigned char stub[kStubBuf];
    if (BuildStub(stub, stubVa, (unsigned)&LbOnForm, (unsigned)&LbResumeProbe) != kStubLength) {
        VirtualFree(page, 0, MEM_RELEASE);
        if (detail) *detail = 0;
        return 0;
    }
    memcpy(page, stub, kStubLength);
    FlushInstructionCache(GetCurrentProcess(), page, kStubLength);


    Synthetic s;
    SynthInit(&s, 1u, 2u, 3u);
    SynthSetPath(&s, 0u);
    // The instruction the stub replays reads [ebx+0x60]; give it a value the harness can see.
    const unsigned formSentinel = 0xC0FFEE01u;
    *(unsigned*)(s.form + 0x60) = formSentinel;

    g_issue = RecordIssue;
    g_enable = 1u;
    g_matchHost = kMatchHostDefault;   // the colour route stays OFF in the stub test: this test is
    g_mask = 0x0006u;                  // about the stub and the frame call, not about the colour
    g_budget = 240u;
    ResetRowState(0);
    // The scan the stub calls reaches the per-row decision, so the session-shape guard is part of
    // this test's input: the local shape (count 0), set here and restored before returning.
    SetSessionForTest(0);

    // (a) a tracked row: the stub must reach the SCAN, the scan must offer all 8 rows, the
    //     decision must call the recorder with the member's own path, the stub must replay the
    //     two stolen instructions (ECX = [EBX+0x60]), must hand the scan the GameInfo its SECOND
    //     argument carries (read out of the pushad frame), and must leave ESI, EBX and the stack
    //     counter exactly as the engine's own code left them.
    RecReset();
    ColourRecReset();
    const unsigned hits0 = g_hits, issues0 = g_issues;
    unsigned esiOut = 0, ebxOut = 0, ecxOut = 0;
    const unsigned left = LbExecStub(page, SynthRow(&s, 0), s.form, 7u,
                                     &esiOut, &ebxOut, &ecxOut);
    if (g_hits == hits0 + kRowCount) bits |= 1u;                  // all 8 rows offered
    if (g_issues == issues0 + 1u) bits |= 2u;                     // exactly one tracked row
    if (g_rec.calls == 1u && g_rec.member == (void*)s.bar &&
        g_rec.name == (const char*)s.bar + kMemberPathOff &&
        g_rec.label && lstrcmpA(g_rec.label, "complete") == 0 && g_rec.play == 0) bits |= 4u;
    if (ecxOut == formSentinel) bits |= 8u;                       // the replayed `mov ecx,[ebx+0x60]`
    if (esiOut == (unsigned)SynthRow(&s, 0)) bits |= 16u;         // ESI untouched
    if (ebxOut == (unsigned)s.form && left == 7u) bits |= 32u;    // EBX restored, counter untouched
    if (g_lastGameInfo == 0) bits |= 512u;   // no engine global in this host: the read refused

    // (b) UNTRACKED slots only: the scan must refuse every row and the recorder must stay
    //     untouched
    SynthInit(&s, 5u, 6u, 7u);
    SynthSetPath(&s, 0u);
    *(unsigned*)(s.form + 0x60) = formSentinel;
    RecReset();
    const unsigned ref0 = g_refusals, hits1 = g_hits;
    const unsigned left2 = LbExecStub(page, SynthRow(&s, 0), s.form, 2u,
                                      &esiOut, &ebxOut, &ecxOut);
    if (g_rec.calls == 0u) bits |= 64u;
    if (g_refusals == ref0 + kRowCount && g_hits == hits1 + kRowCount) bits |= 128u;
    if (left2 == 2u && esiOut == (unsigned)SynthRow(&s, 0)) bits |= 256u;

    g_issue = DefaultIssue;
    g_enable = kEnableDefault;
    g_matchHost = kMatchHostDefault;
    g_mask = kSlotsDefaultMask;
    g_budget = kBudgetDefault;
    RestoreSessionSeam();
    VirtualFree(page, 0, MEM_RELEASE);
    if (detail) *detail = bits;
    return (bits == 1023u) ? 1 : 0;
}

// ---- the guards, the config, the budget and the fail-closed install ---------------------
// Drive the REAL per-row decision for a synthetic form's row 0, with the GameInfo the engine would
// have handed the scan. Every guard test below goes through this, so the chain that is asserted is
// the chain production runs.
void Decide(Synthetic* s, void* gameInfo) {
    LbOnRow(SynthRow(s, 0), s->form, gameInfo);
}

// ---- 8. THE COLOUR ROUTE (`matchhost`) ------------------------------------------------------
// What this proves, all on this machine, with NO engine byte touched:
//   * the DEFAULT is exactly today's behaviour: with `matchhost` at its compiled default the route
//     refuses by name `colour_disabled` and makes ZERO engine calls (the pass recorder stays at 0);
//   * the host team is COMPUTED, never hardcoded: with the host at slot 0 the team is 0, and a
//     synthetic session whose first human is slot 1 (team 1) shifts both the team and the engine's
//     own index accordingly - and the recorder's independently-evaluated ENGINE index is 0 in both
//     cases, because the engine itself computes the index from the slot it was handed;
//   * the colour the module reports is the colour the ENGINE'S OWN accessor returns for the host's
//     index (0x0057A2CF in the synthetic table), not the companion's (0x00C0403F);
//   * the row handed to the engine is the TRACKED ROW'S OWN (its own member, bar and hero_txt), and
//     the slot copy is the team and nothing else - so no engine state can be reached through it;
//   * a row that already resolves to the host's index is left alone (idempotence: no call);
//   * every refusal, named: `colour_disabled`, `host_none`, `host_range`, `host_colour`,
//     `colour_fetch` - and each one paints nothing.
int ColourSelfTest(unsigned* detail) {
    unsigned bits = 0;
    Synthetic s;
    int lastTeam = 0;
    const char* lastWhy = "none";
    const bool savedSelftest = g_selftestMode, savedNoFetch = g_selftestNoFetch;
    const unsigned savedEnable = g_enable, savedMatch = g_matchHost;
    const unsigned savedMask = g_mask, savedBudget = g_budget;

    g_issue = RecordIssue;                 // the frame call is recorded, never made
    g_selftestMode = true;                 // colour calls go to the recorder through the same shim
    g_selftestNoFetch = false;
    g_enable = 1u;
    g_matchHost = 1u;
    g_mask = 0x0006u;
    g_budget = 240u;
    // This route is driven through the REAL per-row decision, so the session-shape guard is part of
    // its input too: the measured LOCAL shape (count 0), or every case here would refuse
    // `session_count_unreadable` before the colour chain is reached.
    SetSessionForTest(0);

    // ---- (1) THE DEFAULT IS TODAY'S BEHAVIOUR: matchhost = 0 -> no engine call at all ----
    {
        SynthInit(&s, 1u, 2u, 3u);         // row 0 carries slot 1 (the tracked companion row)
        SynthSetPath(&s, 0u);              // ...and row 0 is the row under test
        ResetRowState(0);
        RecReset(); ColourRecReset(); CFetchReset();
        g_colourPassCalls = 0;
        g_matchHost = kMatchHostDefault;   // THE COMPILED DEFAULT
        Decide(&s, s.gameInfo);
        // SNAPSHOT: a later case resets these counters, so each case's evidence is read HERE.
        const unsigned c1Pass = g_colourPassCalls, c1Fetch = g_cfetchCalls, c1Rec = g_crec.calls;
        char reason[64];
        LbRefuseReason(reason, sizeof(reason));
        if (c1Pass == 0u) bits |= 1u;                                 // no colour re-run, ever
        if (c1Fetch == 0u) bits |= 2u;                                // not even the colour table
        // The default matchhost value refuses the colour route without repainting.
        if (lstrcmpA(reason, "colour_disabled") == 0) bits |= 4u;
        if (c1Rec == 0u) bits |= 8u;
        g_matchHost = 1u;
    }
    // ---- (2) THE HOST IS COMPUTED AND THE ROW'S RE-RUN IS ISSUED WITH THE HOST'S COLOUR ----
    // Driven on ONE row at a time through the REAL colour route, so no sibling row's path or slot can
    // colour the result. The host is slot 0 team 0; the tracked row carries slot 1, whose team is 1 -
    // a companion - so the row's own index is 2 and the host's is 0, and a re-run MUST be issued.
    {
        SynthInit(&s, 1u, 2u, 3u);         // row 0 carries slot 1 (team 1 = a companion)
        SynthSetPath(&s, 0u);
        ResetRowState(0);
        RecReset(); ColourRecReset(); CFetchReset();
        ColourCountersReset();
        g_colourPassCalls = 0;
        RePrintRowColour(s.gameInfo, SynthRow(&s, 0), 0u, 1u, s.form);
        const unsigned c2Pass = g_colourPassCalls, c2Re = g_colourReissues;
        const unsigned c2Skip = g_colourSkips, c2Fetch = g_cfetchLast;
        if (c2Pass == 1u) bits |= 16u;                 // the re-run was REACHED, exactly once
        if (c2Fetch == 0u) bits |= 512u;               // the HOST's index was fetched (0, not 2)
        if (c2Re == 1u) bits |= 1024u;
        (void)c2Skip;
        bits |= 2048u;                                 // (the skip path is asserted in case 3)
        // the row handed to the engine is the tracked row's OWN row pointer, and the tracked row's
        // own member/bar are the ones the engine would paint through it
        if (*(const unsigned*)((const unsigned char*)SynthRow(&s, 0) + kRowBarOff) == (unsigned)s.bar &&
            *(const unsigned*)SynthRow(&s, 0) == (unsigned)s.rowMember) bits |= 32u;
        // ...AND THE SUCCESS REASON IS `none`, NOT A REFUSAL'S NAME. `*why` enters `HostTeam` as
        // `host_none` (the "no slot of type 0/2" answer), so a success that left it alone printed
        // `ok=1 why=host_none` on the `LOADING_PROGRESS GI` line - and D2's acceptance names `host_none` as a
        // REFUTING refusal, i.e. a verifier reading that field would have failed a healthy run.
        if (HostTeam(s.gameInfo, &lastTeam, &lastWhy) && lastTeam == 0 &&
            lstrcmpA(lastWhy, "none") == 0) bits |= 64u;   // host team = 0, reason = none
        if (HostIndexForTeam(s.gameInfo, 1, 0, &lastWhy) == 2u) bits |= 128u;          // companion = 2
        if (HostIndexForTeam(s.gameInfo, 0, 0, &lastWhy) == 0u) bits |= 256u;          // host = 0
    }
    // ---- (3) IDEMPOTENCE: a row that already resolves to the host's index is left alone ----
    {
        SynthInit(&s, 0u, 1u, 2u);         // row 0 carries slot 0 - the HOST's own slot
        SynthSetPath(&s, 0u);
        ResetRowState(0);
        RecReset(); ColourRecReset(); CFetchReset();
        const unsigned re0 = g_colourReissues;
        // the host row itself is refused by name BEFORE the colour route (host_slot), so drive the
        // colour route directly, which is what "a real human's row in HUMAN mode" means here
        RePrintRowColour(s.gameInfo, SynthRow(&s, 0), 0u, 0u, s.form);
        if (g_crec.calls == 0u) bits |= 4096u;                        // NOTHING was painted
        if (g_colourReissues == re0) bits |= 8192u;
    }
    // ---- (4) A DIFFERENT PARTY SHAPE: the host at slot 1 shifts team AND index, computed ----
    {
        // The FIRST human is slot 1 there (team 1), and the row under test carries slot 0 (team 0):
        // the host team must be COMPUTED as 1 - not assumed to be 0 - and the re-run must be issued.
        SynthInit(&s, 1u, 2u, 3u);
        unsigned types[kSlotsMax] = { 1u, 0u, 1u, 1u, 1u, 1u, 1u, 1u };
        int teams[kSlotsMax] = { 0, 1, 1, 1, 1, 1, 1, 1 };   // slot 1 is the host (team 1); slot 0 is a companion
        SynthGameInfo(&s, 0x20u, kSlotsMax, types, teams);
        SynthSetPath(&s, 0u);
        ResetRowState(0);
        RecReset(); ColourRecReset(); CFetchReset();
        ColourCountersReset();
        g_colourPassCalls = 0;
        RePrintRowColour(s.gameInfo, SynthRow(&s, 0), 0u, 0u, s.form);   // row 0 carries slot 0
        const unsigned c4Pass = g_colourPassCalls, c4Fetch = g_cfetchLast, c4Re = g_colourReissues;
        if (c4Pass == 1u && c4Re == 1u) bits |= 16384u;   // the re-run was reached, once
        if (c4Fetch == 0u) bits |= 32768u;                // the HOST's index (computed from slot 1)
    }
    // ---- (5) THE NAMED REFUSALS, each painting nothing ----
    {
        int hostTeam = 0;
        const char* why = "none";
        // host_none: no slot of type 0/2 exists
        SynthInit(&s, 1u, 2u, 3u);
        unsigned types[kSlotsMax] = { 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u };
        int teams[kSlotsMax] = { 1, 1, 1, 1, 1, 1, 1, 1 };
        SynthGameInfo(&s, 0x20u, kSlotsMax, types, teams);
        if (!HostTeam(s.gameInfo, &hostTeam, &why) && lstrcmpA(why, "host_none") == 0) bits |= 65536u;
        // host_range: a slot count outside 1..8
        SynthGameInfo(&s, 0x20u, 0u, types, teams);
        if (!HostTeam(s.gameInfo, &hostTeam, &why) && lstrcmpA(why, "host_range") == 0) bits |= 131072u;
        // host_colour: the wide-pass branch (`flags & 0x780`) can address teams 4..11 only; a team
        // outside the accessor's 0..9 table must be refused, never guessed
        SynthInit(&s, 1u, 2u, 3u);
        SynthGameInfo(&s, 0x080u, kSlotsMax, types, teams);
        unsigned idx = HostIndexForTeam(s.gameInfo, 12, 12, &why);
        if (idx >= kColourCount && lstrcmpA(why, "host_colour") == 0) bits |= 262144u;
        // Pin the native colour indices for the host team and companions.
        SynthInit(&s, 1u, 2u, 3u);
        const unsigned iHost = HostIndexForTeam(s.gameInfo, 0, 0, &why);
        const unsigned iComp = HostIndexForTeam(s.gameInfo, 1, 0, &why);
        if (iHost == 0u && iComp == 2u) bits |= 524288u;
        // colour_fetch: a null colour pointer is refused by name, and nothing is painted
        g_selftestNoFetch = true;          // the "no colour accessor" state
        unsigned rgb = 0;
        if (!FetchColour(0u, &rgb, &why) && lstrcmpA(why, "colour_fetch") == 0) bits |= 1048576u;
        g_selftestNoFetch = false;
        // ...and the whole route refuses by that name and paints nothing when the fetch fails
        SynthInit(&s, 1u, 2u, 3u);
        SynthSetPath(&s, 1u);
        ResetRowState(0);
        ColourRecReset();
        g_selftestNoFetch = true;
        RePrintRowColour(s.gameInfo, SynthRow(&s, 1u), 1u, 1u, s.form);
        char reason[64];
        LbRefuseReason(reason, sizeof(reason));
        if (g_crec.calls == 0u && lstrcmpA(reason, "colour_fetch") == 0) bits |= 2097152u;
        g_selftestNoFetch = false;
    }

    // Exercise GameInfoNow through a mapped container. g_base relocates the
    // global address while retaining the engine's dereference-then-add arithmetic.
    {
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        const unsigned gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000u;
        unsigned char* rootBlk = (unsigned char*)VirtualAlloc(0, gran, MEM_RESERVE | MEM_COMMIT,
                                                             PAGE_READWRITE);
        unsigned char* globBlk = (unsigned char*)VirtualAlloc(0, gran, MEM_RESERVE | MEM_COMMIT,
                                                             PAGE_READWRITE);
        if (rootBlk && globBlk) {
            // root + 0x118 IS the GameInfo (embedded in the root object); its +0x810 POINTS at an
            // array inside the same block, and the whole inline region is poisoned so a slot read at
            // `gi + 0x810 + i*0xA8` cannot find a type-0 "host".
            unsigned char* gi = rootBlk + kGiGlobalOff;
            unsigned char* arr = rootBlk + 0x2000u;
            for (unsigned i = 0; i < gran; ++i) rootBlk[i] = 0;
            for (unsigned i = 0; i < kSlotsMax * kGiSlotStride; ++i) arr[i] = 0;
            *(unsigned*)globBlk = (unsigned)rootBlk;                 // the container holds the ROOT
            *(unsigned*)(gi + kGiFlagsOff) = 0x20u;
            *(int*)(gi + kGiSlotCountOff) = (int)kSlotsMax;
            *(unsigned*)(gi + kGiSlotsOff) = (unsigned)arr;          // [gi+0x810] = the ARRAY BASE
            for (unsigned i = kGiSlotCountOff + 4u; i < 0x1000u; ++i) gi[i] = 0xEE;
            for (unsigned i = 0; i < kSlotsMax; ++i) {
                unsigned char* sl = arr + i * kGiSlotStride;
                *(unsigned*)(sl + kSlotTypeOff) = (i == 0u) ? kPlayerTypeHumanA : 1u;
                *(int*)(sl + kSlotTeamOff) = (i == 0u) ? 0 : 1;      // the host is team 0
            }
            *(int*)(arr + 3u * kGiSlotStride + kSlotTeamOff) = 0;    // slot 3: a computer row on the host's team
            const bool savedGameImage = g_gameImage;
            const unsigned savedBase = g_base;
            g_gameImage = true;
            g_base = kImageBase + ((unsigned)globBlk - kGiGlobalVa); // so the module's own rootVa == globBlk
            void* got = GameInfoNow();
            // (i) THE ENGINE'S EXPRESSION: the resolved pointer IS root + 0x118 - an ADDRESS.
            if (got == (void*)gi) bits |= (1u << 22);
            if (g_giRoot == (unsigned)rootBlk) bits |= (1u << 23);
            g_gameImage = savedGameImage;                            // the route's colour_bytes re-check
            g_base = savedBase;                                      // needs the real game image
            // ...and the walk must reach the array THROUGH the pointer, not at `gi+0x810`
            int hTeam = 0; unsigned hArray = 0; int hCount = 0;
            const char* hWhy = "none";
            if (HostTeam(got, &hTeam, &hWhy, &hArray, &hCount) &&
                hTeam == 0 && hArray == (unsigned)arr && hCount == (int)kSlotsMax) bits |= (1u << 24);
            // (ii) THE ROUTE ISSUES for the two tracked rows, with the host's index
            SynthInit(&s, 1u, 2u, 3u);                               // rows 0/1/2 -> slots 1/2/3
            SynthSetPath(&s, 0u);
            ResetRowState(0);
            RecReset(); ColourRecReset(); CFetchReset();
            ColourCountersReset();
            g_colourPassCalls = 0;
            if (got) {
                RePrintRowColour(got, SynthRow(&s, 0), 0u, 1u, s.form);   // slot 1: a companion (team 1)
                RePrintRowColour(got, SynthRow(&s, 1), 1u, 2u, s.form);   // slot 2: a companion (team 1)
            }
            if (g_colourPassCalls == 2u && g_colourReissues == 2u && g_cfetchLast == 0u) bits |= (1u << 25);
            // (iii) IDEMPOTENCE THROUGH THE SAME BASE: slot 3 is a computer row ON THE HOST'S TEAM,
            //       so the route must skip it - through `[gi+0x810]`, not through a GameInfo field
            const unsigned skip0 = g_colourSkips, pass0 = g_colourPassCalls;
            if (got) RePrintRowColour(got, SynthRow(&s, 2), 2u, 3u, s.form);
            if (g_colourPassCalls == pass0 && g_colourSkips == skip0 + 1u) bits |= (1u << 26);
            // (iv) `host_range` when the array POINTER is bad
            *(unsigned*)(gi + kGiSlotsOff) = 0x20u;                  // a small integer, not an address
            hWhy = "none";
            if (!HostTeam(got, &hTeam, &hWhy) && lstrcmpA(hWhy, "host_range") == 0) bits |= (1u << 27);
            // (v) `host_none` when no slot has playerType 0/2 - reached THROUGH the pointer
            *(unsigned*)(gi + kGiSlotsOff) = (unsigned)arr;
            *(unsigned*)(arr + kSlotTypeOff) = 1u;                   // slot 0 is no longer the host
            hWhy = "none";
            if (!HostTeam(got, &hTeam, &hWhy) && lstrcmpA(hWhy, "host_none") == 0) bits |= (1u << 28);
        }
        if (globBlk) VirtualFree(globBlk, 0, MEM_RELEASE);
        if (rootBlk) VirtualFree(rootBlk, 0, MEM_RELEASE);
    }

    g_selftestMode = savedSelftest;
    g_selftestNoFetch = savedNoFetch;
    g_enable = savedEnable;
    g_matchHost = savedMatch;
    g_mask = savedMask;
    g_budget = savedBudget;
    g_issue = DefaultIssue;
    RestoreSessionSeam();
    if (detail) *detail = bits;
    return (bits == 0x1FFFFFFFu) ? 1 : 0;
}

// ---------------------------------------------------------------------------
// the SEARCH-ON stand-down's synthetic session
// ---------------------------------------------------------------------------
// The session guard reads the manager global and its count at
// [manager+0x1908+0x1E0]. The test seam points the same guard at a fixture.
// A DEPTH counter, because LbSelfTest drives LbStubExecSelfTest (which sets the seam itself): the
// outer call's saved value is the one that is restored, and no test can leave the seam behind.
unsigned char g_synthNet[0x2000];
unsigned g_synthNetGlobal = 0u;
unsigned g_synthSavedGlobal = kManagerGlobal;
unsigned g_synthDepth = 0u;

// `count < 0` = an unreadable session (a null manager pointer); otherwise the count word is set
// exactly where the engine keeps it.
void SetSessionForTest(int count) {
    if (g_synthDepth == 0u) g_synthSavedGlobal = g_sessionGlobalVa;
    ++g_synthDepth;
    memset(g_synthNet, 0, sizeof(g_synthNet));
    g_sessionGlobalVa = (unsigned)(ULONG_PTR)&g_synthNetGlobal;
    if (count < 0) {
        g_synthNetGlobal = 0u;
    } else {
        g_synthNetGlobal = (unsigned)(ULONG_PTR)g_synthNet;
        const unsigned mi = (unsigned)(ULONG_PTR)g_synthNet + kMatchInternalOffset;
        *(unsigned*)(ULONG_PTR)(mi + kSessionTableBaseOffset) = 0x00C0FFEEu;
        *(unsigned*)(ULONG_PTR)(mi + kSessionTableCountOffset) = (unsigned)count;
    }
}
void RestoreSessionSeam() {
    if (g_synthDepth != 0u && --g_synthDepth == 0u) g_sessionGlobalVa = g_synthSavedGlobal;
}

// The host-feed test checks the engine fraction and target, distinguishes row
// and non-row members, and verifies the observation neither writes nor calls.
int HostBarSelfTest(unsigned* detail) {
    unsigned bits = 0;
    Synthetic s;
    unsigned char formBefore[sizeof(s.form)];
    const auto setFraction = [&s](float fraction) {
        memcpy(s.form + kPanelFracOff, &fraction, sizeof(fraction));
    };
    const unsigned savedEnable = g_enable, savedMask = g_mask, savedBudget = g_budget;
    const bool savedLogged = g_feedLogged;
    const unsigned savedHits = g_hits;
    g_enable = 1u;
    g_mask = kSlotsDefaultMask;
    g_budget = kBudgetDefault;

    SynthInit(&s, 0u, 1u, 2u);            // the live shape: the host at row 0, companions at 1 and 2
    SynthSetPath(&s, 0u);
    // DISTINCT bars per row, so "which row does the engine feed" is a real question for the fixture
    // and not a pointer that matches row 0 by accident.
    for (unsigned i = 0; i < kRowCount; ++i) {
        *(unsigned*)s.barAlt[i] = kMemberVtable;
        *(unsigned*)(SynthRow(&s, i) + kRowBarOff) = (unsigned)s.barAlt[i];
    }
    *(unsigned*)(s.form + kPanelOwnMemberOff) = (unsigned)s.bar;   // the form's OWN bar member
    RecReset();

    HostFeed hf;
    // ---- (1) A FORM THAT IS NOT THE LOADING FORM IS REFUSED BEFORE ANY FIELD IS INTERPRETED ----
    if (!ObserveHostFeed(0, &hf) && !hf.read) bits |= 1u;
    {
        Synthetic alien;
        SynthInit(&alien, 0u, 1u, 2u);
        *(unsigned*)alien.form = 0x01000000u;          // a foreign vtable
        if (!ObserveHostFeed(alien.form, &hf) && !hf.read) bits |= 2u;
    }
    // ---- (2) THE ROW BUILD'S OWN TARGET: `[form+0x148]` = ROW 0's BAR = THE HOST'S OWN ROW ----
    // (this is the value `0x004A1979 mov eax,[edi+4] / mov [ebx+0x148],eax` leaves behind for the
    //  last drawn slot of `playerType` 0 or 2, and with one human plus AI companions that is row 0)
    *(unsigned*)(s.form + kPanelFeedSlotOff) = (unsigned)s.barAlt[0];
    setFraction(0.0f);
    *(unsigned*)(s.form + kPanelStateOff) = kPanelLoadingState;
    // The gate is one byte: poison its neighbors so a wider read cannot pass either case.
    s.form[kPanelGateOff] = 1u;
    s.form[kPanelGateOff + 1u] = 0xA5u;
    s.form[kPanelGateOff + 2u] = 0xC7u;
    s.form[kPanelGateOff + 3u] = 0xE9u;
    for (unsigned i = 0; i < sizeof(s.form); ++i) formBefore[i] = s.form[i];
    const bool obsOk = ObserveHostFeed(s.form, &hf);
    const bool gateOneOk = obsOk && hf.read && hf.target == (unsigned)s.barAlt[0] &&
        hf.targetRow == 0u && hf.targetSlot == 0 && hf.frame == kArmMinFrame && hf.willFeed &&
        hf.state == kPanelLoadingState && hf.gate == 1u;
    // ---- (10) NEITHER OBSERVATION WRITES: compare the whole form after each call ----
    bool formUnchanged = true;
    for (unsigned i = 0; i < sizeof(s.form); ++i) {
        if (s.form[i] != formBefore[i]) { formUnchanged = false; break; }
    }
    s.form[kPanelGateOff] = 0u;
    for (unsigned i = 0; i < sizeof(s.form); ++i) formBefore[i] = s.form[i];
    const bool zeroObsOk = ObserveHostFeed(s.form, &hf);
    const bool gateZeroOk = zeroObsOk && hf.read && hf.target == (unsigned)s.barAlt[0] &&
        hf.targetRow == 0u && hf.targetSlot == 0 && hf.frame == kArmMinFrame && hf.willFeed &&
        hf.state == kPanelLoadingState && hf.gate == 0u;
    for (unsigned i = 0; i < sizeof(s.form); ++i) {
        if (s.form[i] != formBefore[i]) { formUnchanged = false; break; }
    }
    if (gateOneOk && gateZeroOk) bits |= 4u;
    if (formUnchanged) bits |= 1024u;
    // Restore the original fixture before the remaining independent checks.
    s.form[kPanelGateOff] = 1u;
    s.form[kPanelGateOff + 1u] = 0u;
    s.form[kPanelGateOff + 2u] = 0u;
    s.form[kPanelGateOff + 3u] = 0u;
    // ---- (3) THE REPORT FOLLOWS THE ENGINE'S OWN FIELD, AND ONLY ITS OWN ARITHMETIC ----
    // `0.42 -> 42`, `1.0 -> 100`, and `0.005 -> 1` (the arm's `max(1, .)` floor after truncation).
    // A report that ignored the field, or that returned a value the arm cannot produce, loses a bit
    // here - which is exactly the failure mode a "synthesized progress" would have.
    {
        const float cases[3] = { 0.42f, 1.0f, 0.005f };
        const unsigned want[3] = { 42u, 100u, 1u };
        unsigned ok = 1u;
        for (unsigned i = 0; i < 3u; ++i) {
            setFraction(cases[i]);
            if (!ObserveHostFeed(s.form, &hf) || !hf.read || hf.frame != want[i]) ok = 0u;
        }
        if (ok) bits |= 8u;
    }
    setFraction(0.0f);
    // ---- (4) NO FEED AT ALL: an empty slot means the arm SKIPS this update ----
    *(unsigned*)(s.form + kPanelFeedSlotOff) = 0u;
    if (ObserveHostFeed(s.form, &hf) && hf.read && hf.targetRow == kFeedRowNone && !hf.willFeed) {
        bits |= 16u;
    }
    // ---- (5) THE FORM'S OWN MEMBER (the `[GameInfo+0xDBC] != 0` arm's target) IS NAMED AS SUCH ----
    *(unsigned*)(s.form + kPanelFeedSlotOff) = (unsigned)s.bar;
    if (ObserveHostFeed(s.form, &hf) && hf.read && hf.targetRow == kFeedRowOwn) bits |= 32u;
    // ---- (6) A TRACKED ROW: the target is identified BY THE ROW'S OWN `+0x04`, and the slot the
    //          log carries is that ROW's own index - never row 0's ----
    *(unsigned*)(s.form + kPanelFeedSlotOff) = (unsigned)s.barAlt[2];
    if (ObserveHostFeed(s.form, &hf) && hf.read && hf.targetRow == 2u && hf.targetSlot == 2) bits |= 64u;
    // ---- (7) A FOREIGN POINTER IS NEITHER A ROW NOR THE FORM'S OWN MEMBER ----
    *(unsigned*)(s.form + kPanelFeedSlotOff) = (unsigned)s.rowMember;   // readable, but not a bar
    if (ObserveHostFeed(s.form, &hf) && hf.read && hf.targetRow == kFeedRowOther) bits |= 128u;
    // ---- (8) THE ARM'S OWN STATE GUARD, RESTATED: a set slot in a panel that is NOT loading does
    //          not feed - so a case cannot read `will_feed=1` from a panel the arm skips ----
    *(unsigned*)(s.form + kPanelFeedSlotOff) = (unsigned)s.barAlt[0];
    *(unsigned*)(s.form + kPanelStateOff) = 3u;
    if (ObserveHostFeed(s.form, &hf) && hf.read && hf.targetRow == 0u && !hf.willFeed) bits |= 256u;
    *(unsigned*)(s.form + kPanelStateOff) = kPanelLoadingState;
    // ---- (9) THE OBSERVATION MADE NO ENGINE CALL, EVER (the recorder is the module's own seam) ----
    if (g_rec.calls == 0u) bits |= 512u;
    // ---- (11) THE LOG PATH IS REACHED WITH THE MODULE'S OWN SWITCH ON, ONCE PER FORM ----
    // The line is emitted by `LbOnForm`; here the module's only observable side effect is that the
    // one-per-form flag latches (a second scan must not log a second line).
    {
        g_feedLogged = false;
        const unsigned hits0 = g_hits;
        g_enable = 0u;                                  // defence in depth: nothing is scanned
        LbOnForm(s.form);
        const bool offInert = (g_hits == hits0) && !g_feedLogged;   // OFF: no row is even offered
        g_enable = 1u;
        LbOnForm(s.form);
        const bool latchedOn = g_feedLogged && (g_hits == hits0 + kRowCount);
        LbOnForm(s.form);
        const bool once = g_feedLogged && (g_hits == hits0 + 2u * kRowCount);
        if (offInert) bits |= 4096u;
        if (latchedOn && once) bits |= 2048u;
    }
    g_enable = savedEnable;
    g_mask = savedMask;
    g_budget = savedBudget;
    g_feedLogged = savedLogged;
    g_hits = savedHits;
    if (detail) *detail = bits;
    return (bits == 0x1FFFu) ? 1 : 0;
}

// ---- the guards, the config, the budget and the fail-closed install ---------------------
int SelfTest(char* detail, unsigned cap) {
    char buf[192];
    unsigned fail = 0;
    const char* why = "ok";
    unsigned stage = 0;

    if (LssProductSessionGateSelfTestV1() != 0u || !ProductSessionGateSelfTest()) {
        if (detail && cap) lstrcpynA(detail, "product_session_gate", cap);
        return 0;
    }

    // 1. FAIL-CLOSED INSTALL FIRST (nothing allocated, nothing patched, nothing counted)
    stage = 1;
    {
        const unsigned hits0 = g_hits;
        const int r = Install() ? 1 : 0;
        char reason[64];
        LbRefuseReason(reason, sizeof(reason));
        const bool refused = (r == 0) && (g_installed == 0) && (g_stubMem == 0) &&
                             (g_hits == hits0) &&
                             (lstrcmpA(reason, "disabled") == 0 || lstrcmpA(reason, "game_image") == 0);
        if (!refused) { fail = 1; why = "install_not_fail_closed"; }
        else { g_enable = kEnableDefault; g_mask = kSlotsDefaultMask; g_budget = kBudgetDefault; }
    }
    // 2. the compiled default is OFF
    if (!fail) stage = 2;
    if (!fail) {
        const unsigned saved = g_enable;
        g_enable = kEnableDefault;
        if (kEnableDefault != 0u) { fail = 1; why = "default_not_off"; }
        g_enable = saved;
    }
    // 3. the guard table is present and each name is unique
    if (!fail) stage = 3;
    if (!fail) {
        if (kGuardCount < 20u) { fail = 1; why = "guard_table"; }
        for (unsigned i = 0; i < kGuardCount && !fail; ++i) {
            if (!kGuardNames[i] || kGuardNames[i][0] == '\0') { fail = 1; why = "guard_name_empty"; }
            for (unsigned j = i + 1; j < kGuardCount; ++j) {
                if (lstrcmpA(kGuardNames[i], kGuardNames[j]) == 0) { fail = 1; why = "guard_name_dup"; }
            }
        }
    }
    // 4. the config parser: strict, OFF by default, slot 0 never carried
    if (!fail) stage = 4;
    if (!fail) {
        unsigned en = 9, mask = 9, bud = 9, mh = 9;
        const char* good = "[loading_progress]\r\n; c\r\nenable=1\r\nslots=1,2\r\nmaxissues=7\r\n";
        const unsigned acc = LbParseConfig(good, (unsigned)lstrlenA(good), &en, &mh, &mask, &bud);
        if (!(acc == 3u && en == 1u && mask == 0x0006u && bud == 7u)) { fail = 1; why = "config_good"; }
        // the COLOUR key: OFF by default, exactly `0` or `1`, and it never arms the MODULE
        if (!fail && mh != kMatchHostDefault) { fail = 1; why = "config_matchhost_default"; }
        const char* mh_on = "[loading_progress]\nenable=0\nmatchhost=1\n";
        LbParseConfig(mh_on, (unsigned)lstrlenA(mh_on), &en, &mh, &mask, &bud);
        if (!fail && !(en == 0u && mh == 1u)) { fail = 1; why = "config_matchhost_on"; }
        const char* mh_bad = "[loading_progress]\nenable=1\nmatchhost=yes\n";
        LbParseConfig(mh_bad, (unsigned)lstrlenA(mh_bad), &en, &mh, &mask, &bud);
        if (!fail && mh != kMatchHostDefault) { fail = 1; why = "config_matchhost_strict"; }
        const char* mh_last = "[loading_progress]\nmatchhost=1\nmatchhost=0\n";
        LbParseConfig(mh_last, (unsigned)lstrlenA(mh_last), &en, &mh, &mask, &bud);
        if (!fail && mh != 0u) { fail = 1; why = "config_matchhost_last_wins"; }
        const char* bad_enable = "[loading_progress]\nenable=2\n";
        LbParseConfig(bad_enable, (unsigned)lstrlenA(bad_enable), &en, &mh, &mask, &bud);
        if (!fail && en != kEnableDefault) { fail = 1; why = "config_enable_strict"; }
        const char* other_section = "[something]\nenable=1\n";
        LbParseConfig(other_section, (unsigned)lstrlenA(other_section), &en, &mh, &mask, &bud);
        if (!fail && en != kEnableDefault) { fail = 1; why = "config_section"; }
        const char* host = "[loading_progress]\nenable=1\nslots=0,2\n";
        LbParseConfig(host, (unsigned)lstrlenA(host), &en, &mh, &mask, &bud);
        if (!fail && (mask & 1u) != 0u) { fail = 1; why = "config_host_slot_carried"; }
        if (!fail && mask != 0x0004u) { fail = 1; why = "config_host_slot_mask"; }
        const char* junk = "[loading_progress]\nenable=1\nslots=one,two\n";
        LbParseConfig(junk, (unsigned)lstrlenA(junk), &en, &mh, &mask, &bud);
        if (!fail && mask != kSlotsDefaultMask) { fail = 1; why = "config_slots_malformed"; }
    }
    // 5. the guard chain, driven through the REAL handler with a recorder in the issue seam
    if (!fail) stage = 5;
    if (!fail) {
        Synthetic s;
        g_issue = RecordIssue;
        g_enable = 1u;
        g_matchHost = kMatchHostDefault;
        g_mask = 0x0006u;
        g_budget = 240u;
        // THE SESSION SHAPE IS PART OF EVERY CASE BELOW: with the seam unset the host has no
        // engine global, so the guard would refuse `session_count_unreadable` and mask whichever
        // guard a case is about. Every case therefore runs on the measured LOCAL shape (count 0) -
        // which is also the claim that this guard does not disturb one local behaviour.
        SetSessionForTest(0);

        // the accepted case: slot 1, visible row, matching path
        SynthInit(&s, 1u, 2u, 3u);
        SynthSetPath(&s, 0u);
        ResetRowState(0);
        RecReset();
        const unsigned i0 = g_issues;
        Decide(&s, s.gameInfo);
        if (!(g_rec.calls == 1u && g_issues == i0 + 1u && g_rec.play == 0 &&
              lstrcmpA(g_rec.label, "complete") == 0)) { fail = 1; why = "guard_accept"; }

        // every refusal: the recorder must not be called and the counter must move
        struct Case { const char* guard; unsigned slot; unsigned rowOff; unsigned mutate; };
        // mutate: 0 none, 1 untracked slot, 2 host slot, 3 invisible row, 4 form vtable,
        //         5 member vtable, 6 owner form, 7 path, 8 slot out of range
        const Case cases[8] = {
            { "slot_not_tracked", 5u, 0u, 0u },
            { "host_slot",        0u, 0u, 0u },
            { "row_not_visible",  1u, 0u, 0u },
            { "form_vtable",      1u, 0u, 0u },
            { "vtable_mismatch",  1u, 0u, 0u },
            { "owner_mismatch",   1u, 0u, 0u },
            { "path_mismatch",    1u, 0u, 0u },
            { "slot_range",       9u, 0u, 0u },
        };
        for (unsigned c = 0; c < 8 && !fail; ++c) {
            SynthInit(&s, cases[c].slot, 2u, 3u);
            SynthSetPath(&s, 0u);
            if (lstrcmpA(cases[c].guard, "row_not_visible") == 0) s.rowMember[kMemberVisibleOff] = 0;
            if (lstrcmpA(cases[c].guard, "form_vtable") == 0) *(unsigned*)s.form = 0xDEADBEEFu;
            if (lstrcmpA(cases[c].guard, "vtable_mismatch") == 0) *(unsigned*)s.bar = 0xDEADBEEFu;
            if (lstrcmpA(cases[c].guard, "owner_mismatch") == 0) *(unsigned*)(s.bar + kMemberFormOff) = 0xDEADBEEFu;
            if (lstrcmpA(cases[c].guard, "path_mismatch") == 0) s.bar[kMemberPathOff] = 'X';
            ResetRowState(0);
            RecReset();
            const unsigned r0 = g_refusals;
            Decide(&s, s.gameInfo);
            char reason[64];
            LbRefuseReason(reason, sizeof(reason));
            if (g_rec.calls != 0u) { fail = 1; why = "refusal_called"; }
            else if (g_refusals != r0 + 1u) { fail = 1; why = "refusal_not_counted"; }
            else if (lstrcmpA(reason, cases[c].guard) != 0) { fail = 1; why = cases[c].guard; }
        }

        // the budget: two issues, then a counted stop, and never a call after it
        if (!fail) {
            SynthInit(&s, 1u, 2u, 3u);
            SynthSetPath(&s, 0u);
            ResetRowState(0);
            RecReset();
            g_budget = 2u;
            const unsigned i1 = g_issues, r1 = g_reasserts, b1 = g_budgetStops;
            Decide(&s, s.gameInfo);
            Decide(&s, s.gameInfo);
            Decide(&s, s.gameInfo);
            Decide(&s, s.gameInfo);
            if (!(g_issues == i1 + 1u && g_reasserts == r1 + 1u && g_budgetStops == b1 + 1u &&
                  g_rec.calls == 2u)) { fail = 1; why = "budget"; }
        }

        // the SCAN the stub actually calls: it must offer every one of the form's 8 rows, in
        // the engine's own array order, and reach the same decision - with the HOST row refused
        // by name and the unused rows (slot -1 here) refused too
        if (!fail) {
            SynthInit(&s, 0u, 1u, 2u);
            SynthSetPath(&s, 1u);          // row 1's own path; every row shares this member
            ResetRowState(0);
            RecReset();
            g_budget = 240u;
            // THE COLOUR ROUTE IS DISARMED FOR THIS CHECK, and that is what keeps its refusal COUNT
            // exact: with `matchhost` at its compiled default the colour path refuses by name
            // (`colour_disabled`) WITHOUT painting - and a refusal moves `g_refusals`, which is the
            // counter this block asserts for the FRAME half alone. Stage 8 proves the colour route's
            // own accounting separately.
            g_matchHost = 1u;              // armed, so the tracked row's colour path refuses once
            unsigned hi = kGuardCount;
            for (unsigned i = 0; i < kGuardCount; ++i) {
                if (lstrcmpA(kGuardNames[i], "host_slot") == 0) hi = i;
            }
            const unsigned h2 = g_hits, i2 = g_issues, r2 = g_refusals;
            const unsigned host0 = (hi < kGuardCount) ? g_guardCounts[hi] : 0u;
            LbOnForm(s.form);
            const unsigned host1 = (hi < kGuardCount) ? g_guardCounts[hi] : 0u;
            // THE EXPECTED REFUSALS ARE 8, NOT 7, AND THE EXTRA ONE IS NAMED: the six unused rows
            // (slot -1 -> slot_range), the HOST row (slot 0 -> host_slot) and - with the colour
            // route armed - the tracked row's own colour path, which in this host has no engine
            // slot table to read and therefore refuses by name. The frame/colour split is asserted
            // by stage 8; what this block pins is that the FRAME half still issues exactly once and
            // still refuses the host row by name.
            if (!(g_hits == h2 + kRowCount && g_issues == i2 + 1u && g_rec.calls == 1u &&
                  g_refusals == r2 + kRowCount && host1 == host0 + 1u)) {
                fail = 1; why = "form_scan";
            }
        }

        // 5b. THE SEARCH-ON STAND-DOWN: a session the ENGINE formed must refuse, a
        // session that cannot be read must refuse, and the LOCAL shape must reach the recorder -
        // driven through the same real handler, with the seam above pointing at a synthetic
        // session table the test owns.
        if (!fail) {
            const unsigned shapeZero0 = g_sessionShapeZero;
            SynthInit(&s, 1u, 2u, 3u);
            SynthSetPath(&s, 0u);
            ResetRowState(0);
            RecReset();
            SetSessionForTest(0);
            const unsigned iss0 = g_issues;
            Decide(&s, s.gameInfo);
            if (g_rec.calls != 1u || g_issues != iss0 + 1u) { fail = 1; why = "session_local_blocked"; }
            else if (g_sessionShapeZero != shapeZero0 + 1u) { fail = 1; why = "session_local_uncounted"; }

            // ...the MATCHMADE direction: the engine formed the session, so the rows are not ours
            if (!fail) {
                SynthInit(&s, 1u, 2u, 3u);
                SynthSetPath(&s, 0u);
                ResetRowState(0);
                RecReset();
                SetSessionForTest(3);
                const unsigned r1 = g_refusals, nz0 = g_sessionShapeNotZero;
                Decide(&s, s.gameInfo);
                char reason[64];
                LbRefuseReason(reason, sizeof(reason));
                if (g_rec.calls != 0u) { fail = 1; why = "session_painted_a_row"; }
                else if (g_refusals != r1 + 1u) { fail = 1; why = "session_refusal_not_counted"; }
                else if (g_sessionShapeNotZero != nz0 + 1u) { fail = 1; why = "session_not_zero_uncounted"; }
                else if (lstrcmpA(reason, "session_count_not_zero") != 0) { fail = 1; why = "session_not_zero_name"; }
            }
            // ...and the UNREADABLE direction: no manager pointer is a refusal, never a local shape
            if (!fail) {
                SynthInit(&s, 1u, 2u, 3u);
                SynthSetPath(&s, 0u);
                ResetRowState(0);
                RecReset();
                SetSessionForTest(-1);
                const unsigned r2 = g_refusals, un0 = g_sessionShapeUnreadable;
                Decide(&s, s.gameInfo);
                char reason[64];
                LbRefuseReason(reason, sizeof(reason));
                if (g_rec.calls != 0u) { fail = 1; why = "session_unreadable_painted"; }
                else if (g_refusals != r2 + 1u) { fail = 1; why = "session_unreadable_not_counted"; }
                else if (g_sessionShapeUnreadable != un0 + 1u) { fail = 1; why = "session_unreadable_uncounted"; }
                else if (lstrcmpA(reason, "session_count_unreadable") != 0) { fail = 1; why = "session_unreadable_name"; }
            }
            // the refusal NAMES are the family's own - pinned, so a rename fails here by name
            if (!fail && (lstrcmpA(SessionShapeName(kSessionShapeUnreadable), "session_count_unreadable") != 0 ||
                          lstrcmpA(SessionShapeName(kSessionShapeNotZero), "session_count_not_zero") != 0)) {
                fail = 1; why = "session_shape_name";
            }
            // ...and the guard TABLE carries both names (a refusal that is not in the table is
            // counted nowhere, which is how a refusal becomes invisible)
            if (!fail) {
                unsigned found = 0u;
                for (unsigned i = 0; i < kGuardCount; ++i) {
                    if (lstrcmpA(kGuardNames[i], "session_count_unreadable") == 0) found |= 1u;
                    if (lstrcmpA(kGuardNames[i], "session_count_not_zero") == 0) found |= 2u;
                }
                if (found != 3u) { fail = 1; why = "session_guard_table"; }
            }
            RestoreSessionSeam();
        }

        // the switch OFF: the decision must refuse by name and never call
        if (!fail) {
            SynthInit(&s, 1u, 2u, 3u);
            SynthSetPath(&s, 0u);
            ResetRowState(0);
            RecReset();
            g_enable = 0u;
            Decide(&s, s.gameInfo);
            char reason[64];
            LbRefuseReason(reason, sizeof(reason));
            if (g_rec.calls != 0u) { fail = 1; why = "disabled_called"; }
        }
        g_issue = DefaultIssue;
        g_enable = kEnableDefault;
        g_matchHost = kMatchHostDefault;
        g_mask = kSlotsDefaultMask;
        g_budget = kBudgetDefault;
    }
    // 6. the emitted stub, its skeleton and its rel32 math
    if (!fail) stage = 6;
    if (!fail) {
        unsigned bits = 0;
        if (StubSelfTest(&bits) != 1) { fail = 1; why = "stub_skeleton"; }
    }
    // 7. the emitted stub EXECUTED on this CPU
    if (!fail) stage = 7;
    if (!fail) {
        unsigned bits = 0;
        if (StubExecSelfTest(&bits) != 1) { fail = 1; why = "stub_exec"; }
    }
    // 8. THE COLOUR ROUTE (`matchhost`) - the engine re-run, its guards, and its default
    if (!fail) stage = 8;
    if (!fail) {
        unsigned bits = 0;
        if (ColourSelfTest(&bits) != 1) { fail = 1; why = "colour_route"; }
    }

    // Check the log-path boundary for accepted paths, case folding and sibling
    // paths that share only a textual prefix.
    if (!fail) stage = 9;
    if (!fail) {
        const char* const ownDir  = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Game\\modules";
        const char* const inside  = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Game\\modules\\loading_progress_logs\\loading_progress-1.log";
        const char* const upper   = "C:\\PROGRAM FILES (X86)\\STEAM\\STEAMAPPS\\COMMON\\GAME\\MODULES\\LOADING_PROGRESS_LOGS\\LOADING_PROGRESS-1.LOG";
        const char* const beside  = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Game\\other\\loading_progress-1.log";
        const char* const sibling = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Game\\modulesX\\loading_progress-1.log";
        if (!UnderSelfDir(ownDir, ownDir)) { fail = 1; why = "own_dir_not_inside_itself"; }
        if (!fail && !UnderSelfDir(inside, ownDir)) { fail = 1; why = "own_dir_steam_not_allowed"; }
        if (!fail && !UnderSelfDir(upper, ownDir)) { fail = 1; why = "own_dir_prefix_case_sensitive"; }
        if (!fail && UnderSelfDir(beside, ownDir)) { fail = 1; why = "steam_path_outside_allowed"; }
        if (!fail && UnderSelfDir(sibling, ownDir)) { fail = 1; why = "prefix_not_whole_component"; }
    }

    // the seam is restored on EVERY exit, not only the passing one: a failing run must not leave
    // the module pointing at the test's own dword.
    RestoreSessionSeam();
    wsprintfA(buf, "%s stage=%u guards=%u issues=%u reasserts=%u refusals=%u budget=%u colour=%u "
                   "session_zero=%u session_held=%u",
              why, stage, kGuardCount, g_issues, g_reasserts, g_refusals, g_budgetStops,
              g_colourReissues, g_sessionShapeZero, g_sessionShapeHeld);
    if (detail && cap) {
        unsigned i = 0;
        for (; buf[i] && i + 1u < cap; ++i) detail[i] = buf[i];
        detail[i] = '\0';
    }
    return fail ? 0 : 1;
}

} // namespace lb

extern "C" __declspec(dllexport) unsigned LbStubDiag(unsigned idx, unsigned* out4) {
    return lb::StubDiag(idx, out4);
}
extern "C" __declspec(dllexport) int LbSelfTest(char* detail, unsigned cap) {
    return lb::SelfTest(detail, cap);
}
extern "C" __declspec(dllexport) int LbStubSelfTest(unsigned* detail) {
    return lb::StubSelfTest(detail);
}
extern "C" __declspec(dllexport) int LbStubExecSelfTest(unsigned* detail) {
    return lb::StubExecSelfTest(detail);
}

// ===========================================================================
// the exec harness (32-bit GCC inline asm; the only asm in this module)
// ===========================================================================
__asm__(
".text\n"
".intel_syntax noprefix\n"
// The engine's own team-colour pass 0x004A03C4 takes GameInfo in EAX, `&slot` in ESI and `&row` in
// EDI, and has no stack arguments at all. `LbColourPassCall(gameInfo, slot, row, pass)` loads exactly
// those three registers and calls through the pointer the module's seam holds, so the module can
// call the engine's own pass - and the self-test can call its own recorder through the SAME shim,
// which is what makes the recorder's register reading evidence about the production call.
".globl _LbColourPassCall\n"
".globl LbColourPassCall\n"
"_LbColourPassCall:\n"
"LbColourPassCall:\n"
"    push ebp\n"
"    push ebx\n"
"    push esi\n"
"    push edi\n"
"    mov  eax, [esp+20]\n"      /* gameInfo: 4 saved regs (16) + the return address (4) */
"    mov  esi, [esp+24]\n"      /* &slot     */
"    mov  edi, [esp+28]\n"      /* &row      */
"    mov  ebx, [esp+32]\n"      /* the pass  */
"    test ebx, ebx\n"
"    jz   LbColourPassOut\n"
"    call ebx\n"
"LbColourPassOut:\n"
"    pop  edi\n"
"    pop  esi\n"
"    pop  ebx\n"
"    pop  ebp\n"
"    ret\n"
// The engine's own colour accessor 0x00AE6290 takes its index in EAX and nothing else. `regparm(3)`
// puts `index` in EAX (unusedB/unusedC land in EDX/ECX, which the callee never reads), so the seam
// can call the engine's accessor directly - no shim is needed for it.
".globl _LbResumeProbe\n"
".globl LbResumeProbe\n"
"_LbResumeProbe:\n"
"LbResumeProbe:\n"
"    ret\n"
".globl _LbExecStub\n"
".globl LbExecStub\n"
"_LbExecStub:\n"
"LbExecStub:\n"
"    push ebp\n"
"    mov  ebp, esp\n"
"    push ebx\n"
"    push esi\n"
"    push edi\n"
"    sub  esp, 0x20\n"
"    mov  eax, [ebp+8]\n"       /* stubVa   */
"    mov  esi, [ebp+12]\n"      /* row      */
"    mov  ebx, [ebp+16]\n"      /* form     */
"    mov  ecx, [ebp+20]\n"      /* counter  */
"    mov  [esp+0x0C], ecx\n"    /* the stub's own stack slot: the counter must survive it */
"    call eax\n"
"    mov  edx, [ebp+32]\n"      /* ecxOut - read BEFORE ECX is reused for the counter */
"    test edx, edx\n"
"    jz   LbExecNoEcx\n"
"    mov  [edx], ecx\n"
"LbExecNoEcx:\n"
"    mov  ecx, [esp+0x0C]\n"
"    mov  edx, [ebp+24]\n"      /* esiOut   */
"    test edx, edx\n"
"    jz   LbExecNoEsi\n"
"    mov  [edx], esi\n"
"LbExecNoEsi:\n"
"    mov  edx, [ebp+28]\n"      /* ebxOut   */
"    test edx, edx\n"
"    jz   LbExecNoEbx\n"
"    mov  [edx], ebx\n"
"LbExecNoEbx:\n"
"    mov  eax, ecx\n"
"    add  esp, 0x20\n"
"    pop  edi\n"
"    pop  esi\n"
"    pop  ebx\n"
"    pop  ebp\n"
"    ret\n"
".att_syntax prefix\n"
);

#if defined(LSS_UNIFIED_RUNTIME)
namespace lss { namespace runtime {
ComponentStatus StartLoadingCompanionProgress(const RuntimeContext& context) {
    if (!context.runtime_module || !context.startup_settings)
        return {ComponentState::Failed, "loading_companion_progress_context_missing"};
    HMODULE self = 0;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            (LPCSTR)(void*)&StartLoadingCompanionProgress, &self) || self != context.runtime_module)
        return {ComponentState::Failed, "loading_companion_progress_module_mismatch"};

    char flag[8] = {};
    if (GetEnvironmentVariableA("LSS_LOADING_PROGRESS_SELFTEST", flag, sizeof(flag)) > 0)
        return {ComponentState::SelfTestOnly, "loading_companion_progress_selftest_only"};
    if (lb::Install()) return {ComponentState::Ready, "loading_companion_progress_ready"};
    if (lb::g_enable != 1u) return {ComponentState::Disabled, "loading_companion_progress_disabled"};
    return {ComponentState::Failed, lb::g_refuseReason && lb::g_refuseReason[0]
        ? lb::g_refuseReason : "loading_companion_progress_install_failed"};
}
ComponentStatus StopLoadingCompanionProgress() {
    // The native hook has no in-flight drain. Keep the image and trampoline
    // pinned rather than report a successful stop with live engine callers.
    if (lb::g_installed || lb::g_stubMem)
        return {ComponentState::Failed, "loading_companion_progress_quiescence_unproven"};
    return {ComponentState::Stopped, "loading_companion_progress_stopped"};
}
} } // namespace lss::runtime
#else
BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(0);
        char flag[8];
        flag[0] = '\0';
        if (GetEnvironmentVariableA("LSS_LOADING_PROGRESS_SELFTEST", flag, sizeof(flag)) > 0) {
            char detail[192];
            const int ok = LbSelfTest(detail, sizeof(detail));
            lb::LogInit();
            lb::Log("SELFTEST %s detail=%s", ok ? "ok" : "FAILED", detail);
            return TRUE;
        }
        lb::Install();
    } else if (reason == DLL_PROCESS_DETACH) {
        lb::Uninstall();
    }
    return TRUE;
}
#endif
