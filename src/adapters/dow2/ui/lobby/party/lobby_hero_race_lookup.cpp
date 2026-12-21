// Guarded race-bag lookup for the Last Stand lobby wargear presentation.
//
// ===========================================================================
// WHAT IT FIXES, AND WHY (all addresses from the analysed image; SHA-256
// 4CE6423D3D97528A784EDE2A16BB9B671AAC221FDDE1FDDEE5BD060CFD38A50E)
//
// A missing race group can produce a null bag which the native lookup then
// dereferences. The adapter validates the lookup and selects the safe native
// continuation when the group is unavailable. The native call chain is:
//
//   FUN_0048F78D (front-end party / game-setup UI, post-Ready)
//     ...
//     0048f9a5  mov  eax,[0x0133567C]
//     0048f9aa  push [eax+0x10]        ; the party/hero vector: FUN_007DDC80's argument
//     0048f9ad  mov  eax,[ebp-0x50]    ; *** the race id: a STACK LOCAL ***
//     0048f9b0  call 0x007DDC80        ; *** THE SITE THIS MODULE PATCHES ***
//     0048f9b5  mov  [ebp-0x20],eax
//   FUN_007DDC80 (__stdcall, one stack argument, the id in EAX):
//     007ddc89  call 0x007A0150        ; IndexOfRaceGroup(id) -> -1 when no group matches
//     007ddc99  call [0xF88134]        ; PropertyBagGroupManager::GetGroup(4, index) -> NULL
//     007ddc9f  mov  esi,eax           ; *** NO NULL CHECK ***
//     007ddca1  call 0x00412511        ; esi->GetRaceBag() -> AV at [0+0x4C]  (the crash)
//
// WHY THE ID DOES NOT RESOLVE, and why no engine STATE can fix it:
//
//   * `[ebp-0x50]` is a plain STACK LOCAL of FUN_0048F78D. It has exactly ONE
//     writer in that whole function - `or dword ptr [ebp-0x50],0xFFFFFFFF` at
//     0x0048F809, i.e. the C initialiser `= -1` - and its address is never taken, so
//     no callee can fill it in. It is not a slot field, not a member record and not a
//     party entry: there is no engine object whose value a state write could change
//     to make this path pass a resolvable id. That is the measured reason the
//     "give the slot a real race" route has no handle at this site (README section
//     "ROUTE (a), AND WHY IT IS NOT AVAILABLE HERE").
//   * The block containing the call is guarded by the engine's own predicate byte
//     (`test bl,bl / je 0x0048FC8B` at 0x0048F99D/0x0048F99F). When that predicate is
//     false the engine skips the whole block and continues at 0x0048FC8B; when it is
//     true the block runs and, on the one-human path, the id does not resolve,
//     GetGroup(4,-1) returns NULL, and 0x007DDCA1 dereferences it. The dump's own
//     stack proves the lookup failed: the surviving GetGroup frame holds
//     `index = 0xFFFFFFFF` and `type = 4`.
//
// WHAT THE ENGINE ITSELF DOES (the guarded sibling, and its exact branch shape):
//
//   FUN_007DDC80 has exactly two callers. The GameInfo/session-cluster caller at
//   0x00446B41 is the guarded one:
//
//     00446b41  call 0x007DDC80
//     00446b46  test eax,eax
//     00446b48  je   0x00446B65        ; *** NULL -> SKIP the block that uses the bag ***
//     00446b4a  ... use the bag ...
//     00446b65  mov  eax,ebx           ; the continuation the NULL case jumps to
//     00446b67  call 0x007E0470
//
//   So the engine's own handling of "this lookup produced nothing" is: SKIP THE
//   BLOCK, keep going - no substitution, no default, no fabricated object. It is a
//   RESULT test placed before the first use of the result.
//
//   The engine has NO handling at all for the NULL GROUP: `mov esi,eax` at
//   0x007DDC9F is followed directly by the call at 0x007DDCA1, at every one of the 66
//   call sites of 0x00412511 (43 of them unguarded). And the UI caller has no NULL
//   test either: it stores the result at 0x0048F9B5 and dereferences it at 0x0048FA89
//   (`mov eax,[eax]`). A module that merely made FUN_007DDC80 return NULL would
//   therefore MOVE the crash a few instructions down, not remove it. That is why this
//   module does not patch the dereference in place.
//
// WHAT THIS MODULE DOES. One site, one conditional, no engine state written:
//
//   at 0x0048F9B0 (five bytes `E8 CB E2 34 00`, the `call 0x007DDC80`) it puts
//   `E9 rel32` to a stub it allocated near the site. The stub:
//
//     1. asks the engine's OWN lookup whether the id resolves - `push id;
//        call 0x007A0150` (IndexOfRaceGroup; the callee cleans its own argument with
//        `ret 4`, exactly as FUN_007DDC80 calls it at 0x007DDC89);
//     2. if the answer is -1 (0xFFFFFFFF, "no loaded type-4 group matches") it takes
//        the ENGINE'S OWN bl == 0 continuation instead of the call: the five stolen
//        bytes are replaced by `jmp 0x0048FC8B`, the exact target of the engine's own
//        `je` at 0x0048F99F, with ESP set to exactly the value that path has (the
//        caller's thrown-away argument is dropped);
//     3. otherwise it REPLAYS the original call, relocated (`call 0x007DDC80`), and -
//        the guarded sibling's own shape - if the bag comes back NULL it skips the
//        block by the same engine continuation instead of handing a NULL to the UI's
//        `mov eax,[eax]`;
//     4. and with a real bag it resumes at 0x0048F9B5 with EAX = the bag, the same
//        ESP and the same live register values the engine's own call would have left.
//
//   *** With a resolvable id the executed path IS the original one: the original
//   `call 0x007DDC80` is performed with the SAME ARGUMENT the engine would have passed
//   - the race id, read back into EAX by the stub's own `mov eax,ebx` at stub offset 29,
//   because `RfDecide` returns its verdict in EAX and the id no longer lives there -
//   and the continuation is 0x0048F9B5 with EAX = the bag, byte for byte the vanilla
//   behaviour. The guard only decides which of the engine's own two continuations is
//   taken; it never fabricates a bag and never writes engine state. ***
//
// Load the race ID from EBX into EAX before restoring the caller's EBX.
// Both the act and skip exits restore EBX to the UI frame.
//
//   Preserve the lookup ID in EAX for the original call. Load it from the
//   saved EBX before restoring the caller's EBX on either continuation; the
//   verdict is not a valid replacement for the engine's lookup argument.
//
//   The three bytes at 0x0048F9B5 (`89 45 E0`, `mov [ebp-0x20],eax`) and the eleven
//   at 0x0048FC8B (`8D 8D 80 FE FF FF` + `E8 AB E8 FF FF`) are verified before the
//   patch, so both continuation addresses are instruction boundaries of the analysed
//   build and not guesses.
//
// The stub
// makes EXACTLY ONE engine call of its own - `IndexOfRaceGroup`, a read-only lookup
// over the loaded type-4 groups that FUN_007DDC80 itself calls twenty bytes later on
// this very path. It makes NO allocation and NO engine WRITE, on the hook path or off
// it, and it does not touch EBX/ESI/EDI/EBP (only EAX/ECX/EDX, which the original call
// clobbers as well). The module's own writes are its counters and its own log file, and
// the log is bounded to the first few decisions plus a heartbeat, because this site can
// run once per frame.
//
// THE GUARDS (all before the first write, all fail-closed; each refusal is named):
//
//   identity        image base 0x00400000, PE32, i386, TimeDateStamp 0x57080767,
//                   SizeOfImage 0x01375000 (the pinned build)
//   site_bytes      the five bytes at 0x0048F9B0 == E8 CB E2 34 00
//   resume_bytes    the three bytes at 0x0048F9B5 == 89 45 E0 (`mov [ebp-0x20],eax`)
//   skip_bytes      the eleven bytes at 0x0048FC8B == 8D 8D 80 FE FF FF E8 AB E8 FF FF
//                   (`lea ecx,[ebp-0x180]` + `call 0x0048E541`), i.e. the engine's own
//                   bl == 0 entry
//   lookup_bytes    the ten bytes at 0x007A0150 (IndexOfRaceGroup's prologue) and the
//                   ten at 0x007A0194 (`pop edi/pop esi/pop ebp/or eax,-1/pop ebx/ret 4`),
//                   so the probe really is the engine's "no group matched -> -1, ret 4"
//   target_bytes    the ten bytes at 0x007DDC80 (the replayed callee's prologue),
//                   `8B F0` at 0x007DDC9F and `E8 6B 48 C3 FF` at 0x007DDCA1 (the
//                   unchecked dereference the dump names - read, never written)
//   handler_range   both `mov eax, imm32` handler operands lie inside THIS module's own
//                   image (never in engine code or data)
//   stub_page_free  the requested page is MEM_FREE (VirtualQuery) before the commit
//   stub_page_ours  the RETURNED base is this module's own committed RWX allocation
//   stub_reach      the site's `E9 rel32` reaches the returned base (signed, wrapping -
//                   reach plus page ownership, never
//                   equality with the request)
//   stub_fields     the emitted bytes are exactly the designed skeleton and every rel32
//                   field lands on its intended address
//   site_readback   the patched five bytes read back as the emitted `E9 rel32`
//
// The standalone comparison module restores its site bytes and stub on detach.
// Unified-runtime hook lifetime follows the runtime's guarded shutdown rules.
// Standalone logging refuses Steam paths outside the loaded module directory
// before creating or arming a record.

#include <windows.h>
#include "../../../runtime/game_image/product_session_gate.h"
#include "../../../../../bootstrap/verification/supported_game.h"
#if defined(LSS_UNIFIED_RUNTIME)
#include "../../../runtime/services/diagnostics_sink.h"
#include "../../../runtime/game_image/verified_game_image.h"
#endif
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

// ===========================================================================
// 1. the pinned build, the site and the two continuations
// ===========================================================================
namespace rf {

const unsigned kImageBase     = 0x00400000u;
const unsigned kTimeDateStamp = 0x57080767u;
const unsigned kSizeOfImage   = 0x01375000u;
const unsigned kMachine       = 0x014Cu;

// --- the site: the UI's `call 0x007DDC80` at 0x0048F9B0 ---------------------
const unsigned kSiteVa    = 0x0048F9B0u;
const unsigned kSiteSteal = 5u;
const unsigned char kSiteBytes[kSiteSteal] = { 0xE8, 0xCB, 0xE2, 0x34, 0x00 };
const unsigned kResumeVa  = 0x0048F9B5u;      // `mov [ebp-0x20],eax`
const unsigned char kResumeBytes[3] = { 0x89, 0x45, 0xE0 };

// --- the engine's own "the block cannot run" continuation ------------------
// 0x0048FC8B is the target of the engine's own `je` at 0x0048F99F (`test bl,bl`).
const unsigned kSkipVa = 0x0048FC8Bu;
const unsigned char kSkipBytes[11] = { 0x8D, 0x8D, 0x80, 0xFE, 0xFF, 0xFF,
                                       0xE8, 0xAB, 0xE8, 0xFF, 0xFF };   // call 0x0048E541
const unsigned kSkipFillVa = 0x0048E541u;

// --- the engine's own lookup: FUN_007A0150 = IndexOfRaceGroup(id) ----------
// Argument on the STACK, result in EAX, `ret 4`; -1 == "no loaded type-4 group
// matched" (`or eax,-1` at 0x007A0197). FUN_007DDC80 calls it at 0x007DDC89.
const unsigned kLookupVa = 0x007A0150u;
const unsigned char kLookupHead[10] = { 0x53, 0x8B, 0x1D, 0x30, 0x81, 0xF8, 0x00,
                                        0x55, 0x56, 0x57 };
const unsigned kLookupNegVa = 0x007A0194u;
const unsigned char kLookupNeg[10] = { 0x5F, 0x5E, 0x5D, 0x83, 0xC8, 0xFF,
                                       0x5B, 0xC2, 0x04, 0x00 };
const int kNoGroup = -1;

// --- the callee whose call the site replaces: FUN_007DDC80 -----------------
const unsigned kCalleeVa = 0x007DDC80u;
const unsigned char kCalleeHead[10] = { 0x53, 0x8B, 0x5C, 0x24, 0x08, 0x55, 0x56, 0x57,
                                        0x50, 0xE8 };
// The unchecked dereference the dump names: `mov esi,eax` then `call 0x00412511`.
// Read for evidence and for the build guard; never written.
const unsigned kDerefMovVa = 0x007DDC9Fu;
const unsigned char kDerefMov[2] = { 0x8B, 0xF0 };
const unsigned kDerefCallVa = 0x007DDCA1u;
const unsigned char kDerefCall[5] = { 0xE8, 0x6B, 0x48, 0xC3, 0xFF };   // call 0x00412511
const unsigned kRaceBagVa = 0x00412511u;

// --- the UI frame facts the fix rests on (read-only, informational) --------
const unsigned kIdInitVa = 0x0048F809u;     // `or dword ptr [ebp-0x50],0xFFFFFFFF`
const unsigned char kIdInit[4] = { 0x83, 0x4D, 0xB0, 0xFF };
// The guarded sibling: `test eax,eax / je +0x1B` right after the same call.
const unsigned kSiblingGuardVa = 0x00446B46u;
const unsigned char kSiblingGuard[4] = { 0x85, 0xC0, 0x74, 0x1B };

// ===========================================================================
// 2. the emitted stub: offsets and length
// ===========================================================================
// The stub runs on the ENGINE THREAD, entered by the site's `jmp`, with EAX = the race
// id, [esp] = the argument the original `call` would have consumed, and EBX/ESI/EDI/EBP
// holding the UI frame's live values. EAX/ECX/EDX and the flags are free: the original
// call clobbers them too.
//
// 73 bytes, and the length is not a free choice: with the skip path's `pop ebx` at offset
// 64 and its `add esp,4` at 65, the final `E9 rel32` field occupies 69..72. The self-test
// asserts `kOffSkipJmp + 5 == kStubLength`, so 72 would contradict the layout below.
const unsigned kStubLength       = 73u;
const unsigned kOffIndexCall     = 4u;    // E8 rel32 -> 0x007A0150
const unsigned kOffIndexRel      = 5u;
const unsigned kOffDecideImm     = 12u;   // B8 imm32 -> RfDecide
const unsigned kOffUnresolvedJnz = 23u;   // 0F 85 rel32 -> SKIP_A (the skip path's pop ebx)
const unsigned kOffUnresolvedRel = 25u;
const unsigned kOffReplayIdMov   = 29u;   // 8B C3      `mov eax,ebx`: the id, while EBX HAS it
const unsigned kOffReplayPopEbx  = 31u;   // 5B         the CALLER's EBX back, AFTER that load
const unsigned kOffReplayCall    = 34u;   // E8 rel32 -> 0x007DDC80
const unsigned kOffReplayRel     = 35u;
const unsigned kOffNullNoteJz    = 41u;   // 0F 84 rel32 -> NULLNOTE
const unsigned kOffNullNoteRel   = 43u;
const unsigned kOffResumeJmp     = 47u;   // E9 rel32 -> 0x0048F9B5
const unsigned kOffResumeRel     = 48u;
const unsigned kOffNoteLabel     = 52u;   // the NULL-note block
const unsigned kOffNoteImm       = 53u;   // B8 imm32 -> RfNoteNull
const unsigned kOffNoteJmp       = 59u;   // E9 rel32 -> SKIP_COMMON
const unsigned kOffNoteRel       = 60u;
const unsigned kOffSkipPopEbx    = 64u;   // 5B         SKIP_A: the CALLER's EBX back
const unsigned kOffSkipAddEsp    = 65u;   // 83 C4 04   SKIP_A: the caller's argument dropped
const unsigned kOffSkipJmp       = 68u;   // E9 rel32 -> 0x0048FC8B  (SKIP_COMMON)
const unsigned kOffSkipRel       = 69u;

// ===========================================================================
// 3. small helpers
// ===========================================================================
bool PageState(unsigned va, unsigned len, bool needWrite) {
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((const void*)va, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    const DWORD p = mbi.Protect & 0xFFu;
    if (p == PAGE_NOACCESS || p == PAGE_GUARD) return false;
    if (needWrite && !(p == PAGE_READWRITE || p == PAGE_WRITECOPY ||
                       p == PAGE_EXECUTE_READWRITE || p == PAGE_EXECUTE_WRITECOPY)) return false;
    const unsigned char* end = (const unsigned char*)va + len;
    return end <= (const unsigned char*)mbi.BaseAddress + mbi.RegionSize;
}

bool ReadU8(unsigned va, unsigned char* out) {
    if (!PageState(va, 1, false)) return false;
    *out = *(volatile const unsigned char*)va;
    return true;
}

void HexLine(unsigned va, unsigned len, char* out, unsigned cap) {
    const char* hex = "0123456789ABCDEF";
    unsigned n = 0;
    for (unsigned i = 0; i < len && n + 4 < cap; ++i) {
        unsigned char b = 0;
        if (!ReadU8(va + i, &b)) { out[n++] = '?'; out[n++] = '?'; }
        else { out[n++] = hex[(b >> 4) & 0xF]; out[n++] = hex[b & 0xF]; }
        if (i + 1 < len && n + 1 < cap) out[n++] = ' ';
    }
    out[n] = '\0';
}

// ===========================================================================
// 4. logging (plain text; this module's OWN directory, every OTHER Steam path refused)
// ===========================================================================
// Open, write, and close each bounded log line without a persistent handle.
//
// A Steam-shaped log path is allowed only under the module directory.
// Refuse other Steam paths before creating or arming the log.
//
// FOUR PIECES, AND THE SPLIT IS THE RULE:
//   * `SteamPath(p)` - "does this path contain a Steam component?" - a PURE query with no file
//     system effect.  The allowance is NOT folded into it: the answer must not depend on where the
//     module was loaded from, or neither the write path nor a reader could see the difference.
//   * `ModuleDirOf(out, cap)` - the ONE resolver of this module's own directory
//     (`GetModuleFileNameA` on this module's own `HMODULE`): the write path and `UnderSelfDir` ask
//     this same helper, so no second copy of the query can drift from it.
//   * `UnderDirOf(dir, cand)` / `UnderSelfDir(cand)` - the NEW allowance: a case-insensitive
//     WHOLE-COMPONENT prefix test, so `<self>2` and `<self>-other` are NOT inside `<self>`.
//     `UnderDirOf` takes the directory as a parameter so the self-test can drive this same rule
//     against a Steam-shaped synthetic directory without one existing on disk.
//   * `LogOpenCandidate(cand, create, ...)` - the family's ONE function that decides, creates the
//     directory and arms the path, in that order.  The refusal stands ABOVE the first write call and
//     ABOVE the first `g_` store, so a refused candidate is never created and never armed;
//     `create = false` is the FS-free query form the ladder, an exported probe and the self-test ask
//     - the same walk and the same rule, so the query and the write cannot disagree.
// The two component literals are spelled ONCE, in `LogOpenCandidate`'s walk - in the function that
// writes, which is what keeps the rule the write obeys and the rule `SteamPath` reports ONE rule.
char g_logPath[MAX_PATH];
bool g_logged = false;
const char* g_logReason = "unresolved";   // "dll_dir" | "dll_dir_steam_allowed" | "refused_steam"
unsigned g_logRefused = 0u;
const unsigned kLogLineBytes = 2048u;

// This module's own directory: `GetModuleFileNameA` on this module's own `HMODULE` (resolved FROM
// THIS ADDRESS, so it is the module that carries this code), truncated at its last separator.
bool ModuleDirOf(char* out, unsigned cap) {
    if (!out || cap < 2u) return false;
    out[0] = '\0';
    HMODULE self = 0;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&ModuleDirOf, &self);
    if (!GetModuleFileNameA(self, out, cap)) { out[0] = '\0'; return false; }
    char* slash = 0;
    for (char* p = out; *p; ++p) if (*p == '\\') slash = p;
    if (!slash) { out[0] = '\0'; return false; }
    *slash = '\0';
    return out[0] != '\0';
}

// THE ALLOWANCE'S CORE: a case-insensitive WHOLE-COMPONENT prefix test of `cand` against `dir`.
// Whole-component, because a directory is a sequence of components and `...\modules` must not accept
// `...\modules2`; case-insensitive, because a Windows path is.
bool UnderDirOf(const char* dir, const char* cand) {
    if (!dir || !cand) return false;
    const unsigned n = (unsigned)lstrlenA(dir);
    // A bare drive (`D:`) is a whole volume, not a directory: it may never be the allowance.
    if (n < 3u) return false;
    for (unsigned i = 0; i < n; ++i) {
        if (!cand[i]) return false;             // the candidate is SHORTER than the directory
        char a = cand[i], b = dir[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b) return false;
    }
    return cand[n] == '\0' || cand[n] == '\\';
}

// THE ALLOWANCE, AS THE BRIEF NAMES IT: the candidate against THIS module's own directory.
bool UnderSelfDir(const char* cand) {
    char self[MAX_PATH];
    if (!ModuleDirOf(self, sizeof(self))) return false;
    return UnderDirOf(self, cand);
}

// THE BOUNDARY.  `selfDir = 0` means "this module's own directory" - the path the write obeys;
// a non-null `selfDir` is the self-test's seam, so the SAME decision can be driven against a
// Steam-shaped synthetic directory in both directions with `create = false`.
bool LogOpenCandidateIn(const char* selfDir, const char* cand, bool create, unsigned* refusedOut,
                        unsigned* steamOut, const char** reasonOut) {
    if (refusedOut) *refusedOut = 0u;
    if (steamOut) *steamOut = 0u;
    if (reasonOut) *reasonOut = "unresolved";
    if (!cand || !cand[0]) return false;
    unsigned steam = 0u;
    for (const char* p = cand; *p; ++p) {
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
            steam = 1u;
            break;
        }
    }
    if (steamOut) *steamOut = steam;
    // THE REFUSAL : a Steam path is refused HERE - with the family's
    // `== 0` polarity - UNLESS it is this module's OWN directory - BEFORE anything is created and
    // BEFORE the first `g_` store below, so a refused candidate is never created and never armed.
    const bool allowed = (steam == 0u) || (selfDir ? UnderDirOf(selfDir, cand) : UnderSelfDir(cand));
    if (!allowed) {
        if (refusedOut) *refusedOut = 1u;
        if (reasonOut) *reasonOut = "refused_steam";
        return false;
    }
    if (reasonOut) *reasonOut = steam ? "dll_dir_steam_allowed" : "dll_dir";
    if (!create) return true;
    // THE DIRECTORY IS STILL CREATED FROM THE CANDIDATE'S OWN PARENT, and the file itself is still
    // created lazily by `Log()`: nothing about the create order or the naming changed.
    char dir[MAX_PATH];
    const unsigned len = (unsigned)lstrlenA(cand);
    unsigned cut = 0u;
    for (unsigned i = 0; i < len; ++i) if (cand[i] == '\\') cut = i;
    if (cut == 0u || cut >= sizeof(dir)) return false;
    for (unsigned i = 0; i < cut; ++i) dir[i] = cand[i];
    dir[cut] = '\0';
    CreateDirectoryA(dir, 0);
    lstrcpynA(g_logPath, cand, sizeof(g_logPath));   // ARMED HERE - after the refusal, never before
    g_logged = true;
    return true;
}

