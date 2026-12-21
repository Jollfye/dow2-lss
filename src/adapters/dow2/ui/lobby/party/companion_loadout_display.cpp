// Companion loadout presentation for the Last Stand lobby.
//
// The adapter runs after the party panel publishes its row values. The hook at
// 0x00490091 follows the engine's Receive_PopulateList call; [ebp+8] is the
// receiver and the displaced five-byte instruction is replayed before 0x00490096.
// Image identity, hook windows, caller context and row/session state are guarded
// before the adapter uses native objects or changes presentation.
//
// The native form Invoke at 0x0045DB6C takes the receiver in ECX and four stack
// arguments and returns with ret 0x10. Its values are 16-byte Scaleform objects:
// type 4 holds a borrowed string and type 3 holds a double. A result slot carries
// a movie handler's answer; the Invoke return byte is not that answer.
//
// Neutral companion gear is composed in two owned duplicate clips: a frame and
// a question-mark plate. The 84-unit frame stays at the cell geometry; the
// 140-unit plate uses scale 72/140 and position (6,6). Movie loads are asynchronous,
// so an absolute scale is used instead of sizing the clip's pre-load content.
// Duplicates belong to the row clip, not the original cell: the engine can republish
// the original cell independently. The per-cell ledger avoids duplicate layers;
// failed composition requests removal of its partial layers. The host row is not a target.
//
// Companion values and visible equipment must come from the guarded session and
// native presentation owners. A refused guard leaves native presentation in charge.

#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <wincrypt.h>
#include "../../../../../core/model/rules/session_rules.h"
#include "../../../../../core/session/session_state.h"
#include "../../../../../core/model/heroes/hero_identity.h"
#include "../../../../../core/model/wargear/gear_catalog.h"
#include "../../../../../bootstrap/verification/supported_game.h"
#include "host_lobby_profile_presentation.h"
#include "lobby_party_resources.h"
#if defined(LSS_UNIFIED_RUNTIME)
#include "../controls/native_last_stand_lobby.h"
#include "../../../runtime/game_image/component_contract.h"
#include "../../../runtime/services/diagnostics_sink.h"
#include "../../../runtime/services/companion_loadout_resources.h"
#include "../../../runtime/game_image/verified_game_image.h"
#endif

#ifndef CALG_SHA_256
#define CALG_SHA_256 0x0000800Cu
#endif

// the stub's callee (cdecl, one dword = the receiver read from the engine's own frame)
extern "C" void AigOnPublish(void* form, const void* siteStack);

namespace aig {
#if defined(LSS_UNIFIED_RUNTIME)
HMODULE g_runtimeImage = 0;
volatile LONG g_hostGearCatalogReady = 0;
#endif

// ---------------------------------------------------------------------------
// Supported DOW2.exe image SHA-256:
// 4CE6423D3D97528A784EDE2A16BB9B671AAC221FDDE1FDDEE5BD060CFD38A50E.
// ---------------------------------------------------------------------------
const unsigned kImageBase     = 0x00400000u;
const unsigned kTimeDateStamp = 0x57080767u;
const unsigned kSizeOfImage   = 0x01375000u;
const unsigned kMachine       = 0x014Cu;
const char* const kExeSha256  = LSS_SUPPORTED_GAME_SHA256;
const unsigned kSha256HexLen = 64u;

// Hook the instruction immediately after the panel's native publish call.
const unsigned kSiteVa    = 0x00490091u;
const unsigned kSiteSteal = 5u;
const unsigned char kSiteBytes[kSiteSteal] = { 0x83, 0x4C, 0x24, 0x54, 0xFF };  // or [esp+0x54],-1
const unsigned kResumeVa  = 0x00490096u;
const unsigned char kResumeBytes[5] = { 0x8D, 0x4C, 0x24, 0x30, 0xE8 };  // lea ecx,[esp+0x30]

// THE PUBLISH PREAMBLE, verified but never written: 0x0049007A..0x0049008C (18 bytes)
const unsigned kPreVa = 0x0049007Au;
const unsigned char kPreBytes[18] = {
    0x8B, 0x4D, 0x08,              // mov  ecx,[ebp+8]        ; the receiver
    0xC1, 0xF8, 0x04,              // sar  eax,4              ; the 16-byte element stride
    0x50,                          // push eax                ; arg4: the element count
    0xFF, 0x74, 0x24, 0x38,        // push dword [esp+0x38]   ; arg3: the value array
    0x6A, 0x00,                    // push 0                  ; arg2: the RESULT slot (null here)
    0x68, 0xB0, 0x6A, 0x09, 0x01   // push 0x01096AB0         ; arg1: "Receive_PopulateList"
};

// THE PANEL'S OWN PUBLISH CALL, one instruction before the site: CLASSIFIED, never written
const unsigned kCallVa = 0x0049008Cu;
const unsigned kCallLen = 5u;
const unsigned char kCallBytes[kCallLen] = { 0xE8, 0xDB, 0xDA, 0xFC, 0xFF };  // call 0x0045DB6C
const unsigned char kJumpOp = 0xE9u;

// THE METHOD KEY the preamble pushes, and the Invoke it calls
const unsigned kKeyVa = 0x01096AB0u;
const char* const kKeyText = "Receive_PopulateList";
// THE GAME-STATE TELEMETRY'S OWN SITE: named rather than quoted, because the record and the verifier both
// state that this module does not touch it and does not sit against it any more.
const unsigned kGameStateVa = 0x0045E764u;
const unsigned kGameStateLen = 5u;
const unsigned kInvokeVa = 0x0045DB6Cu;
const unsigned char kInvokePrologue[10] = {
    0xB8, 0x59, 0x70, 0xEF, 0x00,   // mov  eax,0x00EF7059
    0xE8, 0x5E, 0xD3, 0x94, 0x00    // call 0x00DAAED4
};
const unsigned kInvokeCallVa   = 0x0045DB71u;   // the `call` inside the prologue
const unsigned kInvokeCallTarget = 0x00DAAED4u;

// THE MOVIE'S OWN SHAPE AND THE COMPOSITION CONSTANTS
const unsigned kCellUnits   = 84u;      // the cell's coordinate space, in units
const unsigned kCellCount   = 7u;       // wargear_00 .. wargear_06
// A PARTY ROW IS AN INDEX INTO THE MOVIE'S OWN `g_partyMCArray`, AND ITS CELLS LIVE IN THE
// CLIP NAMED ONE INDEX HIGHER.  The party panel's own ActionScript is the arbiter - two lines of the
// same frame script, identical in all three extractions (`swf\fs`, `swf\out`, `swf\pp`):
//
//     g_partyMCArray.push(party_mc.party_member_01_mc);   // [0] - the HOST's own row
//     g_partyMCArray.push(party_mc.party_member_02_mc);   // [1] - the first AI row
//     g_partyMCArray.push(party_mc.party_member_03_mc);   // [2] - the second AI row
//
//     var memberIdx = arrayIndex + 1;
//     var wargear_mc = eval("party_mc.party_member_0" + memberIdx + "_mc" + ".wargear_0" + i);
//
// Row indices are zero-based, while movie clip names are one-based. Row 0 is
// the host; only eligible companion rows 1 and 2 may be composed.
const unsigned kRowCount    = 3u;       // the three rows of the movie's own g_partyMCArray
const unsigned kHostRow     = 0u;       // g_partyMCArray[0] is the HOST's row: NEVER composed
#ifdef LSS_COMPANION_LOADOUT_MUTATION_ROWS_CLIP_INDEX
// The mutation build checks that confusing row and clip indices is refused.
const char* const kRowPaths[kRowCount] = {
    "party_mc.party_member_00_mc",
    "party_mc.party_member_01_mc",
    "party_mc.party_member_02_mc"
};
#else
const char* const kRowPaths[kRowCount] = {
    "party_mc.party_member_01_mc",
    "party_mc.party_member_02_mc",
    "party_mc.party_member_03_mc"
};
#endif
const char* const kCellNames[kCellCount] = {
    "wargear_00", "wargear_01", "wargear_02", "wargear_03", "wargear_04", "wargear_05",
    "wargear_06"
};
const char* const kImageChild     = ".image";
// duplicateMovieClip attaches to the source's parent row. Name each copy by
// cell and layer so frame and glyph clips cannot collide or obscure removal.
const char* const kDupStem        = "aigear_";
const unsigned    kDupNameMax     = 16u;    // "aigear_" + the layer char + two digits + NUL
const unsigned    kLayerCount     = 2u;     // the frame layer and the glyph layer
const unsigned    kLayerFrame     = 0u;     // ... layer 1: the frame, in the module's own clip
const unsigned    kLayerGlyph     = 1u;     // ... layer 2: the neutral plate, drawn ABOVE it
const char        kLayerMark[kLayerCount] = { 'f', 'g' };
const char* const kLayerNames[kLayerCount] = { "frame", "glyph" };
const unsigned    kInsetDefault   = lss::lobby::kRandomWargearGlyphInset;
const unsigned    kSizeDefault    = lss::lobby::kRandomWargearGlyphSize;
const unsigned    kInsetMax       = 40u;
const unsigned    kSizeMax        = 80u;
const unsigned    kCapDefault     = 8u;
const unsigned    kCapMax         = 64u;

// THE TWO ARCHIVED MEMBERS (compiled constants on purpose - see the header, section 4)
constexpr const char* kFrameToken = lss::lobby::kRandomWargearFrameUri;
constexpr const char* kGlyphToken = lss::lobby::kNeutralHeroPortraitUri;

// THE HANDLER NAMES, exactly as the movie defines them
const char* const kFnLoadMovie   = "Receive_LoadMovie";
const char* const kFnDuplicate   = "Receive_DuplicateMovieClip";
const char* const kFnExists      = "Receive_DoesInstanceExist";
const char* const kFnSize        = "Receive_SetMovieClipSize";
const char* const kFnPosition    = "Receive_SetMovieClipPosition";
// the movie's own ABSOLUTE scale (`instance._xscale = xScale * 100`, AS line 669).  The plate
// is drawn with THIS and never with `kFnSize`, because the AS load is asynchronous and `_width` is a
// scale of whatever the clip held before the member arrived (section 2e).
const char* const kFnScale       = "Receive_SetMovieClipScale";
// the movie's own removal, used for ONE purpose - dropping the copies of a cell the module
// could not finish, so a refused cell is left exactly as the engine drew it (section 2, step 10).
const char* const kFnRemove      = "Receive_RemoveMovieClip";

// The glyph member is 140 units wide. Scale by g_size / kGlyphMemberUnits;
// sizing pre-load content cannot express the final asynchronous-load scale.
const double kGlyphMemberUnits = lss::lobby::kRandomWargearGlyphSourceSize;

// THE SCALEFORM VALUE TAGS.  4 and 3 are MEASURED from the engine's own wrappers (section 2 of the
// header); 2 is INFERRED (the engine's enum has Null at 1 and Number at 3, and the AS functions this
// module probes return `true`/`false`) - and because it is inferred, NO REFUSAL HANGS ON IT: a slot
// whose tag is not 2 counts as `probe_unknown` (section 9b) and the cell is composed anyway.
const unsigned kValString = 4u;
const unsigned kValNumber = 3u;
const unsigned kValBool   = 2u;
const unsigned kValUndef  = 0u;

// Refuse a panel when the bounded composition ledger is full rather than
// forgetting it and stacking duplicate layers on the next publish.
const unsigned kLedgerMax = 8u;

// ---------------------------------------------------------------------------
// 2. the stub
// ---------------------------------------------------------------------------
// THE STOLEN 5 BYTES ARE REPLAYED FROM `kSiteBytes` ITSELF: the emitter and the pin are one
// source, so a window pinned to different bytes than the stub replays cannot be built.  The
// self-test asserts the emitted replay bytes equal `AigSiteBytes()` byte for byte.
const unsigned kStubLength      = 31u;
const unsigned kStubOffCallDisp = 12u;
const unsigned kStubOffResume   = 27u;
const unsigned kStubOffFormMov  = 7u;    // `mov eax,[ebp+8]`, after borrowing the site stack
const unsigned kStubOffReplay   = 21u;   // the first replayed byte (after popad/popfd)

// ---------------------------------------------------------------------------
// 3. state
// ---------------------------------------------------------------------------
// Diagnostic formatting uses a bounded 2048-byte buffer.
bool g_logged = false;
unsigned g_hits = 0;
unsigned g_publishes = 0;
unsigned g_composed = 0;
unsigned g_cells = 0;
unsigned g_calls = 0;
unsigned g_refusals = 0;
unsigned g_reentrancy = 0;
unsigned g_missing = 0;
unsigned g_already = 0;    // cells already composed by this module for the panel
unsigned g_emptyPublishes = 0;   // publishes that found every wanted cell already composed
// what the movie's own answer was worth, counted rather than obeyed.
unsigned g_probeIgnored = 0;   // unowned cells whose movie probe answered "yes"
unsigned g_probePresent = 0;   // ... whose result slot carried a BOOLEAN TRUE (a real contradiction)
unsigned g_probeUnknown = 0;   // ... whose result slot carried no boolean at all (the tag inference)
unsigned g_movieChanged = 0;   // publishes whose form this module knows with a DIFFERENT movie
// Count cell-scoped and root-scoped duplicate probes for diagnostics; only
// the row-scoped result and owned ledger control composition.
unsigned g_dupInCell = 0;
unsigned g_dupAtRoot = 0;
unsigned g_dupSaidNo = 0;
// A failed layer load, scale or positioning call requests removal of owned
// copies already created for the cell and refuses the partial composition.
unsigned g_dropped = 0;
int      g_lastAl[6] = { -1, -1, -1, -1, -1, -1 };
// Retirement counters distinguish confirmed removal, unconfirmed removal,
// rows not owned by this module, and publishes blocked by kind validation.
unsigned g_retired = 0;
unsigned g_retireRefused = 0;
unsigned g_notOursCells = 0;
unsigned g_kindBlockedPublishes = 0;
// Gear counters distinguish cells drawn from configured items, refused
// cells using a neutral placeholder, and rows whose plan changed.
unsigned g_gearCells = 0;
unsigned g_gearRefused = 0;
// Count cells consumed and left empty separately from unconfigured or refused
// cells; a two-handed weapon consumes its offhand cell.
unsigned g_gearEmpty = 0;
unsigned g_gearRows = 0;
const char* g_gearLastRefusal = "none";
unsigned g_gearRowPlan[kRowCount] = { 0u, 0u, 0u };   // 0 none, 1 configured, 2 refused
unsigned g_gearRowPlanKey[kRowCount] = { 0u, 0u, 0u }; // ... the placement fingerprint, so a CHANGE of
                                                      //     placement is reported and not only a count
const char* g_gearRowRefusal[kRowCount] = { "none", "none", "none" };
bool     g_inHandler = false;
bool     g_installed = false;
bool     g_gameImage = false;
unsigned g_base = kImageBase;
void*    g_stubMem = 0;
unsigned g_stubVa = 0;
unsigned g_callState = 0xFFu;
unsigned g_callTarget = 0u;
const char* g_refuseReason = "none";
char     g_seenSha256[80] = { 0 };
const char* g_shaSrc = "unset";

// the switch
unsigned g_enable = 0u;
unsigned g_inset = kInsetDefault;
unsigned g_size = kSizeDefault;
unsigned g_cap = kCapDefault;
bool     g_rowsWanted[kRowCount] = { false, true, true };
const char* g_enableSrc = "default";
const char* g_rowsSrc = "default";
const char* g_insetSrc = "default";
const char* g_sizeSrc = "default";
const char* g_capSrc = "default";
const char* g_rowsText = "1,2";
unsigned g_productSessionRequired = 0u;
bool g_productSessionConfigInvalid = false;
const char* g_productSessionConfigSrc = "default";
LssSessionStateV1 g_productSessionState;
bool g_productSessionStateSeen = false;
bool g_productSessionStateGood = false;
unsigned g_productSessionGeneration = 0u;
unsigned g_productSessionFreezeGeneration = 0u;
const char* g_productSessionFailure = "not_required";
const char* g_productSessionLastFailureLog = "";
// Offline self-test provider seam. Production reads only the loaded session provider DLL export;
// the seam supplies snapshots to the exact same accept/refuse path without loading game code.
bool g_productSessionTestSeam = false;
bool g_productSessionTestProviderPresent = false;
bool g_productSessionTestQueryOk = false;
LssSessionStateV1 g_productSessionTestState;

// ---------------------------------------------------------------------------
// 3b. PATHS - the switch, the record, and why NEITHER comes from the process exe
// ---------------------------------------------------------------------------
// Legacy comparison paths are resolved from the loaded module's location,
// not the process executable. The unified runtime owns its optional log sink;
// an unresolved comparison configuration is refused by name.
const char* const kWorkspaceMarker = "\\dow2-last-stand\\";
const char* const kConfigRelPath   = "lss\\companion_loadout_config.ini";
const char* const kLogDirLeaf      = "companion_loadout_logs";
const char* const kLogLeaf         = "companion_loadout";
const char* const kLogFlatLeaf     = "companion_loadout_log.txt";
const char* const kLogSrcModule    = "module";
const unsigned    kLogCandidateMax = 3u;

// Production resolves from the loaded module. The alternate process-path rule
// exists only for the self-test and mutation build.
enum PathRule { kPathRuleModule = 0, kPathRuleProcessExe = 1 };
#ifdef LSS_COMPANION_LOADOUT_MUTATION_EXE_PATHS
// Compile the alternate path rule only for the explicit mutation build.
unsigned g_pathRule = kPathRuleProcessExe;
#else
unsigned g_pathRule = kPathRuleModule;
#endif

char        g_modulePath[MAX_PATH * 2] = { 0 };
char        g_exePath[MAX_PATH * 2]    = { 0 };
char        g_logPath[MAX_PATH * 2]    = { 0 };
const char* g_logSrc                   = "unresolved";
unsigned    g_logRefused               = 0u;   // candidates refused because they were Steam paths
unsigned    g_logOwnDirSteam           = 0u;   // accepted Steam path is inside the module directory
unsigned    g_attach                   = 0u;   // DLL_PROCESS_ATTACH seen (the install-on-attach proof)

// Standalone logging accepts a Steam-shaped path only under the loaded module
// directory. Refusal precedes file creation; SteamPath remains a pure query.
bool LogOpenCandidate(const char* cand, const char* src, bool create, bool allowSelfDir,
                      unsigned* refusedOut);

bool SteamPath(const char* p) {
    if (!p || !p[0]) return false;
    return !LogOpenCandidate(p, 0, false, false, 0);
}

// Resolve the loaded module file from an address inside this DLL.
bool ModuleFileOf(const void* addr, char* out, unsigned cap) {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    HMODULE self = 0;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCSTR)addr, &self)) return false;
    if (!GetModuleFileNameA(self, out, cap)) { out[0] = '\0'; return false; }
    return out[0] != '\0';
}

// the process executable - used ONLY for the identity hash (correct: the image to hash IS the host)
// and for the last-resort log candidate, never for the switch
bool ExeFileOf(char* out, unsigned cap) {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    const DWORD n = GetModuleFileNameA(0, out, cap);
    if (n == 0u || n >= cap) { out[0] = '\0'; return false; }
    return true;
}

// "<dir>\<leaf>" -> "<dir>\" (the trailing separator is KEPT so a caller concatenates a leaf).
// A trailing separator in the input is ignored, so DirOf(DirOf(p)) is the parent of p's directory.
bool DirOf(const char* path, char* out, unsigned cap) {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    if (!path || !path[0]) return false;
    const char* end = path + lstrlenA(path);
    while (end > path && (end[-1] == '\\' || end[-1] == '/')) end--;
    const char* slash = 0;
    for (const char* p = path; p < end; ++p) if (*p == '\\' || *p == '/') slash = p;
    if (!slash) return false;
    const unsigned n = (unsigned)(slash - path) + 1u;
    if (n + 1u > cap) return false;
    for (unsigned i = 0; i < n; ++i) out[i] = path[i];
    out[n] = '\0';
    return true;
}

// Test whether the candidate is the module directory or a descendant.
// Match whole path components case-insensitively; keep SteamPath a pure query.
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

// Resolve the loaded module directory once; DirOf retains its trailing
// separator for component-aware candidate checks.
bool SelfDirOf(char* out, unsigned cap) {
    if (out && cap) out[0] = '\0';
    if (g_modulePath[0]) return DirOf(g_modulePath, out, cap);
    char self[MAX_PATH * 2];
    self[0] = '\0';
    if (!ModuleFileOf((const void*)&SelfDirOf, self, sizeof(self))) return false;
    return DirOf(self, out, cap);
}

// Resolve the workspace root from the module path and its root marker.
bool WorkspaceRootOf(const char* path, char* out, unsigned cap) {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    if (!path || !path[0]) return false;
    const unsigned mlen = (unsigned)lstrlenA(kWorkspaceMarker);
    for (const char* p = path; *p; ++p) {
        bool match = true;
        for (unsigned i = 0; i < mlen; ++i) if (p[i] != kWorkspaceMarker[i]) { match = false; break; }
        if (!match) continue;
        const unsigned n = (unsigned)(p - path) + mlen;
        if (n + 1u > cap) return false;
        for (unsigned i = 0; i < n; ++i) out[i] = path[i];
        out[n] = '\0';
        return true;
    }
    return false;
}

// Resolve legacy switch and identity carriers through the same module-relative
// path rule. Only the production rule may authorize a read.
bool RelPathFor(const char* relPath, const char* modulePath, const char* exePath, unsigned rule,
                char* out, unsigned cap, bool* resolvedOut) {
    if (resolvedOut) *resolvedOut = false;
    if (!out || cap == 0u || !relPath) return false;
    out[0] = '\0';
    char root[MAX_PATH * 2];
    root[0] = '\0';
    if (rule == kPathRuleProcessExe) {
        // The alternate process-path rule is a test seam and is never read in production.
        char dir[MAX_PATH * 2];
        if (!DirOf(exePath, dir, sizeof(dir))) return false;
        if (!DirOf(dir, root, sizeof(root))) return false;
    } else {
        if (!WorkspaceRootOf(modulePath, root, sizeof(root))) return false;
        if (resolvedOut) *resolvedOut = true;
    }
    if ((unsigned)lstrlenA(root) + (unsigned)lstrlenA(relPath) + 1u > cap) return false;
    lstrcpynA(out, root, (int)cap);
    lstrcatA(out, relPath);
    return true;
}

// Resolve the legacy switch through the shared module-relative path rule.
bool ConfigPathFor(const char* modulePath, const char* exePath, unsigned rule,
                   char* out, unsigned cap, bool* resolvedOut) {
    return RelPathFor(kConfigRelPath, modulePath, exePath, rule, out, cap, resolvedOut);
}

// Try the module log directory, a flat module-directory log, then the legacy
// flat fallback. Refuse a Steam path outside the module directory before use.
bool LogCandidateAt(const char* modulePath, const char* exePath, unsigned rule, unsigned long pid,
                    unsigned index, char* out, unsigned cap, const char** srcOut,
                    unsigned* refusedOut) {
    if (srcOut) *srcOut = "unresolved";
    if (refusedOut) *refusedOut = 0u;
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    char dir[MAX_PATH * 2];
    const bool haveModule = DirOf(modulePath, dir, sizeof(dir));
    const bool moduleFirst = (rule != kPathRuleProcessExe);
    if (moduleFirst && haveModule) {
        if (index == 0u) {
            _snprintf(out, cap - 1u, "%s%s\\%s-%lu.log", dir, kLogDirLeaf, kLogLeaf, pid);
            out[cap - 1u] = '\0';
            if (srcOut) *srcOut = kLogSrcModule;
        } else if (index == 1u) {
            _snprintf(out, cap - 1u, "%s%s", dir, kLogFlatLeaf);
            out[cap - 1u] = '\0';
            if (srcOut) *srcOut = "module_flat";
        }
    }
    if (out[0] == '\0') {
        char edir[MAX_PATH * 2];
        const unsigned want = moduleFirst && haveModule ? 2u : 0u;
        if (index != want) return false;
        if (!DirOf(exePath, edir, sizeof(edir))) return false;
        _snprintf(out, cap - 1u, "%s%s", edir, kLogFlatLeaf);
        out[cap - 1u] = '\0';
        if (srcOut) *srcOut = "exe";
    }
    if (SteamPath(out)) {
        // Use the same module-directory exception for candidate selection and writing.
        char selfDir[MAX_PATH * 2];
        selfDir[0] = '\0';
        if (!SelfDirOf(selfDir, sizeof(selfDir)) || !UnderSelfDir(out, selfDir)) {
            if (refusedOut) *refusedOut = 1u;
        }
    }
    return true;
}

// The choice, WITHOUT touching the file system: the first candidate that is not refused.  Returns
// false when every candidate is refused (the module would be silent, and `*srcOut` says why).
bool ChooseLogPathFor(const char* modulePath, const char* exePath, unsigned rule, unsigned long pid,
                      char* out, unsigned cap, const char** srcOut, unsigned* refusedOut) {
    if (srcOut) *srcOut = "unresolved";
    if (refusedOut) *refusedOut = 0u;
    unsigned refused = 0u;
    for (unsigned i = 0; i < kLogCandidateMax; ++i) {
        char cand[MAX_PATH * 2];
        const char* src = "unresolved";
        unsigned isRefused = 0u;
        if (!LogCandidateAt(modulePath, exePath, rule, pid, i, cand, sizeof(cand), &src, &isRefused))
            break;
        if (isRefused) { refused++; continue; }
        if (out && cap) lstrcpynA(out, cand, (int)cap);
        if (srcOut) *srcOut = src;
        if (refusedOut) *refusedOut = refused;
        return true;
    }
    if (refusedOut) *refusedOut = refused;
    if (srcOut) *srcOut = refused ? "refused_steam" : "unresolved";
    return false;
}

// THE BOUNDARY, IN CODE, IN THE FUNCTION THAT WRITES (the rule every module in this project carries;
// AGENTS.md 2 and 10).  ONE function decides and performs both: a candidate whose path contains the
// component `\steamapps\` or `\steam\` is REFUSED HERE - with the family's `== 0` polarity - BEFORE
// anything is created and BEFORE anything is armed; otherwise the record is created (only when
// `create` is true: the FS-free queries ask the same walk and touch nothing) and the module's log
// path and source are armed.
//
// A Steam-shaped log path is allowed only under the module directory.
// Refuse other Steam paths before creating or arming the log.
//
// THE ORDER IS THE PROPERTY, NOT DECORATION.  The appender (`Log`, below) lives in another function
// and appends to whatever `g_logPath` holds, so a path armed before the refusal would let it write
// into an installation even though the refusal had returned.  The refusal therefore stands above
// the first write call and above the first `g_` store of this function.
//
// Compare each complete path component, case-insensitively, so a forbidden
// component is detected at any depth rather than only at the end of a path.
//
// The path query and write share this component walk, so the probe and
// actual log boundary apply the same rule.
bool LogOpenCandidate(const char* cand, const char* src, bool create, bool allowSelfDir,
                      unsigned* refusedOut) {
    if (refusedOut) *refusedOut = 0u;
    if (!cand || !cand[0]) return false;
    for (const char* p = cand; *p; ++p) {
        if (p[0] != '\\') continue;
        char comp[32];
        unsigned n = 1u;
        comp[0] = '\\';
        while (p[n] && p[n] != '\\' && n < sizeof(comp) - 2u) { comp[n] = p[n]; ++n; }
        comp[n] = '\\';
        comp[n + 1u] = '\0';
        if (lstrcmpiA(comp, "\\steamapps\\") == 0 || lstrcmpiA(comp, "\\steam\\") == 0) {
            // Refuse Steam paths outside the module directory before creating
            // or arming the log path.
            char selfDir[MAX_PATH * 2];
            selfDir[0] = '\0';
            const bool ownDir = allowSelfDir && SelfDirOf(selfDir, sizeof(selfDir)) &&
                                UnderSelfDir(cand, selfDir);
            if (!ownDir) {
                if (refusedOut) *refusedOut = 1u;
                return false;
            }
            if (create) g_logOwnDirSteam = 1u;   // NAMED, never silent: WHY this path was accepted
            break;                               // one Steam component decides the whole candidate
        }
    }
    if (!create) return true;
    if (src && lstrcmpA(src, kLogSrcModule) == 0) {
        char dir[MAX_PATH * 2];
        if (DirOf(cand, dir, sizeof(dir))) CreateDirectoryA(dir, 0);
    }
    HANDLE h = CreateFileA(cand, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, 0,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    lstrcpynA(g_logPath, cand, sizeof(g_logPath));   // ARMED HERE - after the refusal, never before
    if (src) g_logSrc = src;
    return true;
}

void LogInit() {
    if (g_logged) return;
    g_logged = true;
    // Preserve the existing module/process identity capture independently of
    // optional logging; unified resource reads do not interpret these as paths.
    ModuleFileOf((const void*)&LogInit, g_modulePath, sizeof(g_modulePath));
    ExeFileOf(g_exePath, sizeof(g_exePath));
#if defined(LSS_UNIFIED_RUNTIME)
    return;
#else
    const unsigned long pid = (unsigned long)GetCurrentProcessId();
    unsigned refused = 0u;
    for (unsigned i = 0; i < kLogCandidateMax; ++i) {
        char cand[MAX_PATH * 2];
        const char* src = "unresolved";
        unsigned isRefused = 0u;
        if (!LogCandidateAt(g_modulePath, g_exePath, g_pathRule, pid, i, cand, sizeof(cand), &src,
                            &isRefused)) break;
        // THE WRITE PATH DECIDES IN THE FUNCTION THAT WRITES: `LogOpenCandidate` refuses a candidate
        // inside a Steam installation, creates the record and arms the path, in that order - so this
        // loop never arms a path the refusal has not passed.  The `refusedOut` report of the line
        // above belongs to the FS-free ladder the exports ask (`AigLogCandidateFor` /
        // `AigLogChooseFor`); it is the same walk, and this loop does not need it twice.
        if (!LogOpenCandidate(cand, src, true, true, &isRefused)) {
            if (isRefused) refused++;
            continue;
        }
        break;
    }
    g_logRefused = refused;
    if (!g_logPath[0]) g_logSrc = refused ? "refused_steam" : "unresolved";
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
        lss::runtime::DiagnosticChannel::Log, lss::runtime::ComponentId::CompanionLoadoutDisplay,
        line, (unsigned)length);
}
#else
void Log(const char* fmt, ...) {
    char line[2048];
    line[0] = '\0';
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(line, sizeof(line) - 3u, fmt, ap);
    va_end(ap);
    line[sizeof(line) - 3u] = '\0';
    const unsigned n = (unsigned)lstrlenA(line);
    line[n] = '\r'; line[n + 1u] = '\n'; line[n + 2u] = '\0';
    if (g_logPath[0] == '\0') return;
    // Recheck the path boundary on append; a Steam path outside the module
    // directory is never written even if a stale candidate was retained.
    if (SteamPath(g_logPath) && g_logOwnDirSteam == 0u) return;
    HANDLE h = CreateFileA(g_logPath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, 0,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    SetFilePointer(h, 0, 0, FILE_END);
    DWORD wrote = 0;
    WriteFile(h, line, (DWORD)lstrlenA(line), &wrote, 0);
    CloseHandle(h);
}
#endif
#if defined(LSS_UNIFIED_RUNTIME)
#define Log(...) do { if (lss::runtime::LastStandDiagnostics().ShouldLog()) LogToRuntime(__VA_ARGS__); } while (0)
#endif

// ---------------------------------------------------------------------------
// 4. primitives
// ---------------------------------------------------------------------------
bool ReadableRange(unsigned va, unsigned len) {
    if (va == 0u || len == 0u) return false;
    MEMORY_BASIC_INFORMATION mbi;
    unsigned p = va;
    unsigned left = len;
    while (left > 0u) {
        if (VirtualQuery((const void*)p, &mbi, sizeof(mbi)) != sizeof(mbi)) return false;
        if (mbi.State != MEM_COMMIT) return false;
        if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
        const unsigned avail = (unsigned)((unsigned char*)mbi.BaseAddress + mbi.RegionSize -
                                          (unsigned char*)p);
        if (avail == 0u) return false;
        if (avail >= left) return true;
        left -= avail;
        p += avail;
    }
    return true;
}

bool BytesMatch(unsigned va, const unsigned char* want, unsigned len) {
    if (!ReadableRange(va, len)) return false;
    const unsigned char* p = (const unsigned char*)va;
    for (unsigned i = 0; i < len; ++i) if (p[i] != want[i]) return false;
    return true;
}

bool StringAtEquals(unsigned va, const char* want) {
    if (!ReadableRange(va, (unsigned)lstrlenA(want) + 1u)) return false;
    return lstrcmpA((const char*)va, want) == 0;
}

// the synthetic-engine seam: consulted by the GUARD CHAIN, the classifier and the message
// builder, never by a production write path.  FALSE by default.
struct TestWindow { unsigned va; const unsigned char* bytes; unsigned len; };
const unsigned kTestWindowMax = 16u;
TestWindow g_testWindows[kTestWindowMax];
unsigned   g_testWindowCount = 0u;
bool       g_testEngine = false;

void TestWindowReset() { g_testWindowCount = 0u; }
bool TestWindowAdd(unsigned va, const unsigned char* bytes, unsigned len) {
    if (!bytes || len == 0u || len > 64u) return false;
    for (unsigned i = 0; i < g_testWindowCount; ++i) {
        if (g_testWindows[i].va == va && g_testWindows[i].len == len) {
            g_testWindows[i].bytes = bytes;
            return true;
        }
    }
    if (g_testWindowCount >= kTestWindowMax) return false;
    g_testWindows[g_testWindowCount].va = va;
    g_testWindows[g_testWindowCount].bytes = bytes;
    g_testWindows[g_testWindowCount].len = len;
    g_testWindowCount++;
    return true;
}
const unsigned char* TestWindowAt(unsigned va, unsigned len) {
    for (unsigned i = 0; i < g_testWindowCount; ++i)
        if (g_testWindows[i].va == va && g_testWindows[i].len == len) return g_testWindows[i].bytes;
    return 0;
}
bool WindowMatches(unsigned va, const unsigned char* want, unsigned len) {
    const unsigned char* t = TestWindowAt(va, len);
    if (t) { for (unsigned i = 0; i < len; ++i) if (t[i] != want[i]) return false; return true; }
    return BytesMatch(va, want, len);
}
bool WindowReadable(unsigned va, unsigned len) {
    return TestWindowAt(va, len) ? true : ReadableRange(va, len);
}

// a read of four bytes that prefers a registered synthetic window COVERING the range: the
// self-test has no image at 0x0045DB71, so a guard that dereferenced the real address there would
// crash the host instead of refusing by name.
const unsigned char* TestWindowCover(unsigned va, unsigned len) {
    const unsigned char* best = 0;
    unsigned bestLen = 0u;
    for (unsigned i = 0; i < g_testWindowCount; ++i) {
        const TestWindow& w = g_testWindows[i];
        if (w.va <= va && va + len <= w.va + w.len) {
            if (!best || w.len < bestLen) { best = w.bytes + (va - w.va); bestLen = w.len; }
        }
    }
    return best;
}
bool WindowReadU32(unsigned va, unsigned* out) {
    if (!out) return false;
    const unsigned char* t = TestWindowCover(va, 4u);
    if (t) { memcpy(out, t, sizeof(*out)); return true; }
    if (!ReadableRange(va, 4u)) return false;
    *out = *(const unsigned*)va;
    return true;
}
bool WindowStringEquals(unsigned va, const char* want) {
    const unsigned len = (unsigned)lstrlenA(want) + 1u;
    const unsigned char* t = TestWindowAt(va, len);
    if (t) {
        for (unsigned i = 0; i < len; ++i)
            if (t[i] != (unsigned char)want[i]) return false;
        return true;
    }
    return StringAtEquals(va, want);
}

bool ExecutableRange(unsigned va, unsigned len) {
    if (va == 0u || len == 0u) return false;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((const void*)va, &mbi, sizeof(mbi)) != sizeof(mbi)) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (!(mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                         PAGE_EXECUTE_WRITECOPY))) return false;
    return ReadableRange(va, len);
}

bool WriteCode(void* dst, const void* src, unsigned len) {
    DWORD old = 0;
    if (!VirtualProtect(dst, len, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(dst, src, len);
    FlushInstructionCache(GetCurrentProcess(), dst, len);
    DWORD back = 0;
    VirtualProtect(dst, len, old, &back);
    return true;
}

bool FitsRel32(unsigned from, unsigned to) {
    const long long d = (long long)to - (long long)(from + 4u);
    return d >= -2147483647LL && d <= 2147483647LL;
}

unsigned HexBytes(const unsigned char* p, unsigned len, char* out, unsigned cap) {
    static const char* hex = "0123456789ABCDEF";
    unsigned n = 0;
    for (unsigned i = 0; i < len && n + 3u < cap; ++i) {
        out[n++] = hex[(p[i] >> 4) & 0xF];
        out[n++] = hex[p[i] & 0xF];
        if (i + 1u < len) out[n++] = ' ';
    }
    out[n] = '\0';
    return n;
}

// Classify the five-byte publish call as the pinned engine Invoke call or
// a jump to an executable page. Other windows or invalid targets refuse.
enum CallState { kCallForeign = 0, kCallEngine = 1, kCallInstrumented = 2, kCallJumpBad = 3 };
const char* CallStateName(unsigned st) {
    switch (st) {
        case kCallEngine:       return "engine";
        case kCallInstrumented: return "instrumented";
        case kCallJumpBad:      return "jump-unusable";
        case kCallForeign:      return "foreign";
        default:                return "unclassified";
    }
}
unsigned ClassifyCallWindow(unsigned* targetOut) {
    if (targetOut) *targetOut = 0u;
    const unsigned char* t = TestWindowAt(kCallVa, kCallLen);
    unsigned char got[kCallLen];
    if (t) { for (unsigned i = 0; i < kCallLen; ++i) got[i] = t[i]; }
    else if (!ReadableRange(kCallVa, kCallLen)) return kCallForeign;
    else { for (unsigned i = 0; i < kCallLen; ++i) got[i] = ((const unsigned char*)kCallVa)[i]; }
    bool same = true;
    for (unsigned i = 0; i < kCallLen; ++i) if (got[i] != kCallBytes[i]) { same = false; break; }
    if (same) return kCallEngine;
    if (got[0] != kJumpOp) return kCallForeign;
    const unsigned rel = (unsigned)got[1] | ((unsigned)got[2] << 8) |
                         ((unsigned)got[3] << 16) | ((unsigned)got[4] << 24);
    const unsigned tgt = kCallVa + 5u + rel;
    if (targetOut) *targetOut = tgt;
    return ExecutableRange(tgt, 1u) ? kCallInstrumented : kCallJumpBad;
}

// ---------------------------------------------------------------------------
// 5. the SHA-256 of the running image (the identity guard)
// ---------------------------------------------------------------------------
bool Sha256FileHex(const char* path, char* out, unsigned cap) {
    if (cap < kSha256HexLen + 1u) return false;
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) return false;
    HCRYPTPROV prov = 0;
    HCRYPTHASH hash = 0;
    bool ok = false;
    if (CryptAcquireContextA(&prov, 0, 0, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) {
        if (CryptCreateHash(prov, CALG_SHA_256, 0, 0, &hash)) {
            unsigned char buf[65536];
            DWORD got = 0;
            bool readOk = true;
            while (ReadFile(h, buf, sizeof(buf), &got, 0) && got > 0u) {
                if (!CryptHashData(hash, buf, got, 0)) { readOk = false; break; }
            }
            unsigned char digest[32];
            DWORD dlen = sizeof(digest);
            if (readOk && CryptGetHashParam(hash, HP_HASHVAL, digest, &dlen, 0)) {
                static const char* hex = "0123456789ABCDEF";
                for (unsigned i = 0; i < 32u; ++i) {
                    out[i * 2u] = hex[(digest[i] >> 4) & 0xF];
                    out[i * 2u + 1u] = hex[digest[i] & 0xF];
                }
                out[kSha256HexLen] = '\0';
                ok = true;
            }
            CryptDestroyHash(hash);
        }
        CryptReleaseContext(prov, 0);
    }
    CloseHandle(h);
    return ok;
}

bool Sha256TextHex(const char* text, char* out, unsigned cap) {
    if (cap < kSha256HexLen + 1u) return false;
    HCRYPTPROV prov = 0;
    HCRYPTHASH hash = 0;
    bool ok = false;
    if (CryptAcquireContextA(&prov, 0, 0, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) {
        if (CryptCreateHash(prov, CALG_SHA_256, 0, 0, &hash)) {
            if (CryptHashData(hash, (const BYTE*)text, (DWORD)lstrlenA(text), 0)) {
                unsigned char digest[32];
                DWORD dlen = sizeof(digest);
                if (CryptGetHashParam(hash, HP_HASHVAL, digest, &dlen, 0)) {
                    static const char* hex = "0123456789ABCDEF";
                    for (unsigned i = 0; i < 32u; ++i) {
                        out[i * 2u] = hex[(digest[i] >> 4) & 0xF];
                        out[i * 2u + 1u] = hex[digest[i] & 0xF];
                    }
                    out[kSha256HexLen] = '\0';
                    ok = true;
                }
            }
            CryptDestroyHash(hash);
        }
        CryptReleaseContext(prov, 0);
    }
    return ok;
}

bool GameImage() {
    if (g_testEngine) return true;   // the synthetic engine has no DOW2.exe; see the README
    if (!ReadableRange(kImageBase, 0x400u)) return false;
    const unsigned char* p = (const unsigned char*)kImageBase;
    if (p[0] != 'M' || p[1] != 'Z') return false;
    const unsigned peOff = *(const unsigned*)(p + 0x3C);
    if (!ReadableRange(kImageBase + peOff, 0x60u)) return false;
    const unsigned char* pe = p + peOff;
    if (pe[0] != 'P' || pe[1] != 'E' || pe[2] != 0 || pe[3] != 0) return false;
    const unsigned machine = *(const unsigned short*)(pe + 4);
    const unsigned stamp = *(const unsigned*)(pe + 8);
    const unsigned sizeOfImage = *(const unsigned*)(pe + 0x50);
    return machine == kMachine && stamp == kTimeDateStamp && sizeOfImage == kSizeOfImage;
}

bool ImageShaOk() {
    if (g_testEngine) return true;   // ... and the SHA is proven by the known-answer check
#if defined(LSS_UNIFIED_RUNTIME)
    lss::runtime::VerifiedGameImage proof = {};
    if (!lss::runtime::GetVerifiedGameImage(&proof) || proof.image_base != g_base) {
        g_shaSrc = "verified_game_image_unavailable";
        return false;
    }
    lstrcpynA(g_seenSha256, proof.sha256, sizeof(g_seenSha256));
    g_shaSrc = "verified_game_image";
    return lstrcmpiA(g_seenSha256, kExeSha256) == 0;
#else
    char exe[MAX_PATH * 2];
    exe[0] = '\0';
    // the ONE place the process executable is read for a PATH (section 3b): the identity hash needs
    // the host image - that is what the guard is about - and it is NOT how the switch is found.
    if (!ExeFileOf(exe, sizeof(exe))) { g_shaSrc = "exe_path"; return false; }
    char hex[kSha256HexLen + 1u];
    hex[0] = '\0';
    if (!Sha256FileHex(exe, hex, sizeof(hex))) { g_shaSrc = "hash_failed"; return false; }
    lstrcpynA(g_seenSha256, hex, sizeof(g_seenSha256));
    g_shaSrc = "file";
    return lstrcmpA(hex, kExeSha256) == 0;
#endif
}

// ---------------------------------------------------------------------------
// 5c. Resolve each companion's own declared kind. OPEN and HUMAN rows must
// retain native presentation, including an empty inviteable row.
//
// Row index alone does not establish AI ownership. Check the corresponding
// slot declaration before composing or retaining any cell.
//
// Use the validated per-slot session declaration.
// A placeholder-looking row alone is not evidence that the slot is non-AI.
//
// Unreadable or invalid declarations are inert and refuse the update.
// Party rows 1 and 2 correspond to AI Companion 1 and 2; row 0 is the host
// and is never composed.
const char* const kKindStoreRelPath = "session_provider";
const unsigned    kCompanionRows    = 2u;      // the two AI companion slots of this product
const char* const kKindKeys[kCompanionRows] = { "ai1.kind", "ai2.kind" };
const unsigned    kCompanionNone    = 0xFFFFFFFFu;
// ... the row -> companion map itself: `kCompanionNone` for the host's own place
const unsigned    kCompanionOfRow[kRowCount] = { kCompanionNone, 0u, 1u };

// THE VALUE SPACE, mirrored from lobby party presentation (`kAiKind*`) - one vocabulary, two DLLs.
const int kAiKindOpen   = 0;            // no AI occupant: an empty, inviteable row
const int kAiKindHuman  = 1;            // a real player's place; vanilla owns it
const int kAiKindCustom = 2;            // a CONCRETE configured identity (an AI companion)
const int kAiKindRandom = 3;            // the engine's own roll (an AI companion)
const int kAiKindAbsent         = -1;   // the key is not in the file  -> the legacy derivation
const int kAiKindInertUnknown   = -2;   // an unknown value            -> `config_kind_unknown`
const int kAiKindInertSolo      = -3;   // the preset `SOLO`           -> `config_kind_not_slot`
const int kAiKindInertMalformed = -4;   // empty / over-long          -> `config_malformed`
const unsigned kAiKindTokenMax = 31u;   // mirrored from the MATCH's own reader (scenario.cpp)
const unsigned kAiKindRawMax   = 32u;   // the bounded copy of the raw text the log quotes
const char* const kAiKindSoloToken = "SOLO";

// The KIND a PRESENT value names, or one of the three INERT states - lobby party presentation's `ParseAiKind` rule
// for rule: empty and over-long are MALFORMED, the two tokens are matched case-insensitively (this
// module's idiom), and an unrecognised word is a state of its own rather than a default.
int ParseAiKind(const char* v) {
    if (!v || !v[0]) return kAiKindInertMalformed;
    if (lstrlenA(v) > (int)kAiKindTokenMax) return kAiKindInertMalformed;
    if (lstrcmpiA(v, "OPEN") == 0)        return kAiKindOpen;
    if (lstrcmpiA(v, "HUMAN") == 0)       return kAiKindHuman;
    if (lstrcmpiA(v, "AI_CUSTOM") == 0)   return kAiKindCustom;
    if (lstrcmpiA(v, "AI_RANDOM") == 0)   return kAiKindRandom;
    if (lstrcmpiA(v, kAiKindSoloToken) == 0) return kAiKindInertSolo;
    return kAiKindInertUnknown;
}
// The refusal a PRESENT but unreadable value is reported as: lobby party presentation's own three names, so one
// store read by two modules cannot produce two vocabularies for one fact.
const char* AiKindRefusalName(int kind) {
    if (kind == kAiKindInertSolo) return "config_kind_not_slot";
    if (kind == kAiKindInertMalformed) return "config_malformed";
    return "config_kind_unknown";
}
bool AiKindIsInert(int kind) {
    return kind == kAiKindInertUnknown || kind == kAiKindInertSolo || kind == kAiKindInertMalformed;
}
// "this slot is an AI companion of ours", in ONE predicate.  A caller asks THIS, never `!= OPEN`
// (which would answer "yes" for a slot whose kind is unreadable).
bool AiKindIsAi(int kind) { return kind == kAiKindCustom || kind == kAiKindRandom; }
// The canonical spelling of a PARSEABLE kind, for the record; an absent or inert state has no
// spelling of its own and says so instead of borrowing one.
const char* AiKindToken(int kind) {
    if (kind == kAiKindOpen)   return "OPEN";
    if (kind == kAiKindHuman)  return "HUMAN";
    if (kind == kAiKindCustom) return "AI_CUSTOM";
    if (kind == kAiKindRandom) return "AI_RANDOM";
    if (kind == kAiKindAbsent) return "(absent)";
    return AiKindRefusalName(kind);
}

// THE STATE, one record per companion, exactly as the file spells it - lobby party presentation's own fields
// (`AiCompanionState.kind`/`kindSaw`/`kindSrc`/`kindRaw`), so a case can compare the two modules'
// readings of ONE file field by field.
struct StoreKind {
    int         kind;      // one of the four kinds, or `kAiKindAbsent` / one of the three INERT states
    bool        saw;       // the key was present AT ALL
    bool        parsed;    // ... and its value was one this build can read
    char        raw[kAiKindRawMax];   // the FILE's own text, bounded, quoted by the record
    const char* src;       // the rule that produced the state (`config_file_set`, `config_key_missing`, ...)
};
StoreKind g_kind[kCompanionRows];
const char* g_kindStoreSrc = "unset";
char        g_kindStorePath[MAX_PATH * 2] = { 0 };
char        g_kindStoreTested[MAX_PATH * 2] = { 0 };
unsigned    g_kindStoreLoads = 0u, g_kindStoreUnchanged = 0u, g_kindStoreChanges = 0u;
unsigned    g_kindStoreErrors = 0u;

void StoreGearDefaults(const char* src);   // section 5d: the same lifetime as the kind's own state

void StoreKindDefaults(const char* src) {
    for (unsigned c = 0; c < kCompanionRows; ++c) {
        g_kind[c].kind = kAiKindAbsent;
        g_kind[c].saw = false;
        g_kind[c].parsed = false;
        g_kind[c].raw[0] = '\0';
        g_kind[c].src = src;
    }
    // ... and section 5d's keys are cleared with it: ONE store, ONE lifetime, and a state that is
    // "absent" can never leave a configured id behind from an earlier read.
    StoreGearDefaults(src);
}

// Start each composition with the provider defaults; the frozen session overlay
// supplies the current slot declarations before presentation.
void StoreKindLoad(bool force) {
    (void)force;
    ++g_kindStoreLoads;
    StoreKindDefaults("session_provider");
    g_kindStoreSrc = "session_provider";
}

// A missing kind declaration or AI_CUSTOM/AI_RANDOM is owned; OPEN/HUMAN is
// not. An unreadable declaration refuses the whole update and retires owned
// clips, so unidentifiable rows remain engine-owned.
enum RowOwner { kRowOwnerOurs = 0u, kRowOwnerNotOurs = 1u, kRowOwnerUnreadable = 2u,
                kRowOwnerUnknown = 3u };
const char* RowOwnerName(unsigned o) {
    if (o == kRowOwnerOurs) return "ours";
    if (o == kRowOwnerNotOurs) return "not_ours";
    if (o == kRowOwnerUnreadable) return "unreadable";
    return "unknown";
}
unsigned CompanionOfRow(unsigned row) {
    if (row >= kRowCount) return kCompanionNone;
    return kCompanionOfRow[row];
}
// The previous publish's owner per row, so what the record reports is the CHANGE
// (`KIND_ROW ... owner=not_ours prev=ours`) rather than the same line on every publish.
unsigned g_rowOwnerPrev[kRowCount] = { kRowOwnerUnknown, kRowOwnerUnknown, kRowOwnerUnknown };
unsigned RowOwnerOf(unsigned row) {
#ifdef LSS_COMPANION_LOADOUT_MUTATION_KIND_IGNORED
    // Mutation fixture checks that non-AI rows never receive companion art.
    if (row == kHostRow) return kRowOwnerNotOurs;   // the host's row is still never composed
    return kRowOwnerOurs;
#else
    if (row == kHostRow) return kRowOwnerNotOurs;   // the host's row owns no companion: never ours
    const unsigned c = CompanionOfRow(row);
    if (c >= kCompanionRows) return kRowOwnerUnreadable;
    if (!g_kind[c].saw) return kRowOwnerOurs;       // no declaration: the legacy derivation (AI)
    const int kind = g_kind[c].kind;
    if (AiKindIsInert(kind)) return kRowOwnerUnreadable;
    if (AiKindIsAi(kind)) return kRowOwnerOurs;
    return kRowOwnerNotOurs;                        // OPEN / HUMAN: the row is not ours
#endif
}
// An unreadable declaration blocks composition for the whole update, even
// when the configured row mask selects only one companion.
bool KindBlocked(unsigned* outCompanion) {
    for (unsigned c = 0; c < kCompanionRows; ++c) {
        if (!g_kind[c].saw) continue;
        if (!AiKindIsInert(g_kind[c].kind)) continue;
        if (outCompanion) *outCompanion = c;
        return true;
    }
    return false;
}

// THE RECORD'S OWN KIND LINES (a case reads the decision out of them, not out of a screenshot).
// The field NAMES are lobby party presentation's (`ai<N>.kind`, `<...>_src`, `<...>_effective`) on purpose: the two
// modules' readings of ONE store can then be compared field by field in one evidence file.
void LogKindStore(const char* why) {
    Log("COMPANION_LOADOUT KIND_STORE why=%s store=\"%s\" tested=\"%s\" src=%s reads=%u changes=%u unchanged=%u "
        "errors=%u ai1.kind=\"%s\" ai1_kind_src=%s ai1_effective=%s ai1_saw=%u ai2.kind=\"%s\" "
        "ai2_kind_src=%s ai2_effective=%s ai2_saw=%u (session declarations; OPEN/HUMAN remain "
        "native and unreadable declarations stop the update)",
        why ? why : "-", g_kindStorePath[0] ? g_kindStorePath : "(none)",
        g_kindStoreTested[0] ? g_kindStoreTested : "(none)", g_kindStoreSrc, g_kindStoreLoads,
        g_kindStoreChanges, g_kindStoreUnchanged, g_kindStoreErrors,
        g_kind[0].raw[0] ? g_kind[0].raw : "(none)", g_kind[0].src,
        AiKindToken(g_kind[0].saw ? g_kind[0].kind : kAiKindAbsent), g_kind[0].saw ? 1u : 0u,
        g_kind[1].raw[0] ? g_kind[1].raw : "(none)", g_kind[1].src,
        AiKindToken(g_kind[1].saw ? g_kind[1].kind : kAiKindAbsent), g_kind[1].saw ? 1u : 0u);
}

// ---------------------------------------------------------------------------
// Resolve AI_CUSTOM configured ordinals to item art for their own hero.
// Use neutral placeholders when an item cannot be established as legal.
//
// The party-row adapter supplies neutral row presentation; this component
// composes per-cell art in its own movie clips.
//
// Configured gear uses bounded per-cell ordinals. Resolve art and applicable
// rules through the catalogue owners; reject unreadable or unplaceable values
// without changing host or HUMAN presentation.
//
// A configured ordinal must belong to the selected hero's catalogue page.
// Unknown or different-page entries refuse rather than guessing an item.
//
// FAIL-CLOSED, IN EVERY DIRECTION.  A cell is drawn ONLY when the whole chain is established: the
// table is present, is the artefact it declares itself to be (the header's `table_sha256` re-hashed
// over the bytes after the first LF, `table_bytes`, `counts.entries` and the dense ordinals all
// re-checked HERE, by this module, before a single entry is trusted), the slot declares AI_CUSTOM,
// its configured value is readable, its hero is settled, the ordinal is carried by the table and the
// ordinal's page is that hero.  Anything else refuses BY NAME and leaves the cell as the neutral
// composition - never a different item, never a guess, and never "draw it and hope".  The three
// table states are told apart (`wargear_table_missing`, `wargear_table_corrupt`,
// `wargear_table_unsupported`), because "there is no table", "the table is not what it says it is"
// and "this reader does not implement this table" are three different facts about a run.
//
// Cell art is presentation. This path does not write GameInfo, player or
// equipment pointers; match loadout ownership remains with the match runtime.
const char* const kWargearTableRelPath = "scripts\\overlay\\derived\\wargear_ordinal_art_table.jsonl";
const char* const kWargearTableEv      = "wargear_ordinal_art_table";
const unsigned    kWargearTableFormat  = 1u;
const unsigned    kWargearTableReadMax = 262144u;  // the artefact is 38,559 B; a bigger one is refused
const unsigned    kWargearEntriesMax   = 1024u;    // maximum accepted table entries
// Both table readers share the same header, entry and file bounds.
//
// Bound the resource header before parsing; a header beyond the bound refuses.
const unsigned    kWargearHeaderMax    = 8192u;    // the artefact's HEADER line (line 1) + its NUL
const unsigned    kWargearEntryLineMax = 1024u;    // ONE ENTRY LINE + its NUL (unchanged)
const unsigned    kWargearCountsMax    = 1024u;    // the header's `counts` object plus its NUL
const unsigned    kWargearArtMax       = 192u;     // a cell's own budget is 249 bytes
constexpr char kWargearArtPrefix[] = "img://";
constexpr unsigned kWargearArtPrefixLen = sizeof(kWargearArtPrefix) - 1u;
const unsigned    kWargearCellsMax     = 7u;       // == kCellCount, the row's own seven cells
const unsigned    kWargearDigitsMax    = 5u;       // mirrored from lobby party presentation's ParseAiWargear
const unsigned    kWargearNoItem       = 0xFFFFu;  // the engine's own "no item" marker
const unsigned    kWargearHeroMax      = 7u;       // the engine's own roster ids are 0..7
static_assert(kWargearHeroMax + 1u == lss::kHeroCount, "wargear and companion roster counts differ");
const unsigned    kWargearLevelMin     = 1u;       // mirrored from lobby party presentation's ParseAiLevel
const unsigned    kWargearLevelMax     = 20u;
const unsigned    kWargearLevelDigitsMax = 2u;
const char* const kWargearNoneToken    = "none";
const char* const kWargearHeroAutoToken = "auto";
// ... and the ONE statement this gate makes about the level: NONE is measured, so none is applied.
const char* const kGearLevelRule       = "none_measured";

// ===========================================================================
// The cell-class table maps configured ordinals to native physical cells:
// accessories 0-2, armor 3, commander accessory 4, weapon 5 and offhand 6.
// A two-handed weapon leaves the offhand empty. Ambiguous classifications
// refuse instead of placing an item in an invented cell.
const char* const kWargearCellRelPath   = "scripts\\overlay\\derived\\wargear_ordinal_cell_table.jsonl";
const char* const kWargearCellEv        = "wargear_ordinal_cell_table";
// ... the two facts the DERIVATION can state instead of a class, in the artefact's own spelling.
const char* const kCellRefusalUnknown   = "category_unknown";
const char* const kCellRefusalAmbiguous = "category_ambiguous";
const unsigned    kWargearCellFormat    = 1u;
const unsigned    kWargearCellReadMax   = 262144u;   // the artefact is 116,250 B; bigger is refused
const unsigned    kWargearCellSlotMax   = 24u;       // the longest class token is "commander_accessories"
// THE FIVE CLASSES, in the artefact's own vocabulary, and the CELLS each owns.  `accessories` is the
// only class with more than one cell; every other class has exactly one, which is why a second item of
// that class has NO FREE CELL and refuses by name rather than moving.
const char* const kWargearSlotNames[5] = { "accessories", "armor", "commander_accessories", "weapon",
                                           "offhand" };
const unsigned    kWargearSlotCount    = 5u;
const unsigned    kWargearSlotCells[5][3] = { { 0u, 1u, 2u }, { 3u, 0u, 0u }, { 4u, 0u, 0u },
                                              { 5u, 0u, 0u }, { 6u, 0u, 0u } };
const unsigned    kWargearSlotCounts[5] = { 3u, 1u, 1u, 1u, 1u };
// ... the two indices this module names in code rather than by number: the main-hand weapon's class and
// the offhand's, plus the cell a two-handed weapon CONSUMES.
const unsigned    kWargearSlotWeapon   = 3u;
const unsigned    kWargearSlotOffhand  = 4u;
const unsigned    kWargearCellOffhand  = 6u;
// THE PLAN'S OWN "no item in this cell" VALUE.  It is not 0: position 0 is a real configured ordinal.
const unsigned    kGearPlanNone        = 0xFFFFFFFFu;

// THE NAMED REFUSALS.  One vocabulary, emitted by name and counted per name, so a case reads which
// link of the chain refused instead of guessing from a screenshot.
const char* const kGearRefuseRowNotCustom  = "wargear_row_not_custom";
const char* const kGearRefuseValueMalformed = "wargear_value_malformed";
const char* const kGearRefuseValueRange    = "wargear_value_out_of_range";
const char* const kGearRefuseHeroUnsettled = "wargear_hero_unsettled";
const char* const kGearRefuseHeroMalformed = "wargear_hero_malformed";
const char* const kGearRefuseLevelUnreadable = "wargear_level_unreadable";
const char* const kGearRefuseTableMissing  = "wargear_table_missing";
const char* const kGearRefuseTableCorrupt  = "wargear_table_corrupt";
const char* const kGearRefuseTableUnsupported = "wargear_table_unsupported";
const char* const kGearRefuseUnmeasured    = "wargear_ordinal_unmeasured";
const char* const kGearRefuseNotThisHero   = "wargear_not_this_hero";
// Refusals distinguish cell-table states, derivation failures, and sets
// requesting more cells of a class than the engine map provides.
const char* const kGearRefuseCellTableMissing = "wargear_cell_table_missing";
const char* const kGearRefuseCellTableCorrupt = "wargear_cell_table_corrupt";
const char* const kGearRefuseCellTableUnsupported = "wargear_cell_table_unsupported";
const char* const kGearRefuseCellTableDisagrees = "wargear_cell_table_disagrees";
const char* const kGearRefuseCategoryUnknown = "wargear_category_unknown";
const char* const kGearRefuseCategoryAmbiguous = "wargear_category_ambiguous";
const char* const kGearRefuseNoFreeCell    = "wargear_no_free_cell_of_category";
const char* const kGearRefuseOffhandNotPaired = "wargear_offhand_not_paired";

// THE STORE'S OTHER TWO KEYS PER SLOT, read by THIS module from the SAME file (section 5c's rule:
// one state model, no second store).  `ai<N>.hero` is the id the MATCH commits and the same id the
// loading row's own page is indexed by; `ai<N>.custom.wargear` is the configured loadout.
const char* const kHeroKeys[kCompanionRows] = { "ai1.hero", "ai2.hero" };
const char* const kGearKeys[kCompanionRows] = { "ai1.custom.wargear", "ai2.custom.wargear" };
const char* const kLevelKeys[kCompanionRows] = { "ai1.level", "ai2.level" };
const unsigned    kGearRawMax   = 96u;   // the bounded copy of the raw value the record quotes
const unsigned    kHeroRawMax   = 32u;
const unsigned    kLevelRawMax  = 16u;

// the value reader's own three answers, mirrored from lobby party presentation's `kAiValue*`
const int kGearValueOk         = 0;
const int kGearValueMalformed  = 1;
const int kGearValueOutOfRange = 2;

struct StoreGear {
    bool        set;                        // the key was present and its value is USABLE
    unsigned    count;                      // usable ids; 0 == `none` (the vanilla/default loadout)
    unsigned    id[kWargearCellsMax];
    bool        saw;
    char        raw[kGearRawMax];
    const char* src;                        // `config_file_set` / `config_file_none` / `config_malformed`
};
struct StoreHero {
    bool        set;                        // a concrete, readable id
    unsigned    id;
    bool        saw;
    char        raw[kHeroRawMax];
    const char* src;                        // `config_file_set` / `config_file_none` / `config_file_auto`
};
struct StoreLevel {
    bool        set;
    bool        saw;
    unsigned    value;
    char        raw[kLevelRawMax];
    const char* src;
};
StoreGear  g_gear[kCompanionRows];
StoreHero  g_hero[kCompanionRows];
StoreLevel g_level[kCompanionRows];

unsigned ProductHeroId(const char* token) {
    if (!token || !token[0]) return lss::kHeroCount;
    for (unsigned i = 0; i < lss::kHeroCount; ++i) {
        const char* expected = lss::HeroToken(i);
        if (expected && lstrcmpiA(token, expected) == 0) return i;
    }
    return lss::kHeroCount;
}

bool ProductStateStringTerminated(const char* value, unsigned cap) {
    for (unsigned i = 0; i < cap; ++i) if (value[i] == '\0') return true;
    return false;
}

int ProductStateKind(unsigned kind) {
    if (kind == LSS_SLOT_EMPTY || kind == LSS_SLOT_OPEN) return kAiKindOpen;
    if (kind == LSS_SLOT_HUMAN) return kAiKindHuman;
    if (kind == LSS_SLOT_AI_RANDOM) return kAiKindRandom;
    if (kind == LSS_SLOT_AI_CUSTOM) return kAiKindCustom;
    return kAiKindInertUnknown;
}

bool ProductSessionShapeValid(const LssSessionStateV1* state, const char** why) {
    if (!state || state->abi_version != LSS_SESSION_STATE_ABI_V1 ||
        state->struct_size < (LssU32)sizeof(LssSessionStateV1)) {
        *why = "provider_version_or_size";
        return false;
    }
    if (state->global_mode > LSS_MODE_AI ||
        (state->phase != LSS_SESSION_EDITABLE && state->phase != LSS_SESSION_FROZEN) ||
        state->start_kind > LSS_START_VANILLA_SEARCH) {
        *why = "provider_enum_invalid";
        return false;
    }
    if (!(state->validity & LSS_SNAPSHOT_SELECTION_VALID)) {
        *why = "selection_invalid";
        return false;
    }
    if ((state->phase == LSS_SESSION_EDITABLE && state->start_kind != LSS_START_NONE) ||
        (state->phase == LSS_SESSION_FROZEN && state->start_kind == LSS_START_NONE)) {
        *why = "phase_start_mismatch";
        return false;
    }
    if (state->phase == LSS_SESSION_FROZEN && state->start_kind == LSS_START_LOCAL &&
        !LssSessionAllowsLocalWritesV1(state)) {
        *why = "frozen_local_snapshot_invalid";
        return false;
    }

    unsigned aiCount = 0u, vacantCount = 0u, humanCount = 0u, openCount = 0u;
    bool hasCustom = false;
    for (unsigned c = 0; c < kCompanionRows; ++c) {
        const LssSessionSlotV1* slot = &state->slots[c];
        if (!(slot->fields & LSS_SLOT_HAS_KIND) ||
            slot->kind < LSS_SLOT_EMPTY || slot->kind > LSS_SLOT_OPEN ||
            (slot->fields & ~(LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL |
                              LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR)) != 0u ||
            slot->gear_count > kWargearCellsMax ||
            !ProductStateStringTerminated(slot->hero, sizeof(slot->hero))) {
            *why = "slot_shape_invalid";
            return false;
        }
        if (!(slot->fields & LSS_SLOT_HAS_GEAR) && slot->gear_count != 0u) {
            *why = "slot_gear_fields_mismatch";
            return false;
        }
        if ((slot->fields & LSS_SLOT_HAS_LEVEL) &&
            (slot->level < kWargearLevelMin || slot->level > kWargearLevelMax)) {
            *why = "slot_level_invalid";
            return false;
        }
        if (slot->fields & LSS_SLOT_HAS_GEAR) {
            for (unsigned k = 0; k < slot->gear_count; ++k)
                // Ordinal zero is real gear (Farseer default armor); gear_count marks occupancy.
                // Keep the no-item sentinel refusal; table/hero checks still validate each drawn item.
                if (slot->gear[k] >= 65535u) {
                    *why = "slot_gear_invalid";
                    return false;
                }
        }
        if (state->global_mode != LSS_MODE_AI) continue;
        if (slot->kind == LSS_SLOT_HUMAN) {
            if (state->phase != LSS_SESSION_FROZEN ||
                slot->fields != LSS_SLOT_HAS_KIND || slot->level != 0u ||
                slot->hero[0] != '\0' || slot->gear_count != 0u) {
                *why = "human_slot_invalid";
                return false;
            }
            for (unsigned k = 0u; k < sizeof(slot->hero); ++k)
                if (slot->hero[k] != 0) { *why = "human_slot_invalid"; return false; }
            for (unsigned k = 0u; k < 7u; ++k)
                if (slot->gear[k] != 0u) { *why = "human_slot_invalid"; return false; }
            ++humanCount;
        } else if (slot->kind == LSS_SLOT_AI_RANDOM) {
            ++aiCount;
        } else if (slot->kind == LSS_SLOT_AI_CUSTOM) {
            ++aiCount;
            hasCustom = true;
            if ((slot->fields & LSS_SLOT_HAS_HERO) && ProductHeroId(slot->hero) >= 8u) {
                *why = "slot_hero_invalid";
                return false;
            }
        } else if (slot->kind == LSS_SLOT_EMPTY || slot->kind == LSS_SLOT_OPEN) {
            if (slot->kind == LSS_SLOT_OPEN &&
                (slot->fields != LSS_SLOT_HAS_KIND || slot->level != 0u ||
                 slot->hero[0] != '\0' || slot->gear_count != 0u)) {
                *why = "open_slot_tuple_invalid";
                return false;
            }
            if (slot->kind == LSS_SLOT_OPEN) {
                for (unsigned k = 0u; k < sizeof(slot->hero); ++k)
                    if (slot->hero[k] != 0) { *why = "open_slot_tuple_invalid"; return false; }
                for (unsigned k = 0u; k < 7u; ++k)
                    if (slot->gear[k] != 0u) { *why = "open_slot_tuple_invalid"; return false; }
                ++openCount;
            }
            ++vacantCount;
        } else {
            *why = "ai_selection_kind_invalid";
            return false;
        }
    }
    if (state->global_mode == LSS_MODE_AI) {
        const bool compositionValid = (state->phase == LSS_SESSION_EDITABLE)
            ? (humanCount == 0u && lss::AiLobbyCompositionValid(state->slots[0].kind, state->slots[1].kind))
            : ((humanCount == 2u && state->slots[0].kind == LSS_SLOT_HUMAN &&
                state->slots[1].kind == LSS_SLOT_HUMAN &&
                aiCount == 0u && vacantCount == 0u && openCount == 0u) ||
               (humanCount == 1u && state->slots[0].kind == LSS_SLOT_HUMAN && vacantCount <= 1u && openCount == 0u) ||
               (humanCount == 0u && aiCount != 0u && vacantCount <= 1u && openCount == 0u));
        if (!compositionValid) {
            *why = "ai_composition_invalid";
            return false;
        }
    }
    if (state->phase == LSS_SESSION_FROZEN && state->start_kind == LSS_START_LOCAL &&
        state->global_mode == LSS_MODE_AI && hasCustom &&
        !(state->validity & LSS_SNAPSHOT_CUSTOM_COMPLETE)) {
        *why = "custom_snapshot_incomplete";
        return false;
    }
    return true;
}

void ProductSessionRefuse(const char* why) {
    g_productSessionStateGood = false;
    g_productSessionFailure = why ? why : "provider_failed";
}

bool AcceptProductSessionSnapshot(const LssSessionStateV1* next) {
    const char* why = "provider_state_invalid";
    if (!ProductSessionShapeValid(next, &why)) {
        ProductSessionRefuse(why);
        return false;
    }
    const bool changed = !g_productSessionStateSeen ||
        next->generation != g_productSessionGeneration ||
        next->freeze_generation != g_productSessionFreezeGeneration ||
        !g_productSessionStateGood;
    g_productSessionStateGood = true;
    g_productSessionFailure = "none";
    if (changed) {
        g_productSessionState = *next;
        g_productSessionStateSeen = true;
        g_productSessionGeneration = next->generation;
        g_productSessionFreezeGeneration = next->freeze_generation;
        Log("COMPANION_LOADOUT SESSION_REFRESH gen=%u freeze_gen=%u phase=%s start=%u mode=%u "
            "ai1=%s ai2=%s custom_complete=%u (pure LSS session V1 snapshot; editable "
            "state drives lobby presentation, frozen local state requires valid tuples)",
            next->generation, next->freeze_generation,
            (next->phase == LSS_SESSION_EDITABLE) ? "EDITABLE" : "FROZEN",
            next->start_kind, next->global_mode,
            (next->slots[0].kind == LSS_SLOT_AI_CUSTOM) ? "AI_CUSTOM" :
                (next->slots[0].kind == LSS_SLOT_AI_RANDOM) ? "AI_RANDOM" : "OPEN",
            (next->slots[1].kind == LSS_SLOT_AI_CUSTOM) ? "AI_CUSTOM" :
                (next->slots[1].kind == LSS_SLOT_AI_RANDOM) ? "AI_RANDOM" : "OPEN",
            (next->validity & LSS_SNAPSHOT_CUSTOM_COMPLETE) ? 1u : 0u);
    }
    return true;
}

bool g_twoHumanAiActive = false;
bool g_guestEditableStandDown = false;
unsigned g_twoHumanRow2SourceSlot = 1u;

bool ResolveTwoHumanOpenAiDisplay(const LssSessionStateV1& state, unsigned* outSrcSlot) {
    if (outSrcSlot) *outSrcSlot = 1u;
    if (g_productSessionRequired == 0u || g_productSessionTestSeam ||
        !g_productSessionStateGood || state.global_mode != LSS_MODE_AI) {
        return false;
    }
    if (state.phase == LSS_SESSION_FROZEN && state.slots[0].kind == LSS_SLOT_HUMAN) {
        if (outSrcSlot) *outSrcSlot = 1u;
        return true;
    }
#if defined(LSS_UNIFIED_RUNTIME)
    if (state.phase == LSS_SESSION_EDITABLE) {
        lss::dow2::NativeLastStandPartySnapshot party = {};
        if (lss::dow2::ReadNativeLastStandPartySnapshot(g_base, &party) &&
            party.hasParty && party.memberCount == 2u) {
            if (state.slots[0].kind == LSS_SLOT_OPEN &&
                state.slots[1].kind != LSS_SLOT_OPEN) {
                if (outSrcSlot) *outSrcSlot = 1u;
                return true;
            }
            if (state.slots[1].kind == LSS_SLOT_OPEN &&
                state.slots[0].kind != LSS_SLOT_OPEN) {
                if (outSrcSlot) *outSrcSlot = 0u;
                return true;
            }
        }
    }
#endif
    return false;
}

bool RefreshProductSessionSelection() {
    if (g_productSessionRequired == 0u) return true;
    if (g_productSessionConfigInvalid) {
        ProductSessionRefuse("product_switch_malformed");
    } else if (g_productSessionTestSeam) {
        if (!g_productSessionTestProviderPresent) {
            ProductSessionRefuse("provider_missing");
        } else if (!g_productSessionTestQueryOk) {
            ProductSessionRefuse("provider_query_failed");
        } else {
            AcceptProductSessionSnapshot(&g_productSessionTestState);
        }
    } else {
#if defined(LSS_UNIFIED_RUNTIME)
        lss::runtime::LastStandInterfaceProviderLease provider;
        const bool providerPresent = provider.available();
        LssQuerySessionStateV1Fn query = providerPresent ? provider.providers().query_session : 0;
#else
        HMODULE provider = GetModuleHandleA(LSS_STANDALONE_SESSION_PROVIDER_MODULE);
        const bool providerPresent = provider != 0;
        LssQuerySessionStateV1Fn query = providerPresent ? (LssQuerySessionStateV1Fn)
            GetProcAddress(provider, "LssQuerySessionStateV1") : 0;
#endif
        if (!providerPresent) {
            ProductSessionRefuse("provider_missing");
        } else {
            if (!query) {
                ProductSessionRefuse("provider_export_missing");
            } else {
                LssSessionStateV1 next;
                ZeroMemory(&next, sizeof(next));
                if (!query(&next, (LssU32)sizeof(next))) {
                    ProductSessionRefuse("provider_query_failed");
                } else {
                    AcceptProductSessionSnapshot(&next);
                }
            }
        }
    }
    for (unsigned c = 0; c < kCompanionRows; ++c) g_rowsWanted[c + 1u] = false;
    g_twoHumanAiActive = false;
    g_guestEditableStandDown = false;
    g_twoHumanRow2SourceSlot = 1u;
#if defined(LSS_UNIFIED_RUNTIME)
    if (!g_productSessionTestSeam && g_productSessionStateGood &&
        g_productSessionState.phase == LSS_SESSION_EDITABLE) {
        lss::dow2::NativeLastStandPartySnapshot party = {};
        if (lss::dow2::ReadNativeLastStandPartySnapshot(g_base, &party) &&
            party.hasParty && !party.localIsHost) {
            const bool guestMirroredAi = (g_productSessionState.global_mode == LSS_MODE_AI) &&
                ((g_productSessionState.slots[0].kind == LSS_SLOT_OPEN) !=
                 (g_productSessionState.slots[1].kind == LSS_SLOT_OPEN));
            g_guestEditableStandDown = !guestMirroredAi;
        }
    }
#endif
    if (g_productSessionStateGood && g_productSessionState.global_mode == LSS_MODE_AI &&
        !g_guestEditableStandDown) {
        if (ResolveTwoHumanOpenAiDisplay(g_productSessionState, &g_twoHumanRow2SourceSlot)) {
            g_twoHumanAiActive = true;
            const unsigned kind = g_productSessionState.slots[g_twoHumanRow2SourceSlot].kind;
            g_rowsWanted[1] = false;
            g_rowsWanted[2] = (kind == LSS_SLOT_AI_RANDOM || kind == LSS_SLOT_AI_CUSTOM);
        } else {
            for (unsigned c = 0; c < kCompanionRows; ++c) {
                const unsigned kind = g_productSessionState.slots[c].kind;
                g_rowsWanted[c + 1u] = (kind == LSS_SLOT_AI_RANDOM || kind == LSS_SLOT_AI_CUSTOM);
            }
        }
    }
    if (!g_productSessionStateGood &&
        lstrcmpA(g_productSessionLastFailureLog, g_productSessionFailure) != 0) {
        g_productSessionLastFailureLog = g_productSessionFailure;
        Log("COMPANION_LOADOUT PRODUCT_SESSION_REFUSED reason=%s (no new composition; recorded cells are retired "
            "when the panel remains available)", g_productSessionFailure);
    }
    return g_productSessionStateGood;
}

void ApplyProductSessionOverlay() {
    if (g_productSessionRequired == 0u || !g_productSessionStateGood) return;
    if (g_productSessionState.global_mode != LSS_MODE_AI || g_guestEditableStandDown) {
        for (unsigned c = 0; c < kCompanionRows; ++c) {
            g_kind[c].kind = kAiKindOpen;
            g_kind[c].saw = true;
            g_kind[c].parsed = true;
            lstrcpynA(g_kind[c].raw, "OPEN", sizeof(g_kind[c].raw));
            g_kind[c].src = "lss_session_mode_inactive";
            g_gear[c].set = false; g_gear[c].count = 0u; g_gear[c].saw = false;
            g_hero[c].set = false; g_hero[c].id = 0u; g_hero[c].saw = false;
        }
        return;
    }
    for (unsigned c = 0; c < kCompanionRows; ++c) {
        if (g_twoHumanAiActive && c == 0u) {
            g_kind[c].kind = kAiKindHuman;
            g_kind[c].saw = true;
            g_kind[c].parsed = true;
            lstrcpynA(g_kind[c].raw, "HUMAN", sizeof(g_kind[c].raw));
            g_kind[c].src = "lss_session";
            g_level[c].saw = false; g_level[c].set = false; g_level[c].value = kWargearLevelMax;
            g_level[c].raw[0] = '\0'; g_level[c].src = "lss_session_default";
            g_hero[c].set = false; g_hero[c].id = 0u; g_hero[c].saw = false;
            g_hero[c].raw[0] = '\0'; g_hero[c].src = "lss_session_incomplete";
            g_gear[c].set = false; g_gear[c].count = 0u; g_gear[c].saw = false;
            g_gear[c].raw[0] = '\0'; g_gear[c].src = "lss_session_incomplete";
            for (unsigned k = 0; k < kWargearCellsMax; ++k) g_gear[c].id[k] = 0u;
            continue;
        }
        const LssSessionSlotV1* slot = &g_productSessionState.slots[g_twoHumanAiActive ? g_twoHumanRow2SourceSlot : c];
        const int kind = ProductStateKind(slot->kind);
        g_kind[c].kind = kind;
        g_kind[c].saw = true;
        g_kind[c].parsed = kind != kAiKindInertUnknown;
        lstrcpynA(g_kind[c].raw, (kind == kAiKindCustom) ? "AI_CUSTOM" :
                  (kind == kAiKindRandom) ? "AI_RANDOM" :
                  (kind == kAiKindHuman) ? "HUMAN" :
                  (slot->kind == LSS_SLOT_OPEN) ? "OPEN" : "EMPTY", sizeof(g_kind[c].raw));
        g_kind[c].src = "lss_session";
        g_level[c].saw = (slot->fields & LSS_SLOT_HAS_LEVEL) != 0u || kind == kAiKindCustom;
        g_level[c].set = (slot->fields & LSS_SLOT_HAS_LEVEL) != 0u;
        g_level[c].value = g_level[c].set ? slot->level : kWargearLevelMax;
        _snprintf(g_level[c].raw, sizeof(g_level[c].raw) - 1u, "%u", g_level[c].value);
        g_level[c].raw[sizeof(g_level[c].raw) - 1u] = '\0';
        g_level[c].src = g_level[c].set ? "lss_session" :
            (kind == kAiKindCustom) ? "lss_session_level_incomplete" : "lss_session_default";
        g_hero[c].set = false; g_hero[c].id = 0u; g_hero[c].saw = false;
        g_hero[c].raw[0] = '\0'; g_hero[c].src = "lss_session_incomplete";
        g_gear[c].set = false; g_gear[c].count = 0u; g_gear[c].saw = false;
        g_gear[c].raw[0] = '\0'; g_gear[c].src = "lss_session_incomplete";
        for (unsigned k = 0; k < kWargearCellsMax; ++k) g_gear[c].id[k] = 0u;
        if (kind != kAiKindCustom) continue;  // RANDOM stays generic; OPEN has no AI art.
        if (slot->fields & LSS_SLOT_HAS_HERO) {
            g_hero[c].id = ProductHeroId(slot->hero);
            g_hero[c].set = g_hero[c].id < 8u;
            g_hero[c].saw = true;
            lstrcpynA(g_hero[c].raw, slot->hero, sizeof(g_hero[c].raw));
            g_hero[c].src = g_hero[c].set ? "lss_session" : "lss_session_hero_invalid";
        }
        if (slot->fields & LSS_SLOT_HAS_GEAR) {
            g_gear[c].set = true;
            g_gear[c].saw = true;
            g_gear[c].count = slot->gear_count;
            g_gear[c].src = "lss_session";
            for (unsigned k = 0; k < slot->gear_count; ++k) g_gear[c].id[k] = slot->gear[k];
            if (slot->gear_count == 0u) lstrcpynA(g_gear[c].raw, "none", sizeof(g_gear[c].raw));
            else lstrcpynA(g_gear[c].raw, "LSS session tuple", sizeof(g_gear[c].raw));
        }
    }
}

// Additive read-only presentation view. V1 remains the authority for the tuple;
// LSS session provider returns cells only for that exact current slot/generation/hero/ordered tuple.
typedef int (__cdecl *LssReadAiCustomGearCellsFn)(unsigned, unsigned, unsigned,
    const unsigned*, unsigned, unsigned*);
struct ProductNativeCellView {
    bool required;
    bool valid;
    unsigned cells[kWargearCellsMax];
    unsigned key;
    const char* refusal;
};
ProductNativeCellView g_productNativeCells[kCompanionRows] = {};

void RefreshProductNativeCellViews() {
    bool localGuestOpenView = false;
#if defined(LSS_UNIFIED_RUNTIME)
    if (g_twoHumanAiActive && g_productSessionState.phase == LSS_SESSION_FROZEN && !g_productSessionTestSeam) {
        lss::dow2::NativeLastStandPartySnapshot party = {};
        if (lss::dow2::ReadNativeLastStandPartySnapshot(g_base, &party) &&
            party.hasParty && !party.localIsHost) {
            localGuestOpenView = true;
        }
    }
#endif
    for (unsigned c = 0u; c < kCompanionRows; ++c) {
        ProductNativeCellView next = {};
        if (g_twoHumanAiActive && c == 0u) {
            g_productNativeCells[c] = next;
            continue;
        }
        const unsigned srcSlot = g_twoHumanAiActive ? g_twoHumanRow2SourceSlot : c;
        const LssSessionSlotV1& slot = g_productSessionState.slots[srcSlot];
        const unsigned requiredFields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_HERO |
            LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_GEAR;
        next.required = !localGuestOpenView &&
            g_productSessionRequired != 0u && g_productSessionStateGood &&
            g_productSessionState.global_mode == LSS_MODE_AI &&
            slot.kind == LSS_SLOT_AI_CUSTOM && slot.gear_count != 0u &&
            (slot.fields & requiredFields) == requiredFields;
        if (next.required) {
#if defined(LSS_UNIFIED_RUNTIME)
            lss::runtime::LastStandInterfaceProviderLease provider;
            const bool providerPresent = provider.available();
            LssReadAiCustomGearCellsFn readCells = providerPresent ? provider.providers().read_custom_gear_cells : 0;
#else
            HMODULE provider = GetModuleHandleA(LSS_STANDALONE_SESSION_PROVIDER_MODULE);
            const bool providerPresent = provider != 0;
            LssReadAiCustomGearCellsFn readCells = providerPresent ? (LssReadAiCustomGearCellsFn)
                GetProcAddress(provider, "LssReadAiCustomGearCells") : 0;
#endif
            next.refusal = !providerPresent ? "native_cell_view_provider_missing" :
                (!readCells ? "native_cell_view_export_missing" : "native_cell_view_refused");
            for (unsigned k = 0u; k < kWargearCellsMax; ++k) next.cells[k] = kWargearNoItem;
            if (readCells && slot.gear_count <= kWargearCellsMax &&
                readCells(srcSlot + 1u, g_productSessionState.generation,
                    ProductHeroId(slot.hero), slot.gear, slot.gear_count, next.cells) == 1) {
                next.valid = true;
                unsigned used = 0u;
                next.key = 2166136261u;
                for (unsigned k = 0u; k < slot.gear_count; ++k) {
                    const unsigned cell = next.cells[k];
                    if (cell >= kCellCount || (used & (1u << cell)) != 0u) {
                        next.valid = false;
                        break;
                    }
                    used |= 1u << cell;
                    next.key = (next.key ^ (cell + 1u)) * 16777619u;
                }
                next.refusal = next.valid ? 0 : "native_cell_view_cells_invalid";
            }
            if (!next.valid) next.key = 0xFFFFFFFFu;
        }
        const ProductNativeCellView& old = g_productNativeCells[c];
        if (next.required && (next.required != old.required || next.valid != old.valid ||
            next.key != old.key || lstrcmpA(next.refusal ? next.refusal : "none",
                old.refusal ? old.refusal : "none") != 0)) {
            Log("COMPANION_LOADOUT NATIVE_CELL_VIEW accepted=%u slot=%u generation=%u hero=%u count=%u "
                "key=0x%08X cells=%u,%u,%u,%u,%u,%u,%u reason=%s authority=LssUi_readonly_exact_tuple",
                next.valid ? 1u : 0u, c + 1u, g_productSessionState.generation,
                ProductHeroId(slot.hero), slot.gear_count, next.key,
                next.cells[0], next.cells[1], next.cells[2], next.cells[3],
                next.cells[4], next.cells[5], next.cells[6],
                next.refusal ? next.refusal : "none");
        }
        g_productNativeCells[c] = next;
    }
}

bool ProductNativeCellClassMatches(unsigned slotClass, unsigned cell) {
    return (slotClass == 0u && cell < 3u) || (slotClass == 1u && cell == 3u) ||
        (slotClass == 2u && cell == 4u) ||
        ((slotClass == kWargearSlotWeapon || slotClass == kWargearSlotOffhand) &&
         (cell == 5u || cell == 6u));
}

// THE MEASURED TABLE, in memory, read ONCE per process (the artefact is static per install) and
// never written.  `e` is a fixed array on purpose: this module allocates nothing on a publish path.
struct GearEntry { unsigned ordinal; unsigned page; unsigned artLen; char art[kWargearArtMax]; };

template <size_t Capacity>
bool FormatWargearArtToken(const GearEntry& item, char (&token)[Capacity]) {
    static_assert(Capacity > kWargearArtPrefixLen);
    const unsigned length = item.artLen;
    if (length == 0u || length >= sizeof(item.art) ||
        length >= Capacity - kWargearArtPrefixLen || item.art[length] != '\0') return false;

    memcpy(token, kWargearArtPrefix, kWargearArtPrefixLen);
    memcpy(token + kWargearArtPrefixLen, item.art, length);
    token[kWargearArtPrefixLen + length] = '\0';
    return true;
}

struct GearTable {
    bool        loaded;
    bool        ok;
    const char* src;              // the reader's own state (`read`, or the refusal it ended in)
    const char* why;              // the NAMED refusal, 0 when the table is usable
    unsigned    entries;
    unsigned    minOrdinal;
    unsigned    maxOrdinal;
    unsigned    bytes;
    char        sha[65];          // ... computed HERE, over the bytes after the first LF
    char        want[65];         // ... as the header declares it
    char        path[MAX_PATH * 2];
    char        tested[MAX_PATH * 2];
    GearEntry   e[kWargearEntriesMax];
};
GearTable g_gearTable;
// THE READ BUFFER, static for the same reason (a 38 KB artefact must not go on a stack frame).
char g_gearTableText[kWargearTableReadMax + 1u];
// Self-tests use an isolated store body and copied fixture path; the real
// settings stay read-only, even if a test stops before cleanup.
const char* g_gearTableSeamText = 0;
char        g_gearTableSeamPath[MAX_PATH * 2] = { 0 };

// THE SECOND TABLE, IN MEMORY: the same shape of reader, one entry per ordinal, carrying the CLASS the
// derived artefact gives that ordinal and whether its weapon pairs with an offhand.  `art` and `page`
// are carried so this module can require the TWO tables to agree about the same ordinal (a disagreement
// is a contradiction between two hashed artefacts, and it refuses by name).
struct GearCellEntry {
    unsigned ordinal;
    unsigned page;
    unsigned pair;                     // 1 = a one-handed weapon whose entry carries `pair="offhandList"`
    unsigned slot;                     // an index into `kWargearSlotNames`, or `kWargearSlotCount`
    const char* refusal;               // ... the derivation's own refusal, 0 when the ordinal IS placed
    char     art[kWargearArtMax];
};
struct GearCellTable {
    bool        loaded;
    bool        ok;
    const char* src;
    const char* why;
    unsigned    entries;
    unsigned    minOrdinal;
    unsigned    maxOrdinal;
    unsigned    bytes;
    char        sha[65];
    char        want[65];
    char        path[MAX_PATH * 2];
    char        tested[MAX_PATH * 2];
    GearCellEntry e[kWargearEntriesMax];
};
GearCellTable g_cellTable;
// ... the FILE READ reuses `g_gearTableText`: both readers copy what they need out of it before they
// return, so one buffer serves both and the module does not carry two 256 KB statics.
const char* g_cellTableSeamText = 0;
char        g_cellTableSeamPath[MAX_PATH * 2] = { 0 };

// THE SHA-256 OF A BYTE RANGE.  `Sha256TextHex` bounds the message with `lstrlenA`, which is right
// for a NUL-terminated string and WRONG for a file body: the artefact's own contract is a hash over
// EXACTLY the bytes after the first LF, so the length is explicit here and an embedded NUL is a
// refusal, not a silent truncation.
bool Sha256BytesHex(const unsigned char* data, unsigned len, char* out, unsigned cap) {
    if (!data || cap < kSha256HexLen + 1u) return false;
    HCRYPTPROV prov = 0;
    HCRYPTHASH hash = 0;
    bool ok = false;
    if (CryptAcquireContextA(&prov, 0, 0, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) {
        if (CryptCreateHash(prov, CALG_SHA_256, 0, 0, &hash)) {
            if (CryptHashData(hash, (const BYTE*)data, (DWORD)len, 0)) {
                unsigned char digest[32];
                DWORD dlen = sizeof(digest);
                if (CryptGetHashParam(hash, HP_HASHVAL, digest, &dlen, 0)) {
                    static const char* hex = "0123456789ABCDEF";
                    for (unsigned i = 0; i < 32u; ++i) {
                        out[i * 2u] = hex[(digest[i] >> 4) & 0xF];
                        out[i * 2u + 1u] = hex[digest[i] & 0xF];
                    }
                    out[kSha256HexLen] = '\0';
                    ok = true;
                }
            }
            CryptDestroyHash(hash);
        }
        CryptReleaseContext(prov, 0);
    }
    return ok;
}

// THE TWO JSON READERS.  They are strict and tiny on purpose - the artefact is ONE known shape and a
// general parser is a new failure surface: the key must appear as the QUOTED token (`"page"` cannot
// match `"min_page"`, because the leading quote is part of the needle), followed by optional spaces
// and a `:`.  A number is digits only; a string may carry no backslash (an escape would mean the
// reader's byte-copy is no longer the file's string).
const char* JsonKeyAt(const char* obj, const char* key) {
    if (!obj || !key) return 0;
    char needle[48];
    _snprintf(needle, sizeof(needle) - 1u, "\"%s\"", key);
    needle[sizeof(needle) - 1u] = '\0';
    const char* at = strstr(obj, needle);
    if (!at) return 0;
    at += lstrlenA(needle);
    while (*at == ' ' || *at == '\t') ++at;
    if (*at != ':') return 0;
    ++at;
    while (*at == ' ' || *at == '\t') ++at;
    return at;
}
// ... a missing key and an unreadable value are DIFFERENT answers: `found` says which.
bool JsonUIntAt(const char* obj, const char* key, unsigned* out, bool* found) {
    if (found) *found = false;
    const char* at = JsonKeyAt(obj, key);
    if (!at) return true;                       // the key is not here: not an error of this reader
    if (found) *found = true;
    if (*at < '0' || *at > '9') return false;
    unsigned v = 0u, n = 0u;
    while (*at >= '0' && *at <= '9') {
        if (++n > 9u) return false;
        v = v * 10u + (unsigned)(*at - '0');
        ++at;
    }
    if (out) *out = v;
    return true;
}
bool JsonStrAt(const char* obj, const char* key, char* out, unsigned cap, bool* found) {
    if (found) *found = false;
    const char* at = JsonKeyAt(obj, key);
    if (!at) return true;
    if (found) *found = true;
    if (*at != '"') return false;
    ++at;
    unsigned n = 0u;
    while (*at && *at != '"') {
        if (*at == '\\') return false;          // this reader does not decode escapes
        if (n + 1u >= cap) return false;
        out[n++] = *at++;
    }
    if (*at != '"') return false;
    out[n] = '\0';
    return true;
}
// Parse the counts object by brace depth; nested objects must not terminate
// the outer object early.
bool JsonCountsObject(const char* header, char* out, unsigned cap) {
    const char* at = JsonKeyAt(header, "counts");
    if (!at || *at != '{') return false;
    ++at;                                             // ... the census' INTERIOR, as it always was
#ifdef LSS_COMPANION_LOADOUT_MUTATION_COUNTS_FLAT
    // Mutation fixture checks that nested census objects do not end parsing early.
    const bool nestedObjectIsTheEnd = false;
#else
    const bool nestedObjectIsTheEnd = true;
#endif
    unsigned n = 0u;
    unsigned depth = 0u;
    while (*at) {
        const char c = *at;
        if (c == '}' && (depth == 0u || !nestedObjectIsTheEnd)) { out[n] = '\0'; return true; }
        if (n + 1u >= cap) return false;               // ... it does not fit this reader's own buffer
        out[n++] = c;
        if (c == '{') ++depth;
        else if (c == '}') --depth;
        ++at;
    }
    return false;                                      // ... unterminated: refuse, never guess
}

void GearTableReset(const char* src, const char* why) {
    g_gearTable.loaded = true;
    g_gearTable.ok = false;
    g_gearTable.src = src;
    g_gearTable.why = why;
    g_gearTable.entries = 0u;
    g_gearTable.minOrdinal = 0u;
    g_gearTable.maxOrdinal = 0u;
    g_gearTable.bytes = 0u;
    // THE TWO HASHES ARE DELIBERATELY NOT CLEARED HERE: the ONE case this reader exists for is a table
    // whose declared hash no longer matches its bytes, and a record that erased both strings on the way
    // out would say "the hashes agree" about exactly the table it just refused.  They are cleared where
    // a load BEGINS, and kept where a load refuses.
}

// THE ONE READER.  It refuses by name at every step and it trusts NOTHING before the hash holds: the
// header's own `table_sha256` is re-computed over the bytes after the first LF and compared before a
// single entry is parsed, and `table_bytes`, `counts.entries` and the dense ordinal range are then
// re-checked against what was actually parsed - so an edited or truncated table cannot be read as a
// shorter, plausible one.
bool GearTableLoad(const char* text, unsigned len, const char** whyOut) {
    GearTableReset("read", 0);
    g_gearTable.sha[0] = '\0';        // ... cleared where a load BEGINS (see GearTableReset's note)
    g_gearTable.want[0] = '\0';
    g_gearTable.bytes = 0u;
    if (!text || len == 0u) { GearTableReset("empty", kGearRefuseTableCorrupt); if (whyOut) *whyOut = kGearRefuseTableCorrupt; return false; }
    for (unsigned i = 0; i < len; ++i) {
        if (text[i] == '\0') { GearTableReset("nul_byte", kGearRefuseTableCorrupt); if (whyOut) *whyOut = kGearRefuseTableCorrupt; return false; }
    }
    const char* lf = (const char*)memchr(text, '\n', len);
    if (!lf) { GearTableReset("no_header_line", kGearRefuseTableCorrupt); if (whyOut) *whyOut = kGearRefuseTableCorrupt; return false; }
    const unsigned headerLen = (unsigned)(lf - text);
    const unsigned bodyLen = len - headerLen - 1u;
    const char* body = lf + 1;
#ifdef LSS_COMPANION_LOADOUT_MUTATION_GEAR_HEADER_BOUND
    // Mutation fixture checks the supported header bound. Reads use sizeof(header)
    // so the smaller fixture buffer cannot overflow.
    char header[kWargearEntryLineMax];
#else
    char header[kWargearHeaderMax];
#endif
    if (headerLen + 1u > sizeof(header)) { GearTableReset("header_over_bound", kGearRefuseTableCorrupt); if (whyOut) *whyOut = kGearRefuseTableCorrupt; return false; }
    for (unsigned i = 0; i < headerLen; ++i) header[i] = text[i];
    header[headerLen] = '\0';
    // (a) THE ARTEFACT'S OWN IDENTITY: it must SAY what it is before it is read as one.
    char ev[64], kind[32];
    bool found = false;
    ev[0] = '\0'; kind[0] = '\0';
    if (!JsonStrAt(header, "ev", ev, sizeof(ev), &found) || !found || lstrcmpA(ev, kWargearTableEv) != 0) {
        GearTableReset("header_ev", kGearRefuseTableUnsupported); if (whyOut) *whyOut = kGearRefuseTableUnsupported; return false;
    }
    if (!JsonStrAt(header, "kind", kind, sizeof(kind), &found) || !found || lstrcmpA(kind, "derived") != 0) {
        GearTableReset("header_kind", kGearRefuseTableUnsupported); if (whyOut) *whyOut = kGearRefuseTableUnsupported; return false;
    }
    unsigned format = 0u;
    if (!JsonUIntAt(header, "format", &format, &found) || !found || format != kWargearTableFormat) {
        GearTableReset("header_format", kGearRefuseTableUnsupported); if (whyOut) *whyOut = kGearRefuseTableUnsupported; return false;
    }
    // (b) THE DECLARED PIN, RE-CHECKED OVER THE BYTES AFTER THE FIRST LF - before any entry.
    if (!JsonUIntAt(header, "table_bytes", &g_gearTable.bytes, &found) || !found) {
        GearTableReset("table_bytes_absent", kGearRefuseTableCorrupt); if (whyOut) *whyOut = kGearRefuseTableCorrupt; return false;
    }
    if (!JsonStrAt(header, "table_sha256", g_gearTable.want, sizeof(g_gearTable.want), &found) || !found) {
        GearTableReset("table_sha256_absent", kGearRefuseTableCorrupt); if (whyOut) *whyOut = kGearRefuseTableCorrupt; return false;
    }
    if (g_gearTable.bytes != bodyLen) {
        GearTableReset("table_bytes_mismatch", kGearRefuseTableCorrupt); if (whyOut) *whyOut = kGearRefuseTableCorrupt; return false;
    }
    if (!Sha256BytesHex((const unsigned char*)body, bodyLen, g_gearTable.sha, sizeof(g_gearTable.sha))) {
        GearTableReset("hash_not_computed", kGearRefuseTableCorrupt); if (whyOut) *whyOut = kGearRefuseTableCorrupt; return false;
    }
#ifdef LSS_COMPANION_LOADOUT_MUTATION_GEAR_NO_HASH
    // Mutation check: a changed table with an unchecked declared hash must refuse.
#else
    if (lstrcmpiA(g_gearTable.sha, g_gearTable.want) != 0) {
        GearTableReset("table_sha256_mismatch", kGearRefuseTableCorrupt); if (whyOut) *whyOut = kGearRefuseTableCorrupt; return false;
    }
#endif
    // (c) THE COUNTS, from the header's own `counts` object.
    char counts[kWargearCountsMax];
    if (!JsonCountsObject(header, counts, sizeof(counts))) {
        GearTableReset("counts_absent", kGearRefuseTableCorrupt); if (whyOut) *whyOut = kGearRefuseTableCorrupt; return false;
    }
    unsigned wantEntries = 0u, minOrd = 0u, maxOrd = 0u;
    if (!JsonUIntAt(counts, "entries", &wantEntries, &found) || !found ||
        !JsonUIntAt(counts, "min_ordinal", &minOrd, &found) || !found ||
        !JsonUIntAt(counts, "max_ordinal", &maxOrd, &found) || !found) {
        GearTableReset("counts_incomplete", kGearRefuseTableCorrupt); if (whyOut) *whyOut = kGearRefuseTableCorrupt; return false;
    }
    if (wantEntries == 0u || wantEntries > kWargearEntriesMax) {
        GearTableReset("entries_over_this_reader", kGearRefuseTableUnsupported); if (whyOut) *whyOut = kGearRefuseTableUnsupported; return false;
    }
    // (d) THE ENTRIES, one JSON object per line, ASCENDING AND DENSE from `min_ordinal`.
    unsigned at = 0u, seen = 0u;
    unsigned expect = minOrd;
    while (at < bodyLen) {
        unsigned lineEnd = at;
        while (lineEnd < bodyLen && body[lineEnd] != '\n') ++lineEnd;
        const unsigned lineLen = lineEnd - at;
        if (lineLen != 0u) {
            char line[kWargearEntryLineMax];
            if (lineLen + 1u > sizeof(line)) {
                GearTableReset("entry_over_bound", kGearRefuseTableCorrupt); if (whyOut) *whyOut = kGearRefuseTableCorrupt; return false;
            }
            for (unsigned i = 0; i < lineLen; ++i) line[i] = body[at + i];
            line[lineLen] = '\0';
            if (line[0] != '{' || line[lineLen - 1u] != '}') {
                GearTableReset("entry_shape", kGearRefuseTableCorrupt); if (whyOut) *whyOut = kGearRefuseTableCorrupt; return false;
            }
            if (seen >= kWargearEntriesMax) {
                GearTableReset("entries_over_this_reader", kGearRefuseTableUnsupported); if (whyOut) *whyOut = kGearRefuseTableUnsupported; return false;
            }
            GearEntry* e = &g_gearTable.e[seen];
            unsigned ordinal = 0u, page = 0u, artLen = 0u;
            if (!JsonUIntAt(line, "ordinal", &ordinal, &found) || !found ||
                !JsonUIntAt(line, "page", &page, &found) || !found ||
                !JsonUIntAt(line, "art_len", &artLen, &found) || !found ||
                !JsonStrAt(line, "art", e->art, sizeof(e->art), &found) || !found) {
                GearTableReset("entry_incomplete", kGearRefuseTableCorrupt); if (whyOut) *whyOut = kGearRefuseTableCorrupt; return false;
            }
            if (ordinal != expect) {          // ascending and DENSE: a hole is a refusal, not a skip
                GearTableReset("ordinals_not_dense", kGearRefuseTableCorrupt); if (whyOut) *whyOut = kGearRefuseTableCorrupt; return false;
            }
            if (e->art[0] == '\0' || lstrlenA(e->art) != (int)artLen ||
                strncmp(e->art, "DATA:UI/", 8u) != 0 || strchr(e->art, '\\') != 0) {
                GearTableReset("art_shape", kGearRefuseTableCorrupt); if (whyOut) *whyOut = kGearRefuseTableCorrupt; return false;
            }
            e->ordinal = ordinal;
            e->page = page;
            e->artLen = artLen;
            ++seen;
            ++expect;
        }
        at = (lineEnd < bodyLen) ? lineEnd + 1u : bodyLen;
    }
    if (seen != wantEntries) {
        GearTableReset("entries_mismatch", kGearRefuseTableCorrupt); if (whyOut) *whyOut = kGearRefuseTableCorrupt; return false;
    }
    if (minOrd + seen - 1u != maxOrd) {
        GearTableReset("max_ordinal_mismatch", kGearRefuseTableCorrupt); if (whyOut) *whyOut = kGearRefuseTableCorrupt; return false;
    }
    g_gearTable.ok = true;
    g_gearTable.src = "read";
    g_gearTable.why = 0;
    g_gearTable.entries = seen;
    g_gearTable.minOrdinal = minOrd;
    g_gearTable.maxOrdinal = maxOrd;
    if (whyOut) *whyOut = 0;
    return true;
}

// ... and the ONE place the table is resolved and read, through the same workspace marker the store
// uses (`RelPathFor`, section 3b).  `force` is the self-test's; a publish reads it AT MOST ONCE.
bool GearTableEnsure(bool force) {
    if (g_gearTable.loaded && !force) return g_gearTable.ok;
#if defined(LSS_UNIFIED_RUNTIME)
    lss::runtime::RequiredResourceView view = {};
    if (lss::runtime::GetCompanionArtTable(g_runtimeImage, &view) !=
            lss::runtime::RequiredResourceStatus::Ready) {
        GearTableReset("resource_unavailable", kGearRefuseTableMissing);
        return false;
    }
    const char* why = 0;
    return GearTableLoad((const char*)view.bytes, view.size, &why);
#else
    if (g_gearTableSeamText) {
        const char* why = 0;
        return GearTableLoad(g_gearTableSeamText, (unsigned)lstrlenA(g_gearTableSeamText), &why);
    }
    g_gearTable.path[0] = '\0';
    g_gearTable.tested[0] = '\0';
    char path[MAX_PATH * 2];
    path[0] = '\0';
    bool resolved = false;
    if (g_gearTableSeamPath[0]) {
        lstrcpynA(path, g_gearTableSeamPath, sizeof(path));
        resolved = true;
    } else if (!RelPathFor(kWargearTableRelPath, g_modulePath, g_exePath, g_pathRule, path,
                           sizeof(path), &resolved) || !resolved) {
        lstrcpynA(g_gearTable.tested, kWargearTableRelPath, sizeof(g_gearTable.tested));
        GearTableReset("no_workspace_marker", kGearRefuseTableMissing);
        return false;
    }
    lstrcpynA(g_gearTable.path, path, sizeof(g_gearTable.path));
    lstrcpynA(g_gearTable.tested, path, sizeof(g_gearTable.tested));
    g_gearTable.sha[0] = '\0';
    g_gearTable.want[0] = '\0';
    g_gearTable.bytes = 0u;
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) {
        GearTableReset("open_failed", kGearRefuseTableMissing);
        return false;
    }
    DWORD got = 0;
    const BOOL ok = ReadFile(h, g_gearTableText, kWargearTableReadMax, &got, 0);
    CloseHandle(h);
    if (!ok || got == 0u) {
        GearTableReset("read_failed", kGearRefuseTableCorrupt);
        return false;
    }
    g_gearTableText[got] = '\0';
    const char* why = 0;
    return GearTableLoad(g_gearTableText, (unsigned)got, &why);
#endif
}

// ---------------------------------------------------------------------------
// THE SECOND READER: `wargear_ordinal_cell_table.jsonl`, the ordinal -> CELL CLASS table
// ---------------------------------------------------------------------------
// It is the same contract as the art table's, deliberately, so one case can read both: the artefact
// says what it is (`ev`/`kind`/`format`), the declared `table_sha256` is re-computed HERE over the bytes
// after the first LF BEFORE one entry is parsed, and `table_bytes`, `counts.entries` and the dense
// ordinal range are re-checked against what was actually parsed.  An entry whose `slot` is not one of
// the five classes this reader implements is a CONTRADICTION inside a table it has already accepted as
// format 1, and refuses as CORRUPT rather than being skipped.
void CellTableReset(const char* src, const char* why) {
    g_cellTable.loaded = true;
    g_cellTable.ok = false;
    g_cellTable.src = src;
    g_cellTable.why = why;
    g_cellTable.entries = 0u;
    g_cellTable.minOrdinal = 0u;
    g_cellTable.maxOrdinal = 0u;
    g_cellTable.bytes = 0u;
    // ... the two hashes are KEPT here for the same reason `GearTableReset` keeps them.
}

int CellSlotIndexOf(const char* token) {
    for (unsigned i = 0; i < kWargearSlotCount; ++i) {
        if (lstrcmpA(token, kWargearSlotNames[i]) == 0) return (int)i;
    }
    return -1;
}

bool CellTableLoad(const char* text, unsigned len, const char** whyOut) {
    CellTableReset("read", 0);
    g_cellTable.sha[0] = '\0';
    g_cellTable.want[0] = '\0';
    g_cellTable.bytes = 0u;
    if (!text || len == 0u) { CellTableReset("empty", kGearRefuseCellTableCorrupt); if (whyOut) *whyOut = kGearRefuseCellTableCorrupt; return false; }
    for (unsigned i = 0; i < len; ++i) {
        if (text[i] == '\0') { CellTableReset("nul_byte", kGearRefuseCellTableCorrupt); if (whyOut) *whyOut = kGearRefuseCellTableCorrupt; return false; }
    }
    const char* lf = (const char*)memchr(text, '\n', len);
    if (!lf) { CellTableReset("no_header_line", kGearRefuseCellTableCorrupt); if (whyOut) *whyOut = kGearRefuseCellTableCorrupt; return false; }
    const unsigned headerLen = (unsigned)(lf - text);
    const unsigned bodyLen = len - headerLen - 1u;
    const char* body = lf + 1;
#ifdef LSS_COMPANION_LOADOUT_MUTATION_GEAR_HEADER_BOUND
    // Mutation fixture checks the supported header bound. Reads use sizeof(header)
    // so the smaller fixture buffer cannot overflow.
    char header[kWargearEntryLineMax];
#else
    char header[kWargearHeaderMax];
#endif
    if (headerLen + 1u > sizeof(header)) { CellTableReset("header_over_bound", kGearRefuseCellTableCorrupt); if (whyOut) *whyOut = kGearRefuseCellTableCorrupt; return false; }
    for (unsigned i = 0; i < headerLen; ++i) header[i] = text[i];
    header[headerLen] = '\0';
    char ev[64], kind[32];
    bool found = false;
    ev[0] = '\0'; kind[0] = '\0';
    if (!JsonStrAt(header, "ev", ev, sizeof(ev), &found) || !found || lstrcmpA(ev, kWargearCellEv) != 0) {
        CellTableReset("header_ev", kGearRefuseCellTableUnsupported); if (whyOut) *whyOut = kGearRefuseCellTableUnsupported; return false;
    }
    if (!JsonStrAt(header, "kind", kind, sizeof(kind), &found) || !found || lstrcmpA(kind, "derived") != 0) {
        CellTableReset("header_kind", kGearRefuseCellTableUnsupported); if (whyOut) *whyOut = kGearRefuseCellTableUnsupported; return false;
    }
    unsigned format = 0u;
    if (!JsonUIntAt(header, "format", &format, &found) || !found || format != kWargearCellFormat) {
        CellTableReset("header_format", kGearRefuseCellTableUnsupported); if (whyOut) *whyOut = kGearRefuseCellTableUnsupported; return false;
    }
    if (!JsonUIntAt(header, "table_bytes", &g_cellTable.bytes, &found) || !found) {
        CellTableReset("table_bytes_absent", kGearRefuseCellTableCorrupt); if (whyOut) *whyOut = kGearRefuseCellTableCorrupt; return false;
    }
    if (!JsonStrAt(header, "table_sha256", g_cellTable.want, sizeof(g_cellTable.want), &found) || !found) {
        CellTableReset("table_sha256_absent", kGearRefuseCellTableCorrupt); if (whyOut) *whyOut = kGearRefuseCellTableCorrupt; return false;
    }
    if (g_cellTable.bytes != bodyLen) {
        CellTableReset("table_bytes_mismatch", kGearRefuseCellTableCorrupt); if (whyOut) *whyOut = kGearRefuseCellTableCorrupt; return false;
    }
    if (!Sha256BytesHex((const unsigned char*)body, bodyLen, g_cellTable.sha, sizeof(g_cellTable.sha))) {
        CellTableReset("hash_not_computed", kGearRefuseCellTableCorrupt); if (whyOut) *whyOut = kGearRefuseCellTableCorrupt; return false;
    }
#ifdef LSS_COMPANION_LOADOUT_MUTATION_CELL_NO_HASH
    // Mutation fixture checks that a cell table with an altered hash is refused.
#else
    if (lstrcmpiA(g_cellTable.sha, g_cellTable.want) != 0) {
        CellTableReset("table_sha256_mismatch", kGearRefuseCellTableCorrupt); if (whyOut) *whyOut = kGearRefuseCellTableCorrupt; return false;
    }
#endif
    char counts[kWargearCountsMax];
    if (!JsonCountsObject(header, counts, sizeof(counts))) {
        CellTableReset("counts_absent", kGearRefuseCellTableCorrupt); if (whyOut) *whyOut = kGearRefuseCellTableCorrupt; return false;
    }
    unsigned wantEntries = 0u, minOrd = 0u, maxOrd = 0u;
    if (!JsonUIntAt(counts, "entries", &wantEntries, &found) || !found ||
        !JsonUIntAt(counts, "min_ordinal", &minOrd, &found) || !found ||
        !JsonUIntAt(counts, "max_ordinal", &maxOrd, &found) || !found) {
        CellTableReset("counts_incomplete", kGearRefuseCellTableCorrupt); if (whyOut) *whyOut = kGearRefuseCellTableCorrupt; return false;
    }
    if (wantEntries == 0u || wantEntries > kWargearEntriesMax) {
        CellTableReset("entries_over_this_reader", kGearRefuseCellTableUnsupported); if (whyOut) *whyOut = kGearRefuseCellTableUnsupported; return false;
    }
    unsigned at = 0u, seen = 0u;
    unsigned expect = minOrd;
    while (at < bodyLen) {
        unsigned lineEnd = at;
        while (lineEnd < bodyLen && body[lineEnd] != '\n') ++lineEnd;
        const unsigned lineLen = lineEnd - at;
        if (lineLen != 0u) {
            char line[kWargearEntryLineMax];
            if (lineLen + 1u > sizeof(line)) {
                CellTableReset("entry_over_bound", kGearRefuseCellTableCorrupt); if (whyOut) *whyOut = kGearRefuseCellTableCorrupt; return false;
            }
            for (unsigned i = 0; i < lineLen; ++i) line[i] = body[at + i];
            line[lineLen] = '\0';
            if (line[0] != '{' || line[lineLen - 1u] != '}') {
                CellTableReset("entry_shape", kGearRefuseCellTableCorrupt); if (whyOut) *whyOut = kGearRefuseCellTableCorrupt; return false;
            }
            if (seen >= kWargearEntriesMax) {
                CellTableReset("entries_over_this_reader", kGearRefuseCellTableUnsupported); if (whyOut) *whyOut = kGearRefuseCellTableUnsupported; return false;
            }
            GearCellEntry* e = &g_cellTable.e[seen];
            unsigned ordinal = 0u, page = 0u, pair = 0u;
            char slot[kWargearCellSlotMax];
            slot[0] = '\0';
            if (!JsonUIntAt(line, "ordinal", &ordinal, &found) || !found ||
                !JsonUIntAt(line, "page", &page, &found) || !found ||
                !JsonStrAt(line, "art", e->art, sizeof(e->art), &found) || !found) {
                CellTableReset("entry_incomplete", kGearRefuseCellTableCorrupt); if (whyOut) *whyOut = kGearRefuseCellTableCorrupt; return false;
            }
            if (ordinal != expect) {
                CellTableReset("ordinals_not_dense", kGearRefuseCellTableCorrupt); if (whyOut) *whyOut = kGearRefuseCellTableCorrupt; return false;
            }
            if (e->art[0] == '\0' || strncmp(e->art, "DATA:UI/", 8u) != 0) {
                CellTableReset("art_shape", kGearRefuseCellTableCorrupt); if (whyOut) *whyOut = kGearRefuseCellTableCorrupt; return false;
            }
            // ... the slot: EITHER one of the five classes this reader implements, OR absent with a
            // `refusal` beside it - the two ways the derivation can leave an ordinal unplaced.
            const char* sat = JsonKeyAt(line, "slot");
            if (sat && *sat == '"') {
                if (!JsonStrAt(line, "slot", slot, sizeof(slot), &found) || !found) {
                    CellTableReset("slot_unreadable", kGearRefuseCellTableCorrupt); if (whyOut) *whyOut = kGearRefuseCellTableCorrupt; return false;
                }
                int si = CellSlotIndexOf(slot);
#ifdef LSS_COMPANION_LOADOUT_MUTATION_CELL_ANY_SLOT
                // Mutation fixture checks that unknown cell classes are refused.
                if (si < 0) si = 0;
#endif
                if (si < 0) {
                    CellTableReset("slot_vocabulary", kGearRefuseCellTableCorrupt); if (whyOut) *whyOut = kGearRefuseCellTableCorrupt; return false;
                }
                e->slot = (unsigned)si;
                e->refusal = 0;                   // ... a PLACED entry carries no refusal of any load's
                // A null pair flag means no offhand partner; a numeric flag must be 0 or 1.
                // Reject other values before accepting the cell table.
                pair = 0u;
                {
                    const char* pairAt = JsonKeyAt(line, "pair");
                    const bool pairIsNull = (pairAt && *pairAt == 'n');
#ifdef LSS_COMPANION_LOADOUT_MUTATION_CELL_PAIR_STRICT
                    // Mutation fixture checks that a null pairing value is accepted.
                    const bool nullPairReadsAsTwoHanded = false;
#else
                    const bool nullPairReadsAsTwoHanded = true;
#endif
                    if (!(pairIsNull && nullPairReadsAsTwoHanded)) {
                        if (!JsonUIntAt(line, "pair", &pair, &found) || !found || pair > 1u) {
                            CellTableReset("pair_unreadable", kGearRefuseCellTableCorrupt); if (whyOut) *whyOut = kGearRefuseCellTableCorrupt; return false;
                        }
                    }
                }
                e->pair = pair;
            } else {
                // ... the DERIVATION's own refusal, carried through to the cell verbatim: the module
                // refuses the item with the derivation's own fact, never with a fact of its own.
                char why[64];
                why[0] = '\0';
                if (!JsonStrAt(line, "refusal", why, sizeof(why), &found) || !found) {
                    CellTableReset("refusal_unreadable", kGearRefuseCellTableCorrupt); if (whyOut) *whyOut = kGearRefuseCellTableCorrupt; return false;
                }
                if (lstrcmpA(why, kCellRefusalUnknown) == 0) e->refusal = kGearRefuseCategoryUnknown;
                else if (lstrcmpA(why, kCellRefusalAmbiguous) == 0) e->refusal = kGearRefuseCategoryAmbiguous;
                else {
                    CellTableReset("refusal_unknown", kGearRefuseCellTableCorrupt); if (whyOut) *whyOut = kGearRefuseCellTableCorrupt; return false;
                }
                e->slot = kWargearSlotCount;          // ... out of the vocabulary: NOT PLACED
                e->pair = 0u;
            }
            e->ordinal = ordinal;
            e->page = page;
            ++seen;
            ++expect;
        }
        at = (lineEnd < bodyLen) ? lineEnd + 1u : bodyLen;
    }
    if (seen != wantEntries) {
        CellTableReset("entries_mismatch", kGearRefuseCellTableCorrupt); if (whyOut) *whyOut = kGearRefuseCellTableCorrupt; return false;
    }
    if (minOrd + seen - 1u != maxOrd) {
        CellTableReset("max_ordinal_mismatch", kGearRefuseCellTableCorrupt); if (whyOut) *whyOut = kGearRefuseCellTableCorrupt; return false;
    }
    g_cellTable.ok = true;
    g_cellTable.src = "read";
    g_cellTable.why = 0;
    g_cellTable.entries = seen;
    g_cellTable.minOrdinal = minOrd;
    g_cellTable.maxOrdinal = maxOrd;
    if (whyOut) *whyOut = 0;
    return true;
}

bool CellTableEnsure(bool force) {
    if (g_cellTable.loaded && !force) return g_cellTable.ok;
#if defined(LSS_UNIFIED_RUNTIME)
    lss::runtime::RequiredResourceView view = {};
    if (lss::runtime::GetCompanionCellTable(g_runtimeImage, &view) !=
            lss::runtime::RequiredResourceStatus::Ready) {
        CellTableReset("resource_unavailable", kGearRefuseCellTableMissing);
        return false;
    }
    const char* why = 0;
    return CellTableLoad((const char*)view.bytes, view.size, &why);
#else
    if (g_cellTableSeamText) {
        const char* why = 0;
        return CellTableLoad(g_cellTableSeamText, (unsigned)lstrlenA(g_cellTableSeamText), &why);
    }
    g_cellTable.path[0] = '\0';
    g_cellTable.tested[0] = '\0';
    char path[MAX_PATH * 2];
    path[0] = '\0';
    bool resolved = false;
    if (g_cellTableSeamPath[0]) {
        lstrcpynA(path, g_cellTableSeamPath, sizeof(path));
        resolved = true;
    } else if (!RelPathFor(kWargearCellRelPath, g_modulePath, g_exePath, g_pathRule, path,
                           sizeof(path), &resolved) || !resolved) {
        lstrcpynA(g_cellTable.tested, kWargearCellRelPath, sizeof(g_cellTable.tested));
        CellTableReset("no_workspace_marker", kGearRefuseCellTableMissing);
        return false;
    }
    lstrcpynA(g_cellTable.path, path, sizeof(g_cellTable.path));
    lstrcpynA(g_cellTable.tested, path, sizeof(g_cellTable.tested));
    g_cellTable.sha[0] = '\0';
    g_cellTable.want[0] = '\0';
    g_cellTable.bytes = 0u;
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) {
        CellTableReset("open_failed", kGearRefuseCellTableMissing);
        return false;
    }
    DWORD got = 0;
    const BOOL ok = ReadFile(h, g_gearTableText, kWargearTableReadMax, &got, 0);
    CloseHandle(h);
    if (!ok || got == 0u) {
        CellTableReset("read_failed", kGearRefuseCellTableCorrupt);
        return false;
    }
    g_gearTableText[got] = '\0';
    const char* why = 0;
    return CellTableLoad(g_gearTableText, (unsigned)got, &why);
#endif
}

// THE GATE'S OWN STATE, reset with the store's (one state model, one lifetime).
void StoreGearDefaults(const char* src) {
    for (unsigned c = 0; c < kCompanionRows; ++c) {
        g_gear[c].set = false;
        g_gear[c].count = 0u;
        for (unsigned k = 0; k < kWargearCellsMax; ++k) g_gear[c].id[k] = 0u;
        g_gear[c].saw = false;
        g_gear[c].raw[0] = '\0';
        g_gear[c].src = src;
        g_hero[c].set = false;
        g_hero[c].id = 0u;
        g_hero[c].saw = false;
        g_hero[c].raw[0] = '\0';
        g_hero[c].src = src;
        g_level[c].set = false;
        g_level[c].saw = false;
        g_level[c].value = 0u;
        g_level[c].raw[0] = '\0';
        g_level[c].src = src;
    }
}

// THE MIRROR OF lobby party presentation's `ParseAiWargear` (the lobby party presentation adapter), rule for rule: tokens are decimal,
// no leading zero, at most five digits, each value 1..0xFFFE, at most seven tokens, and an empty
// token or a trailing comma is malformed.  The three answers are lobby party presentation's own, so the two modules
// cannot disagree about ONE value.
int ParseAiWargearMirror(const char* v, unsigned* out, unsigned* count) {
    *count = 0u;
    if (!v || !v[0]) return kGearValueMalformed;
    unsigned i = 0u;
    for (;;) {
        unsigned n = 0u;
        while (v[i + n] && v[i + n] != ',') ++n;
        if (n == 0u) return kGearValueMalformed;
        if (n > 1u && v[i] == '0') return kGearValueMalformed;
        for (unsigned k = 0; k < n; ++k)
            if (v[i + k] < '0' || v[i + k] > '9') return kGearValueMalformed;
        if (n > kWargearDigitsMax) return kGearValueOutOfRange;
        unsigned value = 0u;
        for (unsigned k = 0; k < n; ++k) value = value * 10u + (unsigned)(v[i + k] - '0');
        if (value == 0u || value >= kWargearNoItem) return kGearValueOutOfRange;
        if (*count >= kWargearCellsMax) return kGearValueMalformed;
        out[(*count)++] = value;
        i += n;
        if (!v[i]) break;
        ++i;                                     // the comma
        if (!v[i]) return kGearValueMalformed;   // a trailing comma
    }
    return kGearValueOk;
}
// THE HERO ID: the two SENTINELS lobby party presentation's own namespace uses (`none` is not a hero, `auto` is a
// draw at commit time) leave the hero UNSETTLED - which is a refusal for a configured cell, because
// "legal for this hero" is meaningless while the hero is not settled.
void ParseAiHeroMirror(const char* v, StoreHero* out) {
    out->set = false;
    out->id = 0u;
    if (!v || !v[0]) { out->src = "config_malformed"; return; }
    if (lstrcmpiA(v, kWargearNoneToken) == 0) { out->src = "config_file_none"; return; }
    if (lstrcmpiA(v, kWargearHeroAutoToken) == 0) { out->src = "config_file_auto"; return; }
    unsigned n = 0u;
    for (; v[n]; ++n) if (v[n] < '0' || v[n] > '9') { out->src = "config_malformed"; return; }
    if (n == 0u || n > 1u) { out->src = "config_malformed"; return; }
    const unsigned id = (unsigned)(v[0] - '0');
    if (id > kWargearHeroMax) { out->src = "config_out_of_range"; return; }
    out->set = true;
    out->id = id;
    out->src = "config_file_set";
}
// THE LEVEL: read, recorded and NOT used (see this section's header).  An unreadable level is a
// refusal because the configured tuple is then not established.
void ParseAiLevelMirror(const char* v, StoreLevel* out) {
    out->set = false;
    out->value = 0u;
    if (!v || !v[0]) { out->src = "config_malformed"; return; }
    unsigned n = 0u;
    for (; v[n]; ++n) if (v[n] < '0' || v[n] > '9') { out->src = "config_malformed"; return; }
    if (n > 1u && v[0] == '0') { out->src = "config_malformed"; return; }
    if (n > kWargearLevelDigitsMax) { out->src = "config_out_of_range"; return; }
    unsigned value = 0u;
    for (unsigned i = 0; i < n; ++i) value = value * 10u + (unsigned)(v[i] - '0');
    if (value < kWargearLevelMin || value > kWargearLevelMax) { out->src = "config_out_of_range"; return; }
    out->set = true;
    out->value = value;
    out->src = "config_file_set";
}

// ONE DECISION PER (row, cell), TAKEN BEFORE ANY MESSAGE IS SENT.  This is the availability gate: it
// either establishes the item for THIS slot or it refuses by name - and `refusal == 0` with
// `draw == false` means "nothing was configured for this cell", which is not a refusal.
//
// A cell consumed by a two-handed weapon stays exactly as the engine drew it;
// do not draw an item or a neutral placeholder in that offhand cell.
struct GearCell {
    bool        draw;
    bool        empty;                  // ... this module must leave the cell exactly as the engine drew it
    const char* refusal;
    unsigned    ordinal;
    unsigned    page;
    char        token[kWargearArtMax + kWargearArtPrefixLen + 1u];
};

// THE ROW'S OWN PLACEMENT PLAN: CELL -> CONFIGURED POSITION.  `pos[cell]` indexes `g_gear[c].id[]`, so
// the item a cell draws is `g_gear[c].id[plan.pos[cell]]` - which is what makes the placement follow the
// ITEM'S OWN CATEGORY instead of its position in the configured list.  `kGearPlanNone` means "no
// configured item in this cell".
struct GearRowPlan {
    unsigned    pos[kCellCount];
    unsigned    empty;                  // ... cells consumed and left empty, as a bit per cell
    unsigned    count;                  // ... configured positions this plan placed
    const char* refusal;                // 0 == the plan is established
    unsigned    at;                     // ... the configured position that refused, when it is per item
};
// Resolve an ordinal once through the same two measured table owners for
// both companion placement and host DATA-row presentation.
bool ResolveMeasuredGear(unsigned hero, unsigned ordinal, const GearEntry** art,
                         const GearCellEntry** cell, const char** refusal) {
    *art = 0; *cell = 0; *refusal = 0;
    if (ordinal < g_gearTable.minOrdinal || ordinal > g_gearTable.maxOrdinal) {
        *refusal = kGearRefuseUnmeasured; return false;
    }
    for (unsigned i = 0u; i < g_gearTable.entries; ++i)
        if (g_gearTable.e[i].ordinal == ordinal) { *art = &g_gearTable.e[i]; break; }
    if (!*art) { *refusal = kGearRefuseUnmeasured; return false; }
#ifndef LSS_COMPANION_LOADOUT_MUTATION_GEAR_ANY_ORDINAL
    if ((*art)->page != hero) { *refusal = kGearRefuseNotThisHero; return false; }
#endif
    if (ordinal < g_cellTable.minOrdinal || ordinal > g_cellTable.maxOrdinal) {
        *refusal = kGearRefuseCategoryUnknown; return false;
    }
    for (unsigned i = 0u; i < g_cellTable.entries; ++i)
        if (g_cellTable.e[i].ordinal == ordinal) { *cell = &g_cellTable.e[i]; break; }
    if (!*cell) { *refusal = kGearRefuseCategoryUnknown; return false; }
#ifndef LSS_COMPANION_LOADOUT_MUTATION_CELL_IGNORE_REFUSAL
    if ((*cell)->refusal) { *refusal = (*cell)->refusal; return false; }
#endif
#ifndef LSS_COMPANION_LOADOUT_MUTATION_CELL_IGNORE_DISAGREE
    if ((*cell)->page != (*art)->page || lstrcmpA((*cell)->art, (*art)->art) != 0) {
        *refusal = kGearRefuseCellTableDisagrees; return false;
    }
#endif
    if ((*cell)->slot >= kWargearSlotCount) { *refusal = kGearRefuseCategoryUnknown; return false; }
    return true;
}

// Place configured items in order within their engine cell class. Accessories
// occupy cells 0-2, armor 3, commander accessories 4, weapon 5, and its
// offhand partner 6. A two-handed weapon consumes the offhand cell.
// Refuse a set that overfills a class or pairs an offhand with an incompatible
// weapon; retain the neutral composition when placement cannot be resolved.
void GearPlanRow(unsigned row, GearRowPlan* out) {
    for (unsigned k = 0; k < kCellCount; ++k) out->pos[k] = kGearPlanNone;
    out->empty = 0u;
    out->count = 0u;
    out->refusal = 0;
    out->at = 0u;
    const unsigned c = CompanionOfRow(row);
    if (c >= kCompanionRows) return;                  // not ours: nothing is configured
    if (!g_gear[c].set || g_gear[c].count == 0u) return;
    const bool nativeCells = g_productSessionRequired != 0u &&
        g_productSessionStateGood && g_productNativeCells[c].required;
    if (nativeCells && !g_productNativeCells[c].valid) {
        out->refusal = g_productNativeCells[c].refusal;
        return;
    }
    // ... THE TWO MEASURED TABLES.  The art table carries the ordinal's own measured art and page; the
    // cell table carries the class.  They are required to AGREE about the same ordinal, because two
    // hashed artefacts that disagree about one item's page are a contradiction, not a preference.
    if (!GearTableEnsure(false) || !g_gearTable.ok) {
        out->refusal = g_gearTable.why ? g_gearTable.why : kGearRefuseTableCorrupt;
        return;
    }
    if (!CellTableEnsure(false) || !g_cellTable.ok) {
        out->refusal = g_cellTable.why ? g_cellTable.why : kGearRefuseCellTableCorrupt;
        return;
    }
    unsigned weaponPos = kGearPlanNone, offhandPos = kGearPlanNone, weaponPair = 0u;
    for (unsigned p = 0; p < g_gear[c].count; ++p) {
        out->at = p;
        const unsigned want = g_gear[c].id[p];
        const GearEntry* e = 0;
        const GearCellEntry* s = 0;
        const char* why = 0;
        if (!ResolveMeasuredGear(g_hero[c].id, want, &e, &s, &why)) {
            out->refusal = why; return;
        }
        if (nativeCells) {
            const unsigned cell = g_productNativeCells[c].cells[p];
            if (!ProductNativeCellClassMatches(s->slot, cell) ||
                out->pos[cell] != kGearPlanNone) {
                out->refusal = "native_cell_view_class_or_duplicate";
                return;
            }
            out->pos[cell] = p;
            ++out->count;
            continue;
        }
#ifdef LSS_COMPANION_LOADOUT_MUTATION_GEAR_PLACE_BY_POSITION
        // Mutation fixture checks placement by cell class rather than configured index.
        // Weapon and offhand bookkeeping remains active in this fixture.
        if (p < kCellCount) { out->pos[p] = p; ++out->count; }
        if (s->slot == kWargearSlotWeapon) { weaponPos = p; weaponPair = s->pair; }
        else if (s->slot == kWargearSlotOffhand) { offhandPos = p; }
        continue;
#endif
        const unsigned n = kWargearSlotCounts[s->slot];
        const unsigned* cells = kWargearSlotCells[s->slot];
        unsigned placedAt = kGearPlanNone;
        for (unsigned j = 0; j < n; ++j) {
            // ... within a class, the FIRST free cell: the configured order is kept, and a class with
            // one cell has exactly one candidate, so a second item of it finds none.
            if (out->pos[cells[j]] == kGearPlanNone) { placedAt = cells[j]; break; }
        }
#ifdef LSS_COMPANION_LOADOUT_MUTATION_GEAR_OVERFILL
        // Mutation fixture checks that a full cell class cannot accept another item.
        if (placedAt == kGearPlanNone) placedAt = cells[n - 1u];
#endif
        if (placedAt == kGearPlanNone) { out->refusal = kGearRefuseNoFreeCell; return; }
        out->pos[placedAt] = p;
        ++out->count;
        if (s->slot == kWargearSlotWeapon) { weaponPos = p; weaponPair = s->pair; }
        else if (s->slot == kWargearSlotOffhand) { offhandPos = p; }
    }
    out->at = 0u;
    if (nativeCells) {
        // These are the native editor's validated occupied cells, including sparse holes.
        // This presentation consumer adds no equipment or pairing legality rule.
        for (unsigned cell = 0u; cell < kCellCount; ++cell)
            if (out->pos[cell] == kGearPlanNone) out->empty |= 1u << cell;
        return;
    }
    // ... THE PAIRING RULE, evaluated once the WHOLE set is known: cell 6 is the SECOND CELL OF A
    // ONE-HANDED WEAPON (`heroData`'s `pair="offhandList"` on the weapon's own entry), so an offhand
    // with no one-handed weapon configured - or beside a two-handed one - has no cell it may occupy.
#ifdef LSS_COMPANION_LOADOUT_MUTATION_GEAR_OFFHAND_ANY
    // Mutation fixture checks that an offhand cannot accompany a two-handed weapon.
    (void)offhandPos;
#else
    if (offhandPos != kGearPlanNone) {
        if (weaponPos == kGearPlanNone || weaponPair == 0u) {
            out->refusal = kGearRefuseOffhandNotPaired;
            return;
        }
    }
#endif
    if (weaponPos != kGearPlanNone && weaponPair == 0u) {
#ifdef LSS_COMPANION_LOADOUT_MUTATION_GEAR_NO_EMPTY_CELL
        // Mutation check: a two-handed weapon must consume the offhand cell.
        (void)0;
#else
        out->empty |= (1u << kWargearCellOffhand);   // a two-handed weapon consumes cell 6
#endif
    }
}
void GearPlanCell(unsigned row, unsigned cell, GearCell* out) {
    out->draw = false;
    out->empty = false;
    out->refusal = 0;
    out->ordinal = 0u;
    out->page = 0u;
    out->token[0] = '\0';
    const unsigned c = CompanionOfRow(row);
    if (c >= kCompanionRows) { out->refusal = kGearRefuseRowNotCustom; return; }
    // (1) THE CONFIGURED VALUE IS READ FIRST, and NOTHING CONFIGURED IS NOT A REFUSAL.  A slot with no
    // `ai<N>.custom.wargear` key at all (every shipped store), a slot whose value is `none` (the
    // vanilla/default loadout, spelled out) and a cell past the end of a shorter list all mean the same
    // thing: no claim was made about this cell, so its neutral composition is the correct answer and
    // there is nothing to refuse.  A PRESENT but unreadable value IS a refusal, whatever the slot's
    // kind: the operator asked for something and this module cannot read it.
    if (!g_gear[c].set) {
        if (g_gear[c].saw) {
            out->refusal = (lstrcmpA(g_gear[c].src, "config_out_of_range") == 0)
                           ? kGearRefuseValueRange : kGearRefuseValueMalformed;
        }
        return;                                   // no key at all: nothing was configured
    }
    if (g_gear[c].count == 0u) return;            // `none`: the vanilla/default loadout, nothing drawn
    // Concrete configured gear belongs only to AI_CUSTOM. AI_RANDOM uses neutral
    // placeholders; OPEN/HUMAN are unowned; an absent kind has no concrete gear.
#ifdef LSS_COMPANION_LOADOUT_MUTATION_GEAR_ANY_ROW
    // Mutation fixture checks that only AI_CUSTOM may draw configured gear.
    (void)0;
#else
    if (!g_kind[c].saw || g_kind[c].kind != kAiKindCustom) { out->refusal = kGearRefuseRowNotCustom; return; }
#endif
    // (3) THE HERO.  No configured cell without a SETTLED hero (a `none`/`auto`/absent `ai<N>.hero`
    // cannot answer "is this item legal for this hero", and the engine's own `auto` draw has not
    // happened yet at lobby time).
    if (!g_hero[c].set) {
        out->refusal = (g_hero[c].saw && (lstrcmpA(g_hero[c].src, "config_malformed") == 0 ||
                                          lstrcmpA(g_hero[c].src, "config_out_of_range") == 0))
                       ? kGearRefuseHeroMalformed : kGearRefuseHeroUnsettled;
        return;
    }
    // Record the level without filtering under level_rule=none_measured. Refuse
    // an unreadable level because the configured tuple cannot be established.
    if (g_level[c].saw && !g_level[c].set) { out->refusal = kGearRefuseLevelUnreadable; return; }
#ifdef LSS_COMPANION_LOADOUT_MUTATION_GEAR_LEVEL_RULE
    // Mutation fixture rejects an unverified level threshold.
    if (g_level[c].set && g_level[c].value != kWargearLevelMax) {
        out->refusal = kGearRefuseLevelUnreadable;
        return;
    }
#endif
    // A set-level refusal applies only to configured positions, after kind, hero,
    // and level validation. Placement is by class: for example, an offhand at
    // configured position 1 may claim cell 6.
    if (cell >= g_gear[c].count) {
        GearRowPlan p;
        GearPlanRow(row, &p);
        if (!(p.refusal == 0 && p.pos[cell] != kGearPlanNone)) {
            // ... and this is where the CONSUMED cell is decided: a two-handed weapon's second cell is
            // owned by the set and holds no item, so this module composes nothing in it.
            out->empty = (p.refusal == 0 && (p.empty & (1u << cell))) ? true : false;
            return;
        }
    }
    // (5) THE MEASURED TABLE - present, the artefact it declares itself to be, and readable.  This is
    // the ART table (the cell's own token comes from it); the CELL CLASS table is ensured by the plan
    // below, which is built from it, and its refusal reaches the cell through `plan.refusal`.
    if (!GearTableEnsure(false) || !g_gearTable.ok) {
        out->refusal = g_gearTable.why ? g_gearTable.why : kGearRefuseTableCorrupt;
        return;
    }
    // (6) THE PLACEMENT PLAN - the row's own map from CELL to CONFIGURED POSITION, built from each
    // configured item's DERIVED CELL CLASS.  The plan is computed ONCE per cell call (it is pure: store
    // + two latched tables + the hero), so this cell's line and the row's summary can never be two
    // different opinions about the same row.
    GearRowPlan plan;
    GearPlanRow(row, &plan);
    if (plan.refusal) {
        // ... THE SET CANNOT BE PLACED AS CONFIGURED.  NOTHING of it is drawn - a partial placement
        // would draw a DIFFERENT set from the one the operator configured - and the refusal is reported
        // by the cells the configured positions CLAIM (every cell that reaches this line does: the
        // unclaimed ones returned at (4b) before the tables were even asked).
        out->refusal = plan.refusal;
        return;
    }
    const unsigned at = plan.pos[cell];
    if (at == kGearPlanNone) {
        // A cell consumed by a two-handed weapon is empty; an unconfigured cell
        // retains its neutral composition.
        out->empty = (plan.empty & (1u << cell)) ? true : false;
        return;
    }
    // (7) THE ORDINAL, and the ONE availability statement this gate makes: it must be carried by the
    // measured table AND its measured page must be the configured hero's own page.
    const unsigned want = g_gear[c].id[at];
    if (want < g_gearTable.minOrdinal || want > g_gearTable.maxOrdinal) {
        out->refusal = kGearRefuseUnmeasured;
        return;
    }
    const GearEntry* e = 0;
    for (unsigned i = 0; i < g_gearTable.entries; ++i) {
        if (g_gearTable.e[i].ordinal == want) { e = &g_gearTable.e[i]; break; }
    }
    if (!e) { out->refusal = kGearRefuseUnmeasured; return; }
#ifdef LSS_COMPANION_LOADOUT_MUTATION_GEAR_ANY_ORDINAL
    // Mutation fixture checks that gear belongs to the row hero page.
    (void)0;
#else
    if (e->page != g_hero[c].id) { out->refusal = kGearRefuseNotThisHero; return; }
#endif
    if (!FormatWargearArtToken(*e, out->token)) {
        out->refusal = kGearRefuseTableCorrupt;
        return;
    }
    out->draw = true;
    out->ordinal = want;
    out->page = e->page;
}

#if defined(LSS_UNIFIED_RUNTIME)
// Populate a complete set of DTO image paths from the same pinned table
// readers and cell rule used by companion presentation. Do not touch the row.
bool BuildHostLobbyGearImages(unsigned hero, const unsigned* ordinals, unsigned count,
                              const unsigned* cells, lss::lobby::HostLobbyDraw* out) {
    if (!out || !ordinals || !cells || count > kCellCount || !g_runtimeImage ||
        !InterlockedCompareExchange(&g_hostGearCatalogReady, 0, 0) ||
        !GearTableEnsure(false) || !g_gearTable.ok || !CellTableEnsure(false) || !g_cellTable.ok ||
        !lss::ui::NativeAiGearCellsMatchRules(hero, ordinals, count, cells)) return false;
    for (unsigned cell = 0u; cell < kCellCount; ++cell) out->gear[cell][0] = '\0';
    for (unsigned i = 0u; i < count; ++i) {
        const GearEntry* art = 0; const GearCellEntry* rule = 0; const char* why = 0;
        if (!ResolveMeasuredGear(hero, ordinals[i], &art, &rule, &why) ||
            !ProductNativeCellClassMatches(rule->slot, cells[i]) ||
            !FormatWargearArtToken(*art, out->gear[cells[i]])) return false;
    }
    return true;
}
#endif

// THE REFUSALS BY NAME, counted and logged.  A guard counter alone would say "something was refused";
// the name is what tells a case WHICH link of the chain could not be established, and the run's own
// `GEAR_ROW`/`SUMMARY` lines then carry the census.  The list is exhaustive on purpose: a name that is
// not here cannot be counted, and `GearRefusalCount` is the ONE writer.
const char* const kGearRefusalNames[] = {
    "wargear_row_not_custom",
    "wargear_value_malformed",
    "wargear_value_out_of_range",
    "wargear_hero_unsettled",
    "wargear_hero_malformed",
    "wargear_level_unreadable",
    "wargear_table_missing",
    "wargear_table_corrupt",
    "wargear_table_unsupported",
    "wargear_ordinal_unmeasured",
    "wargear_not_this_hero",
    // Refusals follow the order in which the validation chain reaches them.
    "wargear_cell_table_missing",
    "wargear_cell_table_corrupt",
    "wargear_cell_table_unsupported",
    "wargear_cell_table_disagrees",
    "wargear_category_unknown",
    "wargear_category_ambiguous",
    "wargear_no_free_cell_of_category",
    "wargear_offhand_not_paired"
};
const unsigned kGearRefusalNameCount = sizeof(kGearRefusalNames) / sizeof(kGearRefusalNames[0]);
unsigned g_gearNameCounts[kGearRefusalNameCount] = { 0u };
bool     g_gearNameLogged[kGearRefusalNameCount] = { false };
// ... defined with the guards (section 6), where `Refuse` lives: one refusal per distinct name per run.
void GearRefusalCount(const char* name);
// ... and the census, in ONE bounded string for the summary line (`name=n` pairs, the ones that moved).
char g_gearCensus[320] = { 0 };
const char* GearRefusalCensus() {
    g_gearCensus[0] = '\0';
    for (unsigned i = 0; i < kGearRefusalNameCount; ++i) {
        if (g_gearNameCounts[i] == 0u) continue;
        char piece[64];
        _snprintf(piece, sizeof(piece) - 1u, "%s%s=%u", g_gearCensus[0] ? "," : "",
                  kGearRefusalNames[i], g_gearNameCounts[i]);
        piece[sizeof(piece) - 1u] = '\0';
        if (lstrlenA(g_gearCensus) + lstrlenA(piece) + 1u > (int)sizeof(g_gearCensus)) break;
        lstrcpynA(g_gearCensus + lstrlenA(g_gearCensus), piece,
                  (int)(sizeof(g_gearCensus) - (unsigned)lstrlenA(g_gearCensus)));
    }
    return g_gearCensus[0] ? g_gearCensus : "(none)";
}

// THE TABLE'S OWN RECORD - one line per load, so a case reads the state of the measured artefact even
// when no cell asks for it (the state, the path it was resolved to, the hash it declares, the hash this
// module COMPUTED over the bytes after the first LF, the counts it declares and the ordinals it holds).
void LogGearTable(const char* why) {
    Log("COMPANION_LOADOUT GEAR_TABLE why=%s src=%s refusal=%s path=\"%s\" tested=\"%s\" entries=%u "
        "ordinals=%u..%u bytes=%u sha256=%s want=%s level_rule=%s (the measured ordinal -> art "
        "art table, re-checked HERE over "
        "the bytes after the first LF before one entry is trusted; a missing, corrupt or unsupported "
        "table refuses BY NAME and every configured cell keeps the neutral composition)",
        why ? why : "-", g_gearTable.src ? g_gearTable.src : "(none)",
        g_gearTable.why ? g_gearTable.why : "(none)",
        g_gearTable.path[0] ? g_gearTable.path : "(none)",
        g_gearTable.tested[0] ? g_gearTable.tested : "(none)", g_gearTable.entries,
        g_gearTable.minOrdinal, g_gearTable.maxOrdinal, g_gearTable.bytes,
        g_gearTable.sha[0] ? g_gearTable.sha : "(none)",
        g_gearTable.want[0] ? g_gearTable.want : "(none)", kGearLevelRule);
}

// ... and the SECOND artefact's own record, in the same shape: the placement is only as trustworthy as
// this table, so a case must be able to read its state, its declared hash and the hash computed here
// even when no row asked for a cell.
void LogCellTable(const char* why) {
    Log("COMPANION_LOADOUT CELL_TABLE why=%s src=%s refusal=%s path=\"%s\" tested=\"%s\" entries=%u "
        "ordinals=%u..%u bytes=%u sha256=%s want=%s cells=%u,%u,%u,%u,%u,%u,%u (the DERIVED ordinal -> "
        "lobby CELL CLASS artefact `scripts\\overlay\\derived\\wargear_ordinal_cell_table.jsonl`, "
        "re-checked HERE over the bytes after the first LF before one entry is trusted: the class tells "
        "the module WHICH CELL the item belongs in - accessories 0,1,2 / armor 3 / commander "
        "accessories 4 / weapon 5 / the weapon's offhand 6 - which is the engine's own map, so an "
        "ordinal the table omits refuses BY NAME and is never drawn)",
        why ? why : "-", g_cellTable.src ? g_cellTable.src : "(none)",
        g_cellTable.why ? g_cellTable.why : "(none)",
        g_cellTable.path[0] ? g_cellTable.path : "(none)",
        g_cellTable.tested[0] ? g_cellTable.tested : "(none)", g_cellTable.entries,
        g_cellTable.minOrdinal, g_cellTable.maxOrdinal, g_cellTable.bytes,
        g_cellTable.sha[0] ? g_cellTable.sha : "(none)",
        g_cellTable.want[0] ? g_cellTable.want : "(none)",
        kWargearSlotCells[0][0], kWargearSlotCells[0][1], kWargearSlotCells[0][2], kWargearSlotCells[1][0],
        kWargearSlotCells[2][0], kWargearSlotCells[3][0], kWargearSlotCells[4][0]);
}

// THE ROW'S OWN PLAN, once per change.  It is a SUMMARY of the cells' own decisions (the cells are
// where the gate is taken), so the line and the CELL lines can never disagree about a row: the counts
// here are counted from the same function the composition calls.
void GearRowReport(unsigned row) {
    if (row >= kRowCount) return;
    const unsigned c = CompanionOfRow(row);
    unsigned configured = 0u, refused = 0u, empty = 0u;
    const char* firstRefusal = 0;
    if (c < kCompanionRows) {
        for (unsigned cell = 0; cell < kCellCount; ++cell) {
            GearCell g;
            GearPlanCell(row, cell, &g);
            if (g.draw) ++configured;
            else if (g.refusal) {
                ++refused;
                if (!firstRefusal) firstRefusal = g.refusal;
            } else if (g.empty) ++empty;
        }
    }
    // ... THE PLAN ITSELF, for the same reason: a case must be able to read the PLACEMENT (which
    // configured position each cell took) and not merely the per-cell answer, and the plan's own
    // refusal must be visible even when no cell reached it.  The fingerprint is what makes the line
    // report a CHANGE of placement and not only a change of counts.
    GearRowPlan plan;
    GearPlanRow(row, &plan);
    const unsigned planCode = plan.refusal ? 2u : (plan.count ? 1u : 0u);
    const unsigned planAt = plan.refusal ? plan.at : 0u;
    const unsigned planEmpty = plan.empty;
    const unsigned planCount = plan.count;
    const char* planRefusal = plan.refusal;
    const unsigned planFingerprint = (planCode << 24) | (planEmpty << 8) | (planAt & 0xFFu);
    const unsigned planRow = configured ? 1u : (refused ? 2u : 0u);
    if (planRow == g_gearRowPlan[row] && planFingerprint == g_gearRowPlanKey[row] &&
        (planRow == 0u || lstrcmpA(firstRefusal ? firstRefusal : "none", g_gearRowRefusal[row]) == 0)) {
        return;                       // the record reports the CHANGE, exactly as KIND_ROW does
    }
    g_gearRowPlan[row] = planRow;
    g_gearRowPlanKey[row] = planFingerprint;
    g_gearRowRefusal[row] = firstRefusal ? firstRefusal : "none";
    if (planRow == 0u) return;
    ++g_gearRows;
    Log("COMPANION_LOADOUT GEAR_ROW row=%u key=%s ai_hero=\"%s\" hero_set=%u hero=%u hero_src=%s "
        "kind=%s wargear=\"%s\" wargear_src=%s level=\"%s\" level_src=%s level_rule=%s "
        "cells_configured=%u cells_refused=%u cells_empty=%u empty_mask=0x%02X plan_cells=%u "
        "plan_at=%u refusal=%s (the configured `ai<N>.custom.wargear` for THIS slot, PLACED BY EACH "
        "ITEM'S OWN DERIVED CELL CLASS and not by its position in the list: accessories take cells "
        "0,1,2 in the configured order, armor cell 3, commander accessories cell 4, the weapon cell 5 "
        "and its offhand partner cell 6 - a TWO-HANDED weapon consumes cell 6 and leaves it EMPTY, "
        "`cells_empty` says how many cells the set consumed that way, and an item with no free cell of "
        "its class refuses BY NAME with nothing configured drawn at all; an ordinal is placed only when "
        "the art table carries it, the cell table carries it AND agrees about its art and page, and its "
        "measured hero page is this slot's own `ai<N>.hero`; the level is read, recorded and NOT an "
        "input to any of that - the LS data carries no level gate and the only vanilla level -> item "
        "table is blueprint-keyed with no join to an ordinal, so no level rule exists here to apply or "
        "invent)",
        row, (c < kCompanionRows) ? kHeroKeys[c] : "(none)",
        (c < kCompanionRows && g_hero[c].raw[0]) ? g_hero[c].raw : "(none)",
        (c < kCompanionRows && g_hero[c].set) ? 1u : 0u, (c < kCompanionRows) ? g_hero[c].id : 0u,
        (c < kCompanionRows && g_hero[c].src) ? g_hero[c].src : "(none)",
        (c < kCompanionRows) ? AiKindToken(g_kind[c].saw ? g_kind[c].kind : kAiKindAbsent) : "(none)",
        (c < kCompanionRows && g_gear[c].raw[0]) ? g_gear[c].raw : "(none)",
        (c < kCompanionRows && g_gear[c].src) ? g_gear[c].src : "(none)",
        (c < kCompanionRows && g_level[c].raw[0]) ? g_level[c].raw : "(none)",
        (c < kCompanionRows && g_level[c].src) ? g_level[c].src : "(none)",
        kGearLevelRule, configured, refused, empty, planEmpty, planCount, planAt,
        firstRefusal ? firstRefusal : (planRefusal ? planRefusal : "none"));
}

// ---------------------------------------------------------------------------
// 6. the guards
// ---------------------------------------------------------------------------
enum Guard {
    kGuardDisabled = 0,
    kGuardGameImage,
    kGuardImageSha256,
    kGuardPublishPin,
    kGuardPublishCallBytes,
    kGuardPublishCallTarget,
    kGuardKeyLiteral,
    kGuardInvokeBytes,
    kGuardSiteBytes,
    kGuardResumeBytes,
    kGuardSiteWritable,
    kGuardStubPage,
    kGuardStubReach,
    kGuardStubBuild,
    kGuardPatchTook,
    kGuardReentrant,
    kGuardFormNull,
    kGuardFormUnreadable,
    kGuardMovieNull,
    kGuardInvokeUnset,
    kGuardPanelLayout,
    kGuardPublishCap,
    kGuardRowsEmpty,
    kGuardDupAl,
    kGuardDupMissing,
    // A layer load, scale or position did not answer. Request removal of owned
    // copies and refuse; this guard identifies the failed layer operation.
    kGuardLayerFailed,
    // Refuse a ninth distinct form/movie panel when the ownership ledger is full;
    // this avoids stacking copies without a ledger entry.
    kGuardLedgerFull,
    // An unresolved workspace or configuration path is a named fail-closed
    // condition distinct from the disabled switch.
    kGuardConfigUnresolved,
    // Local row indices do not establish ownership in a formed session. Require
    // a readable zero session count before composing local companion gear.
    kGuardSessionUnreadable,
    kGuardSessionNotZero,
    // An unreadable ai<N>.kind declaration refuses the whole update. Compose
    // nothing and retire owned clips so unidentifiable rows remain engine-owned.
    kGuardKindUnreadable,
    // Keep the ledger bit until both owned layers are confirmed absent by the
    // movie; unconfirmed removal refuses instead of risking stacked copies.
    kGuardRetireUnconfirmed,
    // Refuse missing, corrupt or unsupported ordinal tables before drawing any
    // configured cell; do not guess items when resource identity is unavailable.
    kGuardWargearTable,
    // Refuse a missing, corrupt, unsupported, or inconsistent ordinal-to-cell
    // table; placement depends on agreement with the art table.
    kGuardWargearCellTable,
    // ... and THE CELL THE GATE COULD NOT ESTABLISH.  One configured id that this module cannot place
    // (no settled hero, an ordinal the catalogue does not carry, an ordinal from ANOTHER hero's page,
    // a malformed value, an unreadable level) leaves THAT cell neutral and is counted here with its
    // own name.  The refusal is per CELL and never per row: a row whose third id is unmeasurable still
    // shows its first two, exactly as a real player's row shows the gear it has.
    kGuardWargearCell,
    kGuardNativePublishView,
    kGuardNativeRowUnknown,
    kGuardCount
};
// The publisher-call end and hook site are pinned adjacent addresses; verify
// the real byte windows and targets before applying the hook.
const char* const kGuardNames[kGuardCount] = {
    "disabled", "game_image", "image_sha256", "publish_pin", "publish_call_bytes",
    "publish_call_target", "key_literal", "invoke_bytes", "site_bytes", "resume_bytes",
    "site_writable", "stub_page", "stub_reach", "stub_build", "patch_took",
    "reentrant", "form_null", "form_unreadable", "movie_null", "invoke_unset", "panel_layout",
    "publish_cap", "rows_empty", "dup_al", "dup_missing", "layer_failed", "ledger_full",
    "config_unresolved", "session_count_unreadable", "session_count_not_zero",
    "kind_unreadable", "retire_unconfirmed", "wargear_table", "wargear_cell_table", "wargear_cell",
    "native_publish_view", "native_row_unknown"
};
bool     g_guardLogged[kGuardCount];
unsigned g_guardCounts[kGuardCount];
void     GearRefusalCount(const char* name);   // ... defined below `Refuse`, which it calls

// ---------------------------------------------------------------------------
// 6b. Admit only the checked local session shape.
//
// Read the persistent session count without an engine call or state write.
//
//   proceed  <=>  [ [0x01335030] + 0x1908 + 0x1E0 ]  reads exactly 0
//
// The gate-member half of the family contract is deliberately NOT read here: this handler has no gate
// frame, and that half exists to keep start eligibility ACTING for a lone player who pressed `Start
// Searching` - a shape the session count alone already refuses.
//
// Unreadable or nonlocal session state refuses. This local guard does not
// establish peer interoperability.
const unsigned kManagerGlobal           = 0x01335030u;  // RLink::NetworkManagerInternal*
const unsigned kMatchInternalOffset     = 0x1908u;      // the embedded MatchInternal
const unsigned kSessionTableBaseOffset  = 0x1D8u;
const unsigned kSessionTableCountOffset = 0x1E0u;       // ... == kSessionTableBaseOffset + 8
const unsigned kShapeSessionCount       = 0u;           // the count a LOCAL session reads

enum SessionShape {
    kSessionShapeOk = 0,
    kSessionShapeUnreadable,   // the global, the session object or the count word could not be read
    kSessionShapeNotZero       // ... it was read and is not exactly 0
};

// The test seam: `AigSetSessionForTest` points it at the self-test's own block (the host cannot map
// the engine's global).  The game path never moves it - the module only READS through it.
unsigned g_sessionGlobalVa = kManagerGlobal;
unsigned g_sessionShapeCalls = 0u, g_sessionShapeHeld = 0u;
unsigned g_sessionShapeUnreadable = 0u, g_sessionShapeNotZero = 0u;
unsigned g_sessionShapeZero = 0u;
unsigned g_sessionLastCount = 0u;

int SessionShapeCode() {
    ++g_sessionShapeCalls;
    if (!ReadableRange(g_sessionGlobalVa, 4u)) {
        ++g_sessionShapeUnreadable; ++g_sessionShapeHeld; return kSessionShapeUnreadable;
    }
    const unsigned mgr = *(const unsigned*)(ULONG_PTR)g_sessionGlobalVa;
    if (mgr < 0x00010000u) {
        ++g_sessionShapeUnreadable; ++g_sessionShapeHeld; return kSessionShapeUnreadable;
    }
    const unsigned session = mgr + kMatchInternalOffset;
    if (!ReadableRange(session + kSessionTableBaseOffset, 4u) ||
        !ReadableRange(session + kSessionTableCountOffset, 4u)) {
        ++g_sessionShapeUnreadable; ++g_sessionShapeHeld; return kSessionShapeUnreadable;
    }
    g_sessionLastCount = *(const unsigned*)(ULONG_PTR)(session + kSessionTableCountOffset);
    if (g_sessionLastCount != kShapeSessionCount) {
        ++g_sessionShapeNotZero; ++g_sessionShapeHeld; return kSessionShapeNotZero;
    }
    ++g_sessionShapeZero;
    return kSessionShapeOk;
}

void Refuse(Guard g, const char* detail) {
    if (!g_guardLogged[g]) {
        g_guardLogged[g] = true;
        g_refusals++;
        Log("COMPANION_LOADOUT REFUSED guard=%s detail=\"%s\" (nothing was changed)",
            kGuardNames[g], detail ? detail : "");
    }
    g_guardCounts[g]++;
    // the reason is ALWAYS the last guard that refused, detail or no detail: a refusal without a
    // detail string is still a named refusal, and a reader of the summary must see it.
    g_refuseReason = kGuardNames[g];
}

// ... and section 5d's own refusal counter, which needs `Refuse` and therefore lives here: ONE line per
// distinct NAME per run (a refused cell repeats on every publish, so the log carries the first of each
// and the census on GEAR_SUMMARY), plus the per-name count the summary quotes.
void GearRefusalCount(const char* name) {
    for (unsigned i = 0; i < kGearRefusalNameCount; ++i) {
        if (lstrcmpA(name, kGearRefusalNames[i]) != 0) continue;
        ++g_gearNameCounts[i];
        if (!g_gearNameLogged[i]) {
            g_gearNameLogged[i] = true;
            Refuse(kGuardWargearCell, kGearRefusalNames[i]);
        }
        return;
    }
}

// ---------------------------------------------------------------------------
// 7. THE INVOKE: the engine's own generic form Invoke, called the way the engine calls it
// ---------------------------------------------------------------------------
// The engine's value element is SIXTEEN bytes - the publish site divides the array's byte span by
// 0x10 (`sar eax,4`) and the size wrapper stores its doubles at +8 - so the layout is exactly
// `{ u32 type; u32 pad; union { const char* str; double num; } v; }` with no trailing field.
struct Val {
    unsigned type;
    unsigned pad0;
    union { const char* str; double num; } v;
};

// Consume borrowed Receive_PopulateList values before their destructor. Native
// 490072/76 reads begin/end at site ESP+34/+38; AS2 consumes 17 values per row.
// Portrait[2] and gear[10..16] use native 6878F0: type 4, char* at +8.
// isInvite[6] uses native 461785: type 2, one byte at +8; other bytes are unspecified.
const unsigned kNativeValuesVa = 0x00490072u;
const unsigned char kNativeValuesBytes[8] = { 0x8B, 0x44, 0x24, 0x38, 0x2B, 0x44, 0x24, 0x34 };
const unsigned kNativeValuesPerRow = 17u;
enum NativeRowState { kNativeRowAbsent = 0u, kNativeRowUnknown, kNativeRowActive, kNativeRowClear };
struct NativeRowView {
    unsigned state, typed, empty, invite;
    unsigned badValue;
    const char* refusal;
};
struct NativePublishView {
    unsigned count, rows, cleared;
    NativeRowView row[kRowCount];
    const char* refusal;
};

bool ReadNativePublishView(const void* siteStack, NativePublishView* out) {
    memset(out, 0, sizeof(*out));
    out->refusal = "none";
    const unsigned stack = (unsigned)(ULONG_PTR)siteStack;
    if (sizeof(Val) != 16u || !siteStack || stack > 0xFFFFFFFFu - 0x3Cu ||
        !ReadableRange(stack, 0x3Cu)) {
        out->refusal = "site_stack_unreadable"; return false;
    }
    const unsigned begin = *(const unsigned*)(ULONG_PTR)(stack + 0x34u);
    const unsigned end = *(const unsigned*)(ULONG_PTR)(stack + 0x38u);
    if (end < begin) { out->refusal = "value_span_inverted"; return false; }
    const unsigned span = end - begin;
    if (span > kRowCount * kNativeValuesPerRow * 16u || (span & 15u) != 0u) {
        out->refusal = "value_span_invalid"; return false;
    }
    out->count = span / 16u;
    if (out->count % kNativeValuesPerRow != 0u) {
        out->refusal = "partial_native_row"; return false;
    }
    out->rows = out->count / kNativeValuesPerRow;
    if (span != 0u && (begin == 0u || !ReadableRange(begin, span))) {
        out->refusal = "values_unreadable"; return false;
    }
    // No rows means no native update. Absent/unknown rows never enter a compose or retire path.
    const Val* values = (const Val*)(ULONG_PTR)begin;
    for (unsigned r = 1u; r < out->rows; ++r) {
        NativeRowView& row = out->row[r];
        row.state = kNativeRowUnknown;
        row.refusal = 0;
        const unsigned base = r * kNativeValuesPerRow;
        const Val& isInvite = values[base + 6u];
        const unsigned invite = *((const unsigned char*)&isInvite.v);
        if (isInvite.type == kValBool && invite <= 1u) {
            row.typed |= 1u << 8u; row.invite = invite;
        } else { row.refusal = "isInvite_type_or_value"; row.badValue = base + 6u; }
        for (unsigned t = 0u; t < 8u; ++t) {
            const unsigned index = base + (t == 0u ? 2u : 9u + t);
            const Val& token = values[index];
            if (token.type != kValString) {
                if (!row.refusal) { row.refusal = "token_type"; row.badValue = index; }
                continue;
            }
            row.typed |= 1u << t;
            const unsigned ptr = (unsigned)(ULONG_PTR)token.v.str;
            if (!ptr || !ReadableRange(ptr, 1u)) {
                if (!row.refusal) { row.refusal = "token_unreadable"; row.badValue = index; }
                continue;
            }
            if (*(const unsigned char*)(ULONG_PTR)ptr == 0u) row.empty |= 1u << t;
        }
        if (row.typed != 0x1FFu || row.refusal) continue;
        if (row.invite == 1u && row.empty == 0xFFu) {
            row.state = kNativeRowClear; out->cleared |= 1u << r;
        } else if (row.invite == 0u && row.empty != 0xFFu) {
            row.state = kNativeRowActive;
        } else { row.refusal = "native_row_inconsistent"; row.badValue = base + 6u; }
    }
    return true;
}

// The self-test may supply a fake Invoke, including its result slot. The
// default path calls the engine Invoke.
typedef unsigned char (__cdecl *FakeInvokeFn)(void* form, const char* method, Val* result,
                                              const Val* vals, int count);
FakeInvokeFn g_invokeSeam = 0;
void* g_invoke = 0;                 // the engine Invoke's runtime address

// Invoke uses ECX as receiver, four stack arguments (method name, result slot,
// value array, element count), and ret 0x10. The result slot has a type tag
// at +0 and payload at +8. Address the argument block through a register
// because pushing the four arguments changes ESP.
struct InvokeArgs {
    const char* method;
    Val*        result;
    const Val*  vals;
    int         count;
    void*       form;
};

unsigned char InvokeRaw(void* form, const char* method, Val* result, const Val* vals, int count) {
    if (g_invokeSeam) return g_invokeSeam(form, method, result, vals, count);
    if (!g_invoke) return 0u;
    InvokeArgs a;
    a.method = method;
    a.result = result;
    a.vals = vals;
    a.count = count;
    a.form = form;
    unsigned char al = 0u;
    __asm__ __volatile__ (
        "pushl 12(%[a])\n\t"
        "pushl  8(%[a])\n\t"
        "pushl  4(%[a])\n\t"
        "pushl  0(%[a])\n\t"
        "movl  16(%[a]), %%ecx\n\t"
        "call  *%[fn]\n\t"
        "movb  %%al, %[out]\n\t"
        : [out] "=m"(al)
        : [a] "r"(&a), [fn] "r"(g_invoke)
        : "eax", "ecx", "edx", "memory");
    return al;
}

Val MakeStr(const char* s) {
    Val v;
    v.type = kValString; v.pad0 = 0u; v.v.str = s;
    return v;
}
Val MakeNum(double d) {
    Val v;
    v.type = kValNumber; v.pad0 = 0u; v.v.num = d;
    return v;
}
// THE RESULT SLOT STARTS AS `undefined`, exactly as the engine's own caller initialises it (the
// `mov dword [esp+0x38], ebx` at 0x00460C4B): a movie that writes nothing leaves an answer the
// module reads as UNKNOWN instead of as whatever happened to be on its stack.
Val MakeUndef() {
    Val v;
    v.type = kValUndef; v.pad0 = 0u; v.v.num = 0.0;
    return v;
}

// THE MOVIE'S OWN ANSWER, from the result slot.  The payload sits at +8 for every tag the
// engine's own wrappers use.  A Boolean is `true`/`false`, and this reads the WHOLE 8-byte payload as
// "is anything there at all" rather than one byte or one double: `false` is an all-zero payload under
// EITHER encoding GFx might use for a boolean (a bool byte, or a double `0.0` - the encoding the
// engine's own number values use), and `true` is non-zero under either (a bool `1`, or a double `1.0`,
// whose low bytes are zero but whose top bytes are not).  Reading one byte would call a double `1.0`
// absent and refuse a perfectly good panel - the one way this INFERRED tag could hurt, closed here.
enum MovieAnswer { kAnsUnknown = 0u, kAnsPresent = 1u, kAnsAbsent = 2u };
MovieAnswer MovieAnswerOf(const Val& v) {
    if (v.type != kValBool) return kAnsUnknown;
    const unsigned char* base = (const unsigned char*)&v;
    for (unsigned i = 8u; i < 16u; ++i) if (base[i] != 0u) return kAnsPresent;
    return kAnsAbsent;
}
const char* MovieAnswerName(MovieAnswer a) {
    return (a == kAnsPresent) ? "present" : (a == kAnsAbsent) ? "absent" : "unknown";
}

unsigned char Invoke2(void* form, const char* method, const char* a, const char* b) {
    Val v[2];
    v[0] = MakeStr(a);
    v[1] = MakeStr(b);
    g_calls++;
    return InvokeRaw(form, method, 0, v, 2);
}
unsigned char Invoke3num(void* form, const char* method, const char* a, double x, double y) {
    Val v[3];
    v[0] = MakeStr(a);
    v[1] = MakeNum(x);
    v[2] = MakeNum(y);
    g_calls++;
    return InvokeRaw(form, method, 0, v, 3);
}
// THE EXISTENCE PROBE: ONE string argument - the movie's own handler takes one - and the
// RESULT slot, so the movie's boolean answer comes back instead of being dropped on the floor.  The
// returned byte is the Invoke's dispatch status, which is NOT the answer (see the header, section 2).
unsigned char InvokeAnswer(void* form, const char* method, const char* a, Val* result) {
    Val v[1];
    v[0] = MakeStr(a);
    if (result) *result = MakeUndef();
    g_calls++;
    return InvokeRaw(form, method, result, v, 1);
}
// Receive_DuplicateMovieClip takes source and name strings and returns a
// boolean in the result slot.
unsigned char InvokeAnswer2(void* form, const char* method, const char* a, const char* b,
                            Val* result) {
    Val v[2];
    v[0] = MakeStr(a);
    v[1] = MakeStr(b);
    if (result) *result = MakeUndef();
    g_calls++;
    return InvokeRaw(form, method, result, v, 2);
}

// the target of the Invoke's own `call`, recomputed from the bytes (seam-aware)
unsigned InvokeCallTarget() {
    unsigned v = 0u;
    if (!WindowReadU32(kInvokeCallVa + 1u, &v)) return 0u;
    return kInvokeCallVa + 5u + v;
}

bool InvokePinsOk() {
    if (!WindowMatches(kInvokeVa, kInvokePrologue, sizeof(kInvokePrologue))) {
        Refuse(kGuardInvokeBytes, "the Invoke's prologue");
        return false;
    }
    if (InvokeCallTarget() != kInvokeCallTarget) {
        Refuse(kGuardInvokeBytes, "the Invoke's own call target");
        return false;
    }
    return true;
}

bool PublishPinsOk() {
    if (!WindowMatches(kPreVa, kPreBytes, sizeof(kPreBytes))) {
        Refuse(kGuardPublishPin, "0x0049007A..0x0049008C");
        return false;
    }
    if (!WindowStringEquals(kKeyVa, kKeyText)) {
        Refuse(kGuardKeyLiteral, "0x01096AB0");
        return false;
    }
    if (!WindowMatches(kNativeValuesVa, kNativeValuesBytes, sizeof(kNativeValuesBytes))) {
        Refuse(kGuardPublishPin, "0x00490072..0x00490079 native value-vector loads");
        return false;
    }
    return true;
}

// the composition itself
// THE COPY'S NAME, one per (cell, LAYER).  The seven cells of a row AND the two layers
// of each cell share ONE parent timeline, so a constant name would make fourteen copies collide in
// the same display list; the engine's own duplicates carry their index for the same reason
// (`%s_row%d`, `%s/%s%d`, section 2b).  The layer mark is what makes the frame copy and the glyph
// copy two different clips - which is what lets layer 2 be made LATER (and therefore draw above
// layer 1) and what lets a failed cell remove exactly the copies it made.
void BuildDupName(unsigned cell, unsigned layer, char* out, unsigned cap) {
    if (!out || cap == 0u) return;
    _snprintf(out, cap - 1u, "%s%c%02u", kDupStem, kLayerMark[layer % kLayerCount], cell);
    out[cap - 1u] = '\0';
}

// Duplicate clips are addressed as <row>.<layer-name>, not under the cell.
struct CellPaths {
    char base[192];
    char cellImg[224];
    char inCell[224];
    char dup[kLayerCount][224];
    char dupImg[kLayerCount][256];
    char atRoot[kLayerCount][kDupNameMax];
};

void BuildCellPaths(unsigned row, unsigned cell, CellPaths* p) {
    if (!p) return;
    char tmp[256];
    _snprintf(tmp, sizeof(tmp) - 1u, "%s.%s", kRowPaths[row], kCellNames[cell]);
    tmp[sizeof(tmp) - 1u] = '\0';
    lstrcpynA(p->base, tmp, (int)sizeof(p->base));
    _snprintf(tmp, sizeof(tmp) - 1u, "%s%s", p->base, kImageChild);
    tmp[sizeof(tmp) - 1u] = '\0';
    lstrcpynA(p->cellImg, tmp, (int)sizeof(p->cellImg));
    for (unsigned L = 0; L < kLayerCount; ++L) {
        BuildDupName(cell, L, p->atRoot[L], sizeof(p->atRoot[L]));
        _snprintf(tmp, sizeof(tmp) - 1u, "%s.%s", kRowPaths[row], p->atRoot[L]);
        tmp[sizeof(tmp) - 1u] = '\0';
        lstrcpynA(p->dup[L], tmp, (int)sizeof(p->dup[L]));
        _snprintf(tmp, sizeof(tmp) - 1u, "%s%s", p->dup[L], kImageChild);
        tmp[sizeof(tmp) - 1u] = '\0';
        lstrcpynA(p->dupImg[L], tmp, (int)sizeof(p->dupImg[L]));
    }
    _snprintf(tmp, sizeof(tmp) - 1u, "%s.%s", p->base, p->atRoot[kLayerFrame]);
    tmp[sizeof(tmp) - 1u] = '\0';
    lstrcpynA(p->inCell, tmp, (int)sizeof(p->inCell));
}

// ---------------------------------------------------------------------------
// 9b. THE COMPOSITION LEDGER - the fact this module OWNS
// ---------------------------------------------------------------------------
// The movie dispatch result is not the composed-cell state. The owned ledger
// records which panel and cell layers have actually been composed.
//
// Use the owned panel ledger to decide whether a cell is already composed;
// movie existence probes are observations, not substitutes for ownership.
struct LedgerEntry {
    void*    form;
    void*    movie;
    unsigned mask;      // one bit per (row, cell); the host row's bits can never be set
    // A second ledger plane records layer count per row and cell. Configured item
    // art has one layer; neutral art has two. Retirement removes only layers
    // actually created so the movie can confirm their absence.
    unsigned one;
    unsigned hidden;  // native base cells hidden only after this panel's latest InitPlayer
    unsigned nativeCount, nativeState[kCompanionRows];
    bool nativeSeen;
    // The product tuple whose clips this panel owns, per companion row. Generation alone does
    // not change the art; a saved CUSTOM hero/level/loadout change does.
    LssSessionSlotV1 presentation[kCompanionRows];
    unsigned presentationMask;
    unsigned presentationNativeCellKey[kCompanionRows];
    unsigned presentationNativeCells[kCompanionRows][kWargearCellsMax];
};
LedgerEntry g_ledger[kLedgerMax];
unsigned g_ledgerN = 0u;

unsigned LedgerCellBit(unsigned row, unsigned cell) { return 1u << (row * kCellCount + cell); }

// find-or-create; kLedgerMax means "no room" (the caller refuses by name)
unsigned LedgerFor(void* form, void* movie) {
    for (unsigned i = 0; i < g_ledgerN; ++i)
        if (g_ledger[i].form == form && g_ledger[i].movie == movie) return i;
    if (g_ledgerN >= kLedgerMax) return kLedgerMax;
    g_ledger[g_ledgerN].form = form;
    g_ledger[g_ledgerN].movie = movie;
    g_ledger[g_ledgerN].mask = 0u;
    g_ledger[g_ledgerN].one = 0u;
    g_ledger[g_ledgerN].hidden = 0u;
    g_ledger[g_ledgerN].nativeCount = 0u;
    g_ledger[g_ledgerN].nativeSeen = false;
    g_ledger[g_ledgerN].presentationMask = 0u;
    for (unsigned c = 0u; c < kCompanionRows; ++c)
        g_ledger[g_ledgerN].presentationNativeCellKey[c] = 0u;
    return g_ledgerN++;
}
bool LedgerHas(unsigned panel, unsigned row, unsigned cell) {
    return (g_ledger[panel].mask & LedgerCellBit(row, cell)) != 0u;
}
void LedgerMark(unsigned panel, unsigned row, unsigned cell, unsigned layers) {
    g_ledger[panel].mask |= LedgerCellBit(row, cell);
    if (layers <= 1u) g_ledger[panel].one |= LedgerCellBit(row, cell);
    else              g_ledger[panel].one &= ~LedgerCellBit(row, cell);
}
// ... the number of copies THIS module made for that cell (1 for a configured item's own art, 2 for
// the neutral composition-and-plate pair).
unsigned LedgerLayers(unsigned panel, unsigned row, unsigned cell) {
    return (g_ledger[panel].one & LedgerCellBit(row, cell)) != 0u ? 1u : kLayerCount;
}
// Clear the ledger bit only after the movie confirms removal of every owned
// layer. Otherwise a later publish could stack a copy over a retained one.
void LedgerClear(unsigned panel, unsigned row, unsigned cell) {
    g_ledger[panel].mask &= ~LedgerCellBit(row, cell);
}
// ... and "is there anything of OURS recorded in this row", so the retirement pass costs nothing on
// a row this module never composed into.
bool LedgerRowAny(unsigned panel, unsigned row) {
    for (unsigned c = 0; c < kCellCount; ++c)
        if (LedgerHas(panel, row, c)) return true;
    return false;
}
// A form this module knows, presenting a DIFFERENT movie: a rebuilt panel.  Counted out loud, so a
// case can see it, and composed into (a fresh movie is empty - see the rule above).
bool LedgerFormWithOtherMovie(void* form, void* movie) {
    for (unsigned i = 0; i < g_ledgerN; ++i)
        if (g_ledger[i].form == form && g_ledger[i].movie != movie) return true;
    return false;
}
void LedgerReset() {
    for (unsigned i = 0; i < kLedgerMax; ++i) {
        g_ledger[i].form = 0; g_ledger[i].movie = 0; g_ledger[i].mask = 0u;
        g_ledger[i].hidden = 0u;
        g_ledger[i].presentationMask = 0u;
    }
    g_ledgerN = 0u;
}

// A duplicate whose member has not loaded displays an opaque authored plate.
// On an incomplete composition, request removal of every created copy
// before reporting refusal.
void DropCopy(void* form, const char* dup) {
#ifdef LSS_COMPANION_LOADOUT_MUTATION_NO_CLEANUP
    // MUTATION: a half-composed cell keeps its copies, which is exactly the state the
    // module's own record would then call "as the engine drew it".  The self-test's failed-cell check
    // is what must catch this, by name: "a cell the module could not finish was left covered by its
    // own copy".
    (void)form; (void)dup;
#else
    if (!dup || !dup[0]) return;
    InvokeAnswer(form, kFnRemove, dup, 0);
    g_dropped++;
#endif
}

// Each layer copy uses its caller-supplied per-cell instance name.
unsigned MakeLayerCopy(void* form, const char* base, const char* atRoot, unsigned* madeOut,
                       unsigned char* dupAlOut, MovieAnswer* dupSaidOut) {
    if (madeOut) *madeOut = 0u;
    Val dupSay;
    const unsigned char dupAl = InvokeAnswer2(form, kFnDuplicate, base, atRoot, &dupSay);
    if (dupAlOut) *dupAlOut = dupAl;
    // THE HANDLER'S OWN BOOLEAN IS READ FIRST, COUNTED, AND NEVER OBEYED (the tag is INFERRED -
    // header, section 5): a `false` is worth seeing even - especially - when the call's status was 0.
    const MovieAnswer dupSaid = MovieAnswerOf(dupSay);
    if (dupSaidOut) *dupSaidOut = dupSaid;
    if (dupSaid == kAnsAbsent) g_dupSaidNo++;
    if (dupAl == 0u) {
        g_missing++;
        Refuse(kGuardDupAl, base);
        return 0u;
    }
    if (madeOut) *madeOut = 1u;
    return 1u;
}

// ... AND PROVEN TO BE WHERE THE ENGINE PUTS IT.  `dup_missing` FIRES ON THE MOVIE'S OWN ANSWER, at
// the MEASURED address: the address is `<row>.<name>` because that is where GFx's
// `duplicateMovieClip` puts the copy (section 2b); a FALSE here means the copy really is not there -
// or the movie stopped answering the handler (status 0) - and nothing else is done for that cell.
unsigned ConfirmLayerCopy(void* form, unsigned layer, const char* base, const char* dup,
                          MovieAnswer inCellThere, MovieAnswer atRootThere, const char* inCell,
                          const char* atRoot, unsigned char* existsAlOut) {
    Val after;
    const unsigned char existsAl = InvokeAnswer(form, kFnExists, dup, &after);
    const MovieAnswer exists = MovieAnswerOf(after);
    if (existsAlOut) *existsAlOut = existsAl;
    if (existsAl == 0u || exists == kAnsAbsent) {
        if (!g_guardLogged[kGuardDupMissing] || inCellThere == kAnsPresent ||
            atRootThere == kAnsPresent)
            Log("COMPANION_LOADOUT DUP_LOCATION layer=%s base=\"%s\" dup=\"%s\" in_cell=\"%s\" "
                "in_cell_ans=%s at_root=\"%s\" at_root_ans=%s exists_al=%u exists_ans=%s "
                "(the duplicate call was made and its own copy was not found at the engine's own "
                "address; nothing was changed)",
                kLayerNames[layer], base, dup, inCell, MovieAnswerName(inCellThere), atRoot,
                MovieAnswerName(atRootThere), (unsigned)existsAl, MovieAnswerName(exists));
        g_missing++;
        Refuse(kGuardDupMissing, dup);
        return 0u;
    }
    return 1u;
}

unsigned ComposeCell(void* form, unsigned panel, unsigned row, unsigned cell) {
    CellPaths P;
    BuildCellPaths(row, cell, &P);
    const char* cellBase = P.base;
    const char* cellImg = P.cellImg;
    const char* const dupOf[kLayerCount] = { P.dup[kLayerFrame], P.dup[kLayerGlyph] };
    const char* const dupImgOf[kLayerCount] = { P.dupImg[kLayerFrame], P.dupImg[kLayerGlyph] };
    const char* const frameDup = dupOf[kLayerFrame];
    const char* const glyphDup = dupOf[kLayerGlyph];
    // ---- Configured cell: resolve and validate before invoking the movie.
    GearCell gear;
    GearPlanCell(row, cell, &gear);
#ifdef LSS_COMPANION_LOADOUT_MUTATION_GEAR_PLATE_OVER_ITEM
    // Mutation fixture checks that neutral layers do not cover configured item art.
    const unsigned layerCount = kLayerCount;
#else
    const unsigned layerCount = gear.draw ? 1u : kLayerCount;
#endif
    if (gear.draw) {
        ++g_gearCells;
    } else if (gear.refusal) {
        ++g_gearRefused;
        g_gearLastRefusal = gear.refusal;
        GearRefusalCount(gear.refusal);
    } else if (gear.empty) {
        const unsigned c = CompanionOfRow(row);
        if (g_productSessionRequired != 0u && c < kCompanionRows &&
            g_productNativeCells[c].required &&
            g_productNativeCells[c].valid) {
            // Stock InitPlayer has just assigned base._visible from this publish's token.
            // Hide only the native-view-proven CUSTOM hole. The next stock InitPlayer
            // restores its own exact visibility before this hook, including RANDOM/OPEN.
            Val exists;
            const unsigned char existsAl = InvokeAnswer(form, kFnExists, cellBase, &exists);
            if (existsAl == 0u || MovieAnswerOf(exists) == kAnsAbsent) {
                Refuse(kGuardLayerFailed, "custom_empty_base_missing");
                return 0u;
            }
            Val args[2];
            args[0] = MakeStr(cellBase);
            args[1] = MakeNum(0.0);
            ++g_calls;
            if (InvokeRaw(form, "Receive_SetVisible", 0, args, 2u) == 0u) {
                Refuse(kGuardLayerFailed, "custom_empty_visibility_failed");
                return 0u;
            }
            g_ledger[panel].hidden |= LedgerCellBit(row, cell);
            ++g_gearEmpty;
            return 0u;
        }
        // ---- Consumed empty cell: leave the native cell untouched.
        ++g_gearEmpty;
        return 0u;
    }
    // On repeated panel publishes, skip cells already recorded in this module's
    // ledger without invoking the movie again.
#ifdef LSS_COMPANION_LOADOUT_MUTATION_SEAM_DUP_ALWAYS
    // Mutation fixture checks that the ledger prevents repeated composition.
#else
    if (LedgerHas(panel, row, cell)) {
        g_already++;
        return 0u;
    }
#endif
#ifdef LSS_COMPANION_LOADOUT_MUTATION_DUP_IN_CELL
    // Mutation fixture checks the frame copy is addressed from the cell parent,
    // where the movie attaches it, rather than from inside the cell.
    {
        char mutated[256];
        lstrcpynA(mutated, P.inCell, (int)sizeof(mutated));
        lstrcpynA(P.dup[kLayerFrame], mutated, (int)sizeof(P.dup[kLayerFrame]));
        _snprintf(P.dupImg[kLayerFrame], sizeof(P.dupImg[kLayerFrame]) - 1u, "%s%s",
                  P.dup[kLayerFrame], kImageChild);
        P.dupImg[kLayerFrame][sizeof(P.dupImg[kLayerFrame]) - 1u] = '\0';
    }
#endif
    // THE LAYER ORDER: LAYER 1 IS THE FRAME, LAYER 2 THE PLATE.  A copied clip lands at the
    // ROW's next highest depth (`source_mc._parent.getNextHighestDepth()`, section 2b), so the copy
    // made SECOND draws ABOVE the one made first - and the neutral plate is opaque and must cover the
    // frame's glowing interior, or the glyph would be unreadable on it.
#ifdef LSS_COMPANION_LOADOUT_MUTATION_LAYER_ORDER
    // MUTATION: the PLATE is made first, so the FRAME takes the higher depth and is drawn
    // over it - the "?" is then covered by the frame's own interior.  The self-test's layer-order
    // check is what must catch this, by name.
    const unsigned order[kLayerCount] = { kLayerGlyph, kLayerFrame };
#else
    const unsigned order[kLayerCount] = { kLayerFrame, kLayerGlyph };
#endif

    // Movie probes report observations; the owned ledger decides whether to skip.
    Val answer;
    const unsigned char presentAl = InvokeAnswer(form, kFnExists, P.dup[kLayerFrame], &answer);
    const MovieAnswer says = MovieAnswerOf(answer);
    if (presentAl != 0u) g_probeIgnored++;
    if (says == kAnsPresent) g_probePresent++;
    else if (says == kAnsUnknown) g_probeUnknown++;
#ifdef LSS_COMPANION_LOADOUT_MUTATION_LEDGER_TRUSTS_PROBE
    // Mutation fixture checks that Invoke dispatch status cannot replace the
    // ledger when deciding whether a cell was composed.
    if (presentAl != 0u) {
        g_already++;
        return 0u;
    }
#endif

    // ---- THE TWO LAYERS, IN THE ORDER THAT DECIDES WHICH ONE DRAWS ON TOP -------------
    // The first block is the FRAME (a clip this module owns, loaded at the CELL'S OWN geometry - no
    // size, no position - so its painted border lands on the cell's edge exactly as a real item
    // icon's does), the second is the neutral PLATE (loaded first and only then sized to the frame's
    // interior and placed at its origin, because `_width`/`_height` scale the clip's CURRENT content
    // and a member loaded afterwards inherits that scale).
    unsigned char dupAlOf[kLayerCount] = { 0u, 0u };
    MovieAnswer dupSaidOf[kLayerCount] = { kAnsUnknown, kAnsUnknown };
    unsigned madeOf[kLayerCount] = { 0u, 0u };
    MovieAnswer inCellThere = kAnsUnknown, atRootThere = kAnsUnknown;
    unsigned char frameAl = 1u, glyphAl = 1u, scaleAl = 1u, posAl = 1u;
    // ... AND THE PLATE IS SIMPLY NOT DRAWN FOR A CONFIGURED CELL: `layerCount` is 1 there, so the
    // loop below runs the frame layer only - the copy, its two counterfactual probes, the movie's own
    // confirmation and one load - and `glyph=` on the CELL line says so (`none`) instead of claiming a
    // plate that does not exist.
    for (unsigned i = 0; i < layerCount; ++i) {
        const unsigned L = order[i];
        // THE COPY IS MADE WITH THE CALLER'S OWN NAME: the AS hands the second argument
        // straight to `duplicateMovieClip`, so it - not a path, not something the movie invents - is
        // what the copy is called in the row's timeline.  The handler's own boolean is read out of the
        // result slot and counted, never obeyed (the tag is INFERRED - header, section 5).
        if (!MakeLayerCopy(form, cellBase, P.atRoot[L], &madeOf[L], &dupAlOf[L], &dupSaidOf[L])) {
            for (unsigned j = 0; j < kLayerCount; ++j)
                if (madeOf[j]) DropCopy(form, dupOf[j]);
            g_lastAl[L == kLayerFrame ? 0 : 2] = (int)dupAlOf[L];
            return 0u;
        }
        g_lastAl[L == kLayerFrame ? 0 : 2] = (int)dupAlOf[L];
        if (L == kLayerFrame) {
            // Count alternative cell/root probe results without treating them as the
            // row-scoped duplicate address.
            Val inCellSay, atRootSay;
            InvokeAnswer(form, kFnExists, P.inCell, &inCellSay);
            InvokeAnswer(form, kFnExists, P.atRoot[kLayerFrame], &atRootSay);
            inCellThere = MovieAnswerOf(inCellSay);
            atRootThere = MovieAnswerOf(atRootSay);
            if (inCellThere == kAnsPresent) g_dupInCell++;
            if (atRootThere == kAnsPresent) g_dupAtRoot++;
        }
        // `dup_missing` FIRES ON THE MOVIE'S OWN ANSWER, at the MEASURED address: the copy is
        // a SIBLING of the cell in the ROW (`source_mc._parent`, section 2b), so a FALSE here means
        // the copy really is not there - or the movie stopped answering - and the cell is abandoned.
        if (!ConfirmLayerCopy(form, L, cellBase, dupOf[L], inCellThere, atRootThere, P.inCell,
                              P.atRoot[L], 0)) {
            for (unsigned j = 0; j < kLayerCount; ++j)
                if (madeOf[j]) DropCopy(form, dupOf[j]);
            return 0u;
        }
        // Load the frame into its own copy, then load, scale and position the glyph
        // in a later copy so its depth is above the frame.
        const char* target = dupImgOf[L];
        const char* token = gear.draw ? gear.token : ((L == kLayerFrame) ? kFrameToken : kGlyphToken);
        if (L == kLayerFrame) {
#ifdef LSS_COMPANION_LOADOUT_MUTATION_FRAME_IN_CELL
            // Mutation fixture checks that the frame uses its own copy; the engine
            // reloads and overwrites the cell image on publish.
            target = cellImg;
#endif
        }
        const unsigned char loadAl = Invoke2(form, kFnLoadMovie, target, token);
        if (L == kLayerFrame) { frameAl = loadAl; g_lastAl[1] = (int)frameAl; }
        else { glyphAl = loadAl; g_lastAl[3] = (int)glyphAl; }
        if (loadAl == 0u) {
            for (unsigned j = 0; j < kLayerCount; ++j)
                if (madeOf[j]) DropCopy(form, dupOf[j]);
            Refuse(kGuardLayerFailed, (L == kLayerFrame) ? "frame_load" : "glyph_load");
            return 0u;
        }
        if (L == kLayerGlyph) {
            // Scale the glyph by desired size / member width. A size call against
            // asynchronous pre-load content cannot guarantee the final geometry.
            const double plateScale = (double)g_size / kGlyphMemberUnits;
#ifdef LSS_COMPANION_LOADOUT_MUTATION_SIZE_INSTEAD_OF_SCALE
            // Mutation fixture checks the intended geometry without a size call that
            // produces an oversized plate.
            (void)plateScale;               // this branch draws with `_width`, not with the scale
            scaleAl = Invoke3num(form, kFnSize, target, (double)g_size, (double)g_size);
#elif defined(LSS_COMPANION_LOADOUT_MUTATION_SCALE_ON_COPY)
            // MUTATION: the scale set on the COPY instead of the copy's `image` sprite, so the
            // clip that holds the member keeps scale 1 and the plate is drawn at the member's own 140
            // units - the same named check catches it, and the address it names is the layer's own.
            scaleAl = Invoke3num(form, kFnScale, dupOf[L], plateScale, plateScale);
#elif defined(LSS_COMPANION_LOADOUT_MUTATION_SCALE_BY_CELL)
            // Mutation: use the cell's 84 units instead of the plate member's 140;
            // the scale check must detect the incorrectly sized plate.
            (void)plateScale;               // this branch divides by the cell instead
            const double plateScaleByCell = (double)kCellUnits;
            scaleAl = Invoke3num(form, kFnScale, target, (double)g_size / plateScaleByCell,
                                 (double)g_size / plateScaleByCell);
#else
            scaleAl = Invoke3num(form, kFnScale, target, plateScale, plateScale);
#endif
            g_lastAl[4] = (int)scaleAl;
            if (scaleAl == 0u) {
                for (unsigned j = 0; j < kLayerCount; ++j)
                    if (madeOf[j]) DropCopy(form, dupOf[j]);
                Refuse(kGuardLayerFailed, "glyph_scale");
                return 0u;
            }
            posAl = Invoke3num(form, kFnPosition, target, (double)g_inset, (double)g_inset);
            g_lastAl[5] = (int)posAl;
            if (posAl == 0u) {
                for (unsigned j = 0; j < kLayerCount; ++j)
                    if (madeOf[j]) DropCopy(form, dupOf[j]);
                Refuse(kGuardLayerFailed, "glyph_position");
                return 0u;
            }
        }
#ifdef LSS_COMPANION_LOADOUT_MUTATION_FRAME_SIZED_TO_GLYPH
        // MUTATION: the frame is sized and placed like the plate, so its painted border lands
        // 6 units inside the cell instead of on the cell's edge and the classifier's ring reads no
        // grey at all.  The self-test's frame-geometry check is what must catch this, by name.
        if (L == kLayerFrame) {
            Invoke3num(form, kFnSize, target, (double)g_size, (double)g_size);
            Invoke3num(form, kFnPosition, target, (double)g_inset, (double)g_inset);
        }
#endif
    }
    LedgerMark(panel, row, cell, layerCount);   // ONLY a fully composed cell is remembered
    g_cells++;
    Log("COMPANION_LOADOUT CELL n=%u row=%u cell=%u layout=0x%08X base=\"%s\" cell_img=\"%s\" "
        "frame_dup=\"%s\" glyph_dup=\"%s\" probe_al=%u probe_ans=%s frame_dup_al=%u "
        "frame_dup_ans=%s in_cell=%s at_root=%s frame_al=%u glyph_dup_al=%u glyph_dup_ans=%s "
        "glyph_al=%u scale_al=%u pos_al=%u order=%s,%s gear=%s ordinal=%u page=%u token=\"%s\" "
        "(both layers are drawn in clips THIS module OWNS - `cell_img` is the clip the engine's own "
        "InitPlayer refills on every publish and this module does NOT write it; the frame is drawn at "
        "the CELL's own geometry, the plate is loaded, then SCALED to size/140 and placed - never "
        "SIZED, because `_width` measures the content the clip held before the asynchronous member "
        "arrived; a CONFIGURED cell is ONE layer - the item's own framed art, no plate - and its "
        "token is the engine's own `img://` + the measured art of the configured ordinal)",
        g_cells, row, cell, g_base, cellBase, cellImg, frameDup, glyphDup, (unsigned)presentAl,
        MovieAnswerName(says), (unsigned)dupAlOf[kLayerFrame], MovieAnswerName(dupSaidOf[kLayerFrame]),
        MovieAnswerName(inCellThere), MovieAnswerName(atRootThere), (unsigned)frameAl,
        (unsigned)dupAlOf[kLayerGlyph], MovieAnswerName(dupSaidOf[kLayerGlyph]), (unsigned)glyphAl,
        (unsigned)scaleAl, (unsigned)posAl, kLayerNames[order[0]],
        (layerCount > 1u) ? kLayerNames[order[1]] : "none",
        gear.draw ? "configured" : "neutral", gear.ordinal, gear.page,
        gear.draw ? gear.token : "(none)");
    return 1u;
}

// ===========================================================================
// 9c. Row pass: one ownership decision per tracked row
// ===========================================================================
// Retire owned clips when a row ceases to be a companion. Clear its ledger
// entry only after the movie confirms both layers are absent.
//
// THE THREE STATES OF A TRACKED ROW, each with its own action:
//   OURS        compose the cells that have no ledger bit (a cell that HAS one is skipped: one copy,
//               never two, on any number of publishes);
//   NOT OURS    compose NOTHING and REMOVE both layers of every cell this module recorded there,
//               confirming each removal with the movie's own answer before the bit is cleared;
//   UNREADABLE  the same as NOT OURS, for the WHOLE update (lobby party presentation refuses it whole - see
//               `KindBlocked`), which is why `allow` is a property of the pass and not of a row.
unsigned RetireCell(void* form, unsigned panel, unsigned row, unsigned cell) {
#ifdef LSS_COMPANION_LOADOUT_MUTATION_NO_RETIRE
    // Mutation fixture checks that clips are retired when a row ceases to be owned.
    (void)form; (void)panel; (void)row; (void)cell;
    return 0u;
#else
    CellPaths P;
    BuildCellPaths(row, cell, &P);
    const char* const dupOf[kLayerCount] = { P.dup[kLayerFrame], P.dup[kLayerGlyph] };
    // EXACTLY THE COPIES THIS MODULE MADE (section 5d): a configured cell was composed as ONE layer,
    // so asking the movie to confirm the removal of a second copy that never existed would refuse
    // `retire_unconfirmed` for a cell that is already clean - and the ledger bit would stay set.
    const unsigned layers = LedgerLayers(panel, row, cell);
    unsigned gone = 0u, unconfirmed = 0u;
    for (unsigned L = 0; L < layers; ++L) {
        // Remove each owned layer at its row-scoped movie address.
        InvokeAnswer(form, kFnRemove, dupOf[L], 0);
        g_dropped++;
        // Confirm absence through the movie result slot, not the dispatch status.
        Val after;
        const unsigned char exAl = InvokeAnswer(form, kFnExists, dupOf[L], &after);
        if (exAl == 0u || MovieAnswerOf(after) != kAnsAbsent) unconfirmed++;
        else gone++;
    }
#ifdef LSS_COMPANION_LOADOUT_MUTATION_RETIRE_CLEARS_UNCONFIRMED
    // Mutation fixture checks that unconfirmed removal retains the ledger bit.
    LedgerClear(panel, row, cell);
    g_retired++;
    return 1u;
#endif
    if (gone == layers && unconfirmed == 0u) {
        LedgerClear(panel, row, cell);      // ONLY a removal the movie confirmed gives the bit back
        g_retired++;
        Log("COMPANION_LOADOUT RETIRED n=%u row=%u cell=%u layers=%u dup_frame=\"%s\" dup_glyph=\"%s\" "
            "confirmed=1 (EVERY recorded copy of this cell was "
            "removed with the movie's own Receive_RemoveMovieClip and the movie's own answer confirmed "
            "each one, so the cell is exactly what the engine drew - and the ledger bit is given back, "
            "so the cell can be composed again when needed; a CONFIGURED cell was composed as ONE "
            "layer, so exactly one copy is asked about - section 5d)",
            g_retired, row, cell, layers, dupOf[kLayerFrame],
            (layers > 1u) ? dupOf[kLayerGlyph] : "(none)");
        return 1u;
    }
    g_retireRefused++;
    Refuse(kGuardRetireUnconfirmed, dupOf[kLayerFrame]);
    return 0u;
#endif
}

bool ProductRowHasConfiguredGear(const LssSessionSlotV1& slot) {
    const unsigned fields = LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR;
    return slot.kind == LSS_SLOT_AI_CUSTOM && (slot.fields & fields) == fields &&
           slot.gear_count != 0u;
}

bool SameProductRowPresentation(const LssSessionSlotV1& a, const LssSessionSlotV1& b) {
    const bool aConfigured = ProductRowHasConfiguredGear(a);
    const bool bConfigured = ProductRowHasConfiguredGear(b);
    // RANDOM and incomplete/empty CUSTOM tuples all use the same neutral clips. Keep the
    // existing copies when a generation/kind change leaves that presentation unchanged.
    if (!aConfigured && !bConfigured) return true;
    if (aConfigured != bConfigured || a.level != b.level ||
        lstrcmpiA(a.hero, b.hero) != 0 || a.gear_count != b.gear_count) return false;
    for (unsigned i = 0u; i < a.gear_count; ++i)
        if (a.gear[i] != b.gear[i]) return false;
    return true;
}

bool RefreshProductRowPresentation(void* form, unsigned panel, unsigned row) {
    if (g_productSessionRequired == 0u) return true;
    const unsigned c = CompanionOfRow(row);
    if (!g_productSessionStateGood || c >= kCompanionRows) return false;
    LedgerEntry& entry = g_ledger[panel];
    const LssSessionSlotV1& next = g_productSessionState.slots[c];
    const unsigned bit = 1u << c;
    const bool havePrevious = (entry.presentationMask & bit) != 0u;
    bool same = havePrevious && SameProductRowPresentation(entry.presentation[c], next) &&
        entry.presentationNativeCellKey[c] == g_productNativeCells[c].key;
    if (same && g_productNativeCells[c].required && g_productNativeCells[c].valid)
        for (unsigned k = 0u; k < next.gear_count; ++k)
            if (entry.presentationNativeCells[c][k] != g_productNativeCells[c].cells[k]) same = false;
    if (!same) {
        const unsigned retired0 = g_retired;
        for (unsigned cell = 0u; cell < kCellCount; ++cell)
            if (LedgerHas(panel, row, cell)) RetireCell(form, panel, row, cell);
        // A failed removal keeps its old ledger bit and tuple. Retry only the remaining old
        // copies on a later publish; never stack a new composition over an unconfirmed one.
        if (LedgerRowAny(panel, row)) return false;
        if (havePrevious)
            Log("COMPANION_LOADOUT ROW_REFRESH row=%u generation=%u retired=%u level=%u gear_count=%u "
                "reason=product_presentation_changed", row, g_productSessionGeneration,
                g_retired - retired0, next.level, next.gear_count);
    }
    entry.presentation[c] = next;
    entry.presentationNativeCellKey[c] = g_productNativeCells[c].key;
    for (unsigned k = 0u; k < kWargearCellsMax; ++k)
        entry.presentationNativeCells[c][k] = g_productNativeCells[c].cells[k];
    entry.presentationMask |= bit;
    return true;
}

// THE PASS ITSELF.  `allow` is false when a declaration nobody can read stops the whole update;
// `blockedBy` names the companion whose declaration it was, for the record.
struct RowPass {
    unsigned composed, retired, retireRefused, notOurs;
    bool     allow;
};
RowPass RowPassRun(void* form, unsigned panel, const NativePublishView& native, bool composeAllowed) {
    RowPass out;
    out.composed = 0u; out.retired = 0u; out.retireRefused = 0u; out.notOurs = 0u;
    // THE PER-PUBLISH ACCOUNTING IS A DELTA of the module's own totals: `RetireCell` is the ONE
    // writer of both totals (it is also the one that logs each retired cell), so a publish's numbers
    // and the run's numbers can never be two different counts of the same act.
    const unsigned retired0 = g_retired, refused0 = g_retireRefused;
    // Every actual entry follows stock Receive_PopulateList/InitPlayer. Its own
    // wargearFileNames restored each base cell's native _visible value already;
    // release only our previous visibility marks, never force OPEN cells visible.
    unsigned nativeResetMask = 0u;
    for (unsigned r = 0u; r < native.rows; ++r)
        nativeResetMask |= ((1u << kCellCount) - 1u) << (r * kCellCount);
    if ((g_ledger[panel].hidden & nativeResetMask) != 0u)
        Log("COMPANION_LOADOUT NATIVE_VISIBILITY_RESTORED panel=%u mask=0x%08X authority=stock_InitPlayer",
            panel, g_ledger[panel].hidden & nativeResetMask);
    g_ledger[panel].hidden &= ~nativeResetMask;
    RefreshProductNativeCellViews();
    unsigned blockedBy = 0u;
    out.allow = !KindBlocked(&blockedBy);
    if (!out.allow) {
        char detail[192];
        _snprintf(detail, sizeof(detail) - 1u, "%s=\"%s\" %s (lobby party presentation refuses the whole update for "
                  "this slot and writes nothing, so nothing of ours may stay in any row)",
                  kKindKeys[blockedBy], g_kind[blockedBy].raw[0] ? g_kind[blockedBy].raw : "",
                  g_kind[blockedBy].src);
        detail[sizeof(detail) - 1u] = '\0';
        Refuse(kGuardKindUnreadable, detail);
    }
    for (unsigned r = 0; r < kRowCount; ++r) {
        if (r == kHostRow) continue;                 // the host's own row is NEVER composed
        const unsigned nativeState = native.row[r].state;
        if (nativeState == kNativeRowAbsent || nativeState == kNativeRowUnknown) continue;
        // THE CONFIGURED CELLS' OWN RECORD (section 5d), once per CHANGE: the plan is a summary of the
        // SAME per-cell gate the composition takes, so the row line and the CELL lines agree by
        // construction.  It is evaluated for every tracked row - including one that is not ours, where
        // it reports the reason (kind not AI_CUSTOM) that nothing configured is drawn.
        if (nativeState == kNativeRowActive) GearRowReport(r);
        const unsigned owner = RowOwnerOf(r);
        if (out.allow && g_rowsWanted[r] && owner == kRowOwnerOurs &&
            nativeState == kNativeRowActive) {
            if (!composeAllowed) continue;  // a clear in another row never bypasses the compose cap
            if (!RefreshProductRowPresentation(form, panel, r)) continue;
            const unsigned companion = CompanionOfRow(r);
            if (companion < kCompanionRows && g_productNativeCells[companion].required &&
                !g_productNativeCells[companion].valid) continue;
            if (companion < kCompanionRows && g_productNativeCells[companion].required) {
                GearRowPlan nativePlan;
                GearPlanRow(r, &nativePlan);
                if (nativePlan.refusal) continue;
            }
            for (unsigned c = 0; c < kCellCount; ++c) out.composed += ComposeCell(form, panel, r, c);
            continue;
        }
        // THE ROW IS NOT OURS (or the update is stopped, or `rows=` does not want it): NOTHING of
        // ours may stay in it.  A row this module never composed into costs one ledger test.
        out.notOurs += kCellCount;
        if (!LedgerRowAny(panel, r)) continue;
        for (unsigned c = 0; c < kCellCount; ++c) {
            if (!LedgerHas(panel, r, c)) continue;
            RetireCell(form, panel, r, c);
        }
    }
    out.retired = g_retired - retired0;
    out.retireRefused = g_retireRefused - refused0;
    return out;
}

// ---------------------------------------------------------------------------
// 8. the handler (called from the stub, in the engine's own frame)
// ---------------------------------------------------------------------------
struct SiteFrame { unsigned edi, esi, ebp, esp, ebx, edx, ecx, eax; };

extern "C" void AigOnPublish(void* form, const void* siteStack) {
    g_hits++;
    if (g_enable != 1u) { Refuse(kGuardDisabled, "handler"); return; }
    if (g_inHandler) { g_reentrancy++; Refuse(kGuardReentrant, ""); return; }
    g_inHandler = true;

    // THE SEARCH-ON STAND-DOWN (section 6b), BEFORE ANYTHING IS CALLED.  In a session the engine
    // formed itself, `rows=1,2` are other players' rows - the movie must not be touched for them at
    // all, so this is evaluated before the form is even dereferenced.
    {
        const int shape = SessionShapeCode();
        if (shape == kSessionShapeUnreadable) {
            g_inHandler = false;
            Refuse(kGuardSessionUnreadable, "the engine's session table could not be read");
            return;
        }
        if (shape == kSessionShapeNotZero) {
            g_inHandler = false;
            Refuse(kGuardSessionNotZero, "the engine formed the session itself: the rows are not ours");
            return;
        }
    }

    if (form == 0) { g_inHandler = false; Refuse(kGuardFormNull, ""); return; }
    if (!ReadableRange((unsigned)(ULONG_PTR)form, 0x2Cu)) {
        g_inHandler = false;
        Refuse(kGuardFormUnreadable, "the receiver is not readable");
        return;
    }
    const unsigned movie = *(const unsigned*)((const unsigned char*)form + 0x28u);
    if (movie == 0u) {
        g_inHandler = false;
        Refuse(kGuardMovieNull, "the engine's own Invoke dereferences form+0x28");
        return;
    }
    // the engine Invoke must be resolvable - or the self-test's fake must stand in for it
    if (!g_invoke && !g_invokeSeam) { g_inHandler = false; Refuse(kGuardInvokeUnset, ""); return; }
    if (!PublishPinsOk()) { g_inHandler = false; return; }
    NativePublishView native;
    if (!ReadNativePublishView(siteStack, &native)) {
        g_inHandler = false; Refuse(kGuardNativePublishView, native.refusal); return;
    }
    for (unsigned r = 1u; r < native.rows; ++r) {
        if (native.row[r].state != kNativeRowUnknown) continue;
        char detail[128];
        _snprintf(detail, sizeof(detail) - 1u, "row=%u value=%u reason=%s typed=0x%03X empty=0x%02X",
                  r, native.row[r].badValue, native.row[r].refusal,
                  native.row[r].typed, native.row[r].empty);
        detail[sizeof(detail) - 1u] = '\0';
        Refuse(kGuardNativeRowUnknown, detail);
    }
    const bool productSession = g_productSessionRequired != 0u;
    const bool productSessionFresh = RefreshProductSessionSelection();
    unsigned wanted = 0u;
    for (unsigned r = 0; r < kRowCount; ++r) if (r != kHostRow && g_rowsWanted[r]) wanted++;
    const bool composeAllowed = g_composed < g_cap;
    if (!composeAllowed && native.cleared == 0u && !(productSession && wanted == 0u)) {
        g_inHandler = false;
        Refuse(kGuardPublishCap, "the configured maximum of composed publishes is reached");
        return;
    }

    // THE PANEL'S OWN RECORD, TAKEN BEFORE ANYTHING IS CALLED.  This is what decides, for
    // every cell of this publish, whether the module has already composed it - and a panel the
    // module cannot remember is refused by name rather than forgotten (forgetting one is exactly how
    // a second copy would get stacked on the next republish).
    const unsigned panel = LedgerFor((void*)(ULONG_PTR)form, (void*)(ULONG_PTR)movie);
    if (panel >= kLedgerMax) {
        g_inHandler = false;
        Refuse(kGuardLedgerFull, "no room to remember another panel");
        return;
    }
    if (LedgerFormWithOtherMovie((void*)(ULONG_PTR)form, (void*)(ULONG_PTR)movie)) g_movieChanged++;

    bool hasOwnedRows = false;
    if (productSession && wanted == 0u) {
        for (unsigned r = 0; r < kRowCount; ++r)
            if (r != kHostRow && LedgerRowAny(panel, r)) { hasOwnedRows = true; break; }
        if (!hasOwnedRows) {
            g_inHandler = false;
            Refuse(kGuardRowsEmpty, "product session has no AI rows and no recorded cells to retire");
            return;
        }
    } else if (wanted == 0u) {
        g_inHandler = false;
        Refuse(kGuardRowsEmpty, "rows=");
        return;
    }

    g_publishes++;
    // Validate the first target cell's native movie layout before invoking any
    // composition operations.
    char probe[256];
    const char* firstRow = 0;
    for (unsigned r = 0; r < kRowCount; ++r)
        if (r != kHostRow && g_rowsWanted[r]) { firstRow = kRowPaths[r]; break; }
    if (!firstRow && productSession) {
        for (unsigned r = 0; r < kRowCount; ++r)
            if (r != kHostRow && LedgerRowAny(panel, r)) { firstRow = kRowPaths[r]; break; }
    }
    if (!firstRow) {
        g_inHandler = false;
        Refuse(kGuardRowsEmpty, "no product AI rows or recorded rows");
        return;
    }
    _snprintf(probe, sizeof(probe) - 1u, "%s.%s%s", firstRow, kCellNames[0], kImageChild);
    probe[sizeof(probe) - 1u] = '\0';
    Val layout;
    const unsigned char layoutAl = InvokeAnswer(form, kFnExists, probe, &layout);
    const MovieAnswer layoutSays = MovieAnswerOf(layout);
    Log("COMPANION_LOADOUT PUBLISH n=%u form=0x%08X movie=0x%08X probe=\"%s\" layout_al=%u layout_ans=%s "
        "panel=%u rows=%u cells_per_row=%u inset=%u size=%u", g_publishes,
        (unsigned)(ULONG_PTR)form, movie, probe, (unsigned)layoutAl, MovieAnswerName(layoutSays),
        panel, wanted, kCellCount, g_inset, g_size);
    if (layoutAl == 0u || layoutSays == kAnsAbsent) {
        g_inHandler = false;
        Refuse(kGuardPanelLayout, probe);
        return;
    }
    // Refresh defaults and apply the current frozen provider snapshot.
    StoreKindLoad(false);
    if (productSession && productSessionFresh) ApplyProductSessionOverlay();
    const unsigned ignoredBefore = g_probeIgnored;
    const unsigned presentBefore = g_probePresent;
    // ... and the per-row decision is logged WHEN IT CHANGES, so a case reads the re-examination out
    // of the record: `owner=not_ours prev=ours` on the publish the slot stopped being an AI row, and
    // `owner=ours prev=not_ours` on the one it became one again.
    for (unsigned r = 0; r < kRowCount; ++r) {
        if (r == kHostRow) continue;
        const unsigned c = CompanionOfRow(r);
        const unsigned owner = RowOwnerOf(r);
        const unsigned prev = g_rowOwnerPrev[r];
        g_rowOwnerPrev[r] = owner;
        if (prev == owner) continue;
        Log("COMPANION_LOADOUT KIND_ROW n=%u row=%u key=%s declared=\"%s\" declared_src=%s effective=%s "
            "owner=%s prev=%s (the row's occupant comes from %s; OPEN/HUMAN remain native, "
            "and an unreadable declaration stops the update)",
            g_publishes, r, (c < kCompanionRows) ? kKindKeys[c] : "(none)",
            (c < kCompanionRows && g_kind[c].raw[0]) ? g_kind[c].raw : "(none)",
            (c < kCompanionRows) ? g_kind[c].src : "no_such_companion",
            (c < kCompanionRows && g_kind[c].saw) ? AiKindToken(g_kind[c].kind) : "(absent)",
            RowOwnerName(owner), RowOwnerName(prev), kKindStoreRelPath);
    }
    const RowPass pass = RowPassRun(form, panel, native, composeAllowed);
    unsigned nativeState[kCompanionRows];
    bool nativeChanged = !g_ledger[panel].nativeSeen || g_ledger[panel].nativeCount != native.count;
    for (unsigned c = 0u; c < kCompanionRows; ++c) {
        const NativeRowView& row = native.row[c + 1u];
        nativeState[c] = row.typed | (row.empty << 9u) | (row.invite << 17u) | (row.state << 18u);
        if (!g_ledger[panel].nativeSeen || g_ledger[panel].nativeState[c] != nativeState[c])
            nativeChanged = true;
        g_ledger[panel].nativeState[c] = nativeState[c];
    }
    g_ledger[panel].nativeSeen = true; g_ledger[panel].nativeCount = native.count;
    if (nativeChanged || pass.retired != 0u || pass.retireRefused != 0u)
        Log("COMPANION_LOADOUT NATIVE_ROWS n=%u panel=%u values=%u rows=%u cleared=0x%X "
            "row1=%u typed1=0x%03X empty1=0x%02X invite1=%u "
            "row2=%u typed2=0x%03X empty2=0x%02X invite2=%u retired=%u retire_refused=%u",
            g_publishes, panel, native.count, native.rows, native.cleared,
            native.row[1].state, native.row[1].typed, native.row[1].empty, native.row[1].invite,
            native.row[2].state, native.row[2].typed, native.row[2].empty, native.row[2].invite,
            pass.retired, pass.retireRefused);
    const unsigned done = pass.composed;
    // THE RUN'S TOTALS ARE `RetireCell`'s OWN (`g_retired`/`g_retireRefused`), never a second count of
    // the same act - that is why only the per-publish NUMBER is taken from the pass here.
    g_notOursCells += pass.notOurs;
    if (!pass.allow) g_kindBlockedPublishes++;
    Log("COMPANION_LOADOUT KIND n=%u owner1=%s owner2=%s allow=%u composed=%u retired=%u retire_refused=%u "
        "not_ours=%u declared=\"%s|%s\" (the per-slot kind decides the composition: a row that is not "
        "ours is composed into by NOTHING and loses BOTH of this module's copies per cell, and only a "
        "removal the movie confirmed gives the ledger bit back)",
        g_publishes, RowOwnerName(RowOwnerOf(1u)), RowOwnerName(RowOwnerOf(2u)),
        pass.allow ? 1u : 0u, pass.composed, pass.retired, pass.retireRefused, pass.notOurs,
        g_kind[0].saw ? g_kind[0].raw : "(absent)", g_kind[1].saw ? g_kind[1].raw : "(absent)");
    // Record disagreement between the movie probe and the owned ledger; do not
    // use an unowned probe result as proof of prior composition.
    if (g_probeIgnored != ignoredBefore || g_probePresent != presentBefore)
        Log("COMPANION_LOADOUT PROBE_IGNORED n=%u cells=%u al_yes=%u says_present=%u detail=\"the movie was "
            "asked and did not decide: a cell with no ledger record is composed\"",
            g_publishes, done, g_probeIgnored - ignoredBefore, g_probePresent - presentBefore);
    if (done > 0u) g_composed++; else g_emptyPublishes++;
    g_inHandler = false;
    Log("COMPANION_LOADOUT COMPOSED n=%u cells=%u calls=%u already=%u empty_publishes=%u probe_ignored=%u "
        "probe_present=%u probe_unknown=%u movie_changed=%u refusals=%u retired=%u retire_refused=%u "
        "not_ours=%u store_src=%s",
        g_composed, done, g_calls, g_already, g_emptyPublishes, g_probeIgnored, g_probePresent,
        g_probeUnknown, g_movieChanged, g_refusals, pass.retired, pass.retireRefused, pass.notOurs,
        g_kindStoreSrc);
}

// ---------------------------------------------------------------------------
// 9. the stub and the page
// ---------------------------------------------------------------------------
unsigned BuildStub(unsigned char* out, unsigned stubVa, unsigned callTarget, unsigned resumeVa) {
    if (!out) return 0u;
    for (unsigned i = 0; i < kStubLength; ++i) out[i] = 0xCC;
    unsigned n = 0;
    out[n++] = 0x9C;                                     // pushfd
    out[n++] = 0x60;                                     // pushad
    out[n++] = 0x8D; out[n++] = 0x44; out[n++] = 0x24; out[n++] = 0x24; // lea eax,[esp+36] = site ESP
    out[n++] = 0x50;                                     // push borrowed siteStack (arg2)
    if (n != kStubOffFormMov) return 0u;
    out[n++] = 0x8B; out[n++] = 0x45; out[n++] = 0x08;   // mov eax,[ebp+8]  (the receiver)
    out[n++] = 0x50;                                     // push eax
    out[n++] = 0xE8;                                     // call AigOnPublish
    const unsigned callDispAt = n;
    out[n++] = 0; out[n++] = 0; out[n++] = 0; out[n++] = 0;
    out[n++] = 0x83; out[n++] = 0xC4; out[n++] = 0x08;   // add esp, 8 (cdecl form + siteStack)
    out[n++] = 0x61;                                     // popad
    out[n++] = 0x9D;                                     // popfd
    if (n != kStubOffReplay) return 0u;
    // THE STOLEN INSTRUCTION, REPLAYED FROM THE PIN ITSELF: `or dword ptr [esp+0x54],-1` at the
    // site.  ESP is the site's own ESP here (pushfd/pushad/popad/popfd and the call above are all
    // balanced), which is what makes the replay write the byte the engine's own instruction writes.
#ifdef LSS_COMPANION_LOADOUT_MUTATION_SEAM_OLD_REPLAY
    // Mutation: replay unrelated instructions instead of the pinned site bytes
    // to exercise the replay-consistency check.
    { const unsigned char oldReplay[5] = { 0x8D, 0x4D, 0xB4, 0xC6, 0x45 };
      for (unsigned i = 0; i < 5u; ++i) out[n++] = oldReplay[i]; }
#else
    for (unsigned i = 0; i < kSiteSteal; ++i) out[n++] = kSiteBytes[i];
#endif
    out[n++] = 0xE9;                                     // jmp 0x00490096
    const unsigned resumeDispAt = n;
    out[n++] = 0; out[n++] = 0; out[n++] = 0; out[n++] = 0;
    if (n != kStubLength) return 0u;
    if (callDispAt != kStubOffCallDisp || resumeDispAt != kStubOffResume) return 0u;
    if (!FitsRel32(stubVa + callDispAt, callTarget)) return 0u;
    if (!FitsRel32(stubVa + resumeDispAt, resumeVa)) return 0u;
    const unsigned c = (unsigned)(int)((long long)callTarget - (long long)(stubVa + callDispAt + 4));
    const unsigned r = (unsigned)(int)((long long)resumeVa - (long long)(stubVa + resumeDispAt + 4));
    for (unsigned i = 0; i < 4u; ++i) {
        out[callDispAt + i] = (unsigned char)((c >> (8u * i)) & 0xFFu);
        out[resumeDispAt + i] = (unsigned char)((r >> (8u * i)) & 0xFFu);
    }
    return kStubLength;
}

// ---------------------------------------------------------------------------
// 9a. Search for a stub page outward from the site in allocation-granularity
// steps. Check MEM_FREE before allocation and reject zero or unreachable bases.
// The site jump, handler call and resume jump must all fit rel32. The walk
// bound preserves span + 0x10000 + 31 <= 0x7FFFFFFF after alignment.
const unsigned kStubWalkSpan = 0x7FFE0000u;   // + 0x10000 (alignment) + 31 (the resume field)
const unsigned kStubLowestVa = 0x00010000u;   // the null page is never a request (house rule)
const unsigned kStubPageBytes = 0x1000u;      // one page holds the 31-byte stub kStubLength times over

struct StubStats {
    unsigned candidates;                     // candidates the walk considered
    unsigned inReach;                        // ... of those, how many satisfy ALL THREE rel32 fields
    unsigned freeSeen;                       // ... of those, how many VirtualQuery called MEM_FREE
    unsigned occupied;                       // ... and how many it called committed/reserved
    unsigned allocFailed;                    // VirtualAlloc refused a page VirtualQuery called free
    unsigned rejectSite, rejectCall, rejectResume;   // why a candidate was not usable, per FIELD
    unsigned delta;                          // where the page that was taken was found
    unsigned side;                           // 0 = above the site, 1 = below it (wrapping included)
};
StubStats g_stubStats;

const char* const kStubFieldSite   = "site";
const char* const kStubFieldCall   = "call";
const char* const kStubFieldResume = "resume";

void StubStatsReset() {
    g_stubStats.candidates = 0u; g_stubStats.inReach = 0u; g_stubStats.freeSeen = 0u;
    g_stubStats.occupied = 0u; g_stubStats.allocFailed = 0u;
    g_stubStats.rejectSite = 0u; g_stubStats.rejectCall = 0u; g_stubStats.rejectResume = 0u;
    g_stubStats.delta = 0u; g_stubStats.side = 0u;
}

// WHICH FIELD a candidate fails, as a name for the record - 0 when every field fits. Every test is
// this module's own `FitsRel32`, applied at the offset the emitter will write the field to.
//
// Validate site, handler and resume displacements separately. For these
// addresses the resume limit implies the site limit, but retaining all three
// checks keeps the emitted jump contract explicit.
#ifdef LSS_COMPANION_LOADOUT_MUTATION_NO_RESUME_FIELD
// Mutation: omit the resume displacement check; the self-test catches the
// missing refusal for a jump outside rel32 reach.
const char* StubFieldReject(unsigned stubVa, unsigned siteVa, unsigned handlerVa, unsigned resumeVa) {
    (void)resumeVa;
    if (!FitsRel32(siteVa + 1u, stubVa)) return kStubFieldSite;
    if (!FitsRel32(stubVa + kStubOffCallDisp, handlerVa)) return kStubFieldCall;
    return 0;
}
#else
const char* StubFieldReject(unsigned stubVa, unsigned siteVa, unsigned handlerVa, unsigned resumeVa) {
    if (!FitsRel32(siteVa + 1u, stubVa)) return kStubFieldSite;
    if (!FitsRel32(stubVa + kStubOffCallDisp, handlerVa)) return kStubFieldCall;
    if (!FitsRel32(stubVa + kStubOffResume, resumeVa)) return kStubFieldResume;
    return 0;
}
#endif
bool StubReachOk(unsigned stubVa, unsigned siteVa, unsigned handlerVa, unsigned resumeVa) {
    return StubFieldReject(stubVa, siteVa, handlerVa, resumeVa) == 0;
}
void StubCountReject(const char* field) {
    if (field == kStubFieldSite) ++g_stubStats.rejectSite;
    else if (field == kStubFieldCall) ++g_stubStats.rejectCall;
    else ++g_stubStats.rejectResume;
}

// Require the whole allocation span to be MEM_FREE.
bool StubPageFree(unsigned va, unsigned size) {
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((const void*)va, &mbi, sizeof(mbi)) != sizeof(mbi)) return false;
    if (mbi.State != MEM_FREE) return false;
    const unsigned char* end = (const unsigned char*)va + size;
    return end <= (const unsigned char*)mbi.BaseAddress + mbi.RegionSize;
}

// ... and the page we actually GOT, the way race lookup's `JudgeStubBase` judges it: committed,
// PAGE_EXECUTE_READWRITE, and the whole stub inside one region.
bool StubPageOurs(unsigned va, unsigned size) {
    if (va == 0u) return false;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((const void*)va, &mbi, sizeof(mbi)) != sizeof(mbi)) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if ((mbi.Protect & 0xFFu) != PAGE_EXECUTE_READWRITE) return false;
    const unsigned char* end = (const unsigned char*)va + size;
    return end <= (const unsigned char*)mbi.BaseAddress + mbi.RegionSize;
}