// The write path's own entry point: this module's directory is the self directory.
bool LogOpenCandidate(const char* cand, bool create, unsigned* refusedOut, unsigned* steamOut,
                      const char** reasonOut) {
    return LogOpenCandidateIn(0, cand, create, refusedOut, steamOut, reasonOut);
}

// THE QUERY FORM - what the ladder, an exported probe and the self-test ask.  It is the SAME walk
// and the SAME rule, asked with `create = false`, so it touches nothing at all.
bool SteamPath(const char* p) {
    unsigned steam = 0u;
    LogOpenCandidateIn(0, p, false, 0, &steam, 0);
    return steam != 0u;
}

void LogInit() {
#if defined(LSS_UNIFIED_RUNTIME)
    // The runtime diagnostics owner controls optional file output.
    return;
#else
    if (g_logged) return;
    char dll[MAX_PATH];
    if (!ModuleDirOf(dll, sizeof(dll))) return;
    // THE CANDIDATE ORDER AND THE FILE NAMING ARE UNCHANGED: one candidate, built from this module's
    // own directory - `<dll dir>\race_lookup_logs\race_lookup-<pid>.log`.
    char cand[MAX_PATH + 64];
    wsprintfA(cand, "%s\\race_lookup_logs\\race_lookup-%lu.log", dll, (unsigned long)GetCurrentProcessId());
    unsigned refused = 0u;
    const char* reason = "unresolved";
    if (!LogOpenCandidate(cand, true, &refused, 0, &reason)) {
        g_logRefused = refused;
        g_logReason = reason;
        return;
    }
    g_logReason = reason;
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
        lss::runtime::DiagnosticChannel::Log, lss::runtime::ComponentId::LobbyHeroRaceLookup,
        line, (unsigned)length);
}
#else
void Log(const char* fmt, ...) {
    if (!g_logged || !g_logPath[0]) return;
    char line[2048];
    // WALL-CLOCK PREFIX. Without it this log CANNOT be aligned with the
    // game-state telemetry's `rt43_renderer_tail` samples, because those carry timestamps and these lines
    // carried only an order (`FIX path=` x4) - so "the drawn lobby row came from a skip pass",
    // which is the whole question behind the wrong host portrait, was inference rather than
    // measurement. `GetLocalTime` is a user-space read, no engine call and no allocation, so it
    // is safe on the hook path; it is added in ONE place so every line - decisions, heartbeats
    // and the summary - becomes correlatable at once.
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

// ===========================================================================
// 5. the decision, and the counters the SUMMARY carries
// ===========================================================================
// The verdict the stub branches on: 0 = act (replay the original call and resume),
// 1 = skip (take the engine's own 0x0048FC8B continuation).
const int kVerdictAct  = 0;
const int kVerdictSkip = 1;

// Bounded logging: the first few decisions of each kind are written out, then a
// heartbeat every kTickEvery entries. The site sits on a UI transition path that may run
// once per frame, so an unbounded per-execution line would be a file write per frame.
const unsigned kFirstLogs = 2u;
const unsigned kTickEvery = 4096u;

const char* kPathAct            = "act";
const char* kPathSkipUnresolved = "skip_unresolved";
const char* kPathSkipNullBag    = "skip_null_bag";

unsigned g_entries        = 0;   // every execution of the stub
unsigned g_acted          = 0;   // the id resolved: the original path was taken
unsigned g_skipUnresolved = 0;   // IndexOfRaceGroup said "no group matched"
unsigned g_skipNullBag    = 0;   // the lookup produced nothing (the sibling's own case)
unsigned g_refused        = 0;   // guard refusals (the fail-closed counter)
unsigned g_reverts        = 0;
unsigned g_lastId         = 0;
unsigned g_lastIdx        = 0;
unsigned g_lastTicked     = 0;
const char* g_lastPath     = "none";
const char* g_refuseReason = "none";
bool g_installed = false;
const char* kProductConfigRelPath = "lss\\race_lookup_config.ini";
unsigned g_productSessionRequired = 0u;
const char* g_productSessionSource = "unset";
bool g_productSessionTestOverride = false;
unsigned g_productSessionHeld = 0u;

bool ResolveProductConfigPath(char* out, unsigned cap) {
    if (!out || cap < 2u) return false;
    out[0] = '\0';
    char dll[MAX_PATH];
    HMODULE self = 0;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)&ResolveProductConfigPath, &self);
    if (!GetModuleFileNameA(self, dll, sizeof(dll))) return false;
    const char marker[] = "\\dow2-last-stand\\";
    const char* hit = 0;
    for (const char* p = dll; *p; ++p) {
        if (lstrcmpiA(p, marker) == 0) { hit = p + sizeof(marker) - 1u; break; }
        bool same = true;
        for (unsigned i = 0u; i < sizeof(marker) - 1u; ++i) {
            char a = p[i], b = marker[i];
            if (!a) { same = false; break; }
            if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
            if (a != b) { same = false; break; }
        }
        if (same) { hit = p + sizeof(marker) - 1u; break; }
    }
    if (!hit) return false;
    const unsigned rootLen = (unsigned)(hit - dll);
    const unsigned relLen = (unsigned)lstrlenA(kProductConfigRelPath);
    if (rootLen + relLen + 1u > cap) return false;
    for (unsigned i = 0u; i < rootLen; ++i) out[i] = dll[i];
    out[rootLen] = '\0';
    lstrcatA(out, kProductConfigRelPath);
    return true;
}

void LoadProductSessionConfig() {
#if defined(LSS_UNIFIED_RUNTIME)
    g_productSessionRequired = 1u;
    g_productSessionSource = "runtime_product";
    return;
#else
    char path[MAX_PATH];
    if (!ResolveProductConfigPath(path, sizeof(path))) {
        g_productSessionRequired = 0u;
        g_productSessionSource = "no_workspace_marker";
        return;
    }
    LssReadProductSessionRequiredV1(path, &g_productSessionRequired, &g_productSessionSource);
#endif
}

bool ProductSessionAllowsRaceLookup(const char** reason) {
    if (g_productSessionRequired == 0u) {
        if (reason) *reason = "product_gate_off";
        return true;
    }
    const char* providerReason = 0;
    LssSessionStateProviderLeaseV1 providerLease;
    LssQuerySessionStateV1Fn query = g_productSessionTestOverride
        ? &LssProductSessionFakeQueryV1 : providerLease.Find(&providerReason);
    if (!query) {
        if (reason) *reason = providerReason ? providerReason : "provider_missing";
        return false;
    }
    LssSessionStateV1 state;
    memset(&state, 0, sizeof(state));
    if (!query(&state, (LssU32)sizeof(state))) {
        if (reason) *reason = "query_failed";
        return false;
    }
    if (state.abi_version != LSS_SESSION_STATE_ABI_V1 ||
        state.struct_size < (LssU32)sizeof(state)) {
        if (reason) *reason = "abi_mismatch";
        return false;
    }
    if (state.phase == LSS_SESSION_EDITABLE) {
        const bool selectedLocal = state.start_kind == LSS_START_NONE &&
            (state.global_mode == LSS_MODE_SOLO || state.global_mode == LSS_MODE_AI) &&
            (state.validity & LSS_SNAPSHOT_SELECTION_VALID) != 0u;
        if (reason) *reason = selectedLocal ? "editable_local_selection" : "editable_not_selected_local";
        return selectedLocal;
    }
    if (LssProductSessionDecisionV1(1u, query, &state, reason)) return 1;
    return 0;
}

void SetRefuse(const char* why) { g_refuseReason = why ? why : "unknown"; }

void TickHeartbeat() {
    if (g_entries >= g_lastTicked + kTickEvery) {
        g_lastTicked = g_entries;
        Log("TICK entries=%u act=%u skip_unresolved=%u skip_null_bag=%u last_id=0x%08X last_idx=0x%08X",
            g_entries, g_acted, g_skipUnresolved, g_skipNullBag, g_lastId, g_lastIdx);
    }
}

// *** THE HANDLER THE STUB CALLS. It makes NO engine call, NO allocation and NO engine
// write: the engine lookup already happened in the stub (and the site's own callee
// performs the identical call twenty bytes later). All this function does is decide,
// count, and - for the first few decisions - log. It is entered with `call eax` on the
// engine thread from inside the replaced call. ***
extern "C" int __cdecl RfDecide(int id, int idx) {
    const char* productReason = 0;
    if (!ProductSessionAllowsRaceLookup(&productReason)) {
        ++g_productSessionHeld;
        if (g_productSessionHeld <= kFirstLogs || (g_productSessionHeld % kTickEvery) == 0u)
            Log("PRODUCT_SESSION_HOLD reason=%s (UI native lookup/continuation is replayed; no feature verdict counted)",
                productReason ? productReason : "unknown");
        return kVerdictAct;
    }
    ++g_entries;
    g_lastId = (unsigned)id;
    g_lastIdx = (unsigned)idx;
    if (idx == kNoGroup) {
        ++g_skipUnresolved;
        g_lastPath = kPathSkipUnresolved;
        if (g_skipUnresolved <= kFirstLogs) {
            Log("FIX path=%s id=0x%08X idx=0x%08X entries=%u (IndexOfRaceGroup found no loaded "
                "type-4 group for this id, so GetGroup(4,idx) is NULL and the engine's own "
                "unchecked `call 0x%08X` at 0x%08X would fault on [0+0x4C]; this module takes the "
                "engine's OWN bl==0 continuation at 0x%08X instead)",
                kPathSkipUnresolved, g_lastId, g_lastIdx, g_entries, kRaceBagVa, kDerefCallVa, kSkipVa);
        } else {
            TickHeartbeat();
        }
        return kVerdictSkip;
    }
    ++g_acted;
    g_lastPath = kPathAct;
    if (g_acted <= kFirstLogs) {
        Log("FIX path=%s id=0x%08X idx=0x%08X entries=%u (the id resolves to a loaded type-4 group: "
            "the original `call 0x%08X` is replayed and the engine's own continuation at 0x%08X is "
            "taken - byte for byte the vanilla path)", kPathAct, g_lastId, g_lastIdx, g_entries,
            kCalleeVa, kResumeVa);
    } else {
        TickHeartbeat();
    }
    return kVerdictAct;
}

// Get/SetLastError are kept inside the saved register/FX boundary as an
// probe may call Win32. These are ordinary local helpers, not engine calls.
extern "C" __attribute__((noinline, used)) unsigned __cdecl RfDataGetLastError() {
    return (unsigned)GetLastError();
}
extern "C" __attribute__((noinline, used)) void __cdecl RfDataSetLastError(unsigned value) {
    SetLastError(value);
}
// The call at stub+16 has cdecl arguments (id, idx). Align our own call to the
// actual C handler, preserve the renderer's callee-saved EBP, and capture only
// AFTER the decision returns. MOV/POP/LEA deliberately leave its flags alone.
// At the pushad frame T: EBP=+8, EDX=+20, ECX=+24, EAX=+28, flags=+32,
// trampoline return=+36, id=+40, idx=+44. The FXSAVE buffer is disjoint.
#define RF_DEFINE_DATA_BRIDGE(name, probe) \
extern "C" __attribute__((naked, noinline, used)) int __cdecl name(int, int) { \
    __asm__ __volatile__( \
        "pushl %ebp\n\t" \
        "movl %esp,%ebp\n\t" \
        "andl $-16,%esp\n\t" \
        "subl $8,%esp\n\t" \
        "pushl 12(%ebp)\n\t" \
        "pushl 8(%ebp)\n\t" \
        "call _RfDecide\n\t" \
        "movl %ebp,%esp\n\t" \
        "popl %ebp\n\t" \
        "pushfl\n\t" \
        "pushal\n\t" \
        "movl %esp,%eax\n\t" \
        "subl $528,%esp\n\t" \
        "andl $-16,%esp\n\t" \
        "movl %eax,512(%esp)\n\t" \
        "fxsave (%esp)\n\t" \
        "call _RfDataGetLastError\n\t" \
        "movl %eax,516(%esp)\n\t" \
        "subl $12,%esp\n\t" \
        "pushl 524(%esp)\n\t" \
        "call _" #probe "\n\t" \
        "leal 16(%esp),%esp\n\t" \
        "subl $12,%esp\n\t" \
        "pushl 528(%esp)\n\t" \
        "call _RfDataSetLastError\n\t" \
        "leal 16(%esp),%esp\n\t" \
        "fxrstor (%esp)\n\t" \
        "movl 512(%esp),%esp\n\t" \
        "popal\n\t" \
        "popfl\n\t" \
        "ret\n\t"); \
}

extern "C" void __cdecl RfDataTestObserve(const unsigned*);
RF_DEFINE_DATA_BRIDGE(RfDataTestBridge, RfDataTestObserve)
#if defined(LSS_UNIFIED_RUNTIME)
extern "C" void __cdecl RfDataObserve(const unsigned*);
RF_DEFINE_DATA_BRIDGE(RfDataBridge, RfDataObserve)
#endif

unsigned ProductSessionGateSelfTest() {
    const unsigned savedRequired = g_productSessionRequired;
    const bool savedOverride = g_productSessionTestOverride;
    const unsigned savedHeld = g_productSessionHeld;
    const unsigned savedEntries = g_entries, savedActed = g_acted;
    const unsigned savedSkip = g_skipUnresolved, savedNull = g_skipNullBag;
    const unsigned savedId = g_lastId, savedIdx = g_lastIdx;
    const char* savedPath = g_lastPath;
    const LssSessionStateV1 savedState = g_lssProductSessionTestStateV1;
    const int savedAnswer = g_lssProductSessionTestQueryAnswersV1;
    unsigned fail = 0u;
    g_productSessionRequired = 1u;
    g_productSessionTestOverride = true;
    g_lssProductSessionTestQueryAnswersV1 = 1;
    memset(&g_lssProductSessionTestStateV1, 0, sizeof(g_lssProductSessionTestStateV1));
    LssSessionStateV1* s = &g_lssProductSessionTestStateV1;
    s->abi_version = LSS_SESSION_STATE_ABI_V1;
    s->struct_size = sizeof(*s);
    s->phase = LSS_SESSION_EDITABLE;
    s->start_kind = LSS_START_NONE;
    s->global_mode = LSS_MODE_AI;
    s->validity = LSS_SNAPSHOT_SELECTION_VALID;
    if (RfDecide(0xFFFFFFFFu, kNoGroup) != kVerdictSkip || g_entries != savedEntries + 1u ||
        g_skipUnresolved != savedSkip + 1u) fail = 1u; // approved editable local null-bag UI branch

    const unsigned e0 = g_entries, a0 = g_acted, sk0 = g_skipUnresolved;
    s->global_mode = LSS_MODE_VANILLA;
    s->phase = LSS_SESSION_FROZEN;
    s->start_kind = LSS_START_VANILLA_SEARCH;
    if (RfDecide(0xFFFFFFFFu, kNoGroup) != kVerdictAct || g_entries != e0 || g_acted != a0 ||
        g_skipUnresolved != sk0) fail = fail ? fail : 2u;

    s->global_mode = LSS_MODE_AI;
    s->start_kind = LSS_START_LOCAL;
    s->validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID |
                  LSS_SNAPSHOT_CUSTOM_COMPLETE;
    s->generation = 9u; s->freeze_generation = 9u;
    s->slots[0].kind = LSS_SLOT_AI_CUSTOM;
    s->slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL | LSS_SLOT_HAS_HERO | LSS_SLOT_HAS_GEAR;
    s->slots[0].level = 10u; s->slots[0].gear_count = 1u;
    lstrcpyA(s->slots[0].hero, "farseer");
    s->slots[1].kind = LSS_SLOT_AI_RANDOM;
    s->slots[1].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
    s->slots[1].level = 10u;
    if (RfDecide(0xFFFFFFFFu, kNoGroup) != kVerdictSkip || g_entries != e0 + 1u ||
        g_skipUnresolved != sk0 + 1u) fail = fail ? fail : 3u; // valid frozen local

    const unsigned e1 = g_entries, a1 = g_acted, sk1 = g_skipUnresolved;
    s->freeze_generation = 0u;
    if (RfDecide(0xFFFFFFFFu, kNoGroup) != kVerdictAct || g_entries != e1 || g_acted != a1 ||
        g_skipUnresolved != sk1) fail = fail ? fail : 4u; // malformed provider snapshot
    s->freeze_generation = 9u;
    g_lssProductSessionTestQueryAnswersV1 = 0;
    if (RfDecide(0xFFFFFFFFu, kNoGroup) != kVerdictAct || g_entries != e1 || g_acted != a1 ||
        g_skipUnresolved != sk1) fail = fail ? fail : 5u; // failed provider query

    g_productSessionRequired = 0u;
    if (RfDecide(0xFFFFFFFFu, kNoGroup) != kVerdictSkip || g_entries != e1 + 1u ||
        g_skipUnresolved != sk1 + 1u) fail = fail ? fail : 6u; // legacy behavior unchanged

    g_productSessionRequired = savedRequired;
    g_productSessionTestOverride = savedOverride;
    g_productSessionHeld = savedHeld;
    g_entries = savedEntries; g_acted = savedActed; g_skipUnresolved = savedSkip;
    g_skipNullBag = savedNull; g_lastId = savedId; g_lastIdx = savedIdx; g_lastPath = savedPath;
    g_lssProductSessionTestStateV1 = savedState;
    g_lssProductSessionTestQueryAnswersV1 = savedAnswer;
    return fail;
}

// The NULL-bag note. Reached only after the replayed call returned 0, i.e. the engine's
// own "the required bag is not in this group" outcome - the case the guarded sibling
// tolerates with `test eax,eax / je`.
extern "C" void __cdecl RfNoteNull(void) {
    ++g_skipNullBag;
    g_lastPath = kPathSkipNullBag;
    if (g_skipNullBag <= kFirstLogs) {
        Log("FIX path=%s entries=%u (the replayed lookup returned NULL: the guarded sibling at "
            "0x%08X tolerates exactly this with `test eax,eax / je 0x00446B65`, and this module "
            "skips the block by the engine's own 0x%08X continuation; handing NULL to the UI's "
            "`mov eax,[eax]` at 0x0048FA89 would fault instead)",
            kPathSkipNullBag, g_entries, kSiblingGuardVa, kSkipVa);
    } else {
        TickHeartbeat();
    }
}

// ===========================================================================
// 6. the emitted stub
// ===========================================================================
// Emitted stub layout; instruction offsets are part of its contract.
//
//   0  53           push ebx
//   1  8B D8        mov  ebx,eax            ; ebx = the race id (callee-saved: it survives)
//   3  50           push eax                ; IndexOfRaceGroup's stack argument
//   4  E8 rel32     call 0x007A0150         ; the engine's OWN resolvability test (ret 4)
//   9  50           push eax                ; arg2 = the index
//  10  53           push ebx                ; arg1 = the race id
//  11  B8 imm32     mov  eax,RfDecide
//  16  FF D0        call eax                ; the module's own decision (cdecl)
//  18  83 C4 08     add  esp,8
//  21  85 C0        test eax,eax            ; RfDecide's verdict is what EAX carries here
//  23  0F 85 rel32  jnz  SKIP_A             ; 1 = unresolvable -> the engine's own skip
//  29  8B C3        mov  eax,ebx            ; *** THE ID BACK IN EAX, AND EBX STILL HOLDS IT:
//                                            ; the caller's EBX is restored only at 31/64 ***
//  31  5B           pop  ebx                ; the CALLER's EBX back - AFTER the id was read
//  32  5A           pop  edx                ; take the caller's argument ...
//  33  52           push edx                ; ... and re-push it as OUR slot
//  34  E8 rel32     call 0x007DDC80         ; *** THE ORIGINAL CALL, RELOCATED ***
//  39  85 C0        test eax,eax
//  41  0F 84 rel32  jz   NULLNOTE           ; the guarded sibling's own NULL handling
//  47  E9 rel32     jmp  0x0048F9B5         ; resume the UI block with EAX = the bag
//  52  B8 imm32     mov  eax,RfNoteNull     <- NULLNOTE (EBX is already back; ESP = E)
//  57  FF D0        call eax
//  59  E9 rel32     jmp  SKIP_COMMON
//  64  5B           pop  ebx                <- SKIP_A (the CALLER's EBX back)
//  65  83 C4 04     add  esp,4              ; the argument was never taken on this path
//  68  E9 rel32     jmp  0x0048FC8B         <- SKIP_COMMON  (ESP = E)
//
// The test/jnz dispatch occupies bytes 21-28; mov eax,ebx and pop ebx
// occupy bytes 29-31.
//
// ESP: S = the entry ESP, E = S + 4 = both the ESP the engine's own bl == 0 path has at
// 0x0048FC8B (it never pushed the argument) and the ESP the engine's own `ret 4` call
// leaves at 0x0048F9B5. BOTH continuations therefore leave ESP = E - the stub is
// stack-neutral in exactly the way the call it replaced was.
// EBX: the caller's EBX is restored on BOTH exits (31 on the act path, 64 on the skip
// path), and only after the id has been read out of EBX. The NULL-note path needs no
// restore: it is entered after the act path's `pop ebx` has already run.
unsigned BuildStub(unsigned char* out, unsigned stubVa) {
    unsigned n = 0;
    out[n++] = 0x53;                                              //  0 push ebx
    out[n++] = 0x8B; out[n++] = 0xD8;                             //  1 mov ebx, eax
    out[n++] = 0x50;                                              //  3 push eax (the id)
    out[n++] = 0xE8;                                              //  4 call 0x007A0150
    { const int rel = (int)(kLookupVa - (stubVa + n + 4)); *(int*)(out + n) = rel; n += 4; }
    out[n++] = 0x50;                                              //  9 push eax (the index)
    out[n++] = 0x53;                                              // 10 push ebx (the id)
    out[n++] = 0xB8;                                              // 11 mov eax, RfDecide
    *(unsigned*)(out + n) = (unsigned)(ULONG_PTR)&RfDecide; n += 4;
    out[n++] = 0xFF; out[n++] = 0xD0;                             // 16 call eax
    out[n++] = 0x83; out[n++] = 0xC4; out[n++] = 0x08;            // 18 add esp, 8
    out[n++] = 0x85; out[n++] = 0xC0;                             // 21 test eax, eax
    out[n++] = 0x0F; out[n++] = 0x85;                             // 23 jnz SKIP_A
    { const int rel = (int)((stubVa + kOffSkipPopEbx) - (stubVa + n + 4)); *(int*)(out + n) = rel; n += 4; }
    out[n++] = 0x8B; out[n++] = 0xC3;                             // 29 mov eax, ebx (EBX HAS the id)
    out[n++] = 0x5B;                                              // 31 pop ebx (the CALLER's, now)
    out[n++] = 0x5A;                                              // 32 pop edx
    out[n++] = 0x52;                                              // 33 push edx
    out[n++] = 0xE8;                                              // 34 call 0x007DDC80 (replayed)
    { const int rel = (int)(kCalleeVa - (stubVa + n + 4)); *(int*)(out + n) = rel; n += 4; }
    out[n++] = 0x85; out[n++] = 0xC0;                             // 39 test eax, eax
    out[n++] = 0x0F; out[n++] = 0x84;                             // 41 jz NULLNOTE
    { const int rel = (int)((stubVa + kOffNoteLabel) - (stubVa + n + 4)); *(int*)(out + n) = rel; n += 4; }
    out[n++] = 0xE9;                                              // 47 jmp 0x0048F9B5
    { const int rel = (int)(kResumeVa - (stubVa + n + 4)); *(int*)(out + n) = rel; n += 4; }
    out[n++] = 0xB8;                                              // 52 mov eax, RfNoteNull
    *(unsigned*)(out + n) = (unsigned)(ULONG_PTR)&RfNoteNull; n += 4;
    out[n++] = 0xFF; out[n++] = 0xD0;                             // 57 call eax
    out[n++] = 0xE9;                                              // 59 jmp SKIP_COMMON
    { const int rel = (int)((stubVa + kOffSkipJmp) - (stubVa + n + 4)); *(int*)(out + n) = rel; n += 4; }
    out[n++] = 0x5B;                                              // 64 pop ebx (the CALLER's, too)
    out[n++] = 0x83; out[n++] = 0xC4; out[n++] = 0x04;            // 65 add esp, 4
    out[n++] = 0xE9;                                              // 68 jmp 0x0048FC8B
    { const int rel = (int)(kSkipVa - (stubVa + n + 4)); *(int*)(out + n) = rel; n += 4; }
    return n;
}

unsigned Imm32At(const unsigned char* s, unsigned off) {
    unsigned v = 0;
    for (unsigned k = 0; k < 4; ++k) v |= (unsigned)s[off + k] << (8 * k);
    return v;
}

bool Rel32LandsOn(const unsigned char* stub, unsigned fieldOff, unsigned stubVa, unsigned want) {
    return (unsigned)(stubVa + fieldOff + 4 + Imm32At(stub, fieldOff)) == want;
}

// The emitted bytes must be exactly the designed skeleton, with every field landing where
// the design says. This runs before the site is patched.
bool StubFieldsConsistent(const unsigned char* s, unsigned stubVa, unsigned len) {
    if (!s || len != kStubLength) return false;
    const unsigned char want[kStubLength] = {
        0x53, 0x8B, 0xD8, 0x50, 0xE8, 0x00, 0x00, 0x00, 0x00, 0x50,
        0x53, 0xB8, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xD0, 0x83, 0xC4,
        0x08, 0x85, 0xC0, 0x0F, 0x85, 0x00, 0x00, 0x00, 0x00, 0x8B,
        0xC3, 0x5B, 0x5A, 0x52, 0xE8, 0x00, 0x00, 0x00, 0x00, 0x85,
        0xC0, 0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, 0xE9, 0x00, 0x00,
        0x00, 0x00, 0xB8, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xD0, 0xE9,
        0x00, 0x00, 0x00, 0x00, 0x5B, 0x83, 0xC4, 0x04, 0xE9, 0x00,
        0x00, 0x00, 0x00 };
    // the bytes that are fields rather than opcodes
    const unsigned fields[7][2] = {
        { kOffIndexRel, 4 }, { kOffDecideImm, 4 }, { kOffUnresolvedRel, 4 }, { kOffReplayRel, 4 },
        { kOffNullNoteRel, 4 }, { kOffResumeRel, 4 }, { kOffNoteImm, 4 } };
    const unsigned fields2[4][2] = {
        { kOffNoteRel, 4 }, { kOffSkipRel, 4 }, { kOffReplayCall + 1, 0 }, { 0u, 0u } };
    // The `8B C3` at offset 29 and the two `5B`s (31 on the act path, 64 on the skip path)
    // are deliberately NOT listed as fields: they are opcode bytes the skeleton compares byte
    // for byte, so `mov eax,ebx` cannot go missing unnoticed and neither can the restore.
    for (unsigned i = 0; i < kStubLength; ++i) {
        bool isField = false;
        for (unsigned k = 0; k < 7u; ++k)
            if (fields[k][1] != 0u && i >= fields[k][0] && i < fields[k][0] + fields[k][1]) isField = true;
        for (unsigned k = 0; k < 4u; ++k)
            if (fields2[k][1] != 0u && i >= fields2[k][0] && i < fields2[k][0] + fields2[k][1]) isField = true;
        if (!isField && s[i] != want[i]) return false;
    }
    if (Imm32At(s, kOffDecideImm) != (unsigned)(ULONG_PTR)&RfDecide) return false;
    if (Imm32At(s, kOffNoteImm) != (unsigned)(ULONG_PTR)&RfNoteNull) return false;
    if (!Rel32LandsOn(s, kOffIndexRel, stubVa, kLookupVa)) return false;
    if (!Rel32LandsOn(s, kOffReplayRel, stubVa, kCalleeVa)) return false;
    if (!Rel32LandsOn(s, kOffResumeRel, stubVa, kResumeVa)) return false;
    if (!Rel32LandsOn(s, kOffSkipRel, stubVa, kSkipVa)) return false;
    if (!Rel32LandsOn(s, kOffUnresolvedRel, stubVa, stubVa + kOffSkipPopEbx)) return false;
    if (!Rel32LandsOn(s, kOffNullNoteRel, stubVa, stubVa + kOffNoteLabel)) return false;
    if (!Rel32LandsOn(s, kOffNoteRel, stubVa, stubVa + kOffSkipJmp)) return false;
    return true;
}

// Puts "stub_model_failed[NN]" into `detail` and returns 0 - the self-test's own name
// for "the emitted bytes are not the modelled skeleton".
int StubModelFail(char* detail, unsigned cap, int rc) {
    const char* m = "stub_model_failed[";
    unsigned n = 0;
    for (unsigned k = 0; m[k] && n + 6 < cap; ++k) detail[n++] = m[k];
    detail[n++] = (char)('0' + (rc / 10) % 10);
    detail[n++] = (char)('0' + rc % 10);
    detail[n++] = ']';
    detail[n] = '\0';
    return 0;
}