#ifdef LSS_COMPANION_LOADOUT_MUTATION_FIXED_BAND
// Mutation fixture checks the search when the fixed allocation band is
// unavailable, retaining the search accounting used by the normal walk.
void* AllocStubPageFixedBandFor(unsigned siteVa, unsigned handlerVa, unsigned resumeVa,
                                char* detail, unsigned cap) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const unsigned gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000u;
    unsigned base = (siteVa > 0x20000000u) ? (siteVa - 0x1F000000u) : 0x10000000u;
    base &= ~(gran - 1u);
    for (unsigned i = 0; i < 4096u; ++i) {
        const unsigned cand = base + i * gran;
        ++g_stubStats.candidates;
        const char* bad = StubFieldReject(cand, siteVa, handlerVa, resumeVa);
        if (bad) { StubCountReject(bad); continue; }
        ++g_stubStats.inReach;
        if (!StubPageFree(cand, gran)) { ++g_stubStats.occupied; continue; }
        ++g_stubStats.freeSeen;
        void* p = VirtualAlloc((void*)cand, gran, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (!p) { ++g_stubStats.allocFailed; continue; }
        // Record the allocated page's distance and side relative to the hook site.
        const unsigned got = (unsigned)(ULONG_PTR)p;
        g_stubStats.delta = (got > siteVa) ? (got - siteVa) : (siteVa - got);
        g_stubStats.side = (got > siteVa) ? 0u : 1u;
        return p;
    }
    if (detail && cap) {
        _snprintf(detail, cap - 1u, "no page in rel32 reach");
        detail[cap - 1u] = '\0';
    }
    return 0;
}
#endif