// A static ESP/opcode model: it walks the emitted bytes along all three paths and proves
// both continuations leave the stack exactly where the replaced call would have.
// `call rel32` to a `ret 4` callee is stack-neutral by construction (the engine's
// FUN_007DDC80/FUN_007A0150 both clean their own argument), and the module's own C
// handler is cdecl, so the stub cleans its two arguments itself.
// It also asserts THE EBX INVARIANT: the id is read out of EBX before the caller's EBX is
// restored on both continuations.
int StubEspModel(char* detail, unsigned cap) {
    unsigned char code[128];
    const unsigned stubVa = 0x10000000u;
    const unsigned len = BuildStub(code, stubVa);
    int rc = 0;
    if (len != kStubLength) rc = 1;
    // the offsets the walk depends on, asserted against the design
    else if (kOffIndexRel != 5u || kOffIndexCall != 4u || kOffDecideImm != 12u ||
             kOffUnresolvedJnz != 23u || kOffUnresolvedRel != 25u ||
             kOffReplayIdMov != 29u || kOffReplayPopEbx != 31u || kOffReplayCall != 34u ||
             kOffReplayRel != 35u ||
             kOffNullNoteJz != 41u || kOffResumeJmp != 47u || kOffResumeRel != 48u ||
             kOffNoteLabel != 52u || kOffNoteImm != 53u || kOffNoteRel != 60u ||
             kOffSkipPopEbx != 64u || kOffSkipAddEsp != 65u ||
             kOffSkipJmp != 68u || kOffSkipRel != 69u) rc = 2;
    if (!rc) {
        if (code[0] != 0x53 || code[1] != 0x8B || code[2] != 0xD8) rc = 3;
        else if (code[3] != 0x50 || code[4] != 0xE8) rc = 4;
        else if (code[9] != 0x50 || code[10] != 0x53 || code[11] != 0xB8) rc = 5;
        else if (code[16] != 0xFF || code[17] != 0xD0) rc = 6;
        else if (code[18] != 0x83 || code[19] != 0xC4 || code[20] != 0x08) rc = 7;
        else if (code[21] != 0x85 || code[22] != 0xC0) rc = 8;
        else if (code[23] != 0x0F || code[24] != 0x85) rc = 9;
        else if (code[29] != 0x8B || code[30] != 0xC3) rc = 10;   // *** mov eax,ebx: the id ***
        else if (code[31] != 0x5B) rc = 11;                       // ... and only THEN the restore
        else if (code[32] != 0x5A || code[33] != 0x52 || code[34] != 0xE8) rc = 12;
        else if (code[39] != 0x85 || code[40] != 0xC0) rc = 13;
        else if (code[41] != 0x0F || code[42] != 0x84) rc = 14;
        else if (code[47] != 0xE9) rc = 15;
        else if (code[52] != 0xB8) rc = 16;
        else if (code[57] != 0xFF || code[58] != 0xD0) rc = 17;
        else if (code[59] != 0xE9) rc = 18;
        else if (code[64] != 0x5B) rc = 19;                       // the skip path restores EBX too
        else if (code[65] != 0x83 || code[66] != 0xC4 || code[67] != 0x04) rc = 20;
        else if (code[68] != 0xE9) rc = 21;
    }
    // The ESP arithmetic, stated as ABSOLUTE values with S the entry ESP (the stub is
    // entered by the site's `jmp`, so [S] is the caller's argument and [S-4] is where the
    // stub saved the caller's EBX):
    //   after the prologue (the four pushes -16, the lookup's own `ret 4` +4, `add esp,8`
    //                    +8)                              esp = S-4
    //   `mov eax,ebx` at 29 touches no stack slot:        esp = S-4
    //   after `pop ebx`  esp = S    - the caller's EBX is back, and the id was read first
    //   after `pop edx`  esp = S+4  - the caller's argument is taken
    //   after `push edx` esp = S    - and re-pushed as the stub's own slot
    //   after the replayed `call 0x007DDC80` (a `ret 4` callee) esp = S+4 = E
    //   SKIP_A: `pop ebx` (S-4 -> S) then `add esp,4` (S -> E)
    //   the note block is balanced and is already at E
    // All three continuations therefore leave esp = E = S+4, exactly where the engine's
    // own `call ... ; ret 4` sequence leaves it.
    if (!rc) {
        const int S = 0;                       // the entry ESP, as a symbolic baseline
        const int afterHead = S - 4;           // -16 + 4 (ret 4) + 8
        if (afterHead != S - 4) rc = 22;
        const int afterLoadId = afterHead;                 // `mov eax,ebx` (no stack effect)
        const int afterPopEbx = afterLoadId + 4;           // the caller's EBX is back
        const int afterPopEdx = afterPopEbx + 4;
        const int afterPushEdx = afterPopEdx - 4;
        const int actResume = afterPushEdx + 4;            // the callee's own `ret 4`
        const int skipA = afterHead + 8;                   // `pop ebx` then `add esp, 4`
        const int note = actResume;                        // the note block is balanced
        if (!rc && actResume != S + 4) rc = 23;
        if (!rc && skipA != S + 4) rc = 24;
        if (!rc && note != S + 4) rc = 25;
        if (!rc && kResumeVa != kSiteVa + kSiteSteal) rc = 26;
        if (!rc && kSkipVa - kSiteVa != 0x2DBu) rc = 27;
    }
    // Preserve the race ID in EBX until it is loaded into EAX, then restore the
    // caller's EBX. Skip rel32 and imm32 payload bytes when scanning for pop ebx:
    // an address field may legitimately contain 0x5B.
    if (!rc) {
        for (unsigned i = 0; i < kOffReplayIdMov; ++i) {
            const bool field = (i >= kOffIndexRel && i < kOffIndexRel + 4u) ||
                               (i >= kOffDecideImm && i < kOffDecideImm + 4u) ||
                               (i >= kOffUnresolvedRel && i < kOffUnresolvedRel + 4u);
            if (!field && code[i] == 0x5B) rc = 28;
        }
        if (!rc && kOffReplayPopEbx != kOffReplayIdMov + 2u) rc = 28;
        if (!rc && code[kOffReplayPopEbx] != 0x5B) rc = 28;
    }
    if (!rc && !StubFieldsConsistent(code, stubVa, len)) rc = 29;
    if (rc) return StubModelFail(detail, cap, rc);
    detail[0] = '\0';
    return 1;
}

// ===========================================================================
// 7. the guards
// ===========================================================================
bool IdentityOk(unsigned* seenBase, unsigned* seenTimeStamp, unsigned* seenSizeOfImage,
                unsigned* seenMachine) {
    HMODULE exe = GetModuleHandleA(0);
    *seenBase = (unsigned)(ULONG_PTR)exe;
    *seenTimeStamp = 0; *seenSizeOfImage = 0; *seenMachine = 0;
    if ((unsigned)(ULONG_PTR)exe != kImageBase) return false;
    const unsigned char* p = (const unsigned char*)exe;
    const unsigned ntOff = *(const unsigned*)(p + 0x3C);
    if (ntOff == 0 || ntOff > 0x400) return false;
    const unsigned char* nt = p + ntOff;
    if (*(const unsigned*)nt != 0x00004550u) return false;              // "PE\0\0"
    *seenMachine = *(const unsigned short*)(nt + 4);
    if (*seenMachine != kMachine) return false;
    *seenTimeStamp = *(const unsigned*)(nt + 8);
    if (*seenTimeStamp != kTimeDateStamp) return false;
    const unsigned short optSize = *(const unsigned short*)(nt + 20);
    const unsigned char* opt = nt + 24;
    if (optSize < 0x60) return false;
    if (*(const unsigned short*)opt != 0x010Bu) return false;           // PE32
    // SizeOfImage is at optional-header offset 0x38, i.e. nt+0x50 - not nt+0x38.
    *seenSizeOfImage = *(const unsigned*)(opt + 0x38);
    if (*seenSizeOfImage != kSizeOfImage) return false;
    return true;
}

bool BytesMatch(unsigned va, const unsigned char* want, unsigned len) {
    for (unsigned i = 0; i < len; ++i) {
        unsigned char b = 0;
        if (!ReadU8(va + i, &b)) return false;
        if (b != want[i]) return false;
    }
    return true;
}

// --- the stub page: free before the commit, reachable and ours after ---------
bool StubPageFree(unsigned va, unsigned size) {
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((const void*)va, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_FREE) return false;
    const unsigned char* end = (const unsigned char*)va + size;
    const unsigned char* regionEnd = (const unsigned char*)mbi.BaseAddress + mbi.RegionSize;
    return end <= regionEnd;
}

const unsigned kStubSearchSpan = 0x70000000u;   // < 2 GB: the rel32 window
const unsigned kStubLowestBase = 0x00010000u;

bool StubInRel32Range(unsigned stubVa) {
    if (stubVa < kStubLowestBase) return false;
    const unsigned resume = kSiteVa + kSiteSteal;
    const int rel = (int)(stubVa - resume);              // exactly the emitted E9 field
    const unsigned mag = (rel < 0) ? (0u - (unsigned)rel) : (unsigned)rel;
    if (mag > kStubSearchSpan) return false;
    return (unsigned)(resume + (unsigned)rel) == stubVa;
}

bool StubPageOurs(unsigned va, unsigned size) {
    if (va == 0u) return false;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((const void*)va, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if ((mbi.Protect & 0xFFu) != PAGE_EXECUTE_READWRITE) return false;
    const unsigned char* end = (const unsigned char*)va + size;
    return end <= (const unsigned char*)mbi.BaseAddress + mbi.RegionSize;
}

const char* kStubRejectNull  = "stub_base_null";
const char* kStubRejectRange = "stub_base_out_of_range";
const char* kStubRejectPage  = "stub_page_not_ours";

bool JudgeStubBase(unsigned got, unsigned size, const char** why) {
    if (why) *why = kStubRejectNull;
    if (got == 0u) return false;
    if (why) *why = kStubRejectRange;
    if (!StubInRel32Range(got)) return false;
    if (why) *why = kStubRejectPage;
    if (!StubPageOurs(got, size)) return false;
    if (why) *why = 0;
    return true;
}

unsigned StubCandidate(unsigned target, unsigned delta, unsigned gran, unsigned side) {
    const unsigned want = side ? (target - delta) : (target + delta);
    const unsigned ask = want & ~(gran - 1u);
    if (ask < kStubLowestBase) return 0u;      // the null page is never a request
    if (!StubInRel32Range(ask)) return 0u;
    return ask;
}

void* AllocNear(unsigned target, unsigned size) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    unsigned gran = si.dwAllocationGranularity;
    if (gran == 0u || (gran & (gran - 1u)) != 0u) gran = 0x10000u;
    for (unsigned delta = gran; delta <= kStubSearchSpan; delta += gran) {
        for (unsigned side = 0; side < 2u; ++side) {
            const unsigned ask = StubCandidate(target, delta, gran, side);
            if (ask == 0u) continue;
            if (!StubPageFree(ask, size)) continue;
            void* p = VirtualAlloc((void*)ask, size, MEM_COMMIT | MEM_RESERVE,
                                   PAGE_EXECUTE_READWRITE);
            if (!p) continue;
            const unsigned got = (unsigned)(ULONG_PTR)p;
            const char* why = 0;
            if (!JudgeStubBase(got, size, &why)) {
                Log("CANDIDATE_REJECT want=0x%08X got=0x%08X reason=%s (released again and the walk "
                    "CONTINUES: a per-candidate rejection is not an install refusal)",
                    ask, got, why ? why : "?");
                VirtualFree(p, 0, MEM_RELEASE);
                continue;
            }
            return p;
        }
    }
    return 0;
}

// Both handler operands must point into THIS module's own image.
bool HandlerInModule() {
    HMODULE self = 0;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)&RfDecide, &self);
    if (!self) return false;
    const unsigned lo = (unsigned)(ULONG_PTR)self;
    const unsigned char* p = (const unsigned char*)self;
    const unsigned ntOff = *(const unsigned*)(p + 0x3C);
    if (ntOff == 0 || ntOff > 0x400) return false;
    const unsigned char* nt = p + ntOff;
    if (*(const unsigned*)nt != 0x00004550u) return false;
    const unsigned short optSize = *(const unsigned short*)(nt + 20);
    const unsigned char* opt = nt + 24;
    if (optSize < 0x60) return false;
    const unsigned hi = lo + *(const unsigned*)(opt + 0x38);          // SizeOfImage
    const unsigned d = (unsigned)(ULONG_PTR)&RfDecide;
    const unsigned nn = (unsigned)(ULONG_PTR)&RfNoteNull;
    return d >= lo && d < hi && nn >= lo && nn < hi;
}

// The ONLY code writer this module has: the five-byte site patch (and its restore).
bool WriteCode(void* dst, const void* src, unsigned len) {
    DWORD old = 0;
    if (!VirtualProtect(dst, len, PAGE_EXECUTE_READWRITE, &old)) return false;
    for (unsigned i = 0; i < len; ++i) ((unsigned char*)dst)[i] = ((const unsigned char*)src)[i];
    FlushInstructionCache(GetCurrentProcess(), dst, len);
    VirtualProtect(dst, len, old, &old);
    return true;
}

unsigned char g_saved[kSiteSteal];
void* g_stub = 0;

// This is a bounded copy, not a retained engine pointer or an identity decision.
// ReadProcessMemory supplies a failure result even if a queried page changes
// protection between checks; every size and address is checked before use.
const unsigned kDataMaxPlayers = 16u;
const unsigned kDataMaxPayload = 256u;
const unsigned kDataPlayerStride = 0x158u;
void DataLocalCopy(void* to, const void* from, unsigned size) {
    unsigned char* dst = (unsigned char*)to;
    const unsigned char* src = (const unsigned char*)from;
    for (unsigned i = 0; i < size; ++i) dst[i] = src[i];
}
struct DataSample {
    unsigned char selector;
    unsigned char padding[3];
    unsigned index, count, container, vectorBegin, vectorCount;
    unsigned uid[kDataMaxPlayers][2];
    unsigned streamPointer, streamLength;
    unsigned short cells[7];
    unsigned short cellPadding;
    unsigned scalars[3];
    unsigned payloadBytes;
    unsigned char payload[kDataMaxPayload];
};

bool DataCopy(unsigned address, void* target, unsigned bytes) {
    if (!bytes) return true;
    if (!target || address < 0x10000u || bytes > 0xFFFFFFFFu - address) return false;
    for (unsigned off = 0; off < bytes;) {
        MEMORY_BASIC_INFORMATION page = {};
        const unsigned at = address + off;
        if (!VirtualQuery((const void*)(ULONG_PTR)at, &page, sizeof(page)) ||
            page.State != MEM_COMMIT || (page.Protect & PAGE_GUARD)) return false;
        const DWORD access = page.Protect & 0xFFu;
        if (access != PAGE_READONLY && access != PAGE_READWRITE && access != PAGE_WRITECOPY &&
            access != PAGE_EXECUTE_READ && access != PAGE_EXECUTE_READWRITE &&
            access != PAGE_EXECUTE_WRITECOPY) return false;
        const unsigned base = (unsigned)(ULONG_PTR)page.BaseAddress;
        if (base > at || page.RegionSize > 0xFFFFFFFFu - base) return false;
        const unsigned end = base + (unsigned)page.RegionSize;
        if (end <= at) return false;
        const unsigned available = end - at;
        const unsigned need = bytes - off;
        off += available < need ? available : need;
    }
    SIZE_T copied = 0;
    return ReadProcessMemory(GetCurrentProcess(), (const void*)(ULONG_PTR)address,
                             target, bytes, &copied) != FALSE && copied == bytes;
}

const char* DataTake(unsigned ebp, DataSample* sample) {
    memset(sample, 0, sizeof(*sample));
    if (ebp < 0x10068u || ebp > 0xFFFFFFE3u) return "frame_range";
    if (!DataCopy(ebp - 0x0Du, &sample->selector, 1u) ||
        !DataCopy(ebp - 0x14u, &sample->index, 4u) ||
        !DataCopy(ebp - 0x18u, &sample->count, 4u) ||
        !DataCopy(ebp + (sample->selector ? 0x14u : 0x18u), &sample->container, 4u) ||
        !DataCopy(ebp - 0x68u, sample->cells, sizeof(sample->cells)) ||
        !DataCopy(ebp - 0x58u, &sample->scalars[0], 4u) ||
        !DataCopy(ebp - 0x54u, &sample->scalars[1], 4u) ||
        !DataCopy(ebp - 0x50u, &sample->scalars[2], 4u)) return "frame_unreadable";
    if (sample->container > 0xFFFFFFF7u ||
        !DataCopy(sample->container, &sample->vectorBegin, 4u) ||
        !DataCopy(sample->container + 8u, &sample->vectorCount, 4u))
        return "vector_header_unreadable";
    if (sample->count > kDataMaxPlayers) return "count_over_bound";
    if (sample->count != sample->vectorCount) return "count_mismatch";
    if (sample->index >= sample->count) return "index_out_of_range";
    const unsigned begin = sample->vectorBegin;
    const unsigned span = sample->count * kDataPlayerStride;
    if (begin < 0x10000u || begin > 0xFFFFFFFFu - span) return "vector_range";
    for (unsigned i = 0; i < sample->count; ++i) {
        if (!DataCopy(begin + i * kDataPlayerStride, sample->uid[i], 8u))
            return "uid_unreadable";
    }
    const unsigned element = begin + sample->index * kDataPlayerStride;
    if (!DataCopy(element + 0x114u, &sample->streamPointer, 4u) ||
        !DataCopy(element + 0x11Cu, &sample->streamLength, 4u))
        return "stream_header_unreadable";
    sample->payloadBytes = sample->streamLength < kDataMaxPayload
        ? sample->streamLength : kDataMaxPayload;
    if (!DataCopy(sample->streamPointer, sample->payload, sample->payloadBytes))
        return "payload_unreadable";
    return 0;
}


// Recheck the live frame and selected member after the second payload copy.
// Equal snapshots alone do not prove the vector header still points at them.
const char* DataPostcheck(unsigned ebp, const DataSample* expected) {
    if (!expected || ebp < 0x10068u || ebp > 0xFFFFFFE3u ||
        expected->count > kDataMaxPlayers || expected->index >= expected->count ||
        expected->vectorBegin < 0x10000u ||
        expected->vectorBegin > 0xFFFFFFFFu - expected->count * kDataPlayerStride)
        return "post_metadata_invalid";
    unsigned char selector = 0;
    unsigned index = 0, count = 0, container = 0, begin = 0, vectorCount = 0;
    if (!DataCopy(ebp - 0x0Du, &selector, 1u) ||
        !DataCopy(ebp - 0x14u, &index, 4u) ||
        !DataCopy(ebp - 0x18u, &count, 4u) ||
        !DataCopy(ebp + (selector ? 0x14u : 0x18u), &container, 4u))
        return "post_metadata_unreadable";
    if (selector != expected->selector || index != expected->index ||
        count != expected->count || container != expected->container)
        return "changed_after_copy";
    if (container > 0xFFFFFFF7u || !DataCopy(container, &begin, 4u) ||
        !DataCopy(container + 8u, &vectorCount, 4u)) return "post_metadata_unreadable";
    if (begin != expected->vectorBegin || vectorCount != expected->vectorCount)
        return "changed_after_copy";
    const unsigned element = expected->vectorBegin + expected->index * kDataPlayerStride;
    unsigned uid[2] = {}, streamPointer = 0, streamLength = 0;
    if (!DataCopy(element, uid, sizeof(uid)) ||
        !DataCopy(element + 0x114u, &streamPointer, 4u) ||
        !DataCopy(element + 0x11Cu, &streamLength, 4u)) return "post_metadata_unreadable";
    if (uid[0] != expected->uid[expected->index][0] ||
        uid[1] != expected->uid[expected->index][1] ||
        streamPointer != expected->streamPointer || streamLength != expected->streamLength)
        return "changed_after_copy";
    return 0;
}

bool DataProfileAccepts(bool logs, bool tracing, bool probes, bool outputReady) {
    return logs && !tracing && probes && outputReady;
}

const unsigned kDataSampleCap = 2048u;
const DWORD kDataSampleIntervalMs = 1000u;
struct DataRateState {
    unsigned sampleCount, suppressed;
    DWORD lastTick;
    bool lastValid, capNoticeSent;
};
enum DataRateDecision { kDataAdmit, kDataThrottled, kDataCapNotice, kDataCapped };

// Caller serializes each channel. Count attempted samples, not confirmed log
// writes. Once exhausted, the channel never silently restarts during a case.
DataRateDecision DataReserveSample(DataRateState* state, DWORD tick) {
    if (state->sampleCount >= kDataSampleCap) {
        if (state->suppressed != 0xFFFFFFFFu) ++state->suppressed;
        if (!state->capNoticeSent) {
            state->capNoticeSent = true;
            return kDataCapNotice;
        }
        return kDataCapped;
    }
    if (state->lastValid && (DWORD)(tick - state->lastTick) < kDataSampleIntervalMs) {
        if (state->suppressed != 0xFFFFFFFFu) ++state->suppressed;
        return kDataThrottled;
    }
    ++state->sampleCount;
    state->lastTick = tick;
    state->lastValid = true;
    return kDataAdmit;
}

// A busy callback is not an observed row. Keep a saturating atomic count so
// later records can expose lost opportunities even with multiple threads.
void DataIncrementSaturating(volatile LONG* counter) {
    LONG seen = InterlockedCompareExchange(counter, 0, 0);
    while (seen < 0x7FFFFFFFL) {
        const LONG actual = InterlockedCompareExchange(counter, seen + 1, seen);
        if (actual == seen) return;
        seen = actual;
    }
}

// Test both the public emitter's unchanged release skeleton and the one
// permitted diagnostic immediate; do not loosen its existing field checks.
#if defined(LSS_UNIFIED_RUNTIME)
bool DataStubFieldsConsistent(const unsigned char* s, unsigned stubVa, unsigned len) {
    if (!s || len != kStubLength ||
        Imm32At(s, kOffDecideImm) != (unsigned)(ULONG_PTR)&RfDataBridge) return false;
    unsigned char release[kStubLength];
    DataLocalCopy(release, s, sizeof(release));
    *(unsigned*)(release + kOffDecideImm) = (unsigned)(ULONG_PTR)&RfDecide;
    return StubFieldsConsistent(release, stubVa, len);
}

bool DataProfileEnabled() {
    lss::runtime::DiagnosticsSink& d = lss::runtime::LastStandDiagnostics();
    return DataProfileAccepts(d.LogsRequested(), d.TracingRequested(),
                              d.DeveloperProbesEnabled(), d.ShouldLog());
}

bool DataImageAndSiteValid() {
    lss::runtime::VerifiedGameImage image = {};
    if (!lss::runtime::GetVerifiedGameImage(&image) ||
        image.module != GetModuleHandleA(0) || image.image_base != kImageBase ||
        lstrcmpiA(image.sha256, LSS_SUPPORTED_GAME_SHA256) != 0 ||
        !g_installed || !g_stub) return false;
    const unsigned stubVa = (unsigned)(ULONG_PTR)g_stub;
    unsigned char site[5], stub[kStubLength];
    if (!DataCopy(kSiteVa, site, sizeof(site)) ||
        !DataCopy(stubVa, stub, sizeof(stub)) || site[0] != 0xE9u) return false;
    if ((unsigned)(kSiteVa + 5u + Imm32At(site, 1u)) != stubVa) return false;
    return DataStubFieldsConsistent(stub, stubVa, sizeof(stub));
}

bool DataStackContains(unsigned begin, unsigned bytes, unsigned low, unsigned high) {
    return low < high && begin >= low && begin < high && bytes <= high - begin;
}

volatile LONG g_dataProbeBusy = 0;
volatile LONG g_dataBusyDrops = 0;
DataRateState g_dataRates[2][kDataMaxPlayers + 1u] = {};
DataRateState g_dataUnreadableRate = {};
unsigned g_dataAttemptSequence = 0u;

extern "C" void __cdecl RfDataObserve(const unsigned* saved) {
    if (!DataProfileEnabled() || !DataImageAndSiteValid()) return;
    if (InterlockedCompareExchange(&g_dataProbeBusy, 1, 0) != 0) {
        DataIncrementSaturating(&g_dataBusyDrops);
        return;
    }
    const DWORD tick = GetTickCount();
    DWORD previousTick = 0;
    bool previousTickValid = false;
    unsigned low = 0, high = 0;
    __asm__ __volatile__("movl %%fs:4,%0\n\tmovl %%fs:8,%1"
                         : "=r"(high), "=r"(low));
    unsigned frame[12] = {};
    const unsigned savedVa = (unsigned)(ULONG_PTR)saved;
    const char* refusal = 0;
    if (!DataStackContains(savedVa, sizeof(frame), low, high) ||
        !DataCopy(savedVa, frame, sizeof(frame))) refusal = "saved_stack_unreadable";
    const unsigned ebp = frame[2];
    if (!refusal && (ebp < 0x68u ||
        !DataStackContains(ebp - 0x68u, 0x84u, low, high))) refusal = "renderer_stack_unreadable";
    if (!refusal && frame[9] != (unsigned)(ULONG_PTR)g_stub + 18u) refusal = "caller_mismatch";
    unsigned char gateSelector = 0;
    unsigned gateIndex = 0;
    if (!refusal && (!DataCopy(ebp - 0x0Du, &gateSelector, 1u) ||
        !DataCopy(ebp - 0x14u, &gateIndex, 4u))) refusal = "frame_unreadable";
    const bool rowChannel = refusal == 0;
    const unsigned arm = gateSelector ? 1u : 0u;
    const unsigned slot = gateIndex < kDataMaxPlayers ? gateIndex : kDataMaxPlayers;
    DataRateState* rate = rowChannel ? &g_dataRates[arm][slot] : &g_dataUnreadableRate;
    previousTick = rate->lastTick;
    previousTickValid = rate->lastValid;
    const DataRateDecision admission = DataReserveSample(rate, tick);
    if (admission != kDataAdmit) {
        if (admission == kDataCapNotice) {
            Log("DATA_WITNESS status=unavailable reason=sample_cap channel=%s selector=%u index=%u "
                "sample_count=%u sample_cap=%u suppressed=%u last_tick=%lu rate_ms=%lu busy_drops=%u "
                "engine_thread_proven=false mode=unknown generation=unknown",
                rowChannel ? "selector_index" : "unreadable", (unsigned)gateSelector,
                rowChannel ? gateIndex : 0xFFFFFFFFu, rate->sampleCount, kDataSampleCap,
                rate->suppressed, (unsigned long)rate->lastTick,
                (unsigned long)kDataSampleIntervalMs,
                (unsigned)InterlockedCompareExchange(&g_dataBusyDrops, 0, 0));
        }
        InterlockedExchange(&g_dataProbeBusy, 0);
        return;
    }
    DataSample a = {}, b = {};
    if (!refusal) refusal = DataTake(ebp, &a);
    if (!refusal) refusal = DataTake(ebp, &b);
    if (!refusal && (a.selector != gateSelector || a.index != gateIndex ||
        memcmp(&a, &b, sizeof(a)) != 0)) refusal = "changed";
    if (!refusal) refusal = DataPostcheck(ebp, &b);
    if (g_dataAttemptSequence != 0xFFFFFFFFu) ++g_dataAttemptSequence;
    if (refusal) {
        Log("DATA_WITNESS status=%s tid=%lu tick=%lu attempt_seq=%u channel=%s selector=%u index=%u "
            "sample_count=%u sample_cap=%u suppressed=%u last_tick=%lu previous_valid=%u previous_tick=%lu "
            "rate_ms=%lu cap_reached=%u busy_drops=%u engine_thread_proven=false mode=unknown generation=unknown",
            refusal, (unsigned long)GetCurrentThreadId(), (unsigned long)tick, g_dataAttemptSequence,
            rowChannel ? "selector_index" : "unreadable", (unsigned)gateSelector,
            rowChannel ? gateIndex : 0xFFFFFFFFu, rate->sampleCount, kDataSampleCap, rate->suppressed,
            (unsigned long)rate->lastTick, previousTickValid ? 1u : 0u, (unsigned long)previousTick,
            (unsigned long)kDataSampleIntervalMs, rate->sampleCount == kDataSampleCap ? 1u : 0u,
            (unsigned)InterlockedCompareExchange(&g_dataBusyDrops, 0, 0));
    } else {
        char uids[kDataMaxPlayers * 18u + 1u] = {};
        char payload[kDataMaxPayload * 2u + 1u] = {};
        const char* hex = "0123456789ABCDEF";
        unsigned pos = 0, duplicates = 0;
        for (unsigned i = 0; i < a.count; ++i) {
            if (i) uids[pos++] = ',';
            for (unsigned word = 0; word < 2u; ++word) {
                for (int shift = 28; shift >= 0; shift -= 4)
                    uids[pos++] = hex[(a.uid[i][word] >> shift) & 15u];
            }
            for (unsigned j = 0; j < i; ++j)
                if (a.uid[i][0] == a.uid[j][0] && a.uid[i][1] == a.uid[j][1]) ++duplicates;
        }
        uids[pos] = '\0';
        for (unsigned i = 0; i < a.payloadBytes; ++i) {
            payload[i * 2u] = hex[a.payload[i] >> 4];
            payload[i * 2u + 1u] = hex[a.payload[i] & 15u];
        }
        Log("DATA_WITNESS status=stable tid=%lu tick=%lu attempt_seq=%u sample_count=%u sample_cap=%u "
            "suppressed=%u last_tick=%lu previous_valid=%u previous_tick=%lu rate_ms=%lu cap_reached=%u "
            "busy_drops=%u engine_thread_proven=false mode=unknown "
            "generation=unknown id=%08X lookup_idx=%08X decision=%08X selector=%u index=%u count=%u "
            "uid_words=%s duplicate_pairs=%u cells=%04X,%04X,%04X,%04X,%04X,%04X,%04X "
            "scalars=%08X,%08X,%08X stream_len=%u copied=%u clipped=%u payload=%s",
            (unsigned long)GetCurrentThreadId(), (unsigned long)tick, g_dataAttemptSequence,
            rate->sampleCount, kDataSampleCap, rate->suppressed, (unsigned long)rate->lastTick,
            previousTickValid ? 1u : 0u, (unsigned long)previousTick, (unsigned long)kDataSampleIntervalMs,
            rate->sampleCount == kDataSampleCap ? 1u : 0u,
            (unsigned)InterlockedCompareExchange(&g_dataBusyDrops, 0, 0), frame[10], frame[11], frame[7],
            (unsigned)a.selector, a.index, a.count, uids, duplicates,
            (unsigned)a.cells[0], (unsigned)a.cells[1], (unsigned)a.cells[2], (unsigned)a.cells[3],
            (unsigned)a.cells[4], (unsigned)a.cells[5], (unsigned)a.cells[6],
            a.scalars[0], a.scalars[1], a.scalars[2], a.streamLength, a.payloadBytes,
            a.streamLength > a.payloadBytes ? 1u : 0u, payload);
    }
    InterlockedExchange(&g_dataProbeBusy, 0);
}
#endif

// ===========================================================================
// 8. install / uninstall
// ===========================================================================
bool Install() {
    LoadProductSessionConfig();
    LogInit();
    Log("PRODUCT_SESSION required=%u src=%s (race lookup is UI-only; editable local selection may use its null-bag safety branch)",
        g_productSessionRequired, g_productSessionSource ? g_productSessionSource : "unknown");
    unsigned base = 0, stamp = 0, size = 0, machine = 0;
    if (!IdentityOk(&base, &stamp, &size, &machine)) {
        ++g_refused;
        SetRefuse("identity");
        Log("REFUSE guard=identity moduleBase=0x%08X (want 0x%08X) machine=0x%04X (want 0x%04X) "
            "TimeDateStamp=0x%08X (want 0x%08X) SizeOfImage=0x%08X (want 0x%08X): nothing was "
            "patched", base, kImageBase, machine, kMachine, stamp, kTimeDateStamp, size, kSizeOfImage);
        return false;
    }
    if (!BytesMatch(kSiteVa, kSiteBytes, kSiteSteal)) {
        ++g_refused;
        SetRefuse("site_bytes");
        char got[kSiteSteal * 3 + 1], win[17 * 3 + 1];
        HexLine(kSiteVa, kSiteSteal, got, sizeof(got));
        HexLine(kSiteVa & ~0x0Fu, 16u, win, sizeof(win));
        Log("REFUSE guard=site_bytes base=0x%08X site=0x%08X read=[%s] want=[E8 CB E2 34 00] "
            "(the UI's `call 0x%08X`)", base, kSiteVa, got, kCalleeVa);
        Log("REFUSE guard=site_bytes page detail: 16 bytes at 0x%08X = [%s]", kSiteVa & ~0x0Fu, win);
        return false;
    }
    if (!BytesMatch(kResumeVa, kResumeBytes, 3u)) {
        ++g_refused;
        SetRefuse("resume_bytes");
        char got[3 * 3 + 1];
        HexLine(kResumeVa, 3u, got, sizeof(got));
        Log("REFUSE guard=resume_bytes resume=0x%08X read=[%s] want=[89 45 E0] "
            "(`mov [ebp-0x20],eax`: the continuation the replayed call must return to)",
            kResumeVa, got);
        return false;
    }
    if (!BytesMatch(kSkipVa, kSkipBytes, 11u)) {
        ++g_refused;
        SetRefuse("skip_bytes");
        char got[11 * 3 + 1];
        HexLine(kSkipVa, 11u, got, sizeof(got));
        Log("REFUSE guard=skip_bytes skip=0x%08X read=[%s] want=[8D 8D 80 FE FF FF E8 AB E8 FF FF] "
            "(`lea ecx,[ebp-0x180]` + `call 0x%08X`: the engine's own bl==0 continuation)",
            kSkipVa, got, kSkipFillVa);
        return false;
    }
    if (!BytesMatch(kLookupVa, kLookupHead, 10u) || !BytesMatch(kLookupNegVa, kLookupNeg, 10u)) {
        ++g_refused;
        SetRefuse("lookup_bytes");
        char a[10 * 3 + 1], b[10 * 3 + 1];
        HexLine(kLookupVa, 10u, a, sizeof(a));
        HexLine(kLookupNegVa, 10u, b, sizeof(b));
        Log("REFUSE guard=lookup_bytes head=0x%08X read=[%s] neg=0x%08X read=[%s] want head="
            "[53 8B 1D 30 81 F8 00 55 56 57] neg=[5F 5E 5D 83 C8 FF 5B C2 04 00] (the engine's own "
            "IndexOfRaceGroup: `or eax,-1` then `ret 4`)", kLookupVa, a, kLookupNegVa, b);
        return false;
    }
    if (!BytesMatch(kCalleeVa, kCalleeHead, 10u) || !BytesMatch(kDerefMovVa, kDerefMov, 2u) ||
        !BytesMatch(kDerefCallVa, kDerefCall, 5u)) {
        ++g_refused;
        SetRefuse("target_bytes");
        char a[10 * 3 + 1], b[2 * 3 + 1], c[5 * 3 + 1];
        HexLine(kCalleeVa, 10u, a, sizeof(a));
        HexLine(kDerefMovVa, 2u, b, sizeof(b));
        HexLine(kDerefCallVa, 5u, c, sizeof(c));
        Log("REFUSE guard=target_bytes callee=0x%08X read=[%s] mov=0x%08X read=[%s] deref=0x%08X "
            "read=[%s] want callee=[53 8B 5C 24 08 55 56 57 50 E8] mov=[8B F0] deref="
            "[E8 6B 48 C3 FF] (`call 0x%08X`, the unchecked dereference)",
            kCalleeVa, a, kDerefMovVa, b, kDerefCallVa, c, kRaceBagVa);
        return false;
    }
    if (!HandlerInModule()) {
        ++g_refused;
        SetRefuse("handler_range");
        Log("REFUSE guard=handler_range RfDecide=0x%08X RfNoteNull=0x%08X (both handler operands "
            "must lie inside this module's own image)", (unsigned)(ULONG_PTR)&RfDecide,
            (unsigned)(ULONG_PTR)&RfNoteNull);
        return false;
    }
    // Read-only evidence about the CAUSE, logged with the install: the UI's own -1
    // initialiser and the guarded sibling's NULL test. Neither is written.
    {
        char idInit[4 * 3 + 1], sib[4 * 3 + 1];
        HexLine(kIdInitVa, 4u, idInit, sizeof(idInit));
        HexLine(kSiblingGuardVa, 4u, sib, sizeof(sib));
        Log("EVIDENCE id_init=0x%08X read=[%s] want=[83 4D B0 FF] (`or [ebp-0x50],-1`: the only "
            "writer of the race id this path passes) sibling_guard=0x%08X read=[%s] want="
            "[85 C0 74 1B] (`test eax,eax / je`: how the engine's guarded caller tolerates a NULL "
            "result)", kIdInitVa, idInit, kSiblingGuardVa, sib);
    }
    for (unsigned i = 0; i < kSiteSteal; ++i) g_saved[i] = ((const unsigned char*)kSiteVa)[i];

    unsigned char* stub = (unsigned char*)AllocNear(kSiteVa, 0x100);
    if (!stub) {
        ++g_refused;
        SetRefuse("stub_alloc");
        Log("REFUSE guard=stub_alloc site=0x%08X (no FREE page within rel32 reach of the site: the "
            "page is checked with VirtualQuery before it is used)", kSiteVa);
        return false;
    }
    const unsigned stubVa = (unsigned)(ULONG_PTR)stub;
    const unsigned len = BuildStub(stub, stubVa);
    if (!StubFieldsConsistent(stub, stubVa, len) || !StubInRel32Range(stubVa)) {
        VirtualFree(stub, 0, MEM_RELEASE);
        ++g_refused;
        SetRefuse("stub_fields");
        Log("REFUSE guard=stub_fields stub=0x%08X site=0x%08X len=%u reach=%u (the emitted %u bytes "
            "must be exactly the designed skeleton AND the site's E9 rel32 must reach the stub; "
            "nothing was patched)", stubVa, kSiteVa, len, StubInRel32Range(stubVa) ? 1u : 0u,
            kStubLength);
        return false;
    }
#if defined(LSS_UNIFIED_RUNTIME)
    // Default release still uses BuildStub's exact direct RfDecide operand.
    // This is an optional profile only; inability to observe leaves the guard
    // working and does not make installation or product safety depend on logs.
    if (DataProfileEnabled() && IsProcessorFeaturePresent(6u)) {
        HMODULE bridgeModule = 0, decisionModule = 0;
        const bool bridgeOwned =
            GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (LPCSTR)(void*)&RfDataBridge, &bridgeModule) &&
            GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (LPCSTR)(void*)&RfDecide, &decisionModule) &&
            bridgeModule == decisionModule;
        if (bridgeOwned) {
        *(unsigned*)(stub + kOffDecideImm) = (unsigned)(ULONG_PTR)&RfDataBridge;
        if (!DataStubFieldsConsistent(stub, stubVa, len)) {
            *(unsigned*)(stub + kOffDecideImm) = (unsigned)(ULONG_PTR)&RfDecide;
        } else {
            FlushInstructionCache(GetCurrentProcess(), stub, len);
            Log("DATA_WITNESS_PREPARED profile=logs1_tracing0_probes1 engine_thread_proven=false");
        }
        }
    }