// THE SEARCH: outward from the SITE in BOTH directions, `VirtualQuery` first, every candidate
// certified against all three rel32 fields, and a recount of WHY the walk failed when it does.
// It takes its anchors as parameters so the self-test can drive the SAME function on a real
// module-and-site pair (the seam shape this module already uses for the path resolvers).
void* AllocStubPageFor(unsigned siteVa, unsigned handlerVa, unsigned resumeVa,
                       char* detail, unsigned cap) {
    if (detail && cap) detail[0] = '\0';
    StubStatsReset();
#ifdef LSS_COMPANION_LOADOUT_MUTATION_FIXED_BAND
    return AllocStubPageFixedBandFor(siteVa, handlerVa, resumeVa, detail, cap);
#else
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    unsigned gran = si.dwAllocationGranularity;
    if (gran == 0u || (gran & (gran - 1u)) != 0u) gran = 0x10000u;
    for (unsigned delta = gran; delta <= kStubWalkSpan; delta += gran) {
        for (unsigned side = 0u; side < 2u; ++side) {
            // the DOWN side wraps through 0 and comes back at the top of the address space; that is
            // not an accident, it is the arithmetic the emitted rel32 field uses, and it is exactly
            // where sibling adapters found their pages in the live process.
            const unsigned want = side ? (siteVa - delta) : (siteVa + delta);
            const unsigned ask = want & ~(gran - 1u);
            if (ask < kStubLowestVa) continue;
            ++g_stubStats.candidates;
            const char* bad = StubFieldReject(ask, siteVa, handlerVa, resumeVa);
            if (bad) { StubCountReject(bad); continue; }
            ++g_stubStats.inReach;
            if (!StubPageFree(ask, kStubPageBytes)) { ++g_stubStats.occupied; continue; }
            ++g_stubStats.freeSeen;
            void* p = VirtualAlloc((void*)ask, kStubPageBytes, MEM_COMMIT | MEM_RESERVE,
                                   PAGE_EXECUTE_READWRITE);
            if (!p) { ++g_stubStats.allocFailed; continue; }
            const unsigned got = (unsigned)(ULONG_PTR)p;
            // The page must BE the page that was certified: the address that was asked for, ours, and
            // in reach of all three fields. A per-candidate rejection is NOT an install refusal - the
            // walk continues, exactly as race lookup's `CANDIDATE_REJECT` does.
            if (got != ask || !StubPageOurs(got, kStubPageBytes) ||
                !StubReachOk(got, siteVa, handlerVa, resumeVa)) {
                Log("COMPANION_LOADOUT CANDIDATE_REJECT want=0x%08X got=0x%08X (released again and the walk "
                    "CONTINUES: a per-candidate rejection is not an install refusal)", ask, got);
                VirtualFree(p, 0, MEM_RELEASE);
                continue;
            }
            g_stubStats.delta = delta;
            g_stubStats.side = side;
            return p;
        }
    }
    // Report whether no candidate was reachable or reachable candidates were
    // unavailable, along with the search counts.
    if (detail && cap) {
        _snprintf(detail, cap - 1u,
                  "no free page in the rel32 window (walk: site=0x%08X span=0x%08X both directions, "
                  "candidates=%u in_reach=%u free=%u occupied=%u alloc_failed=%u "
                  "rejected_by_field=site:%u call:%u resume:%u)",
                  siteVa, kStubWalkSpan, g_stubStats.candidates, g_stubStats.inReach,
                  g_stubStats.freeSeen, g_stubStats.occupied, g_stubStats.allocFailed,
                  g_stubStats.rejectSite, g_stubStats.rejectCall, g_stubStats.rejectResume);
        detail[cap - 1u] = '\0';
    }
    return 0;
#endif
}

// ---------------------------------------------------------------------------
// 10. the switch (the INI)
// ---------------------------------------------------------------------------
// `kConfigRelPath` is declared in section 3b, beside the resolver that uses it - ONE definition of
// the relative path, never two.
const char* const kConfigSection   = "companion_loadout";
const char* const kConfigKeyEnable = "enable";
const char* const kConfigKeyRows   = "rows";
const char* const kConfigKeyInset  = "inset";
const char* const kConfigKeySize   = "size";
const char* const kConfigKeyCap    = "max_publishes";
const unsigned    kConfigReadMax   = 4095u;

// The switch's own path, by the production rule (section 3b): the LOADED MODULE's file name through
// the workspace marker.  `g_configPathTested` keeps what was tested even when nothing resolved, so
// the record can always name it.
char g_configPathTested[MAX_PATH * 2] = { 0 };
const char* g_configSrc = "unset";

bool ResolveConfigPath(char* out, unsigned cap) {
    bool resolved = false;
    const bool have = ConfigPathFor(g_modulePath, g_exePath, g_pathRule, out, cap, &resolved);
    lstrcpynA(g_configPathTested, have ? out : "", sizeof(g_configPathTested));
    if (!have) {
        // no path could even be FORMED: name the module path that carried no workspace marker.
        _snprintf(g_configPathTested, sizeof(g_configPathTested) - 1u,
                  "<no '%s' in the module path \"%s\">", kWorkspaceMarker,
                  g_modulePath[0] ? g_modulePath : "(unreadable)");
        g_configPathTested[sizeof(g_configPathTested) - 1u] = '\0';
        g_configSrc = "unresolved";
        return false;
    }
    g_configSrc = resolved ? "resolved" : "exe_rule";
    return true;
}