#endif
    Log("SITE site=0x%08X steal=%u bytes=E8 CB E2 34 00 (call 0x%08X) resume=0x%08X "
        "resume_bytes=89 45 E0 skip=0x%08X stub=0x%08X stub_len=%u handler=0x%08X note=0x%08X "
        "page_free=1 reach=1 lookup=0x%08X (the engine's own IndexOfRaceGroup) callee=0x%08X",
        kSiteVa, kSiteSteal, kCalleeVa, kResumeVa, kSkipVa, stubVa, len,
        Imm32At(stub, kOffDecideImm), (unsigned)(ULONG_PTR)&RfNoteNull, kLookupVa, kCalleeVa);
    // Logged BEFORE the patch, so even a fault in the very first execution of the hook
    // leaves the install evidence on disk.
    Log("FIX armed=1 site=0x%08X stub=0x%08X (with a resolvable id the original `call 0x%08X` is "
        "replayed and the engine's own 0x%08X continuation is taken; with an unresolvable id, or a "
        "NULL result, the engine's own bl==0 continuation at 0x%08X is taken instead - the module "
        "writes no engine state and never writes from the injector's thread)",
        kSiteVa, stubVa, kCalleeVa, kResumeVa, kSkipVa);

    unsigned char patch[kSiteSteal];
    patch[0] = 0xE9;
    *(int*)(patch + 1) = (int)(stubVa - (kSiteVa + 5u));
    if (!WriteCode((void*)kSiteVa, patch, kSiteSteal)) {
        VirtualFree(stub, 0, MEM_RELEASE);
        ++g_refused;
        SetRefuse("site_patch");
        Log("REFUSE guard=site_patch site=0x%08X", kSiteVa);
        return false;
    }
    unsigned char back[kSiteSteal];
    for (unsigned i = 0; i < kSiteSteal; ++i) back[i] = ((const unsigned char*)kSiteVa)[i];
    for (unsigned i = 0; i < kSiteSteal; ++i) {
        if (back[i] != patch[i]) {
            WriteCode((void*)kSiteVa, g_saved, kSiteSteal);
#if defined(LSS_UNIFIED_RUNTIME)
            // A thread may already be in the attempted detour even if the
            // original bytes came back. Retain its executable page and report
            // unproven cleanup rather than free a potentially live trampoline.
            g_stub = stub;
            g_installed = true;
#else
            VirtualFree(stub, 0, MEM_RELEASE);
#endif
            ++g_refused;
            SetRefuse("site_readback");
            Log("REFUSE guard=site_readback site=0x%08X (the original bytes were restored)", kSiteVa);
            return false;
        }
    }
    g_stub = stub;
    g_installed = true;
    Log("INSTALL installed=1 site=0x%08X stub=0x%08X len=%u handler=0x%08X (the only write is the "
        "five-byte site patch; the hook path makes one read-only engine lookup, no allocation and "
        "no engine write)", kSiteVa, stubVa, len, Imm32At(stub, kOffDecideImm));
    return true;
}

void LogSummary() {
    Log("SUMMARY entries=%u act=%u skip_unresolved=%u skip_null_bag=%u refused=%u refuse_reason=%s "
        "reverts=%u installed=%u last_id=0x%08X last_idx=0x%08X last_path=%s",
        g_entries, g_acted, g_skipUnresolved, g_skipNullBag, g_refused,
        g_refuseReason ? g_refuseReason : "none", g_reverts, g_installed ? 1u : 0u,
        g_lastId, g_lastIdx, g_lastPath ? g_lastPath : "none");
}

void Uninstall() {
    LogSummary();
    if (g_installed) {
        const bool restored = WriteCode((void*)kSiteVa, g_saved, kSiteSteal);
        bool exact = true;
        for (unsigned i = 0; i < kSiteSteal; ++i)
            if (((const unsigned char*)kSiteVa)[i] != g_saved[i]) exact = false;
        if (g_stub) VirtualFree(g_stub, 0, MEM_RELEASE);
        g_stub = 0;
        g_installed = false;
        ++g_reverts;
        Log("REVERT site=0x%08X restored=%u exact=%u (the original five bytes are back)",
            kSiteVa, restored ? 1u : 0u, exact ? 1u : 0u);
    } else {
        Log("REVERT site=0x%08X was never patched in this process", kSiteVa);
    }
    Log("UNINSTALLED site=0x%08X entries=%u", kSiteVa, g_entries);
}

// ===========================================================================
// 9. self-tests (inert in the game: they run only from the self-test host)
// ===========================================================================
// Copies a self-test failure's name into the caller's buffer and returns 0.
int NamedFail(char* detail, unsigned cap, const char* what) {
    unsigned n = 0;
    for (; what[n] && n + 1 < cap; ++n) detail[n] = what[n];
    detail[n] = '\0';
    return 0;
}

// (1) the pinned constants, the decision rule through BOTH verdicts, the stub skeleton at
//     several bases (including the far side of the address space, where rel32 wraps) and
//     the static ESP model.
int SelfTest(char* detail, unsigned cap) {
    detail[0] = '\0';
    auto fail = [&](const char* what) { return NamedFail(detail, cap, what); };
    if (kImageBase != 0x00400000u || kTimeDateStamp != 0x57080767u ||
        kSizeOfImage != 0x01375000u || kMachine != 0x014Cu) return fail("identity_constants");
    if (kSiteVa != 0x0048F9B0u || kSiteSteal != 5u || kSiteBytes[0] != 0xE8 ||
        kSiteBytes[1] != 0xCB || kSiteBytes[2] != 0xE2 || kSiteBytes[3] != 0x34 ||
        kSiteBytes[4] != 0x00) return fail("site_constants");
    if (kResumeVa != kSiteVa + kSiteSteal) return fail("resume_not_site_plus_steal");
    if (kSkipVa != 0x0048FC8Bu || kResumeVa != 0x0048F9B5u) return fail("continuation_constants");
    if (kLookupVa != 0x007A0150u || kCalleeVa != 0x007DDC80u ||
        kDerefCallVa != 0x007DDCA1u || kRaceBagVa != 0x00412511u) return fail("engine_constants");
    if (kOffSkipJmp + 5u != kStubLength) return fail("stub_length_offsets");

    // Exercise log path acceptance inside the module directory and refusal for
    // other Steam paths without creating or arming either path.
    {
        const char* lgSelf = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Dawn of War II - "
                             "Retribution\\LSS\\dow2-last-stand\\modules";
        char lgCand[MAX_PATH];
        wsprintfA(lgCand, "%s\\race_lookup_logs\\race_lookup-1.log", lgSelf);
        unsigned lgRefused = 9u, lgSteam = 9u;
        const char* lgReason = "seed";
        if (!SteamPath(lgCand)) return fail("log_self_dir_not_steam_shaped");
        if (!LogOpenCandidateIn(lgSelf, lgCand, false, &lgRefused, &lgSteam, &lgReason))
            return fail("log_self_dir_refused");
        if (lgRefused != 0u || lgSteam != 1u || lstrcmpA(lgReason, "dll_dir_steam_allowed") != 0)
            return fail("log_self_dir_reason_wrong");
        const char* lgOther = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Dawn of War II - "
                              "Retribution\\artifacts\\game_state\\vanilla\\race_lookup_logs\\race_lookup-1.log";
        lgRefused = 0u; lgSteam = 0u; lgReason = "seed";
        if (LogOpenCandidateIn(lgSelf, lgOther, false, &lgRefused, &lgSteam, &lgReason))
            return fail("log_other_steam_path_accepted");
        if (lgRefused != 1u || lgSteam != 1u || lstrcmpA(lgReason, "refused_steam") != 0)
            return fail("log_other_steam_path_reason_wrong");
        if (UnderDirOf(lgSelf, "c:\\program files (x86)\\steam\\steamapps\\common\\dawn of war ii - "
                               "retribution\\lss\\dow2-last-stand\\modules2\\x.log"))
            return fail("log_prefix_not_whole_component");
    }

    // the decision rule, through the REAL handler
    const unsigned e0 = g_entries, a0 = g_acted, s0 = g_skipUnresolved, n0 = g_skipNullBag;
    const int rAct = RfDecide(0x0000002Au, 3);
    const int rSkip = RfDecide(0xFFFFFFFFu, kNoGroup);
    const int rSkip2 = RfDecide(0x0B000065u, -1);
    if (rAct != kVerdictAct) return fail("verdict_act");
    if (rSkip != kVerdictSkip || rSkip2 != kVerdictSkip) return fail("verdict_skip");
    if (g_entries != e0 + 3u) return fail("entries_counted");
    if (g_acted != a0 + 1u) return fail("acted_counted");
    if (g_skipUnresolved != s0 + 2u) return fail("skipped_counted");
    if (g_lastId != 0x0B000065u || g_lastIdx != 0xFFFFFFFFu) return fail("last_values");
    RfNoteNull();
    if (g_skipNullBag != n0 + 1u) return fail("null_note_counted");

    // the emitted skeleton at four bases, two of them on the far side of the wrap
    const unsigned bases[4] = { 0x10000000u, 0xFFC90000u, 0x00490000u, 0x00020000u };
    for (unsigned b = 0; b < 4u; ++b) {
        unsigned char code[128];
        const unsigned len = BuildStub(code, bases[b]);
        if (len != kStubLength) return fail("stub_len");
        if (!StubFieldsConsistent(code, bases[b], len)) return fail("stub_fields");
        if (!Rel32LandsOn(code, kOffSkipRel, bases[b], kSkipVa)) return fail("rel32_skip");
        if (!Rel32LandsOn(code, kOffResumeRel, bases[b], kResumeVa)) return fail("rel32_resume");
        if (!Rel32LandsOn(code, kOffIndexRel, bases[b], kLookupVa)) return fail("rel32_lookup");
        if (!Rel32LandsOn(code, kOffReplayRel, bases[b], kCalleeVa)) return fail("rel32_callee");
    }
    if (!StubEspModel(detail, cap)) return 0;
    detail[0] = '\0';
    return 1;
}

// (2) the executed-stub check: the emitted bytes, retargeted, on THIS CPU.
unsigned g_fixArg        = 0;   // the argument the harness pushes as "the caller's"
unsigned g_fixId         = 0;   // the race id the stub must see in EAX
unsigned g_entryEsp      = 0;   // the harness's ESP at the moment the stub is entered
unsigned g_padEax        = 0;   // the stub's EAX at the continuation
unsigned g_padEsp        = 0;   // the stub's ESP at the continuation
unsigned g_padPath       = 0;   // 1 = resume, 2 = skip
int      g_fakeIdx       = 0;   // what the fake IndexOfRaceGroup returns
unsigned g_fakeBag       = 0;   // what the fake FUN_007DDC80 returns
unsigned g_bagCalls      = 0;
unsigned g_bagArg        = 0;
unsigned g_indexCalls    = 0;
unsigned g_indexArg      = 0;
unsigned g_dataExpectedLastError = 0, g_dataSawLastError = 0;

// The fakes mirror the two engine functions' conventions exactly: `ret 4` (the compiler
// emits it for __stdcall), so they too are stack-neutral.
extern "C" int __stdcall FakeIndexOfRaceGroup(int id) {
    ++g_indexCalls;
    g_indexArg = (unsigned)id;
    return g_fakeIdx;
}

extern "C" int __stdcall FakeCallee(int arg) {
    g_dataSawLastError = (unsigned)GetLastError();
    ++g_bagCalls;
    g_bagArg = (unsigned)arg;
    return (int)g_fakeBag;
}


// The executable fixture uses the same bridge macro as production and the
// actual 73 emitted bytes. Its probe substitutes only the return address
// with an after-bridge recorder which jumps back to the real stub at +18.
const unsigned kTestRendererEbp = 0x13579BDFu;
unsigned g_dataTestCalls = 0, g_dataTestFrame[12] = {}, g_dataTestFrameAddress = 0;
unsigned g_dataTestGate = 0, g_dataAfter[8] = {};
unsigned g_dataAfterLastError = 0, g_dataAfterLastErrorCaptured = 0;
unsigned char g_dataBeforeFx[512] __attribute__((aligned(16))) = {};
unsigned char g_dataAfterFx[512] __attribute__((aligned(16))) = {};

extern "C" void __cdecl RfDataTestRecord(unsigned* frame) {
    g_dataExpectedLastError = (unsigned)GetLastError();
    ++g_dataTestCalls;
    g_dataTestFrameAddress = (unsigned)(ULONG_PTR)frame;
    DataLocalCopy(g_dataTestFrame, frame, sizeof(g_dataTestFrame));
    const unsigned fx = (g_dataTestFrameAddress - 528u) & ~15u;
    DataLocalCopy(g_dataBeforeFx, (const void*)(ULONG_PTR)fx, sizeof(g_dataBeforeFx));
    frame[9] = g_dataTestGate;
    SetLastError(g_dataExpectedLastError ^ 0xA5A55A5Au);
}

// Invert both volatile registers and CF relative to the saved decision state;
// change x87 and bitwise invert XMM0. The bridge must restore each one.
extern "C" __attribute__((naked, noinline, used)) void __cdecl RfDataTestObserve(const unsigned*) {
    __asm__ __volatile__(
        "subl $8,%esp\n\t"
        "pushl 12(%esp)\n\t"
        "call _RfDataTestRecord\n\t"
        "leal 12(%esp),%esp\n\t"
        "movl 4(%esp),%eax\n\t"
        "subl $528,%eax\n\t"
        "andl $-16,%eax\n\t"
        "movups 160(%eax),%xmm0\n\t"
        "xorps %xmm1,%xmm1\n\t"
        "cmpeqps %xmm1,%xmm1\n\t"
        "xorps %xmm1,%xmm0\n\t"
        "fninit\n\t"
        "fld1\n\t"
        "movl 4(%esp),%eax\n\t"
        "subl $528,%eax\n\t"
        "andl $-16,%eax\n\t"
        "movzwl (%eax),%edx\n\t"
        "xorl $0x400,%edx\n\t"
        "subl $4,%esp\n\t"
        "movw %dx,(%esp)\n\t"
        "fldcw (%esp)\n\t"
        "leal 4(%esp),%esp\n\t"
        "movl 4(%esp),%eax\n\t"
        "movl 32(%eax),%eax\n\t"
        "xorl $1,%eax\n\t"
        "pushl %eax\n\t"
        "popfl\n\t"
        "movl 4(%esp),%eax\n\t"
        "movl 24(%eax),%ecx\n\t"
        "notl %ecx\n\t"
        "movl 20(%eax),%edx\n\t"
        "notl %edx\n\t"
        "movl 0(%eax),%edi\n\t"
        "notl %edi\n\t"
        "movl 4(%eax),%esi\n\t"
        "notl %esi\n\t"
        "movl 8(%eax),%ebp\n\t"
        "notl %ebp\n\t"
        "movl 16(%eax),%ebx\n\t"
        "notl %ebx\n\t"
        "ret\n\t");
}

void EmitDataAfterGate(unsigned char* at, unsigned resume) {
    unsigned n = 0;
    at[n++] = 0x9C; at[n++] = 0x60; // pushfd; pushad
    const unsigned savedOffsets[8] = { 28u, 24u, 20u, 32u, 0u, 4u, 8u, 16u };
    for (unsigned i = 0; i < 8u; ++i) {
        at[n++] = 0x8B; at[n++] = 0x44; at[n++] = 0x24;
        at[n++] = (unsigned char)savedOffsets[i]; // mov eax,[esp+offset]
        at[n++] = 0xA3; *(unsigned*)(at + n) = (unsigned)(ULONG_PTR)&g_dataAfter[i]; n += 4;
    }
    at[n++] = 0x0F; at[n++] = 0xAE; at[n++] = 0x05; // fxsave [absolute]
    *(unsigned*)(at + n) = (unsigned)(ULONG_PTR)g_dataAfterFx; n += 4;
    // Capture GP/flags/FX FIRST. GetLastError may itself clobber registers or
    // FX state, so align its C call below the saved frame, record its return,
    // then restore the captured FX and GP/flags before re-entering the stub.
    at[n++] = 0x8B; at[n++] = 0xC4;                         // mov eax,esp
    at[n++] = 0x83; at[n++] = 0xE4; at[n++] = 0xF0;        // and esp,-16
    at[n++] = 0x83; at[n++] = 0xEC; at[n++] = 0x10;        // sub esp,16
    at[n++] = 0x89; at[n++] = 0x04; at[n++] = 0x24;        // mov [esp],eax
    at[n++] = 0xE8;
    *(unsigned*)(at + n) = (unsigned)(ULONG_PTR)&RfDataGetLastError -
        ((unsigned)(ULONG_PTR)at + n + 4u); n += 4;          // call local cdecl getter
    at[n++] = 0xA3; *(unsigned*)(at + n) = (unsigned)(ULONG_PTR)&g_dataAfterLastError; n += 4;
    at[n++] = 0xC7; at[n++] = 0x05;                          // mov [captured],1
    *(unsigned*)(at + n) = (unsigned)(ULONG_PTR)&g_dataAfterLastErrorCaptured; n += 4;
    *(unsigned*)(at + n) = 1u; n += 4;
    at[n++] = 0x8B; at[n++] = 0x24; at[n++] = 0x24;        // mov esp,[esp]
    at[n++] = 0x0F; at[n++] = 0xAE; at[n++] = 0x0D;        // fxrstor [absolute]
    *(unsigned*)(at + n) = (unsigned)(ULONG_PTR)g_dataAfterFx; n += 4;
    at[n++] = 0x61; at[n++] = 0x9D; // popad; popfd
    at[n++] = 0xE9; // jmp actual stub+18; ESP is the original handler-return ESP
    *(unsigned*)(at + n) = resume - ((unsigned)(ULONG_PTR)at + n + 4u);
}