// Exercise the same path classification on supplied fixture paths without
// creating a file.
unsigned ConfigTestedFor(const char* modulePath, const char* exePath, unsigned rule,
                         char* out, unsigned cap) {
    if (!out || cap == 0u) return 0u;
    out[0] = '\0';
    bool resolved = false;
    if (ConfigPathFor(modulePath, exePath, rule, out, cap, &resolved)) return 1u;
    _snprintf(out, cap - 1u, "<no '%s' in the module path \"%s\">", kWorkspaceMarker,
              modulePath && modulePath[0] ? modulePath : "(unreadable)");
    out[cap - 1u] = '\0';
    return 0u;
}

unsigned CopyTrim(const char* s, unsigned len, char* out, unsigned cap) {
    while (len > 0u && (*s == ' ' || *s == '\t')) { s++; len--; }
    while (len > 0u && (s[len - 1u] == ' ' || s[len - 1u] == '\t' || s[len - 1u] == '\r')) len--;
    unsigned n = 0;
    for (unsigned i = 0; i < len && n + 1u < cap; ++i) out[n++] = s[i];
    out[n] = '\0';
    return n;
}

bool ParseDec(const char* s, unsigned* out) {
    if (!s || !*s) return false;
    unsigned v = 0u;
    unsigned digits = 0u;
    for (const char* p = s; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
        if (digits == 0u && *p == '0' && p[1] != '\0') return false;   // no leading zero
        v = v * 10u + (unsigned)(*p - '0');
        if (v > 100000u) return false;
        digits++;
    }
    *out = v;
    return digits > 0u;
}