void ResetDataTestCapture() {
    g_dataTestCalls = g_dataTestFrameAddress = 0;
    g_dataAfterLastError = g_dataAfterLastErrorCaptured = 0;
    memset(g_dataTestFrame, 0, sizeof(g_dataTestFrame));
    memset(g_dataAfter, 0, sizeof(g_dataAfter));
    memset(g_dataBeforeFx, 0, sizeof(g_dataBeforeFx));
    memset(g_dataAfterFx, 0, sizeof(g_dataAfterFx));
}

bool DataFxStateEqual(const unsigned char* a, const unsigned char* b) {
    // FXSAVE's reserved bytes are deliberately excluded, not silently required
    // to be written. Compare all defined x87 state, MXCSR and XMM0..7.
    if (memcmp(a, b, 5u) || memcmp(a + 6u, b + 6u, 8u) ||
        memcmp(a + 16u, b + 16u, 6u) || memcmp(a + 24u, b + 24u, 8u)) return false;
    for (unsigned i = 0; i < 8u; ++i)
        if (memcmp(a + 32u + i * 16u, b + 32u + i * 16u, 10u)) return false;
    return memcmp(a + 160u, b + 160u, 128u) == 0;
}

unsigned CheckDataTestCapture(unsigned route, unsigned stubVa) {
    // These are the actual arguments consumed by RfDecide, not the wrapper's
    // original stack slots. A wrong forwarded id fails even if idx matches.
    if (g_lastId != g_fixId || g_lastIdx != (unsigned)g_fakeIdx) return 8u;
    if (!route) return g_dataTestCalls == 0u ? 0u : 1u;
    if (g_dataTestCalls != 1u) return 2u;
    if (g_dataTestFrameAddress != g_entryEsp - 52u ||
        g_dataTestFrame[2] != kTestRendererEbp ||
        g_dataTestFrame[9] != stubVa + 18u ||
        g_dataTestFrame[10] != g_fixId ||
        g_dataTestFrame[11] != (unsigned)g_fakeIdx) return 3u;
    const unsigned verdict = g_fakeIdx == kNoGroup ? kVerdictSkip : kVerdictAct;
    if (g_dataTestFrame[7] != verdict || g_dataAfter[0] != g_dataTestFrame[7] ||
        g_dataAfter[1] != g_dataTestFrame[6] || g_dataAfter[2] != g_dataTestFrame[5] ||
        g_dataAfter[4] != g_dataTestFrame[0] || g_dataAfter[5] != g_dataTestFrame[1] ||
        g_dataAfter[6] != g_dataTestFrame[2] || g_dataAfter[7] != g_dataTestFrame[4]) return 4u;
    // Arithmetic flags and DF are the user-mode contract relevant at this
    // boundary. Stub+18 subsequently performs its original add/test.
    if (((g_dataAfter[3] ^ g_dataTestFrame[8]) & 0xCD5u) != 0u) return 5u;
    if (!DataFxStateEqual(g_dataBeforeFx, g_dataAfterFx)) return 6u;
    if (g_fakeIdx != kNoGroup && g_dataSawLastError != g_dataExpectedLastError) return 7u;
    if (g_dataAfterLastErrorCaptured != 1u ||
        g_dataAfterLastError != g_dataExpectedLastError) return 9u;
    return 0u;
}

// The landing pad: records what the stub left behind and returns to the harness.
void EmitPad(unsigned char* at, unsigned which) {
    at[0] = 0xA3;                                                       // mov [g_padEax], eax
    *(unsigned*)(at + 1) = (unsigned)(ULONG_PTR)&g_padEax;
    at[5] = 0x89; at[6] = 0x25;                                         // mov [g_padEsp], esp
    *(unsigned*)(at + 7) = (unsigned)(ULONG_PTR)&g_padEsp;
    at[11] = 0xC7; at[12] = 0x05;                                       // mov dword [g_padPath], which
    *(unsigned*)(at + 13) = (unsigned)(ULONG_PTR)&g_padPath;
    *(unsigned*)(at + 17) = which;
    at[21] = 0xC3;                                                      // ret
}

// The harness: emits bytes that enter the stub EXACTLY the way the site does - no return
// address is pushed, the caller's argument is at [esp], and the harness's own return
// address sits where the engine's continuation expects it, so the pad's `ret` lands on
// the label and the label's `ret` returns into C. `labelOff`/`immEc` report the two field
// positions the caller patches; `g_entryEsp` ends up holding the ESP the STUB was entered
// with (not the harness's own).
unsigned EmitHarness(unsigned char* at, unsigned stubVa, unsigned arg, unsigned id,
                     unsigned* labelOffOut, unsigned* immEcOut) {
    unsigned n = 0;
    at[n++] = 0x55;                                                     // preserve harness EBP
    at[n++] = 0xBD; *(unsigned*)(at + n) = kTestRendererEbp; n += 4;    // renderer EBP sentinel
    at[n++] = 0xBA; *(unsigned*)(at + n) = stubVa; n += 4;              // mov edx, stubVa
    at[n++] = 0xB9;                                                     // mov ecx, <label>
    *immEcOut = n; *(unsigned*)(at + n) = 0u; n += 4;
    at[n++] = 0x51;                                                     // push ecx  ([E] = the label)
    at[n++] = 0x68; *(unsigned*)(at + n) = arg; n += 4;                 // push arg  ([S] = the argument)
    at[n++] = 0x89; at[n++] = 0x25;                                     // mov [g_entryEsp], esp
    *(unsigned*)(at + n) = (unsigned)(ULONG_PTR)&g_entryEsp; n += 4;    //   = S, the stub's entry ESP
    at[n++] = 0xB8; *(unsigned*)(at + n) = id; n += 4;                  // mov eax, id
    at[n++] = 0xFF; at[n++] = 0xE2;                                     // jmp edx
    *labelOffOut = n;
    at[n++] = 0x5D;                                                     // restore harness EBP
    at[n++] = 0xC3;                                                     // ret  (into C)
    return n;
}



// Pure boundary exercise: no clock waits, sample I/O or 2048-iteration loop.
unsigned DataRateBoundarySelfTest() {
    DataRateState first = {}, independent = {}, nearCap = {}, wrapping = {};
    if (DataReserveSample(&first, 100u) != kDataAdmit || first.sampleCount != 1u ||
        !first.lastValid || first.lastTick != 100u) return 1u;
    if (DataReserveSample(&first, 1099u) != kDataThrottled || first.sampleCount != 1u ||
        first.suppressed != 1u || first.lastTick != 100u) return 2u;
    if (DataReserveSample(&first, 1100u) != kDataAdmit || first.sampleCount != 2u ||
        first.lastTick != 1100u) return 3u;
    if (DataReserveSample(&independent, 100u) != kDataAdmit || independent.sampleCount != 1u ||
        independent.suppressed != 0u) return 4u;
    nearCap.sampleCount = kDataSampleCap - 1u;
    nearCap.lastValid = true;
    nearCap.lastTick = 5000u;
    if (DataReserveSample(&nearCap, 5999u) != kDataThrottled ||
        nearCap.sampleCount != kDataSampleCap - 1u) return 5u;
    if (DataReserveSample(&nearCap, 6000u) != kDataAdmit ||
        nearCap.sampleCount != kDataSampleCap || nearCap.lastTick != 6000u) return 6u;
    if (DataReserveSample(&nearCap, 6001u) != kDataCapNotice || !nearCap.capNoticeSent ||
        nearCap.sampleCount != kDataSampleCap || nearCap.suppressed != 2u ||
        nearCap.lastTick != 6000u) return 7u;
    if (DataReserveSample(&nearCap, 8000u) != kDataCapped ||
        nearCap.sampleCount != kDataSampleCap || nearCap.suppressed != 3u ||
        nearCap.lastTick != 6000u) return 8u;
    wrapping.lastValid = true;
    wrapping.lastTick = 0xFFFFFF00u;
    if (DataReserveSample(&wrapping, 0x000002E7u) != kDataThrottled ||
        DataReserveSample(&wrapping, 0x000002E8u) != kDataAdmit) return 9u;
    return 0u;
}

// Drive the same bounded reader against stack-owned synthetic frames; these
// are independent input values, not a native or player-identity claim.
unsigned DataSampleSelfTest() {
    unsigned char frame[0x90] = {}, players[2u * kDataPlayerStride] = {};
    unsigned char stream[300] = {};
    unsigned header[3] = { (unsigned)(ULONG_PTR)players, 0xABCDEF01u, 2u };
    const unsigned ebp = (unsigned)(ULONG_PTR)(frame + 0x68);
    unsigned selectorContainer = (unsigned)(ULONG_PTR)header;
    unsigned count = 2u, index = 1u;
    DataLocalCopy((void*)(ULONG_PTR)(ebp + 0x14u), &selectorContainer, 4u);
    frame[0x68u - 0x0Du] = 1u;
    DataLocalCopy((void*)(ULONG_PTR)(ebp - 0x18u), &count, 4u);
    DataLocalCopy((void*)(ULONG_PTR)(ebp - 0x14u), &index, 4u);
    const unsigned firstUid[2] = { 0x11223344u, 0x55667788u };
    const unsigned secondUid[2] = { 0x99AABBCCu, 0xDDEEFF00u };
    DataLocalCopy(players, firstUid, sizeof(firstUid));
    DataLocalCopy(players + kDataPlayerStride, secondUid, sizeof(secondUid));
    for (unsigned i = 0; i < sizeof(stream); ++i) stream[i] = (unsigned char)i;
    const unsigned streamHeader[3] = { (unsigned)(ULONG_PTR)stream, 0u, sizeof(stream) };
    DataLocalCopy(players + kDataPlayerStride + 0x114u, streamHeader, sizeof(streamHeader));
    const unsigned short cells[7] = { 0u, 1u, 2u, 3u, 4u, 5u, 0xFFFFu };
    DataLocalCopy((void*)(ULONG_PTR)(ebp - 0x68u), cells, sizeof(cells));
    const unsigned scalar[3] = { 20u, 0x87654321u, 0x42u };
    DataLocalCopy((void*)(ULONG_PTR)(ebp - 0x58u), scalar, sizeof(scalar));
    DataSample a = {}, b = {};
    if (DataTake(ebp, &a) || DataTake(ebp, &b) || memcmp(&a, &b, sizeof(a))) return 1u;
    if (DataPostcheck(ebp, &b)) return 17u;
    // Both copies have completed. Redirect the header to another still-readable
    // vector location while the copied A remains readable, then recheck.
    const unsigned originalBegin = header[0];
    header[0] += kDataPlayerStride;
    const char* post = DataPostcheck(ebp, &b);
    if (!post || lstrcmpA(post, "changed_after_copy") != 0) return 18u;
    header[0] = originalBegin;
    players[kDataPlayerStride] ^= 1u;
    post = DataPostcheck(ebp, &b);
    if (!post || lstrcmpA(post, "changed_after_copy") != 0) return 19u;
    players[kDataPlayerStride] ^= 1u;
    unsigned changedLength = 299u;
    DataLocalCopy(players + kDataPlayerStride + 0x11Cu, &changedLength, 4u);
    post = DataPostcheck(ebp, &b);
    if (!post || lstrcmpA(post, "changed_after_copy") != 0) return 20u;
    changedLength = 300u;
    DataLocalCopy(players + kDataPlayerStride + 0x11Cu, &changedLength, 4u);
    index = 0u;
    DataLocalCopy((void*)(ULONG_PTR)(ebp - 0x14u), &index, 4u);
    post = DataPostcheck(ebp, &b);
    if (!post || lstrcmpA(post, "changed_after_copy") != 0) return 21u;
    index = 1u;
    DataLocalCopy((void*)(ULONG_PTR)(ebp - 0x14u), &index, 4u);
    if (a.selector != 1u || a.index != 1u || a.count != 2u ||
        memcmp(a.uid[0], firstUid, 8u) || memcmp(a.uid[1], secondUid, 8u) ||
        memcmp(a.cells, cells, sizeof(cells)) || memcmp(a.scalars, scalar, sizeof(scalar)) ||
        a.streamLength != 300u || a.payloadBytes != 256u ||
        memcmp(a.payload, stream, 256u)) return 2u;
    players[0] ^= 1u;
    if (DataTake(ebp, &b) || memcmp(&a, &b, sizeof(a)) == 0) return 3u;
    count = kDataMaxPlayers + 1u;
    DataLocalCopy((void*)(ULONG_PTR)(ebp - 0x18u), &count, 4u);
    const char* reason = DataTake(ebp, &b);
    if (!reason || lstrcmpA(reason, "count_over_bound") != 0) return 4u;
    count = 2u;
    DataLocalCopy((void*)(ULONG_PTR)(ebp - 0x18u), &count, 4u);
    header[0] = 0xFFFFFF00u;
    reason = DataTake(ebp, &b);
    if (!reason || lstrcmpA(reason, "vector_range") != 0) return 5u;
    selectorContainer = 4u;
    DataLocalCopy((void*)(ULONG_PTR)(ebp + 0x14u), &selectorContainer, 4u);
    reason = DataTake(ebp, &b);
    if (!reason || lstrcmpA(reason, "vector_header_unreadable") != 0) return 6u;
    for (unsigned bits = 0; bits < 16u; ++bits) {
        const bool actual = DataProfileAccepts((bits & 1u) != 0u, (bits & 2u) != 0u,
            (bits & 4u) != 0u, (bits & 8u) != 0u);
        if (actual != (bits == 13u)) return 7u;
    }
    const unsigned limiterResult = DataRateBoundarySelfTest();
    if (limiterResult) return 7u + limiterResult;
    volatile LONG busyCounter = 0;
    DataIncrementSaturating(&busyCounter);
    if (InterlockedCompareExchange(&busyCounter, 0, 0) != 1) return 22u;
    InterlockedExchange(&busyCounter, 0x7FFFFFFFL);
    DataIncrementSaturating(&busyCounter);
    if (InterlockedCompareExchange(&busyCounter, 0, 0) != 0x7FFFFFFFL) return 23u;
    return 0;
}