struct ParsedConfig {
    unsigned enable, inset, size, cap;
    bool rows[kRowCount];
    unsigned rowsSeen;
    bool enableSet, insetSet, sizeSet, capSet;
    unsigned productSessionRequired;
    bool productSessionSet, productSessionInvalid;
    bool fileInSection;
};
ParsedConfig g_cfg;

void ParseConfigText(const char* text, unsigned len, ParsedConfig* out) {
    *out = ParsedConfig();
    out->enable = 0u; out->inset = kInsetDefault; out->size = kSizeDefault; out->cap = kCapDefault;
    out->rows[0] = false; out->rows[1] = true; out->rows[2] = true;
    bool inSection = false, inProductSection = false;
    unsigned i = 0;
    while (i < len) {
        unsigned j = i;
        while (j < len && text[j] != '\n') j++;
        const char* line = text + i;
        unsigned llen = j - i;
        i = j + 1u;
        if (llen > 0u && line[llen - 1u] == '\r') llen--;
        char key[64], val[256];
        key[0] = '\0'; val[0] = '\0';
        // comments
        unsigned cut = llen;
        for (unsigned k = 0; k < llen; ++k)
            if (line[k] == ';' || line[k] == '#') { cut = k; break; }
        llen = cut;
        char buf[512] = {};
        const unsigned n = CopyTrim(line, llen, buf, sizeof(buf));
        if (n == 0u) continue;
        if (buf[0] == '[') {
            char sec[64] = {};
            CopyTrim(buf + 1, (n > 1u) ? n - 1u : 0u, sec, sizeof(sec));
            const unsigned sl = (unsigned)lstrlenA(sec);
            if (sl > 0u && sec[sl - 1u] == ']') sec[sl - 1u] = '\0';
            inSection = (lstrcmpiA(sec, kConfigSection) == 0);
            inProductSection = (lstrcmpiA(sec, "product") == 0);
            if (inSection) out->fileInSection = true;
            continue;
        }
        const char* eq = strchr(buf, '=');
        if (!eq) continue;
        const unsigned klen = (unsigned)(eq - buf);
        CopyTrim(buf, klen, key, sizeof(key));
        CopyTrim(eq + 1, (unsigned)lstrlenA(eq + 1), val, sizeof(val));
        if (inProductSection) {
            if (lstrcmpiA(key, "product_session_required") == 0) {
                unsigned v = 0u;
                if (ParseDec(val, &v) && v <= 1u) {
                    out->productSessionRequired = v;
                    out->productSessionSet = true;
                    out->productSessionInvalid = false;
                } else {
                    out->productSessionRequired = 1u;
                    out->productSessionSet = false;
                    out->productSessionInvalid = true;
                }
            }
            continue;
        }
        if (!inSection) continue;
        if (lstrcmpiA(key, kConfigKeyEnable) == 0) {
            unsigned v = 0u;
            if (ParseDec(val, &v) && v <= 1u) { out->enable = v; out->enableSet = true; }
        } else if (lstrcmpiA(key, kConfigKeyInset) == 0) {
            unsigned v = 0u;
            if (ParseDec(val, &v) && v <= kInsetMax) { out->inset = v; out->insetSet = true; }
        } else if (lstrcmpiA(key, kConfigKeySize) == 0) {
            unsigned v = 0u;
            if (ParseDec(val, &v) && v >= 8u && v <= kSizeMax) { out->size = v; out->sizeSet = true; }
        } else if (lstrcmpiA(key, kConfigKeyCap) == 0) {
            unsigned v = 0u;
            if (ParseDec(val, &v) && v >= 1u && v <= kCapMax) { out->cap = v; out->capSet = true; }
        } else if (lstrcmpiA(key, kConfigKeyRows) == 0) {
            // a LIST of row numbers; a row out of range, a duplicate or an empty list is ignored
            // WHOLE (so an invalid line never half-applies)
            bool seen[kRowCount] = { false, false, false };
            unsigned count = 0u;
            const char* p = val;
            bool bad = false;
            while (*p) {
                while (*p == ' ' || *p == ',') p++;
                if (!*p) break;
                const char* q = p;
                while (*q && *q != ',') q++;
                char one[16];
                CopyTrim(p, (unsigned)(q - p), one, sizeof(one));
                unsigned v = 0u;
                if (!ParseDec(one, &v) || v >= kRowCount || v == kHostRow || seen[v]) { bad = true; break; }
                seen[v] = true; count++;
                p = q;
            }
            if (!bad && count > 0u) {
                for (unsigned r = 0; r < kRowCount; ++r) out->rows[r] = seen[r];
                out->rowsSeen = count;
            }
        }
    }
}

void ReadConfig() {
    // The synthetic engine has no workspace beside it, so the file is not read in test-engine
    // mode: the parser itself is driven directly by AigParseConfig (self-test check 4), and the
    // switch is set through the seam.  A game always reads the file.
    if (g_testEngine) { g_enableSrc = "selftest"; g_configSrc = "selftest"; return; }
    g_enable = 1u;
    g_inset = kInsetDefault;
    g_size = kSizeDefault;
    g_cap = 64u;
    g_rowsWanted[0] = false; g_rowsWanted[1] = true; g_rowsWanted[2] = true;
    g_enableSrc = g_rowsSrc = g_insetSrc = g_sizeSrc = g_capSrc = "product_default";
    g_configSrc = "runtime_product";
    g_productSessionRequired = 1u;
    g_productSessionConfigInvalid = false;
    g_productSessionConfigSrc = "runtime_product";
    return;
}

// ---------------------------------------------------------------------------
// 11. install / uninstall
// ---------------------------------------------------------------------------
bool Install() {
    LogInit();
    // Record the resolved output and settings paths before reporting values.
    Log("COMPANION_LOADOUT LOG path=\"%s\" src=%s refused=%u own_dir_steam=%u module=\"%s\" exe=\"%s\" (the record "
        "is written beside the LOADED MODULE, never beside the process executable; a path containing "
        "\\steamapps\\ or \\steam\\ is refused on the create and on the append path UNLESS it is inside "
        "this module's own directory, and `own_dir_steam=1` names "
        "that acceptance)",
        g_logPath[0] ? g_logPath : "(none)", g_logSrc, g_logRefused, g_logOwnDirSteam,
        g_modulePath[0] ? g_modulePath : "(unreadable)",
        g_exePath[0] ? g_exePath : "(unreadable)");
    ReadConfig();
    Log("COMPANION_LOADOUT_CONFIG enable=%u rows=%s inset=%u size=%u max_publishes=%u src=%s rows_src=%s "
        "inset_src=%s size_src=%s cap_src=%s path=\"%s\" config_src=%s (compiled default enable=0 "
        "rows=1,2 inset=%u size=%u cap=%u)", g_enable, g_rowsText, g_inset, g_size, g_cap,
        g_enableSrc, g_rowsSrc, g_insetSrc, g_sizeSrc, g_capSrc,
        g_configPathTested[0] ? g_configPathTested : "(none)", g_configSrc, kInsetDefault,
        kSizeDefault, kCapDefault);
    Log("COMPANION_LOADOUT ASSETS frame=\"%s\" glyph=\"%s\" layers=%u glyph_px=%u (compiled constants: the frame "
        "member is the only GENERIC framed one and the glyph is the AI rows' own neutral avatar; "
        "neither names a race, a hero or an item, and neither is configurable; the frame is "
        "layer 1, drawn in a clip this module owns at the CELL's own geometry; the plate is layer 2, "
        "made later so it draws above the frame; the plate is SCALED to size/%u - the AS load "
        "is asynchronous, so `_width` would always measure the pre-load content - and then placed)",
        kFrameToken, kGlyphToken, kLayerCount, (unsigned)kGlyphMemberUnits, (unsigned)kGlyphMemberUnits);
    // Read slot kinds at install and re-read them on publish so ownership changes
    // are considered before composition.
    StoreKindLoad(true);
    LogKindStore("install");
    // ... AND SECTION 5d's MEASURED ORDINAL TABLE, resolved and read HERE, once, through the same
    // workspace marker: a case must be able to read the table's own state - the path it resolved, the
    // hash the artefact DECLARES, the hash this module COMPUTED over the bytes after the first LF, the
    // counts and the ordinal range - BEFORE a lobby, whether or not any slot is configured.  A table
    // that is missing, corrupt or unsupported is logged with its own refusal NAME here; nothing is
    // written, nothing is refused at install for it (only a configured CELL is), and the next publish
    // re-reads it at most once.
#if defined(LSS_UNIFIED_RUNTIME)
    GearTableEnsure(false); // Start validated the same immutable resource once.
#else
    GearTableEnsure(true);
#endif
    LogGearTable("install");
    // Record the resolved cell-class table and its state even when no slot is
    // configured; placement depends on its path, hashes, and counts.
#if defined(LSS_UNIFIED_RUNTIME)
    CellTableEnsure(false);
#else
    CellTableEnsure(true);
#endif
    LogCellTable("install");
    // THE WORKSPACE COULD NOT BE RESOLVED: refuse BY NAME, before the switch is even considered -
    // "off" would be a false statement about a file that was never looked for.
    if (lstrcmpA(g_configSrc, "unresolved") == 0) {
        Refuse(kGuardConfigUnresolved, g_configPathTested);
        Log("COMPANION_LOADOUT DISARMED enable=%u reason=config_unresolved (no site byte written, no page "
            "allocated, no engine function called)", g_enable);
        return false;
    }
    if (g_enable != 1u) {
        Refuse(kGuardDisabled, "the carrier is off");
        Log("COMPANION_LOADOUT DISARMED enable=%u (no site byte written, no page allocated, no engine function "
            "called)", g_enable);
        return false;
    }
    if (!GameImage()) { Refuse(kGuardGameImage, "the host is not the analysed DOW2.exe"); return false; }
    g_gameImage = true;
    if (!ImageShaOk()) {
        char d[1024];
        wsprintfA(d, "sha256=%s want=%s src=%s", g_seenSha256[0] ? g_seenSha256 : "(none)",
                  kExeSha256, g_shaSrc);
        Refuse(kGuardImageSha256, d);
        return false;
    }
    Log("COMPANION_LOADOUT IDENTITY sha256=%s src=%s base=0x%08X", g_seenSha256, g_shaSrc, g_base);

    // Classify the publisher call and check its adjacency to the hook site.
    const unsigned st = ClassifyCallWindow(&g_callTarget);
    g_callState = st;
    Log("COMPANION_LOADOUT PUBLISH_CALL va=0x%08X len=%u state=%s target=0x%08X site=0x%08X adjacent=%u "
        "key=\"%s\" (the party panel's own publish; either state is accepted because another "
        "module's hook may sit on it, and this module never writes these bytes)",
        kCallVa, kCallLen, CallStateName(st), g_callTarget, kSiteVa,
        (kCallVa + kCallLen == kSiteVa) ? 1u : 0u, kKeyText);
    if (st == kCallForeign) { Refuse(kGuardPublishCallBytes, "neither the engine's call nor a jump"); return false; }
    if (st == kCallJumpBad) { Refuse(kGuardPublishCallTarget, "the jump target is not executable"); return false; }
    Log("COMPANION_LOADOUT GAME_STATE_WINDOW va=0x%08X len=%u written=0 (%.4f KB away; unused window because that publish never fires in The Last Stand lobby)", kGameStateVa, kGameStateLen,
        (double)(kSiteVa - kGameStateVa) / 1024.0);

    if (!PublishPinsOk()) return false;
    if (!InvokePinsOk()) return false;
    if (!WindowMatches(kSiteVa, kSiteBytes, kSiteSteal)) { Refuse(kGuardSiteBytes, "0x00490091"); return false; }
    if (!WindowMatches(kResumeVa, kResumeBytes, sizeof(kResumeBytes))) { Refuse(kGuardResumeBytes, "0x00490096"); return false; }
    Log("COMPANION_LOADOUT SITE va=0x%08X steal=%u resume=0x%08X publish_call=0x%08X key=0x%08X "
        "invoke=0x%08X rows=%s inset=%u size=%u", kSiteVa, kSiteSteal, kResumeVa, kCallVa, kKeyVa,
        kInvokeVa, g_rowsText, g_inset, g_size);

    if (g_testEngine || !ReadableRange(kSiteVa, kSiteSteal)) {
        Refuse(kGuardSiteWritable, "0x00490091");
        return false;
    }
    DWORD probe = 0;
    if (!VirtualProtect((void*)kSiteVa, kSiteSteal, PAGE_EXECUTE_READWRITE, &probe)) {
        Refuse(kGuardSiteWritable, "VirtualProtect");
        return false;
    }
    DWORD probeBack = 0;
    VirtualProtect((void*)kSiteVa, kSiteSteal, probe, &probeBack);

    char pageDetail[640];
    pageDetail[0] = '\0';
    void* page = AllocStubPageFor(kSiteVa, (unsigned)(ULONG_PTR)&::AigOnPublish, kResumeVa,
                                  pageDetail, sizeof(pageDetail));
    if (!page) { Refuse(kGuardStubPage, pageDetail[0] ? pageDetail : "no page in rel32 reach"); return false; }
    const unsigned stubVa = (unsigned)(ULONG_PTR)page;
    // Report page-search candidates and reachability without changing admission.
    Log("COMPANION_LOADOUT STUB page=0x%08X site=0x%08X span=0x%08X delta=%u side=%s free=1 reach=1 "
        "candidates=%u in_reach=%u occupied=%u alloc_failed=%u rejected_by_field=site:%u call:%u "
        "resume:%u (the walk asks the address space AROUND the site in both directions, never a band "
        "derived from a constant, and certifies every candidate against all three rel32 fields)",
        stubVa, kSiteVa, kStubWalkSpan, g_stubStats.delta, g_stubStats.side ? "below" : "above",
        g_stubStats.candidates, g_stubStats.inReach, g_stubStats.occupied, g_stubStats.allocFailed,
        g_stubStats.rejectSite, g_stubStats.rejectCall, g_stubStats.rejectResume);
    unsigned char stub[kStubLength];
    if (BuildStub(stub, stubVa, (unsigned)(ULONG_PTR)&::AigOnPublish, kResumeVa) != kStubLength) {
        VirtualFree(page, 0, MEM_RELEASE);
        Refuse(kGuardStubBuild, "");
        return false;
    }
    if (!FitsRel32(stubVa + kStubOffCallDisp, (unsigned)(ULONG_PTR)&::AigOnPublish) ||
        !FitsRel32(stubVa + kStubOffResume, kResumeVa)) {
        VirtualFree(page, 0, MEM_RELEASE);
        Refuse(kGuardStubReach, "the stub's rel32 fields");
        return false;
    }
    memcpy(page, stub, kStubLength);
    FlushInstructionCache(GetCurrentProcess(), page, kStubLength);

    unsigned char patch[kSiteSteal];
    patch[0] = 0xE9;
    const unsigned rel = (unsigned)(int)((long long)stubVa - (long long)(kSiteVa + 5u));
    for (unsigned i = 0; i < 4u; ++i) patch[1u + i] = (unsigned char)((rel >> (8u * i)) & 0xFFu);
    for (unsigned i = 5u; i < kSiteSteal; ++i) patch[i] = 0x90;   // only if the steal exceeds 5
#if defined(LSS_UNIFIED_RUNTIME)
    // Preserve page custody on an ambiguous patch or readback failure.
    g_stubMem = page;
    g_stubVa = stubVa;
    g_installed = true;
#endif
    if (!WriteCode((void*)kSiteVa, patch, kSiteSteal)) { Refuse(kGuardSiteWritable, "patch"); return false; }
    if (!BytesMatch(kSiteVa, patch, kSiteSteal)) { Refuse(kGuardPatchTook, ""); return false; }

    g_stubMem = page;
    g_stubVa = stubVa;
    g_installed = true;
    g_invoke = (void*)(ULONG_PTR)(kInvokeVa + (g_base - kImageBase));
    Log("COMPANION_LOADOUT INSTALL installed=1 site=0x%08X steal=%u stub=0x%08X resume=0x%08X "
        "handler=0x%08X invoke=0x%08X publish_call=%s rows=%s inset=%u size=%u cap=%u", kSiteVa,
        kSiteSteal, stubVa, kResumeVa, (unsigned)(ULONG_PTR)&::AigOnPublish,
        (unsigned)(ULONG_PTR)g_invoke, CallStateName(g_callState), g_rowsText, g_inset, g_size,
        g_cap);
    return true;
}

void Uninstall() {
    unsigned restored = 0;
    if (g_installed) {
        if (WriteCode((void*)kSiteVa, kSiteBytes, kSiteSteal)) {
            if (BytesMatch(kSiteVa, kSiteBytes, kSiteSteal)) restored = 1u;
        }
        g_installed = false;
    }
    Log("COMPANION_LOADOUT GEAR_SUMMARY cells_configured=%u cells_refused=%u cells_empty=%u rows_planned=%u "
        "refusal_last=%s table_src=%s table_refusal=%s table_entries=%u table_ordinals=%u..%u "
        "table_sha256=%s table_want=%s table_path=\"%s\" cell_src=%s cell_refusal=%s cell_entries=%u "
        "cell_ordinals=%u..%u cell_sha256=%s cell_want=%s cell_path=\"%s\" level_rule=%s "
        "refusals=\"%s\" "
        "(section 5d: a CONFIGURED cell is one layer of the item's own measured art, PLACED BY THE "
        "ITEM'S DERIVED CELL CLASS, a refused cell keeps the neutral composition, a cell the configured "
        "set CONSUMED is left exactly as the engine drew it and the table facts are the ones this module "
        "re-checked itself)",
        g_gearCells, g_gearRefused, g_gearEmpty, g_gearRows, g_gearLastRefusal,
        g_gearTable.src ? g_gearTable.src : "(none)",
        g_gearTable.why ? g_gearTable.why : "(none)", g_gearTable.entries,
        g_gearTable.minOrdinal, g_gearTable.maxOrdinal,
        g_gearTable.sha[0] ? g_gearTable.sha : "(none)",
        g_gearTable.want[0] ? g_gearTable.want : "(none)",
        g_gearTable.path[0] ? g_gearTable.path : "(none)",
        g_cellTable.src ? g_cellTable.src : "(none)",
        g_cellTable.why ? g_cellTable.why : "(none)", g_cellTable.entries,
        g_cellTable.minOrdinal, g_cellTable.maxOrdinal,
        g_cellTable.sha[0] ? g_cellTable.sha : "(none)",
        g_cellTable.want[0] ? g_cellTable.want : "(none)",
        g_cellTable.path[0] ? g_cellTable.path : "(none)", kGearLevelRule,
        GearRefusalCensus());
    Log("COMPANION_LOADOUT SUMMARY hits=%u publishes=%u composed=%u cells=%u calls=%u dup_missing=%u "
        "already=%u empty_publishes=%u probe_ignored=%u probe_present=%u probe_unknown=%u "
        "movie_changed=%u panels=%u dup_in_cell=%u dup_at_root=%u dup_said_no=%u dropped=%u "
        "reentrancy=%u refusals=%u site=0x%08X steal=%u restore=%u readback=%s sha256=%s "
        "publish_call=%s rows=%s inset=%u size=%u enable=%u installed=0 page_kept=%u reason=%s "
        "session_zero=%u session_held=%u session_not_zero=%u session_unreadable=%u session_calls=%u "
        "retired=%u retire_refused=%u not_ours=%u kind_blocked=%u store_src=%s store_reads=%u "
        "store_changes=%u store_unchanged=%u store_errors=%u store_tested=\"%s\" gear_cells=%u "
        "gear_refused=%u gear_empty=%u gear_rows=%u",
        g_hits, g_publishes, g_composed, g_cells, g_calls, g_missing, g_already, g_emptyPublishes,
        g_probeIgnored, g_probePresent, g_probeUnknown, g_movieChanged, g_ledgerN,
        g_dupInCell, g_dupAtRoot, g_dupSaidNo, g_dropped,
        g_reentrancy, g_refusals,
        kSiteVa, kSiteSteal, restored, restored ? "engine_bytes" : "n/a",
        g_seenSha256[0] ? g_seenSha256 : "(none)", CallStateName(g_callState), g_rowsText, g_inset,
        g_size, g_enable, g_stubMem ? 1u : 0u, g_refuseReason,
        g_sessionShapeZero, g_sessionShapeHeld, g_sessionShapeNotZero, g_sessionShapeUnreadable,
        g_sessionShapeCalls,
        g_retired, g_retireRefused, g_notOursCells, g_kindBlockedPublishes, g_kindStoreSrc,
        g_kindStoreLoads, g_kindStoreChanges, g_kindStoreUnchanged, g_kindStoreErrors,
        g_kindStoreTested[0] ? g_kindStoreTested : "(none)",
        g_gearCells, g_gearRefused, g_gearEmpty, g_gearRows);
    for (unsigned i = 0; i < kGuardCount; ++i)
        if (g_guardCounts[i]) Log("COMPANION_LOADOUT REFUSED_TOTAL guard=%s n=%u", kGuardNames[i], g_guardCounts[i]);
    // Keep the stub page until process exit: a thread may still be executing it
    // while the hook site is being restored.
}

}  // namespace aig