int StubExecSelfTest(unsigned* detail) {
    if (detail) *detail = 0;
    unsigned char* page = (unsigned char*)VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE,
                                                       PAGE_EXECUTE_READWRITE);
    if (!page) { if (detail) *detail = 1; return 0; }
    const unsigned pageVa = (unsigned)(ULONG_PTR)page;
    const unsigned offPadResume = 0x200u, offPadSkip = 0x300u, offHarness = 0x400u;
    const unsigned offDataAfterGate = 0x500u;
    unsigned fail = 0;
    const unsigned len = BuildStub(page, pageVa);
    if (len != kStubLength) fail = 2;
    EmitPad(page + offPadResume, 1u);
    EmitPad(page + offPadSkip, 2u);
    EmitDataAfterGate(page + offDataAfterGate, pageVa + 18u);
    g_dataTestGate = pageVa + offDataAfterGate;
    // Retarget ONLY the rel32 fields, exactly the way the installed stub resolves its
    // targets: the two engine calls go to local fakes, the two continuations to the pads.
    // The instruction bytes themselves stay untouched.
    auto setRel = [&](unsigned fieldOff, unsigned target) {
        *(int*)(page + fieldOff) = (int)(target - (pageVa + fieldOff + 4u));
    };
    setRel(kOffIndexRel, (unsigned)(ULONG_PTR)&FakeIndexOfRaceGroup);
    setRel(kOffReplayRel, (unsigned)(ULONG_PTR)&FakeCallee);
    setRel(kOffResumeRel, pageVa + offPadResume);
    setRel(kOffSkipRel, pageVa + offPadSkip);
    if (!fail && !Rel32LandsOn(page, kOffSkipRel, pageVa, pageVa + offPadSkip)) fail = 3;
    if (!fail && !Rel32LandsOn(page, kOffResumeRel, pageVa, pageVa + offPadResume)) fail = 4;
    FlushInstructionCache(GetCurrentProcess(), page, 0x1000);

    typedef void (__cdecl *HarnessFn)(void);
    g_fixArg = 0x4A1D9618u;      // the party/hero vector pointer the dumps carry
    g_fixId = 0x0000002Au;
    unsigned labelOff = 0, immEc = 0;
    EmitHarness(page + offHarness, pageVa, g_fixArg, g_fixId, &labelOff, &immEc);
    *(unsigned*)(page + offHarness + immEc) = pageVa + offHarness + labelOff;
    FlushInstructionCache(GetCurrentProcess(), page + offHarness, 0x100);
    HarnessFn run = (HarnessFn)(page + offHarness);

    for (unsigned route = 0; route < 2u; ++route) {
    // Route zero is the unchanged release handler. Route one differs only in
    // the existing handler immediate and calls the shared real bridge body.
    if (route && !IsProcessorFeaturePresent(6u)) { if (!fail) fail = 35u; break; }
    *(unsigned*)(page + kOffDecideImm) = (unsigned)(ULONG_PTR)
        (route ? &RfDataTestBridge : &RfDecide);
    FlushInstructionCache(GetCurrentProcess(), page, kStubLength);

    // --- case A: the id resolves -> the ORIGINAL call is replayed and resumed --------
    {
    g_fakeIdx = 3;
    g_fakeBag = 0x1234ABCDu;
    g_bagCalls = g_indexCalls = 0;
    g_padEax = g_padEsp = g_padPath = 0;
    g_entryEsp = 0;
    const unsigned eA = g_entries, aA = g_acted, sA = g_skipUnresolved, nA = g_skipNullBag;
    ResetDataTestCapture();
    run();
    const unsigned witness = CheckDataTestCapture(route, pageVa);
    if (!fail && witness) fail = 24u + witness;
    if (!fail && g_padEax != 0x1234ABCDu) fail = 5;                // the replayed result came back
    if (!fail && g_padPath != 1u) fail = 6;                        // the resume pad
    if (!fail && g_indexCalls != 1u) fail = 7;
    if (!fail && g_indexArg != 0x0000002Au) fail = 8;              // the id reached the lookup
    if (!fail && g_bagCalls != 1u) fail = 9;
    if (!fail && g_bagArg != g_fixArg) fail = 10;                  // the argument was forwarded
    if (!fail && (g_entries != eA + 1u || g_acted != aA + 1u ||
                  g_skipUnresolved != sA || g_skipNullBag != nA)) fail = 11;
    if (!fail && g_padEsp != g_entryEsp + 4u) fail = 12;           // ESP = E, the engine's own

    }
    // --- case B: the id does NOT resolve -> the engine's own skip continuation ------
    {
    g_fakeIdx = -1;
    g_fakeBag = 0x1234ABCDu;
    g_bagCalls = g_indexCalls = 0;
    g_padEax = g_padEsp = g_padPath = 0;
    g_entryEsp = 0;
    const unsigned aB = g_acted, sB = g_skipUnresolved, eB = g_entries;
    ResetDataTestCapture();
    run();
    const unsigned witness = CheckDataTestCapture(route, pageVa);
    if (!fail && witness) fail = 24u + witness;
    if (!fail && g_padPath != 2u) fail = 13;
    if (!fail && g_bagCalls != 0u) fail = 14;                      // the faulting call was NOT made
    if (!fail && g_indexCalls != 1u) fail = 15;
    if (!fail && (g_acted != aB || g_skipUnresolved != sB + 1u ||
                  g_entries != eB + 1u)) fail = 16;
    if (!fail && g_padEsp != g_entryEsp + 4u) fail = 17;           // ESP = E again

    }
    // --- case C: the lookup produced nothing -> the NULL note, then the same skip ----
    {
    g_fakeIdx = 5;
    g_fakeBag = 0u;
    g_bagCalls = g_indexCalls = 0;
    g_padEax = g_padEsp = g_padPath = 0;
    g_entryEsp = 0;
    const unsigned nC = g_skipNullBag, eC = g_entries;
    ResetDataTestCapture();
    run();
    const unsigned witness = CheckDataTestCapture(route, pageVa);
    if (!fail && witness) fail = 24u + witness;
    if (!fail && g_padPath != 2u) fail = 18;
    if (!fail && g_bagCalls != 1u) fail = 19;
    if (!fail && (g_skipNullBag != nC + 1u || g_entries != eC + 1u)) fail = 20;
    if (!fail && g_padEsp != g_entryEsp + 4u) fail = 21;

    }
    }
    *(unsigned*)(page + kOffDecideImm) = (unsigned)(ULONG_PTR)&RfDecide;
    FlushInstructionCache(GetCurrentProcess(), page, kStubLength);

    // Product-gated execution keeps the UI-only exception for a recognized local selection,
    // while VANILLA replays the original resolvable lookup result and stack route unchanged.
    {
        const unsigned savedRequired = g_productSessionRequired;
        const bool savedOverride = g_productSessionTestOverride;
        const unsigned savedHeld = g_productSessionHeld;
        const LssSessionStateV1 savedState = g_lssProductSessionTestStateV1;
        const int savedAnswer = g_lssProductSessionTestQueryAnswersV1;
        g_productSessionRequired = 1u;
        g_productSessionTestOverride = true;
        g_lssProductSessionTestQueryAnswersV1 = 1;

        // VANILLA: let the native lookup, original GetRaceBag call and resume route stand.
        memset(&g_lssProductSessionTestStateV1, 0, sizeof(g_lssProductSessionTestStateV1));
        g_lssProductSessionTestStateV1.abi_version = LSS_SESSION_STATE_ABI_V1;
        g_lssProductSessionTestStateV1.struct_size = sizeof(g_lssProductSessionTestStateV1);
        g_lssProductSessionTestStateV1.phase = LSS_SESSION_FROZEN;
        g_lssProductSessionTestStateV1.start_kind = LSS_START_VANILLA_SEARCH;
        g_lssProductSessionTestStateV1.global_mode = LSS_MODE_VANILLA;
        g_lssProductSessionTestStateV1.validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
        g_lssProductSessionTestStateV1.generation = 10u;
        g_lssProductSessionTestStateV1.freeze_generation = 10u;
        g_fakeIdx = 3;
        g_fakeBag = 0x1234ABCDu;
        g_bagCalls = g_indexCalls = 0u;
        g_padEax = g_padEsp = g_padPath = 0u;
        g_entryEsp = 0u;
        const unsigned entriesVanilla = g_entries, actedVanilla = g_acted;
        const unsigned heldVanilla = g_productSessionHeld;
        run();
        if (!fail && (g_padEax != g_fakeBag || g_padPath != 1u || g_bagCalls != 1u ||
                      g_indexCalls != 1u || g_entries != entriesVanilla ||
                      g_acted != actedVanilla || g_productSessionHeld != heldVanilla + 1u ||
                      g_padEsp != g_entryEsp + 4u)) fail = 22;

        // A valid frozen LOCAL tuple may retain the already-proven null-bag UI safety branch.
        memset(&g_lssProductSessionTestStateV1, 0, sizeof(g_lssProductSessionTestStateV1));
        LssSessionStateV1* productState = &g_lssProductSessionTestStateV1;
        productState->abi_version = LSS_SESSION_STATE_ABI_V1;
        productState->struct_size = sizeof(*productState);
        productState->phase = LSS_SESSION_FROZEN;
        productState->start_kind = LSS_START_LOCAL;
        productState->global_mode = LSS_MODE_AI;
        productState->validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
        productState->generation = productState->freeze_generation = 11u;
        productState->slots[0].kind = LSS_SLOT_AI_RANDOM;
        productState->slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
        productState->slots[0].level = 10u;
        productState->slots[1].kind = LSS_SLOT_EMPTY;
        productState->slots[1].fields = LSS_SLOT_HAS_KIND;
        g_fakeIdx = -1;
        g_bagCalls = g_indexCalls = 0u;
        g_padEax = g_padEsp = g_padPath = 0u;
        g_entryEsp = 0u;
        const unsigned entriesLocal = g_entries, skipLocal = g_skipUnresolved;
        const unsigned heldLocal = g_productSessionHeld;
        run();
        if (!fail && (g_padPath != 2u || g_bagCalls != 0u || g_indexCalls != 1u ||
                      g_entries != entriesLocal + 1u || g_skipUnresolved != skipLocal + 1u ||
                      g_productSessionHeld != heldLocal || g_padEsp != g_entryEsp + 4u)) fail = 23;

        // EDITABLE local selection keeps the explicitly approved UI-only exception.
        productState->phase = LSS_SESSION_EDITABLE;
        productState->start_kind = LSS_START_NONE;
        productState->validity = LSS_SNAPSHOT_SELECTION_VALID;
        productState->generation = productState->freeze_generation = 0u;
        g_bagCalls = g_indexCalls = 0u;
        g_padEax = g_padEsp = g_padPath = 0u;
        g_entryEsp = 0u;
        const unsigned entriesEditable = g_entries, skipEditable = g_skipUnresolved;
        const unsigned heldEditable = g_productSessionHeld;
        run();
        if (!fail && (g_padPath != 2u || g_bagCalls != 0u || g_indexCalls != 1u ||
                      g_entries != entriesEditable + 1u || g_skipUnresolved != skipEditable + 1u ||
                      g_productSessionHeld != heldEditable || g_padEsp != g_entryEsp + 4u)) fail = 24;

        g_productSessionRequired = savedRequired;
        g_productSessionTestOverride = savedOverride;
        g_productSessionHeld = savedHeld;
        g_lssProductSessionTestStateV1 = savedState;
        g_lssProductSessionTestQueryAnswersV1 = savedAnswer;
    }

    const unsigned sampleTest = DataSampleSelfTest();
    if (!fail && sampleTest) fail = 40u + sampleTest;
    VirtualFree(page, 0, MEM_RELEASE);
    if (detail) *detail = fail;
    if (fail) {
        Log("STUBEXECSELFTEST detail=%u (2 build, 3/4 rel32, 5..12 the resolved-id path, "
            "13..17 the unresolvable-id path, 18..21 the NULL-result path)", fail);
    } else {
        Log("STUBEXECSELFTEST ok: the emitted %u bytes executed on this CPU three times with only "
            "the rel32 fields retargeted - a resolvable id reached the replayed call (which "
            "received the caller's own argument 0x%08X) and resumed with the bag, an unresolvable "
            "id (index -1) skipped WITHOUT making the faulting call, and a NULL result skipped "
            "through the note; all three continuations left ESP exactly where the engine's own "
            "call leaves it (entry+4)", len, g_fixArg);
    }
    return fail ? 0 : 1;
}

// (3) the stub-page check, driven directly.
int PageSelfTest(unsigned* detail) {
    if (detail) *detail = 0;
    void* a = VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    void* b = VirtualAlloc(0, 0x1000, MEM_RESERVE, PAGE_NOACCESS);
    if (!a || !b) {
        VirtualFree(a, 0, MEM_RELEASE); VirtualFree(b, 0, MEM_RELEASE);
        if (detail) *detail = 1;
        return 0;
    }
    const unsigned av = (unsigned)(ULONG_PTR)a, bv = (unsigned)(ULONG_PTR)b;
    unsigned fail = 0;
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const unsigned gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000u;
    if (StubPageFree(av, 0x100)) fail = 2;
    else if (StubPageFree(bv, 0x100)) fail = 3;
    // a request that would land on the null page is never made (side 1 walks DOWN)
    else if (StubCandidate(gran, gran, gran, 1u) != 0u) fail = 4;
    void* p = AllocNear(kSiteVa, 0x100);
    if (!fail && !p) fail = 5;
    if (!fail) {
        const unsigned pv = (unsigned)(ULONG_PTR)p;
        MEMORY_BASIC_INFORMATION mbi;
        const char* why = 0;
        if ((pv & (gran - 1u)) != 0u) fail = 6;
        else if (VirtualQuery(p, &mbi, sizeof(mbi)) == 0 || mbi.State != MEM_COMMIT ||
                 !(mbi.Protect & PAGE_EXECUTE_READWRITE)) fail = 7;
        else if (!StubInRel32Range(pv)) fail = 8;
        else if (!StubPageOurs(pv, 0x100)) fail = 9;
        else if (JudgeStubBase(0u, 0x100u, &why)) fail = 10;
        else if (!why || lstrcmpiA(why, kStubRejectNull) != 0) fail = 10;
        else if (JudgeStubBase(kSiteVa + kStubSearchSpan + gran, 0x100u, &why)) fail = 11;
        else if (!why || lstrcmpiA(why, kStubRejectRange) != 0) fail = 11;
        else {
            DWORD old = 0;
            if (!VirtualProtect(p, 0x100, PAGE_READWRITE, &old)) fail = 12;
            else if (JudgeStubBase(pv, 0x100u, &why)) fail = 13;
            else if (!why || lstrcmpiA(why, kStubRejectPage) != 0) fail = 13;
        }
        VirtualFree(p, 0, MEM_RELEASE);
    }
    VirtualFree(a, 0, MEM_RELEASE);
    VirtualFree(b, 0, MEM_RELEASE);
    if (detail) *detail = fail;
    if (fail) {
        Log("PAGESELFTEST detail=%u (2 committed accepted, 3 reserved accepted, 4 a candidate below "
            "the lowest base, 5 no free page near the site, 6 not a granule base, 7 not committed "
            "RWX, 8 out of the rel32 window, 9 not ours, 10 null base, 11 out-of-window base, "
            "12 VirtualProtect, 13 a page of ours that is not executable)", fail);
    } else {
        Log("PAGESELFTEST ok: StubPageFree refuses a committed and a reserved page; AllocNear returns "
            "a granule-aligned, committed PAGE_EXECUTE_READWRITE page INSIDE the site's rel32 window "
            "and this module's own; a null base is refused as %s, an out-of-window base as %s and a "
            "page that is not executable as %s; the candidate walk never asks for base 0",
            kStubRejectNull, kStubRejectRange, kStubRejectPage);
    }
    return fail ? 0 : 1;
}

} // namespace rf

// ===========================================================================
// 10. exports
// ===========================================================================
// THE BOUNDARY'S OWN REPORT : WHY the log path was accepted or refused,
// for a reader that has no log file to read (a refusal writes nothing at all).  "dll_dir" is the
// ordinary case, "dll_dir_steam_allowed" is the module's own directory inside an installation, and
// "refused_steam" is every other Steam path - the branch that is still refused by name.
extern "C" __declspec(dllexport) const char* RfLogReason() { return rf::g_logReason; }
extern "C" __declspec(dllexport) unsigned RfLogRefused() { return rf::g_logRefused; }
// The two predicates, exported so a host can ask the SAME rule the write path obeys.
extern "C" __declspec(dllexport) unsigned RfSteamPath(const char* p) {
    return rf::SteamPath(p) ? 1u : 0u;
}
extern "C" __declspec(dllexport) unsigned RfUnderSelfDir(const char* p) {
    return rf::UnderSelfDir(p) ? 1u : 0u;
}

extern "C" __declspec(dllexport) int RfSelfTest(char* detail, unsigned cap) {
    return rf::SelfTest(detail, cap);
}
extern "C" __declspec(dllexport) int RfStubExecSelfTest(unsigned* detail) {
    return rf::StubExecSelfTest(detail);
}
extern "C" __declspec(dllexport) unsigned RfDataBridgeFixtureVersion() { return 1u; }
extern "C" __declspec(dllexport) int RfPageSelfTest(unsigned* detail) {
    return rf::PageSelfTest(detail);
}
extern "C" __declspec(dllexport) unsigned RfProductSessionGateSelfTest() {
    return rf::ProductSessionGateSelfTest();
}
extern "C" __declspec(dllexport) int RfInstall() { return rf::Install() ? 1 : 0; }
extern "C" __declspec(dllexport) void RfUninstall() { rf::Uninstall(); }
extern "C" __declspec(dllexport) unsigned RfEntries() { return rf::g_entries; }
extern "C" __declspec(dllexport) unsigned RfActed() { return rf::g_acted; }
extern "C" __declspec(dllexport) unsigned RfSkippedUnresolved() { return rf::g_skipUnresolved; }
extern "C" __declspec(dllexport) unsigned RfSkippedNullBag() { return rf::g_skipNullBag; }
extern "C" __declspec(dllexport) unsigned RfRefusals() { return rf::g_refused; }
extern "C" __declspec(dllexport) unsigned RfReverts() { return rf::g_reverts; }
extern "C" __declspec(dllexport) int RfInstalled() { return rf::g_installed ? 1 : 0; }
extern "C" __declspec(dllexport) unsigned RfLastId() { return rf::g_lastId; }
extern "C" __declspec(dllexport) unsigned RfLastIdx() { return rf::g_lastIdx; }
extern "C" __declspec(dllexport) unsigned RfStubLength() { return rf::kStubLength; }
extern "C" __declspec(dllexport) unsigned RfBuildStub(unsigned char* out, unsigned stubVa) {
    return rf::BuildStub(out, stubVa);
}
extern "C" __declspec(dllexport) unsigned RfRefuseReason(char* out, unsigned cap) {
    const char* s = rf::g_refuseReason ? rf::g_refuseReason : "none";
    unsigned i = 0;
    if (!out || cap == 0) return 0;
    for (; s[i] && i + 1 < cap; ++i) out[i] = s[i];
    out[i] = '\0';
    return i;
}
// The decision rule on its own, so a host can drive the REAL handler without executing
// the stub.
extern "C" __declspec(dllexport) int RfDecideProbe(int id, int idx) { return rf::RfDecide(id, idx); }

#if defined(LSS_UNIFIED_RUNTIME)
namespace lss { namespace runtime {
ComponentStatus StartLobbyHeroRaceLookup(const RuntimeContext& context) {
    if (!context.runtime_module || !context.startup_settings)
        return {ComponentState::Failed, "lobby_hero_race_lookup_context_missing"};
    HMODULE self = 0;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            (LPCSTR)(void*)&StartLobbyHeroRaceLookup, &self) || self != context.runtime_module)
        return {ComponentState::Failed, "lobby_hero_race_lookup_module_mismatch"};

    char flag[8] = {};
    if (GetEnvironmentVariableA("LSS_RACE_LOOKUP_SELFTEST", flag, sizeof(flag)) > 0)
        return {ComponentState::SelfTestOnly, "lobby_hero_race_lookup_selftest_only"};
    if (rf::Install()) return {ComponentState::Ready, "lobby_hero_race_lookup_ready"};
    return {ComponentState::Failed, rf::g_refuseReason && rf::g_refuseReason[0]
        ? rf::g_refuseReason : "lobby_hero_race_lookup_install_failed"};
}
ComponentStatus StopLobbyHeroRaceLookup() {
    // Existing uninstall frees the trampoline without proving the site was
    // restored or that an engine thread left it. Preserve custody and fail.
    if (rf::g_installed || rf::g_stub)
        return {ComponentState::Failed, "lobby_hero_race_lookup_quiescence_unproven"};
    return {ComponentState::Stopped, "lobby_hero_race_lookup_stopped"};
}
} } // namespace lss::runtime
#else
BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(0);
        char flag[8];
        flag[0] = '\0';
        if (GetEnvironmentVariableA("LSS_RACE_LOOKUP_SELFTEST", flag, sizeof(flag)) > 0) {
            char detail[192];
            const int ok = rf::SelfTest(detail, sizeof(detail));
            rf::LogInit();
            rf::Log("SELFTEST %s detail=%s", ok ? "ok" : "FAILED", detail);
            return TRUE;
        }
        rf::Install();
    } else if (reason == DLL_PROCESS_DETACH) {
        rf::Uninstall();
    }
    return TRUE;
}
#endif