// ===========================================================================
// 12. the exported surface (the self-test host and the verifier read these)
// ===========================================================================
extern "C" __declspec(dllexport) int AigInstall() { return aig::Install() ? 1 : 0; }
extern "C" __declspec(dllexport) void AigUninstall() { aig::Uninstall(); }
extern "C" __declspec(dllexport) int AigInstalled() { return aig::g_installed ? 1 : 0; }
extern "C" __declspec(dllexport) unsigned AigHits() { return aig::g_hits; }
extern "C" __declspec(dllexport) unsigned AigPublishes() { return aig::g_publishes; }
extern "C" __declspec(dllexport) unsigned AigComposed() { return aig::g_composed; }
extern "C" __declspec(dllexport) unsigned AigCells() { return aig::g_cells; }
extern "C" __declspec(dllexport) unsigned AigAlready() { return aig::g_already; }
extern "C" __declspec(dllexport) unsigned AigEmptyPublishes() { return aig::g_emptyPublishes; }
// what the movie answered, and how much of it was refused belief.
extern "C" __declspec(dllexport) unsigned AigProbeIgnored() { return aig::g_probeIgnored; }
extern "C" __declspec(dllexport) unsigned AigProbePresent() { return aig::g_probePresent; }
extern "C" __declspec(dllexport) unsigned AigProbeUnknown() { return aig::g_probeUnknown; }
extern "C" __declspec(dllexport) unsigned AigMovieChanged() { return aig::g_movieChanged; }
extern "C" __declspec(dllexport) unsigned AigLedgerCount() { return aig::g_ledgerN; }
extern "C" __declspec(dllexport) unsigned AigLedgerMax() { return aig::kLedgerMax; }
extern "C" __declspec(dllexport) unsigned AigLedgerMask(unsigned i) {
    return (i < aig::g_ledgerN) ? aig::g_ledger[i].mask : 0u;
}
extern "C" __declspec(dllexport) void AigLedgerReset() { aig::LedgerReset(); }
extern "C" __declspec(dllexport) unsigned AigValBool() { return aig::kValBool; }
extern "C" __declspec(dllexport) unsigned AigGuardLedgerFull() {
    return aig::g_guardCounts[aig::kGuardLedgerFull];
}
extern "C" __declspec(dllexport) unsigned AigCalls() { return aig::g_calls; }
extern "C" __declspec(dllexport) unsigned AigRefusals() { return aig::g_refusals; }
extern "C" __declspec(dllexport) unsigned AigDupMissing() { return aig::g_guardCounts[aig::kGuardDupMissing]; }
extern "C" __declspec(dllexport) unsigned AigDupAl() { return aig::g_guardCounts[aig::kGuardDupAl]; }
extern "C" __declspec(dllexport) unsigned AigGuardCount() { return aig::kGuardCount; }
extern "C" __declspec(dllexport) const char* AigGuardNameAt(unsigned i) {
    return (i < aig::kGuardCount) ? aig::kGuardNames[i] : "";
}
extern "C" __declspec(dllexport) unsigned AigGuardCountAt(unsigned i) {
    return (i < aig::kGuardCount) ? aig::g_guardCounts[i] : 0u;
}
extern "C" __declspec(dllexport) unsigned AigRefuseReason(char* out, unsigned cap) {
    if (!out || cap == 0u) return 0u;
    lstrcpynA(out, aig::g_refuseReason, (int)cap);
    return (unsigned)lstrlenA(out);
}
extern "C" __declspec(dllexport) unsigned AigSiteVa() { return aig::kSiteVa; }
extern "C" __declspec(dllexport) unsigned AigSiteSteal() { return aig::kSiteSteal; }
extern "C" __declspec(dllexport) unsigned AigResumeVa() { return aig::kResumeVa; }
extern "C" __declspec(dllexport) unsigned AigCallVa() { return aig::kCallVa; }
extern "C" __declspec(dllexport) unsigned AigCallLen() { return aig::kCallLen; }
extern "C" __declspec(dllexport) unsigned AigKeyVa() { return aig::kKeyVa; }
extern "C" __declspec(dllexport) const char* AigKeyText() { return aig::kKeyText; }
extern "C" __declspec(dllexport) unsigned AigInvokeVa() { return aig::kInvokeVa; }
extern "C" __declspec(dllexport) unsigned AigInvokeCallTarget() { return aig::InvokeCallTarget(); }
extern "C" __declspec(dllexport) unsigned AigInvokeCallTargetPin() { return aig::kInvokeCallTarget; }
extern "C" __declspec(dllexport) unsigned AigCellUnits() { return aig::kCellUnits; }
// Expose the plate member width and its absolute scale to the self-test.
extern "C" __declspec(dllexport) unsigned AigGlyphMemberUnits() {
    return (unsigned)aig::kGlyphMemberUnits;
}
extern "C" __declspec(dllexport) double AigPlateScale() {
    return (double)aig::g_size / aig::kGlyphMemberUnits;
}
extern "C" __declspec(dllexport) unsigned AigInset() { return aig::g_inset; }
extern "C" __declspec(dllexport) unsigned AigSize() { return aig::g_size; }
extern "C" __declspec(dllexport) unsigned AigCap() { return aig::g_cap; }
extern "C" __declspec(dllexport) unsigned AigRowCount() { return aig::kRowCount; }
extern "C" __declspec(dllexport) unsigned AigHostRow() { return aig::kHostRow; }
extern "C" __declspec(dllexport) unsigned AigCellCount() { return aig::kCellCount; }
extern "C" __declspec(dllexport) const char* AigRowPath(unsigned i) {
    return (i < aig::kRowCount) ? aig::kRowPaths[i] : "";
}
extern "C" __declspec(dllexport) const char* AigCellName(unsigned i) {
    return (i < aig::kCellCount) ? aig::kCellNames[i] : "";
}
extern "C" __declspec(dllexport) const char* AigFrameToken() { return aig::kFrameToken; }
extern "C" __declspec(dllexport) const char* AigGlyphToken() { return aig::kGlyphToken; }
// Duplicate names are per cell and layer; the builder produces both forms.
extern "C" __declspec(dllexport) const char* AigDupLayerNameAt(unsigned i, unsigned layer) {
    static char out[aig::kDupNameMax];
    if (i >= aig::kCellCount) return "";
    aig::BuildDupName(i, layer, out, sizeof(out));
    return out;
}
extern "C" __declspec(dllexport) const char* AigDupNameAt(unsigned i) {
    return AigDupLayerNameAt(i, aig::kLayerFrame);
}
extern "C" __declspec(dllexport) unsigned AigLayerCount() { return aig::kLayerCount; }
extern "C" __declspec(dllexport) const char* AigLayerNameAt(unsigned i) {
    return (i < aig::kLayerCount) ? aig::kLayerNames[i] : "";
}
// how many of this module's own copies were REMOVED again because their cell could not be
// finished.  A case that reads `dropped=` greater than 0 alongside `guard=layer_failed` is looking at
// cells the module took back, not at cells it half-composed.
extern "C" __declspec(dllexport) unsigned AigDropped() { return aig::g_dropped; }
extern "C" __declspec(dllexport) const char* AigFnRemove() { return aig::kFnRemove; }
extern "C" __declspec(dllexport) unsigned AigDupInCell() { return aig::g_dupInCell; }
extern "C" __declspec(dllexport) unsigned AigDupAtRoot() { return aig::g_dupAtRoot; }
extern "C" __declspec(dllexport) unsigned AigDupSaidNo() { return aig::g_dupSaidNo; }
extern "C" __declspec(dllexport) const char* AigDupStem() { return aig::kDupStem; }
extern "C" __declspec(dllexport) const char* AigFnLoadMovie() { return aig::kFnLoadMovie; }
extern "C" __declspec(dllexport) const char* AigFnDuplicate() { return aig::kFnDuplicate; }
extern "C" __declspec(dllexport) const char* AigFnExists() { return aig::kFnExists; }
extern "C" __declspec(dllexport) const char* AigFnSize() { return aig::kFnSize; }
extern "C" __declspec(dllexport) const char* AigFnScale() { return aig::kFnScale; }
extern "C" __declspec(dllexport) const char* AigFnPosition() { return aig::kFnPosition; }
extern "C" __declspec(dllexport) unsigned AigValString() { return aig::kValString; }
extern "C" __declspec(dllexport) unsigned AigValNumber() { return aig::kValNumber; }
extern "C" __declspec(dllexport) const char* AigShaPin() { return aig::kExeSha256; }
extern "C" __declspec(dllexport) unsigned AigSha256TextHex(const char* text, char* out, unsigned cap) {
    return aig::Sha256TextHex(text, out, cap) ? 1u : 0u;
}
extern "C" __declspec(dllexport) unsigned AigStubLength() { return aig::kStubLength; }
extern "C" __declspec(dllexport) unsigned AigStubOffCall() { return aig::kStubOffCallDisp; }
extern "C" __declspec(dllexport) unsigned AigStubOffResume() { return aig::kStubOffResume; }
extern "C" __declspec(dllexport) unsigned AigStubOffReplay() { return aig::kStubOffReplay; }
extern "C" __declspec(dllexport) unsigned AigSiteBytes(unsigned char* out, unsigned cap) {
    if (!out || cap < aig::kSiteSteal) return 0u;
    for (unsigned i = 0; i < aig::kSiteSteal; ++i) out[i] = aig::kSiteBytes[i];
    return aig::kSiteSteal;
}
extern "C" __declspec(dllexport) unsigned AigBuildStub(unsigned char* out, unsigned stubVa,
                                                      unsigned callTarget, unsigned resumeVa) {
    return aig::BuildStub(out, stubVa, callTarget, resumeVa);
}
extern "C" __declspec(dllexport) unsigned AigClassifyCall(unsigned* targetOut) {
    return aig::ClassifyCallWindow(targetOut);
}
// THE SEARCH, DRIVEN.  `AigStubSearchFor` is the SAME function the production install calls,
// on caller-supplied anchors - the seam shape this module already uses for the path resolvers
// (`AigConfigPathFor`) - so the self-test drives a REAL module-and-site pair through the real walk and
// then EXECUTES the stub on the page it returned.  `AigStubFieldReject` is the per-candidate
// certification on its own, so check 14 can prove it and the emitters cannot disagree.
extern "C" __declspec(dllexport) const char* AigStubFieldReject(unsigned stubVa, unsigned siteVa,
                                                               unsigned handlerVa, unsigned resumeVa) {
    const char* why = aig::StubFieldReject(stubVa, siteVa, handlerVa, resumeVa);
    return why ? why : "-";
}
extern "C" __declspec(dllexport) unsigned AigStubReachOk(unsigned stubVa, unsigned siteVa,
                                                         unsigned handlerVa, unsigned resumeVa) {
    return aig::StubReachOk(stubVa, siteVa, handlerVa, resumeVa) ? 1u : 0u;
}
extern "C" __declspec(dllexport) unsigned AigStubWalkSpan() { return aig::kStubWalkSpan; }
extern "C" __declspec(dllexport) unsigned AigStubPageBytes() { return aig::kStubPageBytes; }
extern "C" __declspec(dllexport) unsigned AigStubSearchFor(unsigned siteVa, unsigned handlerVa,
                                                           unsigned resumeVa, unsigned* outVa,
                                                           char* detail, unsigned cap) {
    if (outVa) *outVa = 0u;
    void* p = aig::AllocStubPageFor(siteVa, handlerVa, resumeVa, detail, cap);
    if (!p) return 0u;
    if (outVa) *outVa = (unsigned)(ULONG_PTR)p;
    return 1u;
}
extern "C" __declspec(dllexport) void AigStubSearchFree(unsigned va) {
    if (va != 0u) VirtualFree((void*)(ULONG_PTR)va, 0, MEM_RELEASE);
}
// 0 candidates, 1 in_reach, 2 free_seen, 3 occupied, 4 alloc_failed, 5 rejected_site, 6 rejected_call,
// 7 rejected_resume, 8 delta, 9 side - the walk's own accounting, as the record carries it.
extern "C" __declspec(dllexport) unsigned AigStubStat(unsigned which) {
    switch (which) {
        case 0u: return aig::g_stubStats.candidates;
        case 1u: return aig::g_stubStats.inReach;
        case 2u: return aig::g_stubStats.freeSeen;
        case 3u: return aig::g_stubStats.occupied;
        case 4u: return aig::g_stubStats.allocFailed;
        case 5u: return aig::g_stubStats.rejectSite;
        case 6u: return aig::g_stubStats.rejectCall;
        case 7u: return aig::g_stubStats.rejectResume;
        case 8u: return aig::g_stubStats.delta;
        case 9u: return aig::g_stubStats.side;
        default: return 0u;
    }
}
extern "C" __declspec(dllexport) const char* AigCallStateName(unsigned st) {
    return aig::CallStateName(st);
}
extern "C" __declspec(dllexport) unsigned AigTestWindowAdd(unsigned va, const unsigned char* bytes,
                                                           unsigned len) {
    return aig::TestWindowAdd(va, bytes, len) ? 1u : 0u;
}
extern "C" __declspec(dllexport) void AigTestWindowReset() { aig::TestWindowReset(); }
extern "C" __declspec(dllexport) void AigSetTestEngine(unsigned on) { aig::g_testEngine = (on != 0u); }
extern "C" __declspec(dllexport) void AigSetInvokeSeam(void* fn) { aig::g_invokeSeam = (aig::FakeInvokeFn)fn; }
extern "C" __declspec(dllexport) void AigSetEnable(unsigned v, const char* src) {
    aig::g_enable = v;
    aig::g_enableSrc = src ? src : "seam";
}
extern "C" __declspec(dllexport) void AigSetRows(unsigned row0, unsigned row1, unsigned row2) {
    aig::g_rowsWanted[0] = (row0 != 0u);
    aig::g_rowsWanted[1] = (row1 != 0u);
    aig::g_rowsWanted[2] = (row2 != 0u);
}
extern "C" __declspec(dllexport) void AigSetProductSessionForTest(
    const LssSessionStateV1* state, unsigned providerPresent) {
    aig::g_productSessionRequired = 1u;
    aig::g_productSessionConfigInvalid = false;
    aig::g_productSessionTestSeam = true;
    aig::g_productSessionTestProviderPresent = (providerPresent != 0u);
    aig::g_productSessionTestQueryOk = (state != 0);
    if (state) aig::g_productSessionTestState = *state;
    else ZeroMemory(&aig::g_productSessionTestState, sizeof(aig::g_productSessionTestState));
}
extern "C" __declspec(dllexport) void AigClearProductSessionForTest() {
    aig::g_productSessionTestSeam = false;
    aig::g_productSessionTestProviderPresent = false;
    aig::g_productSessionTestQueryOk = false;
    aig::g_productSessionRequired = 0u;
    aig::g_productSessionConfigInvalid = false;
    aig::g_productSessionStateGood = false;
    aig::g_productSessionStateSeen = false;
    aig::g_productSessionFailure = "not_required";
    ZeroMemory(&aig::g_productSessionTestState, sizeof(aig::g_productSessionTestState));
}
extern "C" __declspec(dllexport) unsigned AigProductSessionGoodForTest() {
    return aig::g_productSessionStateGood ? 1u : 0u;
}
extern "C" __declspec(dllexport) const char* AigProductSessionFailureForTest() {
    return aig::g_productSessionFailure;
}
extern "C" __declspec(dllexport) unsigned AigParseConfig(const char* text, unsigned len) {
    aig::ParsedConfig c;
    aig::ParseConfigText(text, len, &c);
    aig::g_cfg = c;
    return (c.enable & 1u) | ((c.inset & 0x3Fu) << 1) | ((c.size & 0x7Fu) << 7) |
           ((c.rows[1] ? 1u : 0u) << 14) | ((c.rows[2] ? 1u : 0u) << 15) |
           ((c.enableSet ? 1u : 0u) << 16) | ((c.rowsSeen ? 1u : 0u) << 17) |
           ((c.cap & 0x3Fu) << 18) | ((c.rows[0] ? 1u : 0u) << 24);
}
extern "C" __declspec(dllexport) void AigRunHandler(void* form) {
    // Existing legacy test export: explicit populated native rows, not a production fallback.
    aig::Val values[aig::kRowCount * aig::kNativeValuesPerRow];
    memset(values, 0, sizeof(values));
    for (unsigned i = 0u; i < aig::kRowCount * aig::kNativeValuesPerRow; ++i) {
        values[i].type = aig::kValString; values[i].v.str = "native_selftest_active";
    }
    for (unsigned r = 0u; r < aig::kRowCount; ++r) {
        values[r * aig::kNativeValuesPerRow + 6u].type = aig::kValBool;
        values[r * aig::kNativeValuesPerRow + 6u].v.num = 0.0;
    }
    unsigned stack[15]; memset(stack, 0, sizeof(stack));
    stack[0x34u / 4u] = (unsigned)(ULONG_PTR)values;
    stack[0x38u / 4u] = (unsigned)(ULONG_PTR)(values + aig::kRowCount * aig::kNativeValuesPerRow);
    ::AigOnPublish(form, stack);
}
// THE SESSION-SHAPE SEAM (section 6b). `count < 0` = an unreadable session (a null manager pointer);
// otherwise the count word is set exactly where the engine keeps it. The game path never calls this.
extern "C" __declspec(dllexport) void AigSetSessionForTest(int count) {
    static unsigned char synthNet[0x2000];
    static unsigned synthNetGlobal = 0u;
    memset(synthNet, 0, sizeof(synthNet));
    aig::g_sessionGlobalVa = (unsigned)(ULONG_PTR)&synthNetGlobal;
    if (count < 0) {
        synthNetGlobal = 0u;
    } else {
        synthNetGlobal = (unsigned)(ULONG_PTR)synthNet;
        const unsigned mi = (unsigned)(ULONG_PTR)synthNet + aig::kMatchInternalOffset;
        *(unsigned*)(ULONG_PTR)(mi + aig::kSessionTableBaseOffset) = 0x00C0FFEEu;
        *(unsigned*)(ULONG_PTR)(mi + aig::kSessionTableCountOffset) = (unsigned)count;
    }
}
extern "C" __declspec(dllexport) void AigRestoreSessionSeam() {
    aig::g_sessionGlobalVa = aig::kManagerGlobal;
}
extern "C" __declspec(dllexport) unsigned AigSessionShapeZero() { return aig::g_sessionShapeZero; }
extern "C" __declspec(dllexport) unsigned AigSessionShapeHeld() { return aig::g_sessionShapeHeld; }
// ---------------------------------------------------------------------------
// Kind store, row decisions, and retirement counters
// ---------------------------------------------------------------------------
// THE KIND STORE (section 5c).  `AigKindStorePath` is the path the module RESOLVED (or the seam's);
// `AigKindStoreTested` the path it TESTED; `AigKindStoreSrc` the state of the read; the two raw
// values and sources are the FILE's own text, so a case compares this module's reading with
// lobby party presentation's `AI_KIND_CONFIG` line field by field.
extern "C" __declspec(dllexport) unsigned AigKindStorePath(char* out, unsigned cap) {
    if (!out || cap == 0u) return 0u;
    lstrcpynA(out, aig::g_kindStorePath, (int)cap);
    return (unsigned)lstrlenA(out);
}
extern "C" __declspec(dllexport) unsigned AigKindStoreTested(char* out, unsigned cap) {
    if (!out || cap == 0u) return 0u;
    lstrcpynA(out, aig::g_kindStoreTested, (int)cap);
    return (unsigned)lstrlenA(out);
}
extern "C" __declspec(dllexport) const char* AigKindStoreSrc() { return aig::g_kindStoreSrc; }
extern "C" __declspec(dllexport) const char* AigKindKeyAt(unsigned c) {
    return (c < aig::kCompanionRows) ? aig::kKindKeys[c] : "";
}
extern "C" __declspec(dllexport) unsigned AigCompanionRows() { return aig::kCompanionRows; }
extern "C" __declspec(dllexport) unsigned AigCompanionOfRow(unsigned row) {
    return aig::CompanionOfRow(row);
}
extern "C" __declspec(dllexport) unsigned AigKindOfCompanion(unsigned c) {
    return (c < aig::kCompanionRows) ? (unsigned)(unsigned long)aig::g_kind[c].kind : 0u;
}
extern "C" __declspec(dllexport) unsigned AigKindSawCompanion(unsigned c) {
    return (c < aig::kCompanionRows && aig::g_kind[c].saw) ? 1u : 0u;
}
extern "C" __declspec(dllexport) const char* AigKindRawAt(unsigned c) {
    return (c < aig::kCompanionRows) ? aig::g_kind[c].raw : "";
}
extern "C" __declspec(dllexport) const char* AigKindSrcAt(unsigned c) {
    return (c < aig::kCompanionRows) ? aig::g_kind[c].src : "";
}
// THE DECISION ITSELF: 0 = ours, 1 = not ours (a declared OPEN/HUMAN), 2 = unreadable (a PRESENT
// declaration this build cannot read: the whole update is stopped), 3 = unknown (never decided yet).
extern "C" __declspec(dllexport) unsigned AigRowOwner(unsigned row) { return aig::RowOwnerOf(row); }
extern "C" __declspec(dllexport) const char* AigRowOwnerName(unsigned row) {
    return aig::RowOwnerName(aig::RowOwnerOf(row));
}
extern "C" __declspec(dllexport) unsigned AigKindBlocked() {
    unsigned c = 0u;
    return aig::KindBlocked(&c) ? (c + 1u) : 0u;    // 1-based companion, 0 = nothing blocks
}
// THE RETIREMENT (section 9c): how many cells lost BOTH copies with the movie's own confirmation,
// how many could not be confirmed (their ledger bit stays set), and how many cells were left
// uncomposed because their row is not ours.
extern "C" __declspec(dllexport) unsigned AigRetired() { return aig::g_retired; }
extern "C" __declspec(dllexport) unsigned AigRetireRefused() { return aig::g_retireRefused; }
extern "C" __declspec(dllexport) unsigned AigNotOursCells() { return aig::g_notOursCells; }
extern "C" __declspec(dllexport) unsigned AigKindBlockedPublishes() {
    return aig::g_kindBlockedPublishes;
}
extern "C" __declspec(dllexport) unsigned AigGuardKindUnreadable() {
    return aig::g_guardCounts[aig::kGuardKindUnreadable];
}
extern "C" __declspec(dllexport) unsigned AigGuardRetireUnconfirmed() {
    return aig::g_guardCounts[aig::kGuardRetireUnconfirmed];
}
// THE PARSER ITSELF, driven by the self-test over lobby party presentation's own value table (the mirror is only
// worth something if the same table produces the same states in BOTH modules).
extern "C" __declspec(dllexport) int AigParseKindForTest(const char* v) { return aig::ParseAiKind(v); }
extern "C" __declspec(dllexport) const char* AigKindRefusalNameForTest(int kind) {
    return aig::AiKindRefusalName(kind);
}
extern "C" __declspec(dllexport) unsigned AigKindTokenMaxForTest() { return aig::kAiKindTokenMax; }
extern "C" __declspec(dllexport) unsigned AigKindRawMaxForTest() { return aig::kAiKindRawMax; }
extern "C" __declspec(dllexport) unsigned AigKindAbsentForTest() {
    return (unsigned)(unsigned long)aig::kAiKindAbsent;
}
extern "C" __declspec(dllexport) unsigned AigKindInertUnknownForTest() {
    return (unsigned)(unsigned long)aig::kAiKindInertUnknown;
}
extern "C" __declspec(dllexport) unsigned AigKindInertSoloForTest() {
    return (unsigned)(unsigned long)aig::kAiKindInertSolo;
}
extern "C" __declspec(dllexport) unsigned AigKindInertMalformedForTest() {
    return (unsigned)(unsigned long)aig::kAiKindInertMalformed;
}
// ... and the CHANGE GATE's own two counters, so the self-test can prove that an unchanged store is
// not re-read (`unchanged` grows) while a changed one is picked up by the very next publish.
extern "C" __declspec(dllexport) unsigned AigKindStoreLoadsForTest() { return aig::g_kindStoreLoads; }
extern "C" __declspec(dllexport) unsigned AigKindStoreUnchangedForTest() {
    return aig::g_kindStoreUnchanged;
}
// Derive the fixture path from the same root and keep it separate from the
// operator settings file.
extern "C" __declspec(dllexport) unsigned AigSelfTestFixturePath(const char* leaf, char* out,
                                                                 unsigned cap) {
    if (!out || cap == 0u || !leaf || !leaf[0]) return 0u;
    out[0] = '\0';
    char root[MAX_PATH * 2];
    root[0] = '\0';
    if (!aig::WorkspaceRootOf(aig::g_modulePath, root, sizeof(root))) return 0u;
    _snprintf(out, cap - 1u, "%swork\\companion_loadout_selftest\\%s", root, leaf);
    out[cap - 1u] = '\0';
    return (unsigned)lstrlenA(out);
}
// ---------------------------------------------------------------------------
// Configured loadout and availability diagnostics
// ---------------------------------------------------------------------------
// THE CONFIGURED STATE, per slot, exactly as the FILE spells it (mirroring the kind's own exports, so
// a case compares this module's reading of ONE store with lobby party presentation's, field by field).
extern "C" __declspec(dllexport) const char* AigGearKeyAt(unsigned c) {
    return (c < aig::kCompanionRows) ? aig::kGearKeys[c] : "";
}
extern "C" __declspec(dllexport) const char* AigHeroKeyAt(unsigned c) {
    return (c < aig::kCompanionRows) ? aig::kHeroKeys[c] : "";
}
extern "C" __declspec(dllexport) const char* AigLevelKeyAt(unsigned c) {
    return (c < aig::kCompanionRows) ? aig::kLevelKeys[c] : "";
}
extern "C" __declspec(dllexport) unsigned AigGearCount(unsigned c) {
    return (c < aig::kCompanionRows && aig::g_gear[c].set) ? aig::g_gear[c].count : 0u;
}
extern "C" __declspec(dllexport) unsigned AigGearId(unsigned c, unsigned k) {
    if (c >= aig::kCompanionRows || k >= aig::kWargearCellsMax) return 0u;
    return (aig::g_gear[c].set && k < aig::g_gear[c].count) ? aig::g_gear[c].id[k] : 0u;
}
extern "C" __declspec(dllexport) unsigned AigGearSet(unsigned c) {
    return (c < aig::kCompanionRows && aig::g_gear[c].set) ? 1u : 0u;
}
extern "C" __declspec(dllexport) unsigned AigGearSaw(unsigned c) {
    return (c < aig::kCompanionRows && aig::g_gear[c].saw) ? 1u : 0u;
}
extern "C" __declspec(dllexport) const char* AigGearRawAt(unsigned c) {
    return (c < aig::kCompanionRows) ? aig::g_gear[c].raw : "";
}
extern "C" __declspec(dllexport) const char* AigGearSrcAt(unsigned c) {
    return (c < aig::kCompanionRows) ? aig::g_gear[c].src : "";
}
extern "C" __declspec(dllexport) unsigned AigHeroSet(unsigned c) {
    return (c < aig::kCompanionRows && aig::g_hero[c].set) ? 1u : 0u;
}
extern "C" __declspec(dllexport) unsigned AigHeroId(unsigned c) {
    return (c < aig::kCompanionRows) ? aig::g_hero[c].id : 0u;
}
extern "C" __declspec(dllexport) const char* AigHeroSrcAt(unsigned c) {
    return (c < aig::kCompanionRows) ? aig::g_hero[c].src : "";
}
extern "C" __declspec(dllexport) const char* AigLevelRawAt(unsigned c) {
    return (c < aig::kCompanionRows) ? aig::g_level[c].raw : "";
}
extern "C" __declspec(dllexport) const char* AigLevelSrcAt(unsigned c) {
    return (c < aig::kCompanionRows) ? aig::g_level[c].src : "";
}
// THE ONE STATEMENT THIS GATE MAKES ABOUT THE LEVEL: none is measured, so none is applied.
extern "C" __declspec(dllexport) const char* AigGearLevelRule() { return aig::kGearLevelRule; }
// THE GATE ITSELF, cell by cell: 1 = draw the item's own measured art, 0 = neutral.  The refusal NAME
// is returned through the second export, so the self-test asserts the NAME and not merely the answer.
extern "C" __declspec(dllexport) unsigned AigGearCellDraw(unsigned row, unsigned cell) {
    if (row >= aig::kRowCount || cell >= aig::kCellCount) return 0u;
    aig::GearCell g;
    aig::GearPlanCell(row, cell, &g);
    return g.draw ? 1u : 0u;
}
extern "C" __declspec(dllexport) const char* AigGearCellRefusal(unsigned row, unsigned cell) {
    if (row >= aig::kRowCount || cell >= aig::kCellCount) return "(row)";
    aig::GearCell g;
    aig::GearPlanCell(row, cell, &g);
    return g.refusal ? g.refusal : "none";
}
extern "C" __declspec(dllexport) unsigned AigGearCellOrdinal(unsigned row, unsigned cell) {
    if (row >= aig::kRowCount || cell >= aig::kCellCount) return 0u;
    aig::GearCell g;
    aig::GearPlanCell(row, cell, &g);
    return g.ordinal;
}
extern "C" __declspec(dllexport) unsigned AigGearCellPage(unsigned row, unsigned cell) {
    if (row >= aig::kRowCount || cell >= aig::kCellCount) return 0u;
    aig::GearCell g;
    aig::GearPlanCell(row, cell, &g);
    return g.page;
}
extern "C" __declspec(dllexport) unsigned AigGearCellToken(unsigned row, unsigned cell, char* out,
                                                           unsigned cap) {
    if (!out || cap == 0u) return 0u;
    out[0] = '\0';
    if (row >= aig::kRowCount || cell >= aig::kCellCount) return 0u;
    aig::GearCell g;
    aig::GearPlanCell(row, cell, &g);
    if (!g.draw) return 0u;
    lstrcpynA(out, g.token, (int)cap);
    return (unsigned)lstrlenA(out);
}
// THE TABLE'S OWN STATE, as THIS MODULE read it (never as the artefact claims it): the state string,
// the named refusal, the counts, and BOTH hashes - the one the header declares and the one computed
// here over the bytes after the first LF, so a case can read a mismatch as a mismatch.
extern "C" __declspec(dllexport) const char* AigGearTableSrc() {
    return aig::g_gearTable.src ? aig::g_gearTable.src : "(none)";
}
extern "C" __declspec(dllexport) const char* AigGearTableRefusal() {
    return aig::g_gearTable.why ? aig::g_gearTable.why : "none";
}
extern "C" __declspec(dllexport) unsigned AigGearTableEntries() { return aig::g_gearTable.entries; }
extern "C" __declspec(dllexport) unsigned AigGearTableMin() { return aig::g_gearTable.minOrdinal; }
extern "C" __declspec(dllexport) unsigned AigGearTableMax() { return aig::g_gearTable.maxOrdinal; }
extern "C" __declspec(dllexport) const char* AigGearTableSha() { return aig::g_gearTable.sha; }
extern "C" __declspec(dllexport) const char* AigGearTableWant() { return aig::g_gearTable.want; }
extern "C" __declspec(dllexport) unsigned AigGearTablePath(char* out, unsigned cap) {
    if (!out || cap == 0u) return 0u;
    lstrcpynA(out, aig::g_gearTable.path, (int)cap);
    return (unsigned)lstrlenA(out);
}
extern "C" __declspec(dllexport) const char* AigGearTableRelPath() {
    return aig::kWargearTableRelPath;
}
extern "C" __declspec(dllexport) const char* AigGearArtPrefix() { return aig::kWargearArtPrefix; }
extern "C" __declspec(dllexport) unsigned AigGearEntriesMax() { return aig::kWargearEntriesMax; }
// Expose the table-reader bounds so fixtures use the same limits.
extern "C" __declspec(dllexport) unsigned AigGearHeaderMax() { return aig::kWargearHeaderMax; }
extern "C" __declspec(dllexport) unsigned AigGearEntryLineMax() { return aig::kWargearEntryLineMax; }
extern "C" __declspec(dllexport) unsigned AigGearCountsMax() { return aig::kWargearCountsMax; }
extern "C" __declspec(dllexport) unsigned AigGearCellsMax() { return aig::kWargearCellsMax; }
extern "C" __declspec(dllexport) unsigned AigGearNameCount() { return aig::kGearRefusalNameCount; }
extern "C" __declspec(dllexport) const char* AigGearNameAt(unsigned i) {
    return (i < aig::kGearRefusalNameCount) ? aig::kGearRefusalNames[i] : "";
}
extern "C" __declspec(dllexport) unsigned AigGearNameCountAt(unsigned i) {
    return (i < aig::kGearRefusalNameCount) ? aig::g_gearNameCounts[i] : 0u;
}
extern "C" __declspec(dllexport) unsigned AigGearCells() { return aig::g_gearCells; }
extern "C" __declspec(dllexport) unsigned AigGearRefused() { return aig::g_gearRefused; }
// Export consumed cells, configured-position placement, and row-level refusal
// so diagnostics can report the plan without inferring it from cell lines.
extern "C" __declspec(dllexport) unsigned AigGearEmptyCells() { return aig::g_gearEmpty; }
extern "C" __declspec(dllexport) unsigned AigGearPlanPos(unsigned row, unsigned cell) {
    if (row >= aig::kRowCount || cell >= aig::kCellCount) return aig::kGearPlanNone;
    aig::GearRowPlan plan;
    aig::GearPlanRow(row, &plan);
    return plan.pos[cell];
}
extern "C" __declspec(dllexport) unsigned AigGearPlanCount(unsigned row) {
    if (row >= aig::kRowCount) return 0u;
    aig::GearRowPlan plan;
    aig::GearPlanRow(row, &plan);
    return plan.count;
}
extern "C" __declspec(dllexport) unsigned AigGearPlanEmptyMask(unsigned row) {
    if (row >= aig::kRowCount) return 0u;
    aig::GearRowPlan plan;
    aig::GearPlanRow(row, &plan);
    return plan.empty;
}
extern "C" __declspec(dllexport) const char* AigGearPlanRefusal(unsigned row) {
    if (row >= aig::kRowCount) return "(row)";
    aig::GearRowPlan plan;
    aig::GearPlanRow(row, &plan);
    return plan.refusal ? plan.refusal : "none";
}
extern "C" __declspec(dllexport) unsigned AigGearPlanAt(unsigned row) {
    if (row >= aig::kRowCount) return 0u;
    aig::GearRowPlan plan;
    aig::GearPlanRow(row, &plan);
    return plan.refusal ? plan.at : 0u;
}
// THE CELL TABLE'S OWN STATE, exactly as the art table's: the state, the named refusal, the counts and
// BOTH hashes, so a case reads the placement's own artefact the same way it reads the art's.
extern "C" __declspec(dllexport) const char* AigCellTableSrc() {
    return aig::g_cellTable.src ? aig::g_cellTable.src : "(none)";
}
extern "C" __declspec(dllexport) const char* AigCellTableRefusal() {
    return aig::g_cellTable.why ? aig::g_cellTable.why : "none";
}
extern "C" __declspec(dllexport) unsigned AigCellTableEntries() { return aig::g_cellTable.entries; }
extern "C" __declspec(dllexport) unsigned AigCellTableMin() { return aig::g_cellTable.minOrdinal; }
extern "C" __declspec(dllexport) unsigned AigCellTableMax() { return aig::g_cellTable.maxOrdinal; }
extern "C" __declspec(dllexport) const char* AigCellTableSha() { return aig::g_cellTable.sha; }
extern "C" __declspec(dllexport) const char* AigCellTableWant() { return aig::g_cellTable.want; }
extern "C" __declspec(dllexport) unsigned AigCellTablePath(char* out, unsigned cap) {
    if (!out || cap == 0u) return 0u;
    lstrcpynA(out, aig::g_cellTable.path, (int)cap);
    return (unsigned)lstrlenA(out);
}
extern "C" __declspec(dllexport) const char* AigCellTableRelPath() { return aig::kWargearCellRelPath; }
extern "C" __declspec(dllexport) unsigned AigCellSlotCount() { return aig::kWargearSlotCount; }
extern "C" __declspec(dllexport) const char* AigCellSlotName(unsigned i) {
    return (i < aig::kWargearSlotCount) ? aig::kWargearSlotNames[i] : "";
}
// ... the CELLS a class owns, so the self-test asserts the engine's own map rather than restating it.
extern "C" __declspec(dllexport) unsigned AigCellSlotCell(unsigned i, unsigned j) {
    if (i >= aig::kWargearSlotCount || j >= aig::kWargearSlotCounts[i]) return 0xFFFFFFFFu;
    return aig::kWargearSlotCells[i][j];
}
extern "C" __declspec(dllexport) unsigned AigCellSlotCellCount(unsigned i) {
    return (i < aig::kWargearSlotCount) ? aig::kWargearSlotCounts[i] : 0u;
}
// ... THE CELL TABLE'S TWO SEAMS (self-test only, never set in a game), exactly as the art table's.
extern "C" __declspec(dllexport) void AigSetCellTableTextForTest(const char* text) {
    aig::g_cellTableSeamText = text;
    aig::g_cellTable.loaded = false;
}
extern "C" __declspec(dllexport) void AigSetCellTablePathForTest(const char* path) {
    lstrcpynA(aig::g_cellTableSeamPath, path ? path : "", sizeof(aig::g_cellTableSeamPath));
    aig::g_cellTable.loaded = false;
}
extern "C" __declspec(dllexport) unsigned AigCellTableReloadForTest() {
    return aig::CellTableEnsure(true) ? 1u : 0u;
}
extern "C" __declspec(dllexport) unsigned AigGearRowsPlanned() { return aig::g_gearRows; }
extern "C" __declspec(dllexport) unsigned AigGuardWargearTable() {
    return aig::g_guardCounts[aig::kGuardWargearTable];
}
extern "C" __declspec(dllexport) unsigned AigGuardWargearCell() {
    return aig::g_guardCounts[aig::kGuardWargearCell];
}
// THE TABLE'S TWO SEAMS (self-test only, never set in a game): a table BODY parsed exactly as a
// file's would be, and a PATH so the REAL reader is driven against a fixture.  `force` re-reads.
extern "C" __declspec(dllexport) void AigSetGearTableTextForTest(const char* text) {
    aig::g_gearTableSeamText = text;
    aig::g_gearTable.loaded = false;
}
extern "C" __declspec(dllexport) void AigSetGearTablePathForTest(const char* path) {
    lstrcpynA(aig::g_gearTableSeamPath, path ? path : "", sizeof(aig::g_gearTableSeamPath));
    aig::g_gearTable.loaded = false;
}
extern "C" __declspec(dllexport) unsigned AigGearTableReloadForTest() {
    return aig::GearTableEnsure(true) ? 1u : 0u;
}
extern "C" __declspec(dllexport) unsigned AigSha256TextHexForTest(const char* text, char* out,
                                                                  unsigned cap) {
    return aig::Sha256TextHex(text, out, cap) ? 1u : 0u;
}
// ... and the gate's own counters are cleared with the module's, so one fixture cannot inherit another
// fixture's census (the reset below is the ONE place that does it).
extern "C" __declspec(dllexport) void AigGearResetForTest() {
    aig::g_gearCells = 0u;
    aig::g_gearRefused = 0u;
    aig::g_gearEmpty = 0u;
    aig::g_gearRows = 0u;
    aig::g_gearLastRefusal = "none";
    for (unsigned i = 0; i < aig::kRowCount; ++i) {
        aig::g_gearRowPlan[i] = 0u;
        aig::g_gearRowPlanKey[i] = 0u;
        aig::g_gearRowRefusal[i] = "none";
    }
    for (unsigned i = 0; i < aig::kGearRefusalNameCount; ++i) {
        aig::g_gearNameCounts[i] = 0u;
        aig::g_gearNameLogged[i] = false;
    }
}
extern "C" __declspec(dllexport) void AigResetCounters() {
    aig::g_hits = 0; aig::g_publishes = 0; aig::g_composed = 0; aig::g_cells = 0; aig::g_calls = 0;
    aig::g_refusals = 0; aig::g_reentrancy = 0; aig::g_missing = 0;
    aig::g_already = 0; aig::g_emptyPublishes = 0;
    aig::g_probeIgnored = 0; aig::g_probePresent = 0; aig::g_probeUnknown = 0;
    aig::g_movieChanged = 0;
    aig::g_dropped = 0;
    aig::g_retired = 0; aig::g_retireRefused = 0; aig::g_notOursCells = 0;
    aig::g_kindBlockedPublishes = 0;
    // ... and section 5d's own counters and plans, cleared in the SAME place: one reset, one lifetime,
    // so no fixture can inherit another's census or another's row plan.
    aig::g_gearCells = 0u; aig::g_gearRefused = 0u; aig::g_gearEmpty = 0u; aig::g_gearRows = 0u;
    aig::g_gearLastRefusal = "none";
    for (unsigned i = 0; i < aig::kRowCount; ++i) {
        aig::g_gearRowPlan[i] = 0u;
        aig::g_gearRowPlanKey[i] = 0u;
        aig::g_gearRowRefusal[i] = "none";
    }
    for (unsigned i = 0; i < aig::kGearRefusalNameCount; ++i) {
        aig::g_gearNameCounts[i] = 0u;
        aig::g_gearNameLogged[i] = false;
    }
    aig::g_kindStoreLoads = 0; aig::g_kindStoreChanges = 0; aig::g_kindStoreUnchanged = 0;
    aig::g_kindStoreErrors = 0;
    for (unsigned i = 0; i < aig::kRowCount; ++i) aig::g_rowOwnerPrev[i] = aig::kRowOwnerUnknown;
    for (unsigned i = 0; i < aig::kGuardCount; ++i) {
        aig::g_guardCounts[i] = 0u; aig::g_guardLogged[i] = false;
    }
    aig::g_refuseReason = "none";
    for (unsigned i = 0; i < 6u; ++i) aig::g_lastAl[i] = -1;
}
#if !defined(LSS_UNIFIED_RUNTIME)
extern "C" __declspec(dllexport) int AigSelfTest(char* detail, unsigned cap);
#endif

// ===========================================================================
// 13. Verify path resolution and the standalone attach entry.
extern "C" __declspec(dllexport) unsigned AigModulePath(char* out, unsigned cap) {
    if (!out || cap == 0u) return 0u;
    lstrcpynA(out, aig::g_modulePath, (int)cap);
    return (unsigned)lstrlenA(out);
}
extern "C" __declspec(dllexport) unsigned AigExePathHere(char* out, unsigned cap) {
    if (!out || cap == 0u) return 0u;
    lstrcpynA(out, aig::g_exePath, (int)cap);
    return (unsigned)lstrlenA(out);
}
extern "C" __declspec(dllexport) unsigned AigLogPath(char* out, unsigned cap) {
    if (!out || cap == 0u) return 0u;
    lstrcpynA(out, aig::g_logPath, (int)cap);
    return (unsigned)lstrlenA(out);
}
extern "C" __declspec(dllexport) const char* AigLogSource() { return aig::g_logSrc; }
extern "C" __declspec(dllexport) unsigned AigLogRefused() { return aig::g_logRefused; }
extern "C" __declspec(dllexport) unsigned AigConfigPathTested(char* out, unsigned cap) {
    if (!out || cap == 0u) return 0u;
    lstrcpynA(out, aig::g_configPathTested, (int)cap);
    return (unsigned)lstrlenA(out);
}
extern "C" __declspec(dllexport) const char* AigConfigSource() { return aig::g_configSrc; }
// how many times DLL_PROCESS_ATTACH was seen: the self-test host reads it BEFORE it calls anything,
// so `>= 1` is the proof that this module installs itself when it is loaded.
extern "C" __declspec(dllexport) unsigned AigAttachCount() { return aig::g_attach; }
// the seam: 0 = the production rule (the loaded module's own file name), 1 = the process executable.
// NOTHING in production sets it; the self-test uses it to show that the two rules DIFFER, and the
// mutation build (LSS_COMPANION_LOADOUT_MUTATION_EXE_PATHS) makes rule 1 the compiled behaviour so that the build
// can require the checks to FAIL against it.
extern "C" __declspec(dllexport) void AigSetPathRule(unsigned rule) {
    aig::g_pathRule = (rule == aig::kPathRuleProcessExe) ? aig::kPathRuleProcessExe
                                                        : aig::kPathRuleModule;
}
extern "C" __declspec(dllexport) unsigned AigPathRule() { return aig::g_pathRule; }
// the synthetic drivers: the same functions the production path calls, on caller-supplied paths
extern "C" __declspec(dllexport) unsigned AigConfigPathFor(const char* modulePath, const char* exePath,
                                                           unsigned rule, char* out, unsigned cap) {
    bool resolved = false;
    return aig::ConfigPathFor(modulePath, exePath, rule, out, cap, &resolved) ? 1u : 0u;
}
// Verify the named unresolved-configuration refusal.
extern "C" __declspec(dllexport) unsigned AigConfigTestedFor(const char* modulePath,
                                                             const char* exePath, unsigned rule,
                                                             char* out, unsigned cap) {
    return aig::ConfigTestedFor(modulePath, exePath, rule, out, cap);
}
extern "C" __declspec(dllexport) unsigned AigLogChooseFor(const char* modulePath, const char* exePath,
                                                          unsigned rule, unsigned long pid,
                                                          char* out, unsigned cap, char* srcOut,
                                                          unsigned srcCap, unsigned* refusedOut) {
    const char* src = "unresolved";
    unsigned refused = 0u;
    const bool ok = aig::ChooseLogPathFor(modulePath, exePath, rule, pid, out, cap, &src, &refused);
    if (srcOut && srcCap) lstrcpynA(srcOut, src, (int)srcCap);
    if (refusedOut) *refusedOut = refused;
    return ok ? 1u : 0u;
}
extern "C" __declspec(dllexport) unsigned AigLogCandidateFor(const char* modulePath, const char* exePath,
                                                             unsigned rule, unsigned long pid,
                                                             unsigned index, char* out, unsigned cap,
                                                             char* srcOut, unsigned srcCap,
                                                             unsigned* refusedOut) {
    const char* src = "unresolved";
    unsigned refused = 0u;
    const bool ok = aig::LogCandidateAt(modulePath, exePath, rule, pid, index, out, cap, &src, &refused);
    if (srcOut && srcCap) lstrcpynA(srcOut, src, (int)srcCap);
    if (refusedOut) *refusedOut = refused;
    return ok ? 1u : 0u;
}
extern "C" __declspec(dllexport) unsigned AigSteamPath(const char* p) {
    return aig::SteamPath(p) ? 1u : 0u;
}

// The loader calls LoadLibraryA, so install from DLL_PROCESS_ATTACH. The
// mutation fixture can omit this entry to verify attach-time installation.
#if defined(LSS_UNIFIED_RUNTIME)
namespace lss { namespace runtime {
bool BuildHostLobbyGearImages(unsigned hero, const unsigned* ordinals, unsigned count,
                              const unsigned* cells, lobby::HostLobbyDraw* out) {
    return aig::BuildHostLobbyGearImages(hero, ordinals, count, cells, out);
}
ComponentStatus StartCompanionLoadoutDisplay(const RuntimeContext& context) {
    if (!context.runtime_module || !context.startup_settings)
        return {ComponentState::Failed, "companion_loadout_display_context_missing"};
    HMODULE self = 0;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            (LPCSTR)(void*)&StartCompanionLoadoutDisplay, &self) || self != context.runtime_module)
        return {ComponentState::Failed, "companion_loadout_display_module_mismatch"};
    aig::g_runtimeImage = context.runtime_module;
    ++aig::g_attach;
    if (!aig::GearTableEnsure(true))
        return {ComponentState::Failed, "companion_art_table_invalid"};
    if (!aig::CellTableEnsure(true))
        return {ComponentState::Failed, "companion_cell_table_invalid"};
    if (aig::Install()) {
        InterlockedExchange(&aig::g_hostGearCatalogReady, 1);
        return {ComponentState::Ready, "companion_loadout_display_ready"};
    }
    if (aig::g_enable != 1u) return {ComponentState::Disabled, "companion_loadout_display_disabled"};
    return {ComponentState::Failed, aig::g_refuseReason && aig::g_refuseReason[0]
        ? aig::g_refuseReason : "companion_loadout_display_install_failed"};
}
ComponentStatus StopCompanionLoadoutDisplay() {
    InterlockedExchange(&aig::g_hostGearCatalogReady, 0);
    if (aig::g_installed || aig::g_stubMem)
        return {ComponentState::Failed, "companion_loadout_display_quiescence_unproven"};
    return {ComponentState::Stopped, "companion_loadout_display_stopped"};
}
} } // namespace lss::runtime
#elif !defined(LSS_COMPANION_LOADOUT_MUTATION_NO_DLLMAIN)
BOOL APIENTRY DllMain(HMODULE self, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(self);
        aig::g_attach++;
        aig::Install();
    } else if (reason == DLL_PROCESS_DETACH) {
        aig::Uninstall();
    }
    return TRUE;
}
#endif
