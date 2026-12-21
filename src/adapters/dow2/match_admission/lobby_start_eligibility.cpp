// Last Stand lobby start eligibility and its guarded gate hook.
// The component validates the game image and session context before changing
// the start decision; its fallback follows the native comparison.
// Instruction, register and branch contracts are specified below.
//
// ---------------------------------------------------------------------------
// THE SITE, and the exact bytes at it (read out of the analysed image with the
// project's pinned Capstone, anchor 0x004486EE = the gate FUN_004486EE):
//
//   0x00448747  8b 06 56 ff 50 0c   mov eax,[esi] ; push esi ; call [eax+0xC]
//   0x0044874D  83 7d e4 01         cmp dword ptr [ebp - 0x1C], 1
//   0x00448751  77 0e               ja 0x00448761          <- rel8!
//   0x00448753  83 4d fc ff ...     the refusal path (or [ebp-4], -1; ...)
//   0x00448761  8d 85 bc fe ff ff   the success path (lea eax, [ebp-0x144])
//
// The window this module steals is the SIX bytes at 0x0044874D:
//
//   83 7d e4 01   the comparison the task names
//   77 0e         the WHOLE branch, opcode AND displacement
//
// The six-byte window contains both the comparison and the entire rel8 branch.
// Rebuild the branch as rel32 in the stub; its exits are the original taken
// and fall-through instruction boundaries, never the overwritten window.
//
// The gate window starts at 0x0044874D, immediately after the game-state telemetry window.
// The game-state telemetry replays its bytes and resumes here; the two patches do not overlap.
//
// ---------------------------------------------------------------------------
// Emitted stub: instruction offsets are part of the contract.
//
//   off  bytes              meaning
//    0   9C                  pushfd
//    1   60                  pushad
//    2   55                  push ebp                  ; arg = the gate frame
//    3   FF 74 24 08         push dword ptr [esp+8]    ; arg = saved ESI (block+0x04)
//    7   B8 <handler>        mov eax, handler
//   12   FF D0               call eax                  ; cdecl verdict in EAX
//   14   83 C4 08            add esp, 8                ; ESP = block base
//   17   89 44 24 1C         mov [esp+0x1C], eax       ; park the verdict in the block's saved-EAX slot
//   21   61                  popad                     ; EAX = verdict, all other registers restored
//   22   8D 64 24 04         lea esp, [esp+4]          ; drop the saved flags WITHOUT touching the flags
//   26   85 C0               test eax, eax
//   28   75 0F               jnz .forced
//   30   83 7D E4 01         cmp dword ptr [ebp-0x1C], 1   ; the stolen comparison, reproduced
//   34   0F 87 <rel32>       ja 0x00448761
//   40   E9 <rel32>          jmp 0x00448753
//   45   83 7D E4 01         cmp dword ptr [ebp-0x1C], 1
//   49   E9 <rel32>          jmp 0x00448761
//
//   total 54 bytes. Every rel32 is computed modulo 2^32 from the stub's own
//   address, so an allocation on the far side of the 32-bit wrap still resolves
//   (unit-tested in SelfTest).
//
//   Why each step is the one it is:
//   * `pushfd`/`pushad` capture the engine's flags and registers before anything
//     else runs, and `popad`/`lea esp,[esp+4]` put every register except EAX
//     back. LEA, not ADD: `add esp, 4` would write the flags and destroy the
//     comparison's result, which is the whole point of the exercise.
//   * The verdict reaches the continuation through the saved-EAX slot. Hooking
//     EAX in-place is impossible in 32-bit x86 (no `push eax` opcode); `pushad`
//     writes EAX into the block, so `mov [esp+0x1C], eax` after `add esp, 8`
//     (ESP is then the block base, and the saved EAX is at block+0x1C) makes
//     `popad` hand the verdict back in EAX. EAX is free: 0x00448761 immediately
//     does `lea eax,[ebp-0x144]` and 0x00448753 does not read EAX at all.
//   * The forced path's final `cmp dword ptr [ebp-0x1C], 1` exists only for the
//     FLAGS: 0x00448761 is entered by vanilla with the flags of that comparison
//     (the `ja` does not write them), and it must be entered with the same flags
//     here. The fall-through path got them from the comparison at offset 30.
//
// ---------------------------------------------------------------------------
// THE HANDLER AND THE DECISION. The stub calls this module's own handler, which
// receives the gate's frame (EBP at the site) and the saved ESI (the session
// object the gate overwrote ESI with - RLink::MatchInternal at
// [[0x01335030]+0x1908]; it is NOT the arbiter):
//
//   memberCount = [frame-0x1C]    the dword the gate's own comparison reads
//   callerRet   = [frame+4]       the gate's return address  (EVIDENCE ONLY)
//   arbiter     = [frame-0x14C]   the caller's saved ESI (a DERIVED frame slot)
//   mode        = [arbiter+0x54]  3 = Last Stand
//   rosterCount = g_rosterReader()  [0x01335030]+0x1AF8+0x48
//
// and forces the branch (verdict 1 = "taken") if and only if
//
//   memberCount <= 1  AND  rosterCount == 1  AND  arbiter != 0  AND  mode == 3
//
// The arbiter slot is read from the gate's own frame at [frame-0x14C]: the gate
// saves the caller's ESI there (`push esi` at 0x00448707) before it overwrites
// ESI with the session object, and the arbiter tick FUN_0044917A is the only
// thing that ever calls the gate. That slot was a DERIVED value when this module
// was written; it is now MEASURED. A live one-member lobby (pid 43816) logged
//
//   DECIDE call=1 members=1 callerRet=0x2F36001E arbiter=0x4A1D7F18 mode=3 roster=1 ...
//
// and the game-state telemetry's independent tick telemetry for the same process read
// `"arbiter":"0x4a1d7f18"` with `mode=3`, `state=-1`: two independent readers,
// one object. The arbiter and its mode are therefore part of the DECISION, and
// a null or unreadable arbiter refuses (fail closed).
//
// The gate call can be replayed from an instrumentation trampoline, so its
// return address is observed but cannot establish caller identity.
//
// ---------------------------------------------------------------------------
// THE SECOND ACTION: the transient per-member flag fix-up. The stub's window sits
// immediately after the member-count getter has filled the gate's copy, so the
// same handler that decides the branch also runs BEFORE the engine's own loop
// reads that copy. The gate's loop refuses on a per-member flag byte:
//
//   0x0044878E  mov  ebx,[ebp-0x1C]     ; the count
//   0x00448791  mov  eax,[ebp-0x24]     ; the gate's LOCAL vector's begin
//   0x00448794  imul ebx,ebx,0x158      ; the element stride
//   0x004487A0  lea  edi,[eax+0x124]    ; the member element's flag byte
//   0x004487C9  cmp  byte [edi],0
//   0x004487CC  je   0x00448801         ; flag == 0 -> cleanup -> 0x00448753 = REFUSE
//
// so the handler sets `byte[begin + i*0x158 + 0x124] = 1` for every element of the
// copy, having first proved the count, the begin pointer and the whole span.
//
// IT RUNS ONLY ON THE OVERRIDE PATH - exactly `verdict == 1`, i.e. the very
// predicate the decision just used (memberCount <= 1 AND a live arbiter in mode 3
// AND roster == 1), never a second copy of that condition. On every other call
// this module writes NOTHING AT ALL: the copy stays byte-for-byte as the engine
// built it, so a two- or three-human lobby and every non-Last-Stand mode are
// vanilla. One consequence is worth stating: `FLAGFIX` can only ever appear in
// the log directly after its own `OVERRIDE` line and with the same `call=%u` -
// if the override did not fire, the fix-up did not run - and in a game process
// `flagfix + flagfix_refused` must equal `overrides` exactly, because the handler
// enters the fix-up once per override and on no other call.
//
// The gate owns a temporary member-vector copy that is destroyed on return.
// The bounded update changes at most one byte per eligible element, never a
// vector header or pointer. Every guard refusal leaves the copy untouched.
//
// ---------------------------------------------------------------------------
// WHAT THIS MODULE DOES NOT DO, and the corrected safety property:
//
// The stub replays the comparison and both native exits. It calls only the
// component handler. Game identity, hook windows, branch targets and readback
// must pass before patching; failed guards leave engine state unchanged.
//
// ---------------------------------------------------------------------------
// An optional legacy switch can withhold the per-member flag fix while leaving
// the count override active. Its default enables both actions.
//
//   0x004487C9  80 3F 00     cmp byte ptr [edi], 0      ; edi = element+0x124
//   0x004487CC  74 33        je 0x00448801             ; -> cleanup -> REFUSE
//
// Withheld flag repair leaves the native per-member gate decision in control.
//
// Resolve the legacy switch from the loaded module location; standalone log
// paths are checked before creating or arming a log.
//
// The legacy carrier uses [flagfix] enable.
//
// enable=1 runs both actions; enable=0 withholds only flag repair.
//
// Missing, unreadable, or malformed configuration defaults enable to 1.
// Read once before patching. When fix-up is withheld, the decision and
// fail-closed guards still run; record each withholding separately.
//
// Diagnostics distinguish the count override from a withheld flag repair.
//
// so a run states which of the two actions it took rather than going quiet, and
// `flagfix_withheld=` in the SUMMARY counts every withheld call.

#include <windows.h>
#include "../runtime/game_image/native_memory_guard.h"
#include "../runtime/game_image/product_session_gate.h"
#if defined(LSS_UNIFIED_RUNTIME)
#include "../runtime/services/diagnostics_sink.h"
#endif
#include <stdio.h>
#include <wincrypt.h>

// The configured Windows SDK target does not name these platform CryptoAPI
// constants; use their platform values.
#ifndef CALG_SHA_256
#define CALG_SHA_256 0x0000800Cu
#endif
#ifndef PROV_RSA_AES
#define PROV_RSA_AES 24u
#endif

namespace gc {

// ===========================================================================
// 1. the pinned build, the site, and every constant the checks depend on
// ===========================================================================
const unsigned kImageBase     = 0x00400000u;
const unsigned kTimeDateStamp = 0x57080767u;
const unsigned kSizeOfImage   = 0x01375000u;

// --- the patch window: SIX bytes at 0x0044874D -----------------------------
const unsigned kSiteVa    = 0x0044874Du;   // cmp dword ptr [ebp-0x1C], 1
const unsigned kSiteSteal = 6u;            // the whole cmp AND the whole `ja`
const unsigned char kSiteBytes[kSiteSteal] = { 0x83, 0x7D, 0xE4, 0x01, 0x77, 0x0E };

// The two halves of that window, kept as named pins: the comparison the stub
// reproduces and the branch it makes for itself.
const unsigned kCompareVa = 0x0044874Du;
const unsigned char kCompareBytes[4] = { 0x83, 0x7D, 0xE4, 0x01 };   // cmp dword ptr [ebp-0x1C], 1
const unsigned kBranchVa  = 0x00448751u;                             // inside the stolen window
const unsigned char kBranchBytes[2] = { 0x77, 0x0E };                // ja 0x00448761 (rel8)

// The two places the stub hands control to. The stub never returns into the
// stolen window, so these ARE the continuation - and they must still be the
// engine's own instructions.
const unsigned kBranchTakenVa = 0x00448761u;   // branch taken -> the success path
const unsigned char kBranchTakenBytes[6] = { 0x8D, 0x85, 0xBC, 0xFE, 0xFF, 0xFF }; // lea eax,[ebp-0x144]
const unsigned kFallThroughVa = 0x00448753u;   // fall-through -> the refusal path
const unsigned char kFallThroughBytes[4] = { 0x83, 0x4D, 0xFC, 0xFF };            // or dword [ebp-4], -1

const unsigned kGateEntryVa = 0x004486EEu;     // FUN_004486EE, the enclosing gate

// The game-state telemetry window 0x00448747..0x0044874C is adjacent and must not overlap.
const unsigned kGameStateWindowEndVa = 0x0044874Du;

// --- the gate's only caller ------------------------------------------------
// 0x0044919D `e8 4c f5 ff ff` = call 0x004486EE, inside the arbiter tick
// FUN_0044917A, reached only when [arbiter+0x54] == 3. EVIDENCE, not a guard:
// the project's own game-state telemetry hooks that same site (`lobby_arbiter_gate_call`, a 5-byte
// linear-post window) and replays the stolen call from its trampoline, so at run
// time the gate's [ebp+4] is the TRAMPOLINE's return point and never this value.
const unsigned kCallerSiteVa   = 0x0044919Du;
const unsigned kCallerReturnVa = 0x004491A2u;   // == kCallerSiteVa + 5 - what a VANILLA run shows
const unsigned kLiveCallerRetVa = 0x2F36001Eu;  // example game-state telemetry trampoline return

// --- the gate frame slots the handler reads --------------------------------
const unsigned kFrameCountOffset     = 0x1Cu;    // [ebp-0x1C]  the member count
const unsigned kFrameCallerRetOffset = 4u;       // [ebp+4]     the return address (logged)
const unsigned kFrameArbiterOffset   = 0x14Cu;   // [ebp-0x14C] the caller's saved ESI (the arbiter)

// --- the second action: the gate's own per-call member copy ----------------
// Read straight out of the engine's loop (0x00448791 / 0x00448794 / 0x004487A0,
// `mov eax,[ebp-0x24]` / `imul ebx,ebx,0x158` / `lea edi,[eax+0x124]`), so the
// stride and the flag offset are the engine's own numbers and not a guess.
const unsigned kFrameVectorBeginOffset = 0x24u;  // [ebp-0x24] the copy's begin pointer
const unsigned kMemberStride     = 0x158u;       // imul ebx,ebx,0x158
const unsigned kMemberFlagOffset = 0x124u;       // lea edi,[eax+0x124]
// The ceiling this module will ever walk. Last Stand has three hero slots and the
// engine's own table has been measured at 8 rows; 16 leaves room for both
// while keeping the write bounded by a compile-time constant.
const unsigned kMaxMembers = 16u;

// --- the roster (unchanged; the self-test drives the reader seam) ----------
const unsigned kPartyServiceGlobal = 0x01335030u;
const unsigned kPartyServiceOffset = 0x1AF8u;
const unsigned kPartyCountOffset   = 0x48u;

// --- THE SESSION-SHAPE GUARD (section 8c): the two fields of the ALLOW-LIST -
// The rule is "proceed only when the gate's own member count reads exactly 1 AND
// the persistent session table's count reads exactly 0". Both are the READINGS the
// game-state telemetry publishes (game-state telemetry 1.2.35, `matchmade_summary`), with the same offsets:
//   * the gate's own member count is the dword the gate compares at the site this
//     module patches (0x0044874D), filled through `&[ebp-0x24]` by
//     `MatchInternal::vtbl+0x0C` - this handler receives it as `memberCount`;
//   * the persistent session table is `RLink::MatchInternal` (the object the gate
//     loaded at 0x0044870C and hands this handler as `session`): base at +0x1D8,
//     element COUNT at +0x1E0, elements 0xC8 stride. The game-state telemetry reads it as
//     `session_member_count` / `phase=persistent_session` and measured it ZERO on
//     every one of the 8,711 gate ticks of a local case.
const unsigned kSessionTableBaseOffset  = 0x1D8u;
const unsigned kSessionTableCountOffset = 0x1E0u;
const unsigned kShapeMemberCount        = 1u;   // the gate's count, exactly
const unsigned kShapeSessionCount       = 0u;   // the session table's count, exactly

// --- the arbiter's mode: a DECISION input (measured, see the header) -------
const unsigned kArbiterModeOffset = 0x54u;
const unsigned kLastStandMode     = 3u;

// --- the emitted stub ------------------------------------------------------
const unsigned kStubLength = 54u;
const unsigned kStubOffSavedEsi       = 3u;    // push dword ptr [esp+disp8]
const unsigned kStubSavedEsiDisp      = 0x08u; // ... = block+0x04 (the saved ESI)
const unsigned kStubOffParkVerdict    = 17u;   // mov [esp+0x1C], eax
const unsigned kStubParkedVerdictDisp = 0x1Cu; // ... = block+0x1C (the saved EAX)
const unsigned kStubOffJnzForced      = 28u;   // jnz .forced
const unsigned kStubOffCmpMain        = 30u;   // cmp dword ptr [ebp-0x1C], 1
const unsigned kStubOffJaRel32        = 34u;   // ja 0x00448761      (0F 87 rel32, 6 bytes)
const unsigned kStubOffJaRel32Field   = 36u;   // ... the rel32 dword itself
const unsigned kStubOffJmpFallThrough = 40u;   // jmp 0x00448753     (E9 rel32, 5 bytes)
const unsigned kStubOffJmpFallField   = 41u;   // ... the rel32 dword itself
const unsigned kStubOffCmpForced      = 45u;   // cmp dword ptr [ebp-0x1C], 1
const unsigned kStubOffJmpForced      = 49u;   // jmp 0x00448761
const unsigned kStubOffJmpForcedField = 50u;   // ... the rel32 dword itself
// Every rel32 field ends exactly 4 bytes after it starts, i.e. at the end of its
// own instruction: 36+4 == 40, 41+4 == 45, 50+4 == 54 == kStubLength.
const unsigned kStubRelFieldSize = 4u;

// pushad stores EAX, ECX, EDX, EBX, saved ESP, EBP, ESI, and EDI in that
// order; ascending addresses from the final stack top begin with EDI.
const unsigned kIdxEdi = 0u, kIdxEsi = 1u, kIdxEbp = 2u, kIdxEsp = 3u,
               kIdxEbx = 4u, kIdxEdx = 5u, kIdxEcx = 6u, kIdxEax = 7u;
// Sanity pin: the two indices the game-state telemetry's live-validated code depends on.
const unsigned kIdxCheckEsiExpected = 1u;
const unsigned kIdxCheckEaxExpected = 7u;

// --- the synthetic gate frame the self-tests build -------------------------
// The handler reads exactly three dwords out of the frame, so the block is laid
// out so that all three land inside it:
//   [frame-0x14C] = block+0x000   the saved caller ESI (the arbiter)
//   [frame-0x1C]  = block+0x130   the gate's own member count
//   [frame+4]     = block+0x150   the gate's return address
const unsigned kTestBlockFrameOff = kFrameArbiterOffset;   // frame = block + 0x14C

// ===========================================================================
// 2. tiny helpers
// ===========================================================================
// Guarded reads: the page is checked first (VirtualQuery), then read directly.
// GCC on this target has no __try/__except, and this is the same discipline the
// game-state telemetry uses: never read an address whose mapping has not been verified.
bool PageCovers(unsigned va, unsigned len) {
    return lss::dow2::native_memory::PageCovers(va, len);
}

bool ReadU32(unsigned va, unsigned* out) {
    return lss::dow2::native_memory::ReadU32(va, out);
}

// The same question for a region this module is about to WRITE. Readability is
// not enough: a committed PAGE_READONLY mapping passes PageCovers and would fault
// on the first store, so the write path asks for a writable protection as well and
// refuses (logging the guard) instead of taking the process down.
bool PageWritable(unsigned va, unsigned len) {
    return lss::dow2::native_memory::PageWritable(va, len);
}

bool ReadU8(unsigned va, unsigned char* out) {
    return lss::dow2::native_memory::ReadU8(va, out);
}

// Report the observed byte window and base in a bounded caller buffer so an
// address mismatch can be distinguished from changed in-memory bytes.
void HexLine(unsigned va, unsigned len, char* out, unsigned cap) {
    unsigned n = 0;
    for (unsigned i = 0; i < len && n + 4 < cap; ++i) {
        unsigned char b = 0;
        if (!ReadU8(va + i, &b)) {
            const char* m = "??";
            for (unsigned k = 0; m[k] && n + 1 < cap; ++k) out[n++] = m[k];
        } else {
            const char* hex = "0123456789ABCDEF";
            out[n++] = hex[(b >> 4) & 0xF];
            out[n++] = hex[b & 0xF];
        }
        if (i + 1 < len) out[n++] = ' ';
    }
    out[n] = '\0';
}

// ===========================================================================
// 3. the decision rule (pure, so the self-test can walk every path)
// ===========================================================================
// Returns 1 when the branch at 0x00448751 must be TAKEN although the engine's
// own comparison at 0x0044874D said "not greater than 1", and 0 for every other
// case. There is no third value and no other input: the gate's return address is
// deliberately absent - it is logged as evidence, never consulted, because any
// module that instruments the call site changes it (see the header).
int DecideJaTaken(unsigned memberCount, bool modeOk, unsigned rosterCount) {
    if (memberCount > 1u) return 0;          // vanilla already takes the branch
    if (!modeOk) return 0;                   // no live arbiter, or not Last Stand mode 3
    if (rosterCount != 1u) return 0;         // 2+ members, or none: vanilla
    return 1;                                // the one-member case: force the taken branch
}

int DecideJaTakenForMode(unsigned memberCount, bool modeOk, unsigned rosterCount,
                         unsigned expectedMembers) {
    if (expectedMembers <= 1u) return DecideJaTaken(memberCount, modeOk, rosterCount);
    if (!modeOk || rosterCount != 1u) return 0;
    return memberCount == expectedMembers ? 1 : 0;
}

// ===========================================================================
// 4. logging (plain text; this module's OWN directory, every OTHER Steam path refused)
// ===========================================================================
// In the standalone comparison build, Steam paths are allowed only
// under this module's own directory. Refuse other Steam paths before
// creating a file or storing an armed log path.
//
// FOUR PIECES, AND THE SPLIT IS THE RULE:
//   * `SteamPath(p)` - "does this path contain a Steam component?" - a PURE query with no file
//     system effect.  The allowance is NOT folded into it: the answer must not depend on where the
//     module was loaded from, or neither the write path nor a reader could see the difference.
//   * `ModuleDirOf(out, cap)` - the ONE resolver of this module's own directory
//     (`GetModuleFileNameA` on this module's own `HMODULE`): the write path and `UnderSelfDir` ask
//     this same helper, so no second copy of the query can drift from it.
//   * `UnderDirOf(dir, cand)` / `UnderSelfDir(cand)` - the directory test: a case-insensitive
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
    // Optional output is owned by the runtime diagnostics service.
    return;
#else
    char dll[MAX_PATH];
    if (!ModuleDirOf(dll, sizeof(dll))) return;
    // THE CANDIDATE ORDER AND THE FILE NAMING ARE UNCHANGED: one candidate, built from this module's
    // own directory - `<dll dir>\start_eligibility_logs\start_eligibility-<pid>.log`.
    char cand[MAX_PATH + 64];
    wsprintfA(cand, "%s\\start_eligibility_logs\\start_eligibility-%lu.log", dll, (unsigned long)GetCurrentProcessId());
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
        lss::runtime::DiagnosticChannel::Log, lss::runtime::ComponentId::LobbyStartEligibility,
        line, (unsigned)length);
}
#else
void Log(const char* fmt, ...) {
    if (!g_logged || !g_logPath[0]) return;
    // Bound formatting and explicitly terminate the buffer; msvcrt _vsnprintf
    // may omit the terminator after truncation.
    char line[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(line, sizeof(line) - 1, fmt, ap);
    va_end(ap);
    line[sizeof(line) - 1] = '\0';
    HANDLE h = CreateFileA(g_logPath, FILE_APPEND_DATA, FILE_SHARE_READ, 0, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD wrote = 0;
    SetFilePointer(h, 0, 0, FILE_END);
    WriteFile(h, line, lstrlenA(line), &wrote, 0);
    WriteFile(h, "\r\n", 2, &wrote, 0);
    CloseHandle(h);
}
#endif
#if defined(LSS_UNIFIED_RUNTIME)
#define Log(...) do { if (lss::runtime::LastStandDiagnostics().ShouldLog()) LogToRuntime(__VA_ARGS__); } while (0)
#endif

// ===========================================================================
// 4b. Legacy optional flag-repair withholding switch.
//
// The legacy carrier uses [flagfix] enable.
//
// Missing, unreadable or malformed settings retain the default: both actions
// remain enabled. Only an explicit valid enable=0 withholds flag repair.
const char*    kFlagFixConfigRelPath = "lss\\start_eligibility_config.ini";
const char*    kFlagFixConfigSection = "flagfix";
const char*    kFlagFixConfigKey     = "enable";
const unsigned kFlagFixEnableDefault = 1u;      // 1 = BOTH actions = the baseline

unsigned    g_flagFixEnable      = kFlagFixEnableDefault;   // the effective value
bool        g_flagFixEnableSet   = false;                   // a well-formed value was read
const char* g_flagFixEnableSrc   = "unset";                 // ... and where it came from
bool        g_flagFixConfigLogged = false;

char g_flagFixConfigPath[MAX_PATH];
bool g_flagFixConfigPathOk = false;
const char* kFlagFixTestLeaf = "start_eligibility_test_config.ini";
char g_flagFixTestPath[MAX_PATH] = { 0 };
// Self-tests use a separate carrier fixture; the operator's carrier is read
// only and is never deleted or replaced by a fixture.
const char* kFlagFixFixtureDirLeaf = "lss\\start_eligibility_selftest";
const char* kFlagFixFixtureLeaf    = "start_eligibility_config.ini";
char g_flagFixFixturePath[MAX_PATH] = { 0 };
bool g_flagFixFixtureOn = false;

// ---------------------------------------------------------------------------
// Optional lobby barrier. Host registration must remain available while the
// lobby initializes; this barrier withholds only the gate override and flag
// repair until the lobby signal. Missing or malformed settings leave it off.
// ---------------------------------------------------------------------------
const char*    kBarrierConfigSection = "barrier";
const char*    kBarrierConfigKey     = "withhold";
unsigned       g_productSessionRequired = 0u;
const char*    g_productSessionSource = "unset";
bool           g_productSessionTestOverride = false;
unsigned       g_productSessionHeld = 0u;
const unsigned kBarrierDefault       = 0u;      // 0 = both actions run

unsigned    g_barrierWithhold = kBarrierDefault;   // the effective value
bool        g_barrierSet      = false;             // a well-formed value was read
const char* g_barrierSrc      = "unset";           // ... and where it came from
bool        g_barrierLogged   = false;

// The visibility latch uses LastStandMatchMakingForm::OnVisibilityChanged at
// 0x004798A1. The receiver is in ECX and the boolean argument at [esp+4].
const unsigned kLatchSiteVa    = 0x004798A1u;
const unsigned kLatchSteal     = 5u;
const unsigned char kLatchBytes[kLatchSteal] = { 0x0F, 0xB6, 0x44, 0x24, 0x04 };
const unsigned kLatchResumeVa  = 0x004798A6u;
const unsigned kLatchClassVtable = 0x010954ACu;
const unsigned kLatchFrameArgOff = 0x28u;   // E+4 inside the pushfd/pushad block
const unsigned kLatchFrameEcxOff = 0x18u;   // ECX at the site, from the same block

// The latch stub: the gate stub's skeleton plus the frame handoff the latch handler
// needs (`mov ecx,esp` / `push ecx` / `add esp,4`), and the replayed `movzx`.
const unsigned kLatchStubLength     = 27u;
const unsigned kLatchStubOffPushEcx = 4u;
const unsigned kLatchStubOffHandler = 5u;
const unsigned kLatchStubOffCall    = 10u;
const unsigned kLatchStubOffAddEsp  = 12u;
const unsigned kLatchStubOffPopad   = 15u;
const unsigned kLatchStubOffPopfd   = 16u;
const unsigned kLatchStubOffReplay  = 17u;
const unsigned kLatchStubOffJmp     = 22u;
const unsigned kLatchStubOffJmpField = 23u;

volatile bool g_lobbied = false;      // sticky per process, set on the engine thread
unsigned g_latchCalls = 0, g_latchFalse = 0, g_latchTrue = 0;
unsigned g_latchOddThis = 0, g_latchUnreadable = 0;
unsigned g_barrierHeld = 0;           // calls whose BOTH actions were withheld
unsigned char g_latchSaved[kLatchSteal];
void* g_latchStub = 0;
bool g_latchInstalled = false;

bool ResolveFlagFixConfigPath(void);

// The self-test uses the directory resolved for production with a test leaf,
// so it exercises the actual path resolver rather than a separate path.
bool BuildFlagFixTestPath(void) {
    if (g_flagFixTestPath[0]) return true;
    if (!g_flagFixConfigPathOk && !ResolveFlagFixConfigPath()) return false;
    if (!g_flagFixConfigPath[0]) return false;
    const char* last = 0;
    for (const char* p = g_flagFixConfigPath; *p; ++p) if (*p == '\\' || *p == '/') last = p;
    if (!last) return false;
    const unsigned dirLen = (unsigned)(last - g_flagFixConfigPath) + 1u;   // keep the separator
    if (dirLen + (unsigned)lstrlenA(kFlagFixTestLeaf) + 1u >= sizeof(g_flagFixTestPath)) return false;
    for (unsigned i = 0; i < dirLen; ++i) g_flagFixTestPath[i] = g_flagFixConfigPath[i];
    g_flagFixTestPath[dirLen] = '\0';
    lstrcatA(g_flagFixTestPath, kFlagFixTestLeaf);
    return true;
}

// Resolve the legacy carrier from the loaded module path. Keep the workspace
// marker trailing separator; the relative carrier has no leading separator.
bool ResolveFlagFixConfigPath(void) {
    if (g_flagFixConfigPathOk) return true;
    char dll[MAX_PATH];
    dll[0] = '\0';
    HMODULE self = 0;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)&ResolveFlagFixConfigPath, &self);
    if (!GetModuleFileNameA(self, dll, sizeof(dll))) return false;
    const char* marker = "\\dow2-last-stand\\";       // leading AND trailing separator
    const unsigned mlen = (unsigned)lstrlenA(marker); // 17: measure it, never assume it
    char* hit = 0;
    for (char* p = dll; *p; ++p) {
        if (lstrcmpiA(p, marker) == 0) { hit = p + mlen; break; }   // the path ends here
        bool match = true;                                          // bounded: no read past it
        for (unsigned i = 0; i < mlen; ++i) { if (p[i] != marker[i]) { match = false; break; } }
        if (match) { hit = p + mlen; break; }
    }
    if (!hit) return false;
    const unsigned rootLen = (unsigned)(hit - dll);   // includes the trailing separator
    if (rootLen + (unsigned)lstrlenA(kFlagFixConfigRelPath) + 1u >= sizeof(g_flagFixConfigPath))
        return false;
    for (unsigned i = 0; i < rootLen; ++i) g_flagFixConfigPath[i] = dll[i];
    g_flagFixConfigPath[rootLen] = '\0';
    lstrcatA(g_flagFixConfigPath, kFlagFixConfigRelPath);
    g_flagFixConfigPathOk = true;
    return true;
}

// The test arms an isolated fixture seam derived from the production resolver;
// while disarmed, fixture writes cannot reach any path.
const char* FlagFixFixturePath(void) { return g_flagFixFixtureOn ? g_flagFixFixturePath : 0; }

bool BuildFlagFixFixturePath(void) {
    if (g_flagFixFixturePath[0]) return true;
    if (!g_flagFixConfigPathOk && !ResolveFlagFixConfigPath()) return false;
    const unsigned fullLen = (unsigned)lstrlenA(g_flagFixConfigPath);
    const unsigned relLen = (unsigned)lstrlenA(kFlagFixConfigRelPath);
    if (fullLen <= relLen) return false;          // no workspace root in front of the relative path
    const unsigned rootLen = fullLen - relLen;    // the root, INCLUDING its trailing separator
    char dir[MAX_PATH];
    if (rootLen + (unsigned)lstrlenA(kFlagFixFixtureDirLeaf) + 1u >= sizeof(dir)) return false;
    for (unsigned i = 0; i < rootLen; ++i) dir[i] = g_flagFixConfigPath[i];
    dir[rootLen] = '\0';
    lstrcatA(dir, kFlagFixFixtureDirLeaf);
    CreateDirectoryA(dir, 0);                     // already there is not an error
    const DWORD attrs = GetFileAttributesA(dir);
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY)) return false;
    if ((unsigned)lstrlenA(dir) + 1u + (unsigned)lstrlenA(kFlagFixFixtureLeaf) + 1u >=
        sizeof(g_flagFixFixturePath))
        return false;
    lstrcpynA(g_flagFixFixturePath, dir, sizeof(g_flagFixFixturePath));
    lstrcatA(g_flagFixFixturePath, "\\");
    lstrcatA(g_flagFixFixturePath, kFlagFixFixtureLeaf);
    return true;
}

// Remove the isolated fixture and close the seam during cleanup.
void DisarmFlagFixFixture(void) {
    if (g_flagFixFixturePath[0]) DeleteFileA(g_flagFixFixturePath);
    g_flagFixFixtureOn = false;
    g_flagFixFixturePath[0] = '\0';
}

void FlagFixTrimInPlace(char* s) {
    unsigned n = (unsigned)lstrlenA(s);
    while (n > 0u && (s[n - 1u] == '\r' || s[n - 1u] == '\n' || s[n - 1u] == ' ' ||
                      s[n - 1u] == '\t')) s[--n] = '\0';
    unsigned lead = 0;
    while (s[lead] == ' ' || s[lead] == '\t') ++lead;
    if (lead) {
        unsigned i = 0;
        while (s[lead + i]) { s[i] = s[lead + i]; ++i; }
        s[i] = '\0';
    }
}

// The only two accepted values are the single characters `0` and `1`. Nothing else is
// read as a switch - "off", "true", "2", "01", "-0" and an empty value all leave the
// module at its default, which is both actions.
bool FlagFixParseBool(const char* v, unsigned* out) {
    if (!v || !*v || v[1] != '\0') return false;
    if (v[0] == '0') { *out = 0u; return true; }
    if (v[0] == '1') { *out = 1u; return true; }
    return false;
}

bool FlagFixWriteConfigAt(const char* path, const char* text) {
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const unsigned len = (unsigned)lstrlenA(text);
    const BOOL wroteOk = WriteFile(h, text, len, &wrote, 0);
    CloseHandle(h);
    return wroteOk && wrote == len;
}

// Reads one file into the switch. ALWAYS resets to the default first, so a stale value
// can never survive a failed read, and names the source in g_flagFixEnableSrc.
void LoadFlagFixConfigAt(const char* path) {
    g_flagFixEnable = kFlagFixEnableDefault;
    g_flagFixEnableSet = false;
    g_flagFixEnableSrc = "unset";

    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) { g_flagFixEnableSrc = "config_absent"; return; }
    char buf[4096];
    DWORD got = 0;
    const BOOL readOk = ReadFile(h, buf, sizeof(buf) - 1u, &got, 0);
    CloseHandle(h);
    if (!readOk) { g_flagFixEnableSrc = "config_unreadable"; return; }
    buf[got] = '\0';

    // The same deliberately tiny INI reader player validation uses: find `[flagfix]`, then the
    // first `enable=` inside it.
    bool inSection = false, sawSection = false, sawKey = false, parsed = false;
    unsigned value = 0;
    char line[256];
    unsigned ln = 0;
    for (unsigned i = 0; i <= got; ++i) {
        const char c = (i < got) ? buf[i] : '\n';
        if (c != '\n' && ln + 1u < sizeof(line)) { line[ln++] = c; continue; }
        line[ln] = '\0';
        ln = 0;
        FlagFixTrimInPlace(line);
        if (line[0] == ';' || line[0] == '#' || line[0] == '\0') continue;
        if (line[0] == '[') {
            char sec[64];
            unsigned k = 0;
            for (unsigned j = 1u; line[j] && line[j] != ']' && k + 1u < sizeof(sec); ++j) sec[k++] = line[j];
            sec[k] = '\0';
            FlagFixTrimInPlace(sec);
            inSection = (lstrcmpiA(sec, kFlagFixConfigSection) == 0);
            if (inSection) sawSection = true;
            continue;
        }
        if (!inSection) continue;
        unsigned eq = 0;
        while (line[eq] && line[eq] != '=') ++eq;
        if (!line[eq]) continue;
        line[eq] = '\0';
        char key[64];
        lstrcpynA(key, line, sizeof(key));
        FlagFixTrimInPlace(key);
        if (lstrcmpiA(key, kFlagFixConfigKey) != 0) continue;
        sawKey = true;
        char val[64];
        lstrcpynA(val, line + eq + 1u, sizeof(val));
        FlagFixTrimInPlace(val);
        if (!FlagFixParseBool(val, &value)) { g_flagFixEnableSrc = "config_malformed"; return; }
        parsed = true;
        break;
    }

    if (!sawSection) { g_flagFixEnableSrc = "config_section_missing"; return; }
    if (!sawKey)     { g_flagFixEnableSrc = "config_key_missing"; return; }
    if (!parsed)     { g_flagFixEnableSrc = "config_malformed"; return; }

    g_flagFixEnable = value;
    g_flagFixEnableSet = true;
    g_flagFixEnableSrc = (value == 0u) ? "config_file_off" : "config_file_on";
}

void LoadFlagFixConfig(void) {
#if defined(LSS_UNIFIED_RUNTIME)
    g_flagFixEnable = 1u;
    g_flagFixEnableSet = true;
    g_flagFixEnableSrc = "product_default";
    return;
#else
    if (!ResolveFlagFixConfigPath()) {
        g_flagFixEnable = kFlagFixEnableDefault;
        g_flagFixEnableSet = false;
        g_flagFixEnableSrc = "no_workspace_marker";
        return;
    }
    LoadFlagFixConfigAt(g_flagFixConfigPath);
#endif
}

// One line, once, at install - what was read and what it means, so a run proves which
// of the two actions the module is about to take instead of inferring it.
void LogFlagFixConfig(void) {
    if (g_flagFixConfigLogged) return;
    g_flagFixConfigLogged = true;
    const char* path = g_flagFixConfigPathOk ? g_flagFixConfigPath : "(unresolved)";
    if (g_flagFixEnable == 0u) {
        Log("FLAGFIX_CONFIG enable=0 src=%s path=%s (WITHHELD EXPERIMENT VARIANT: only the "
            "count override runs; the flag fix-up writes nothing and the gate keeps the flag "
            "byte the engine built)", g_flagFixEnableSrc, path);
    } else {
        Log("FLAGFIX_CONFIG enable=1 src=%s path=%s (BOTH ACTIONS: today's behaviour - the "
            "count override AND the per-member flag fix-up)",
            g_flagFixEnableSrc, path);
    }
}

// ===========================================================================
// 4b. the lobby barrier: its switch, its latch and its handler
// ===========================================================================
// The reader is the flagfix reader one section over, with its own section, key and
// default: ONE `[barrier] withhold` in the same workspace file, read ONCE at install,
// never from the hook path.
void LoadBarrierConfigAt(const char* path) {
    g_barrierWithhold = kBarrierDefault;
    g_barrierSet = false;
    g_barrierSrc = "unset";

    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) { g_barrierSrc = "config_absent"; return; }
    char buf[4096];
    DWORD got = 0;
    const BOOL readOk = ReadFile(h, buf, sizeof(buf) - 1u, &got, 0);
    CloseHandle(h);
    if (!readOk) { g_barrierSrc = "config_unreadable"; return; }
    buf[got] = '\0';

    bool inSection = false, sawSection = false, sawKey = false, parsed = false;
    unsigned value = 0;
    char line[256];
    unsigned ln = 0;
    for (unsigned i = 0; i <= got; ++i) {
        const char c = (i < got) ? buf[i] : '\n';
        if (c != '\n' && ln + 1u < sizeof(line)) { line[ln++] = c; continue; }
        line[ln] = '\0';
        ln = 0;
        FlagFixTrimInPlace(line);
        if (line[0] == ';' || line[0] == '#' || line[0] == '\0') continue;
        if (line[0] == '[') {
            char sec[64];
            unsigned k = 0;
            for (unsigned j = 1u; line[j] && line[j] != ']' && k + 1u < sizeof(sec); ++j) sec[k++] = line[j];
            sec[k] = '\0';
            FlagFixTrimInPlace(sec);
            inSection = (lstrcmpiA(sec, kBarrierConfigSection) == 0);
            if (inSection) sawSection = true;
            continue;
        }
        if (!inSection) continue;
        unsigned eq = 0;
        while (line[eq] && line[eq] != '=') ++eq;
        if (!line[eq]) continue;
        line[eq] = '\0';
        char key[64];
        lstrcpynA(key, line, sizeof(key));
        FlagFixTrimInPlace(key);
        if (lstrcmpiA(key, kBarrierConfigKey) != 0) continue;
        sawKey = true;
        char val[64];
        lstrcpynA(val, line + eq + 1u, sizeof(val));
        FlagFixTrimInPlace(val);
        if (!FlagFixParseBool(val, &value)) { g_barrierSrc = "config_malformed"; return; }
        parsed = true;
        break;
    }

    if (!sawSection) { g_barrierSrc = "config_section_missing"; return; }
    if (!sawKey)     { g_barrierSrc = "config_key_missing"; return; }
    if (!parsed)     { g_barrierSrc = "config_malformed"; return; }

    g_barrierWithhold = value;
    g_barrierSet = true;
    g_barrierSrc = (value == 0u) ? "config_file_off" : "config_file_on";
}

void LoadBarrierConfig(void) {
#if defined(LSS_UNIFIED_RUNTIME)
    g_barrierWithhold = 0u;
    g_barrierSet = true;
    g_barrierSrc = "product_default";
    return;
#else
    if (!ResolveFlagFixConfigPath()) {
        g_barrierWithhold = kBarrierDefault;
        g_barrierSet = false;
        g_barrierSrc = "no_workspace_marker";
        return;
    }
    LoadBarrierConfigAt(g_flagFixConfigPath);
#endif
}

void LoadProductSessionConfig(void) {
#if defined(LSS_UNIFIED_RUNTIME)
    g_productSessionRequired = 1u;
    g_productSessionSource = "runtime_product";
    return;
#else
    if (!ResolveFlagFixConfigPath()) {
        g_productSessionRequired = 0u;
        g_productSessionSource = "no_workspace_marker";
        return;
    }
    LssReadProductSessionRequiredV1(g_flagFixConfigPath, &g_productSessionRequired,
                                    &g_productSessionSource);
#endif
}

bool ProductSessionAllowsWrites(const char** reason, LssSessionStateV1* out = 0) {
    if (out) memset(out, 0, sizeof(*out));
    if (g_productSessionRequired == 0u)
        return LssProductSessionDecisionV1(0u, 0, out, reason) != 0;
    LssSessionStateV1 state;
    bool ok = false;
    {
        const char* providerReason = 0;
        LssSessionStateProviderLeaseV1 providerLease;
        LssQuerySessionStateV1Fn query = g_productSessionTestOverride
                                             ? &LssProductSessionFakeQueryV1
                                             : providerLease.Find(&providerReason);
        if (!query) {
            if (reason) *reason = providerReason;
            return false;
        }
        ok = LssProductSessionDecisionV1(g_productSessionRequired, query, &state, reason) != 0;
    }
#if defined(LSS_UNIFIED_RUNTIME)
    if (ok && !g_productSessionTestOverride &&
        state.start_kind == LSS_START_LOCAL &&
        (state.global_mode == LSS_MODE_SOLO ||
         (state.global_mode == LSS_MODE_AI &&
          state.slots[0].kind != LSS_SLOT_HUMAN &&
          state.slots[1].kind != LSS_SLOT_HUMAN))) {
        lss::runtime::LastStandInterfaceProviderLease lease;
        if (lease.available() && lease.providers().poll_local_map_pending &&
            lease.providers().poll_local_map_pending() != 0) {
            if (reason) *reason = "local_map_setter_pending";
            return false;
        }
    }
#endif
    if (ok && out) *out = state;
    return ok;
}

void LogBarrierConfig(void) {
    if (g_barrierLogged) return;
    g_barrierLogged = true;
    const char* path = g_flagFixConfigPathOk ? g_flagFixConfigPath : "(unresolved)";
    if (g_barrierWithhold == 1u) {
        Log("BARRIER_CONFIG withhold=1 src=%s path=%s (THE BARRIER IS ACTIVE: both actions are "
            "withheld until 0x%08X reports visible=1 - the gate keeps the engine's own bytes)",
            g_barrierSrc, path, kLatchSiteVa);
    } else {
        Log("BARRIER_CONFIG withhold=0 src=%s path=%s (DEFAULT: both actions run and the "
            "latch hook is NOT installed at 0x%08X)", g_barrierSrc, path, kLatchSiteVa);
    }
}

// THE LATCH HANDLER. The emitted stub calls it with the pushfd/pushad block base as its
// one cdecl argument, so `visible` is [frame+0x28] (E+4 at the site) and `this` is
// [frame+0x18] (ECX). It writes nothing to the engine and calls no engine function:
// every read is guarded, and an unreadable frame, an unreadable argument or an ECX
// that does not carry the form's vtable leaves the latch exactly as it was.
extern "C" void GcLatchHandler(const unsigned char* frame) {
    ++g_latchCalls;
    unsigned visible = 0;
    if (!frame || !ReadU32((unsigned)(ULONG_PTR)frame + kLatchFrameArgOff, &visible)) {
        ++g_latchUnreadable;
        if (g_latchUnreadable <= 4u)
            Log("LATCH_UNREADABLE call=%u frame=0x%08X (no value claimed, the latch is unchanged)",
                g_latchCalls, (unsigned)(ULONG_PTR)frame);
        return;
    }
    unsigned ecx = 0, vt = 0;
    const bool ecxOk = ReadU32((unsigned)(ULONG_PTR)frame + kLatchFrameEcxOff, &ecx);
    const bool vtOk = ecxOk && ReadU32(ecx, &vt);
    if (!vtOk || vt != kLatchClassVtable) {
        ++g_latchOddThis;
        if (g_latchOddThis <= 4u)
            Log("LATCH_ODD_THIS call=%u ecx=%s0x%08X vt=%s0x%08X want=0x%08X visible=%u "
                "(fail closed: the latch is NOT opened)",
                g_latchCalls, ecxOk ? "" : "?", ecxOk ? ecx : 0u, vtOk ? "" : "?", vtOk ? vt : 0u,
                kLatchClassVtable, visible & 0xFFu);
        return;
    }
    if ((visible & 0xFFu) != 0u) {
        if (!g_lobbied) {
            g_lobbied = true;
            ++g_latchTrue;
            Log("LATCH visible=1 call=%u ecx=0x%08X vt=0x%08X -> LOBBIED (sticky; both actions may "
                "run from the next call on; barrier_held_so_far=%u)",
                g_latchCalls, ecx, vt, g_barrierHeld);
        }
    } else {
        ++g_latchFalse;
        if (g_latchFalse <= 4u)
            Log("LATCH visible=0 call=%u ecx=0x%08X vt=0x%08X (logged, NOT required: only visible=1 "
                "opens the latch)", g_latchCalls, ecx, vt);
    }
}

// ===========================================================================
// 5. the handler, and the ABI adapter the emitted stub calls
// ===========================================================================
// The handler, exactly as the design specifies it: the gate's frame first, the
// session second.
extern "C" __declspec(dllexport) int __cdecl GcGateHandler(const unsigned long* frame, unsigned session);

// THE STUB'S OWN ENTRY. The emitted skeleton pushes the frame FIRST (`push ebp`)
// and the saved ESI SECOND (`push dword ptr [esp+8]`), and cdecl puts the LAST
// push at the LOWEST address - which is parameter 1. So the two values reach the
// callee as (session, frame), and the function the stub calls must be declared
// that way or it would read the frame pointer as the session and the session as
// the frame. This adapter is that declaration: it swaps them once, in C, and
// calls the handler above with the design's own order. The mapping is NOT taken
// on faith: GcStubExecSelfTest executes the real emitted bytes on the real CPU
// with EBP and ESI set to a synthetic frame and session, and the four verdict
// paths it drives can only come out right if both arrive in the right parameter.
extern "C" int __cdecl GcGateHandlerAbi(unsigned session, const unsigned long* frame) {
    return GcGateHandler(frame, session);
}

// ===========================================================================
// 6. patch machinery
// ===========================================================================
unsigned char g_saved[kSiteSteal];
void* g_stub = 0;
bool g_installed = false;
const unsigned char* g_site = (const unsigned char*)kSiteVa;

bool BytesMatch(unsigned va, const unsigned char* want, unsigned len) {
    for (unsigned i = 0; i < len; ++i) {
        unsigned char b = 0;
        if (!ReadU8(va + i, &b)) return false;
        if (b != want[i]) return false;
    }
    return true;
}

bool SiteBytesMatch()   { return BytesMatch(kSiteVa, kSiteBytes, kSiteSteal); }

// The two places the stub leaves to must still be the engine's own instructions.
// This is the successor of the old "the cmp and the ja are still there" check:
// the comparison and the branch now live INSIDE the stolen window (so they are
// covered by SiteBytesMatch), and what the stub must not be handed is a changed
// CONTINUATION - a different instruction at 0x00448761 or 0x00448753 would make
// the reproduced flags meaningless.
bool ExitsIntact() {
    return BytesMatch(kBranchTakenVa, kBranchTakenBytes, sizeof(kBranchTakenBytes)) &&
           BytesMatch(kFallThroughVa, kFallThroughBytes, sizeof(kFallThroughBytes));
}

// The image base and the raw PE identity fields the module actually sees, so a
// refusal can print them. Reading the headers of a module that is mapped is
// direct; outSizeOfImage/outTimeStamp stay 0 when the headers do not parse, which
// is itself the diagnosis.
unsigned g_seenBase = 0, g_seenTimeStamp = 0, g_seenSizeOfImage = 0, g_seenMachine = 0;

bool IdentityOk() {
    HMODULE exe = GetModuleHandleA(0);
    g_seenBase = (unsigned)(ULONG_PTR)exe;
    if ((unsigned)(ULONG_PTR)exe != kImageBase) return false;
    // The PE headers of the main module are always mapped, so these reads are
    // direct; a mismatch in any field refuses the install.
    const unsigned char* p = (const unsigned char*)exe;
    const unsigned ntOff = *(const unsigned*)(p + 0x3C);
    if (ntOff == 0 || ntOff > 0x400) return false;
    const unsigned char* nt = p + ntOff;
    if (*(const unsigned*)nt != 0x00004550u) return false;          // "PE\0\0"
    g_seenMachine = *(const unsigned short*)(nt + 4);
    if (g_seenMachine != 0x014Cu) return false;                     // i386
    g_seenTimeStamp = *(const unsigned*)(nt + 8);
    if (g_seenTimeStamp != kTimeDateStamp) return false;
    const unsigned short optSize = *(const unsigned short*)(nt + 20);
    const unsigned char* opt = nt + 24;
    if (optSize < 0x60) return false;
    if (*(const unsigned short*)opt != 0x010Bu) return false;       // PE32
    g_seenSizeOfImage = *(const unsigned*)(opt + 0x38);
    if (g_seenSizeOfImage != kSizeOfImage) return false;
    return true;
}

void* AllocNear(unsigned target, unsigned size) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    unsigned gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000u;
    for (unsigned delta = gran; delta < 0x70000000u; delta += gran) {
        void* p = VirtualAlloc((void*)(target - delta), size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (p) return p;
        p = VirtualAlloc((void*)(target + delta), size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (p) return p;
    }
    return 0;
}

// The ONLY writer this module has. Every call site targets kSiteVa (the static
// verifier counts them: patch, failure restore, uninstall), and every write is
// followed by a cache flush.
bool WriteCode(void* dst, const void* src, unsigned len) {
    DWORD old = 0;
    if (!VirtualProtect(dst, len, PAGE_EXECUTE_READWRITE, &old)) return false;
    for (unsigned i = 0; i < len; ++i) ((unsigned char*)dst)[i] = ((const unsigned char*)src)[i];
    FlushInstructionCache(GetCurrentProcess(), dst, len);
    VirtualProtect(dst, len, old, &old);
    return true;
}

// ===========================================================================
// 7. the stub, byte for byte
// ===========================================================================
// Stack walk, exactly (E = ESP at the site, B = the block base pushfd+pushad
// leave behind, B = E-36):
//
//   off  0  pushfd            ESP = E-4
//   off  1  pushad            ESP = B
//   off  2  push ebp          ESP = B-4   <- the FIRST push: cdecl parameter 2
//   off  3  push [esp+8]      ESP = B-8   <- the LAST push:  cdecl parameter 1
//                                        ([esp+8] with ESP = B-4 is B+4 = the saved ESI)
//   off 12  call eax          arguments at B-8/B-4, return address at B-12
//   off 14  add esp, 8        ESP = B
//   off 17  mov [esp+0x1C],eax  the saved-EAX slot, block+0x1C
//   off 21  popad             ESP = E-4, EAX = the verdict
//   off 22  lea esp, [esp+4]  ESP = E   (the flags are left exactly as popad left them)
//   off 26+ decide, and leave through 0x00448761 or 0x00448753 with ESP = E,
//           i.e. the stack the engine's continuation expects.
unsigned BuildStub(unsigned char* out, unsigned stubVa) {
    unsigned n = 0;
    out[n++] = 0x9C;                                    //  0 pushfd
    out[n++] = 0x60;                                    //  1 pushad
    out[n++] = 0x55;                                    //  2 push ebp  (the gate's frame pointer)
    out[n++] = 0xFF; out[n++] = 0x74; out[n++] = 0x24;
    out[n++] = (unsigned char)kStubSavedEsiDisp;        //  3 push [esp+0x08] = the saved ESI
    out[n++] = 0xB8;                                    //  7 mov eax, <handler adapter>
    *(unsigned*)(out + n) = (unsigned)(ULONG_PTR)&GcGateHandlerAbi;
    n += 4;
    out[n++] = 0xFF; out[n++] = 0xD0;                   // 12 call eax
    out[n++] = 0x83; out[n++] = 0xC4; out[n++] = 0x08;  // 14 add esp, 8  (two cdecl arguments)
    out[n++] = 0x89; out[n++] = 0x44; out[n++] = 0x24;
    out[n++] = (unsigned char)kStubParkedVerdictDisp;   // 17 mov [esp+0x1C], eax
    out[n++] = 0x61;                                    // 21 popad  (EAX := the verdict)
    out[n++] = 0x8D; out[n++] = 0x64; out[n++] = 0x24; out[n++] = 0x04;  // 22 lea esp, [esp+4]
    out[n++] = 0x85; out[n++] = 0xC0;                   // 26 test eax, eax
    out[n++] = 0x75; out[n++] = 0x0F;                   // 28 jnz .forced (offset 45)
    // the stolen comparison, reproduced: it reads the same dword the engine's own
    // `cmp` reads and leaves the flags vanilla would have left here ...
    out[n++] = 0x83; out[n++] = 0x7D; out[n++] = (unsigned char)(0 - (int)kFrameCountOffset);
    out[n++] = 0x01;                                    // 30 cmp dword ptr [ebp-0x1C], 1
    out[n++] = 0x0F; out[n++] = 0x87;                   // 34 ja <taken>
    { int rel = (int)(kBranchTakenVa - (stubVa + n + 4)); *(int*)(out + n) = rel; n += 4; }
    out[n++] = 0xE9;                                    // 40 jmp <fall-through>
    { int rel = (int)(kFallThroughVa - (stubVa + n + 4)); *(int*)(out + n) = rel; n += 4; }
    // the forced path: the same comparison again, for its FLAGS only, so that
    // 0x00448761 is entered with exactly the flags vanilla's own comparison left
    // there (the `ja` does not write flags, and neither does a jmp).
    out[n++] = 0x83; out[n++] = 0x7D; out[n++] = (unsigned char)(0 - (int)kFrameCountOffset);
    out[n++] = 0x01;                                    // 45 cmp dword ptr [ebp-0x1C], 1
    out[n++] = 0xE9;                                    // 49 jmp <taken>
    { int rel = (int)(kBranchTakenVa - (stubVa + n + 4)); *(int*)(out + n) = rel; n += 4; }
    return n;
}

// A rel32 field of the emitted stub, decoded back: does the field at
// `fieldOff` (whose instruction ends at fieldOff+4) land exactly on `want`?
// The arithmetic is 32-bit and therefore wraps, which is what makes an
// allocation on the far side of the address space work instead of being
// rejected by a range test.
bool Rel32LandsOn(const unsigned char* stub, unsigned fieldOff, unsigned stubVa, unsigned want) {
    unsigned jmpRel = 0;
    for (unsigned k = 0; k < 4; ++k) jmpRel |= (unsigned)stub[fieldOff + k] << (8 * k);
    return (unsigned)(stubVa + fieldOff + 4 + jmpRel) == want;
}

// ---- the LATCH stub: the barrier hook's skeleton (27 bytes) -----------------
//   0  9C            pushfd
//   1  60            pushad
//   2  89 E1         mov  ecx, esp
//   4  51            push ecx            <- the handler's one cdecl argument
//   5  B8 <handler>  mov  eax, <handler>
//  10  FF D0         call eax
//  12  83 C4 04      add  esp, 4
//  15  61            popad
//  16  9D            popfd
//  17  <5 stolen>    movzx eax, byte ptr [esp+4]   (replayed verbatim)
//  22  E9 <rel32>    jmp 0x004798A6
// The gate stub above needs none of this: its handler takes the frame in EBP. This one
// hands the FRAME BASE over, which is the only way the handler can read the engine's
// own [esp+4] (the visibility) and ECX (the form object).
unsigned BuildLatchStub(unsigned char* out, unsigned stubVa) {
    unsigned n = 0;
    out[n++] = 0x9C;
    out[n++] = 0x60;
    out[n++] = 0x89; out[n++] = 0xE1;
    out[n++] = 0x51;
    out[n++] = 0xB8;
    *(unsigned*)(out + n) = (unsigned)(ULONG_PTR)&GcLatchHandler; n += 4;
    out[n++] = 0xFF; out[n++] = 0xD0;
    out[n++] = 0x83; out[n++] = 0xC4; out[n++] = 0x04;
    out[n++] = 0x61;
    out[n++] = 0x9D;
    for (unsigned i = 0; i < kLatchSteal; ++i) out[n++] = kLatchBytes[i];
    out[n++] = 0xE9;
    { const int rel = (int)(kLatchResumeVa - (stubVa + n + 4)); *(int*)(out + n) = rel; n += 4; }
    return n;
}

bool LatchStubFieldsConsistent(const unsigned char* stub, unsigned stubVa, unsigned len) {
    if (!stub || len != kLatchStubLength) return false;
    unsigned i = 0;
    if (stub[i++] != 0x9C) return false;
    if (stub[i++] != 0x60) return false;
    if (stub[i++] != 0x89 || stub[i++] != 0xE1) return false;
    if (stub[i++] != 0x51) return false;
    if (stub[i++] != 0xB8) return false;
    unsigned handler = 0;
    for (unsigned k = 0; k < 4; ++k) handler |= (unsigned)stub[i + k] << (8 * k);
    if (handler != (unsigned)(ULONG_PTR)&GcLatchHandler) return false;
    i += 4;
    if (stub[i++] != 0xFF || stub[i++] != 0xD0) return false;
    if (stub[i++] != 0x83 || stub[i++] != 0xC4 || stub[i++] != 0x04) return false;
    if (stub[i++] != 0x61) return false;
    if (stub[i++] != 0x9D) return false;
    for (unsigned k = 0; k < kLatchSteal; ++k) if (stub[i++] != kLatchBytes[k]) return false;
    if (stub[i++] != 0xE9) return false;
    const unsigned field = i; i += kStubRelFieldSize;
    if (i != len) return false;
    if (field != kLatchStubOffJmpField) return false;
    return Rel32LandsOn(stub, field, stubVa, kLatchResumeVa);
}

// The ESP model of the latch stub, walked byte by byte: pushfd 4, pushad 32, `push ecx`
// 4, `call` returns to the same ESP, `add esp,4` takes the argument back off, popad 32,
// popfd 4 - the continuation sees the engine's own ESP and flags, and the handler is
// called with ESP four below its own argument.
int LatchStubReadSelfTest(char* detail, unsigned cap) {
    unsigned char code[64];
    const unsigned stubVa = 0x10000000u;
    const unsigned len = BuildLatchStub(code, stubVa);
    const unsigned entryEsp = 0x00200000u;
    unsigned esp = entryEsp;
    unsigned i = 0;
    int rc = 0;
    if (code[i] != 0x9C) rc = 1; else { esp -= 4; i += 1; }
    if (!rc) { if (code[i] != 0x60) rc = 2; else { esp -= 32; i += 1; } }
    if (!rc) { if (code[i] != 0x89 || code[i + 1] != 0xE1) rc = 3; i += 2; }
    if (!rc) { if (code[i] != 0x51) rc = 4; else { esp -= 4; i += 1; } }
    if (!rc) {
        if (code[i] != 0xB8) rc = 5;
        else {
            unsigned h = 0;
            for (unsigned k = 0; k < 4; ++k) h |= (unsigned)code[i + 1 + k] << (8 * k);
            if (h != (unsigned)(ULONG_PTR)&GcLatchHandler) rc = 6;
            i += 5;
        }
    }
    if (!rc) {
        if (code[i] != 0xFF || code[i + 1] != 0xD0) rc = 7;
        else { if (esp != entryEsp - 40u) rc = 8; i += 2; }
    }
    if (!rc) {
        if (code[i] != 0x83 || code[i + 1] != 0xC4 || code[i + 2] != 0x04) rc = 9;
        else { esp += 4; i += 3; }
    }
    if (!rc) { if (code[i] != 0x61) rc = 10; else { esp += 32; i += 1; } }
    if (!rc) { if (code[i] != 0x9D) rc = 11; else { esp += 4; i += 1; } }
    if (!rc) {
        for (unsigned k = 0; k < kLatchSteal; ++k) if (code[i + k] != kLatchBytes[k]) rc = 12;
        i += kLatchSteal;
    }
    if (!rc) { if (code[i] != 0xE9) rc = 13; i += 5; }
    if (!rc && i != len) rc = 14;
    if (!rc && esp != entryEsp) rc = 15;
    if (!rc && !LatchStubFieldsConsistent(code, stubVa, len)) rc = 16;
    if (!rc && !Rel32LandsOn(code, kLatchStubOffJmpField, stubVa, kLatchResumeVa)) rc = 17;
    if (!rc && LatchStubFieldsConsistent(code, stubVa + 0x1000u, len)) rc = 18;
    if (!rc && LatchStubFieldsConsistent(code, stubVa, len - 1u)) rc = 19;
    if (rc && detail && cap) {
        const char* m = nullptr;
        switch (rc) {
            case 1: m = "latch_stub_pushfd;"; break;
            case 2: m = "latch_stub_pushad;"; break;
            case 3: m = "latch_stub_mov_ecx_esp;"; break;
            case 4: m = "latch_stub_push_ecx;"; break;
            case 5: case 6: m = "latch_stub_handler;"; break;
            case 7: case 8: m = "latch_stub_call_frame;"; break;
            case 9: m = "latch_stub_add_esp;"; break;
            case 10: m = "latch_stub_popad;"; break;
            case 11: m = "latch_stub_popfd;"; break;
            case 12: m = "latch_stub_replay;"; break;
            case 13: case 14: m = "latch_stub_jmp;"; break;
            case 15: m = "latch_stub_not_stack_neutral;"; break;
            default: m = "latch_stub_fields;"; break;
        }
        lstrcpynA(detail, m, cap);
    }
    return rc ? 0 : 1;
}

// Checks the emitted skeleton positionally and decodes all THREE rel32 fields
// back. A byte dump cannot tell a stub that jumps to the gate's success path
// from one that jumps into the middle of its own comparison, so the fields are
// not trusted: they are recomputed from where the stub was placed.
bool StubFieldsConsistent(const unsigned char* stub, unsigned stubVa, unsigned len) {
    if (!stub || len != kStubLength) return false;
    const unsigned char disp = (unsigned char)(0 - (int)kFrameCountOffset);   // 0xE4 = -0x1C
    unsigned i = 0;
    if (stub[i++] != 0x9C) return false;                                       //  0 pushfd
    if (stub[i++] != 0x60) return false;                                       //  1 pushad
    if (stub[i++] != 0x55) return false;                                       //  2 push ebp
    if (stub[i++] != 0xFF || stub[i++] != 0x74 || stub[i++] != 0x24) return false;
    if (stub[i++] != (unsigned char)kStubSavedEsiDisp) return false;           //  3 push [esp+8]
    if (stub[i++] != 0xB8) return false;                                       //  7 mov eax, <adapter>
    unsigned handler = 0;
    for (unsigned k = 0; k < 4; ++k) handler |= (unsigned)stub[i + k] << (8 * k);
    if (handler != (unsigned)(ULONG_PTR)&GcGateHandlerAbi) return false;
    i += 4;
    if (stub[i++] != 0xFF || stub[i++] != 0xD0) return false;                  // 12 call eax
    if (stub[i++] != 0x83 || stub[i++] != 0xC4 || stub[i++] != 0x08) return false;   // 14 add esp,8
    if (stub[i++] != 0x89 || stub[i++] != 0x44 || stub[i++] != 0x24) return false;
    if (stub[i++] != (unsigned char)kStubParkedVerdictDisp) return false;      // 17 mov [esp+0x1C],eax
    if (stub[i++] != 0x61) return false;                                       // 21 popad
    if (stub[i++] != 0x8D || stub[i++] != 0x64 || stub[i++] != 0x24 || stub[i++] != 0x04) return false;  // 22 lea
    if (stub[i++] != 0x85 || stub[i++] != 0xC0) return false;                  // 26 test eax,eax
    if (stub[i++] != 0x75 || stub[i++] != 0x0F) return false;                  // 28 jnz .forced
    if (stub[i++] != 0x83 || stub[i++] != 0x7D || stub[i++] != disp || stub[i++] != 0x01) return false;  // 30 cmp
    if (stub[i++] != 0x0F || stub[i++] != 0x87) return false;                  // 34 ja <taken>
    const unsigned jaField = i; i += kStubRelFieldSize;
    if (stub[i++] != 0xE9) return false;                                       // 40 jmp <fall>
    const unsigned fallField = i; i += kStubRelFieldSize;
    if (stub[i++] != 0x83 || stub[i++] != 0x7D || stub[i++] != disp || stub[i++] != 0x01) return false;  // 45 cmp
    if (stub[i++] != 0xE9) return false;                                       // 49 jmp <taken>
    const unsigned forcedField = i; i += kStubRelFieldSize;
    if (i != len) return false;                                                // nothing else
    if (jaField != kStubOffJaRel32Field || fallField != kStubOffJmpFallField ||
        forcedField != kStubOffJmpForcedField) return false;                   // the field offsets are the contract
    return Rel32LandsOn(stub, jaField, stubVa, kBranchTakenVa) &&
           Rel32LandsOn(stub, fallField, stubVa, kFallThroughVa) &&
           Rel32LandsOn(stub, forcedField, stubVa, kBranchTakenVa);
}

// ===========================================================================
// 8. what the site saw and decided
// ===========================================================================
// Counters for this module's own log. They exist so a run can tell the very
// different reasons for "nothing happened" apart: the site was never reached,
// the arbiter was absent or not in Last Stand mode, the gate's own count was
// already > 1, or the roster was not a one-member party. The caller counters are
// evidence about the CALLER, not about the gate: caller_bad means some module
// (the game-state telemetry's `lobby_arbiter_gate_call` trampoline, for instance) displaced the call
// site and replayed it, which is exactly what a gating return-address check would
// have got wrong.
unsigned g_sites = 0, g_overrides = 0;
unsigned g_mode3 = 0, g_modeNot3 = 0;
unsigned g_membersGt1 = 0, g_membersLe1 = 0;
unsigned g_roster0 = 0, g_roster1 = 0, g_rosterN = 0;
unsigned g_callerOk = 0, g_callerBad = 0;
unsigned g_frameUnreadable = 0;
// The second action (the flag fix-up): how often it ran and how many element flag
// bytes it set, plus one counter per refusal guard so a run can tell the guards
// apart without parsing log text.
unsigned g_flagFixOk = 0, g_flagFixWrote = 0;
unsigned g_flagFixRefuseCount = 0, g_flagFixRefuseChanged = 0, g_flagFixRefuseBegin = 0;
unsigned g_flagFixRefuseSpan = 0, g_flagFixRefuseWritable = 0, g_flagFixRefuseNoFrame = 0;
unsigned g_flagFixCalls = 0;
// The opt-in variant: how many override calls the fix-up was WITHHELD from (the opt-in
// switch above). It is a separate counter precisely so "the fix-up did not run because
// the switch said so" can never be confused with "the fix-up ran and refused" or with
// "the fix-up was never reached": the three are three different numbers.
unsigned g_flagFixWithheld = 0;
// How many times Install() refused to touch anything. The self-test host reads
// this through GcRefusals() to prove the module fails closed off-target.
unsigned g_refusals = 0;

// ===========================================================================
// 8b. the second action: the bounded, transient flag fix-up
// ===========================================================================
// Guard codes, so every refusal names itself in the log AND in a counter.
enum FlagFixCode {
    kFlagFixOk = 0,
    kFlagFixRefuseNoFrame,          // no frame pointer at all
    kFlagFixRefuseCountChanged,     // [frame-0x1C] is no longer the count the verdict used
    kFlagFixRefuseCountRange,       // count < 1 or count > kMaxMembers
    kFlagFixRefuseBeginNull,        // [frame-0x24] is null (the copy does not exist yet)
    kFlagFixRefuseSpanUnreadable,   // the whole span is not one committed readable region
    kFlagFixRefuseSpanUnwritable    // ... or it is readable but not writable
};

// The THIRD outcome, and it is deliberately NOT a refusal: the opt-in switch withheld
// the fix-up, so nothing was attempted, nothing was written and no guard was evaluated.
// Keeping it out of the refusal codes is what makes `flagfix + flagfix_refused` and
// `flagfix + flagfix_refused + flagfix_withheld == overrides` two different statements -
// a run can tell "we withheld on purpose" from "we tried and refused".
const int kFlagFixWithheldCode = -2;

const char* FlagFixCodeName(int code) {
    switch (code) {
    case kFlagFixOk:                    return "ok";
    case kFlagFixRefuseNoFrame:         return "no_frame";
    case kFlagFixRefuseCountChanged:    return "count_changed";
    case kFlagFixRefuseCountRange:      return "count_range";
    case kFlagFixRefuseBeginNull:       return "begin_null";
    case kFlagFixRefuseSpanUnreadable:  return "span_unreadable";
    case kFlagFixRefuseSpanUnwritable:  return "span_unwritable";
    default:                            return "unknown";
    }
}

// Every refusal, guard by guard, so the log can throttle on the total without
// ever hiding which guard fired first.
unsigned FlagFixRefusals() {
    return g_flagFixRefuseNoFrame + g_flagFixRefuseChanged + g_flagFixRefuseCount +
           g_flagFixRefuseBegin + g_flagFixRefuseSpan + g_flagFixRefuseWritable;
}

struct FlagFixReport {
    int code;          // FlagFixCode
    unsigned count;    // the element count the fix-up was asked for
    unsigned begin;    // the copy's begin pointer ([frame-0x24]); 0 when it could not be read
    unsigned wrote;    // how many element flag bytes were set
    unsigned firstWas; // the previous value of the first element's flag byte
};

// The second action, in one place (the handler calls it, and the self-test calls
// it directly so every guard can be driven without a game).
//
// Every guard is evaluated BEFORE the first store, and a refusal leaves the copy
// byte-for-byte untouched. `countUsed` is the count the verdict was computed on:
// the count is re-read from the frame and must still be that value, so the fix-up
// can only ever act on the copy of the call it was decided for.
int FlagFixRun(const unsigned long* frame, unsigned countUsed, FlagFixReport* out) {
    FlagFixReport rep;
    rep.code = kFlagFixOk;
    rep.count = countUsed;
    rep.begin = 0;
    rep.wrote = 0;
    rep.firstWas = 0;

    int code = kFlagFixOk;
    if (!frame) {
        code = kFlagFixRefuseNoFrame;
    } else {
        const unsigned frameVa = (unsigned)(ULONG_PTR)frame;
        unsigned countNow = 0;
        if (!ReadU32(frameVa - kFrameCountOffset, &countNow)) {
            code = kFlagFixRefuseNoFrame;
        } else if (countNow != countUsed) {
            code = kFlagFixRefuseCountChanged;
        } else if (countUsed < 1u || countUsed > kMaxMembers) {
            code = kFlagFixRefuseCountRange;
        } else {
            unsigned begin = 0;
            if (!ReadU32(frameVa - kFrameVectorBeginOffset, &begin) || begin == 0) {
                code = kFlagFixRefuseBeginNull;
            } else {
                rep.begin = begin;
                // ONE check for the WHOLE span, exactly the range the loop will
                // walk: count * stride bytes, from the begin pointer.
                const unsigned span = countUsed * kMemberStride;
                if (!PageCovers(begin, span)) {
                    code = kFlagFixRefuseSpanUnreadable;
                } else if (!PageWritable(begin, span)) {
                    code = kFlagFixRefuseSpanUnwritable;
                } else {
                    for (unsigned i = 0; i < countUsed; ++i) {
                        unsigned char* flag = (unsigned char*)(begin + i * kMemberStride + kMemberFlagOffset);
                        const unsigned char was = *flag;
                        if (i == 0) rep.firstWas = was;
                        *flag = 1;
                        ++rep.wrote;
                    }
                }
            }
        }
    }
    rep.code = code;

    // Counters are maintained here, not in the handler, so the self-test's own
    // direct calls are counted too and each guard's counter can be asserted.
    ++g_flagFixCalls;
    switch (code) {
    case kFlagFixOk:                    ++g_flagFixOk; g_flagFixWrote += rep.wrote; break;
    case kFlagFixRefuseNoFrame:         ++g_flagFixRefuseNoFrame; break;
    case kFlagFixRefuseCountChanged:    ++g_flagFixRefuseChanged; break;
    case kFlagFixRefuseCountRange:      ++g_flagFixRefuseCount; break;
    case kFlagFixRefuseBeginNull:       ++g_flagFixRefuseBegin; break;
    case kFlagFixRefuseSpanUnreadable:  ++g_flagFixRefuseSpan; break;
    case kFlagFixRefuseSpanUnwritable:  ++g_flagFixRefuseWritable; break;
    default: break;
    }
    if (out) *out = rep;
    return code;
}

// ===========================================================================
// 8c. Session-shape guard.
// Allow the local shape only when the gate member count is one and the
// persistent session count is zero; unknown or other shapes refuse.
//
//     proceed  <=>  the gate's own member count == 1
//                   AND the persistent session table's count == 0
//
// Every other case - including a field that cannot be READ - is a refusal by name.
// There is no config key: this is a safety guard, ON by default in any injected
// module, and the operator-facing kill switch remains the barrier switch above.
//
// Both values are required together; unreadable or mismatched state refuses.
//
// WHAT IT DOES ON A REFUSAL: `return 0`, exactly like the barrier - the emitted
// stub then reproduces the engine's own `cmp [ebp-0x1C],1` and `ja`, the gate
// keeps its own byte, and NEITHER action runs (the flag fix-up lives inside the
// `verdict == 1` block below). Nothing is written, no engine function is called,
// and only this guard's own counters move.
enum ShapeCode {
    kShapeOk = 0,
    kShapeGateMemberUnreadable,   // the gate's own member count could not be read
    kShapeGateMemberNotOne,       // ... it was read and is not exactly 1
    kShapeSessionUnreadable,      // the session (or its count word) could not be read
    kShapeSessionNotZero          // ... it was read and is not exactly 0
};

// The names are the log's `guard=` values AND the shared vocabulary of the two
// modules that consult this rule (Scenario's copy uses the same four names).
const char* ShapeCodeName(int code) {
    switch (code) {
    case kShapeOk:                     return "ok";
    case kShapeGateMemberUnreadable:   return "gate_member_unreadable";
    case kShapeGateMemberNotOne:       return "gate_member_not_one";
    case kShapeSessionUnreadable:      return "session_count_unreadable";
    case kShapeSessionNotZero:         return "session_count_not_zero";
    default:                           return "unknown";
    }
}

struct ShapeReport {
    int code;             // ShapeCode
    bool memberKnown;     // the gate's count was read from the frame
    unsigned memberCount; // ... its value (meaningless when !memberKnown)
    unsigned session;     // the session object (the gate's saved ESI)
    bool sessionRead;     // the session table header was read
    unsigned sessionBase; // [session+0x1D8]
    unsigned sessionCount;// [session+0x1E0]
};

// The counters. They are separate from every existing counter on purpose: "the
// shape refused" must never be confused with "the roster refused", "the arbiter
// was not in mode 3", or "the barrier withheld", and the self-test asserts each
// one. `g_shapeHeld` counts the refusals the handler actually returned 0 for.
unsigned g_shapeCalls = 0;
unsigned g_shapeHeld = 0;
unsigned g_shapeGateUnreadable = 0, g_shapeGateNotOne = 0;
unsigned g_shapeSessionUnreadable = 0, g_shapeSessionNotZero = 0;
unsigned g_shapeSessionZero = 0;   // samples on which the session table read a MEASURED 0

// The guard, in one place (the handler calls it, and the self-test calls it
// directly so every direction can be driven without a game). `memberKnown` is the
// handler's own frame-read result: an unreadable frame is `gate_member_unreadable`,
// never an assumed value.
int ShapeGuardForExpected(bool memberKnown, unsigned memberCount, unsigned expectedMembers,
                          unsigned session, ShapeReport* out) {
    ShapeReport rep;
    rep.code = kShapeOk;
    rep.memberKnown = memberKnown;
    rep.memberCount = memberCount;
    rep.session = session;
    rep.sessionRead = false;
    rep.sessionBase = 0;
    rep.sessionCount = 0;

    int code = kShapeOk;
    if (!memberKnown) {
        code = kShapeGateMemberUnreadable;
    } else if (memberCount != expectedMembers) {
        code = kShapeGateMemberNotOne;
    } else if (session == 0u) {
        code = kShapeSessionUnreadable;
    } else {
        unsigned base = 0, count = 0;
        if (!ReadU32(session + kSessionTableBaseOffset, &base) ||
            !ReadU32(session + kSessionTableCountOffset, &count)) {
            code = kShapeSessionUnreadable;
        } else {
            rep.sessionRead = true;
            rep.sessionBase = base;
            rep.sessionCount = count;
            if (count != kShapeSessionCount) code = kShapeSessionNotZero;
        }
    }
    rep.code = code;

    // Counted here, not in the handler, so the self-test's direct calls are
    // counted too and each direction's counter can be asserted.
    ++g_shapeCalls;
    if (code == kShapeOk && rep.sessionRead) ++g_shapeSessionZero;
    switch (code) {
    case kShapeOk:                     break;
    case kShapeGateMemberUnreadable:   ++g_shapeGateUnreadable; break;
    case kShapeGateMemberNotOne:       ++g_shapeGateNotOne; break;
    case kShapeSessionUnreadable:      ++g_shapeSessionUnreadable; break;
    case kShapeSessionNotZero:         ++g_shapeSessionNotZero; break;
    default: break;
    }
    if (out) *out = rep;
    return code;
}

int ShapeGuard(bool memberKnown, unsigned memberCount, unsigned session, ShapeReport* out) {
    return ShapeGuardForExpected(memberKnown, memberCount, kShapeMemberCount, session, out);
}

// The roster read. It is behind a function pointer so the self-test can prove
// the OVERRIDE path deterministically: mapping the party-service global at its
// real address is a matter of luck in a host process (ASLR), and a test that
// depends on the address being free is a test that fails on some builds - it
// did, with detail=5. The pointer is never touched by the game path; only the
// self-tests swap it, for the duration of one call.
unsigned ReadRosterCountFromGlobal() {
    unsigned nm = 0, count = 0;
    if (!ReadU32(kPartyServiceGlobal, &nm) || nm == 0) return 0;
    if (!ReadU32(nm + kPartyServiceOffset + kPartyCountOffset, &count)) return 0;
    return count;
}
unsigned (*g_rosterReader)() = &ReadRosterCountFromGlobal;

extern "C" __declspec(dllexport) int __cdecl GcGateHandler(const unsigned long* frame, unsigned session) {
    const char* productReason = 0;
    LssSessionStateV1 productState = {};
    if (!ProductSessionAllowsWrites(&productReason, &productState)) {
        ++g_productSessionHeld;
        if (g_productSessionHeld <= 8u || (g_productSessionHeld % 2000u) == 0u)
            Log("REFUSED guard=product_session reason=%s (native gate bytes decide; no feature write)",
                productReason ? productReason : "unknown");
        return 0;
    }
    const unsigned expectedMembers =
        (g_productSessionRequired != 0u && productState.global_mode == LSS_MODE_AI &&
         productState.slots[0].kind == LSS_SLOT_HUMAN)
            ? (productState.slots[1].kind == LSS_SLOT_HUMAN ? 3u : 2u)
            : kShapeMemberCount;
    // Every read is guarded, and a read that fails is NOT silently treated as
    // zero: a frame that cannot be read leaves modeOk false, which refuses.
    unsigned memberCount = 0, callerRet = 0, arbiter = 0, mode = 0;
    bool frameOk = (frame != 0);
    if (frameOk) {
        const unsigned frameVa = (unsigned)(ULONG_PTR)frame;
        frameOk = ReadU32(frameVa - kFrameCountOffset, &memberCount) &&
                  ReadU32(frameVa + kFrameCallerRetOffset, &callerRet);
        if (!frameOk) ++g_frameUnreadable;
        // The arbiter is the caller's saved ESI in the gate frame, pushed before ESI
        // is overwritten. A null or unreadable arbiter refuses the decision.
        if (ReadU32(frameVa - kFrameArbiterOffset, &arbiter) && arbiter != 0) {
            unsigned raw = 0;
            if (ReadU32(arbiter + kArbiterModeOffset, &raw)) mode = raw;
        }
    } else {
        ++g_frameUnreadable;
    }
    unsigned count = g_rosterReader();
    const bool modeOk = frameOk && arbiter != 0 && mode == kLastStandMode;

    ++g_sites;
    if (mode == kLastStandMode) ++g_mode3; else ++g_modeNot3;
    if (memberCount > 1u) ++g_membersGt1; else ++g_membersLe1;
    if (count == 0) ++g_roster0;
    else if (count == 1) ++g_roster1;
    else ++g_rosterN;
    // The return address is bucketed for the log only - it is what tells an
    // instrumented run (an game-state telemetry trampoline replayed the call) from a vanilla
    // one (0x004491A2). It is never part of the decision.
    if (callerRet == kCallerReturnVa) ++g_callerOk; else ++g_callerBad;

    int verdict = DecideJaTakenForMode(memberCount, modeOk, count, expectedMembers);

    // ---- THE SESSION-SHAPE GUARD (section 8c; safety, ON by default) --------
    // ONE allow-list of the measured LOCAL readings, evaluated before the decision
    // is used and before the barrier: unless the gate's own member count is exactly
    // 1 AND the persistent session table's count is exactly 0, this module performs
    // NEITHER action. The return value 0 is not a new decision - it is "no
    // override", so the stub reproduces the engine's own comparison and branch. A
    // refused call writes nothing, calls no engine function, and moves only this
    // guard's own counters; the log line names the direction (bounded exactly like
    // the barrier's: the first 20 and every 2000th).
    {
        ShapeReport shape;
        const int shapeCode = ShapeGuardForExpected(frameOk, memberCount, expectedMembers, session, &shape);
        if (shapeCode != kShapeOk) {
            ++g_shapeHeld;
            if (g_shapeHeld <= 20u || (g_shapeHeld % 2000u) == 0u) {
                Log("REFUSED guard=%s call=%u member_known=%u members=%u session=0x%08X "
                    "session_read=%u session_count=%u session_base=0x%08X "
                    "would_have_verdict=%d (BOTH actions withheld: no count override and no "
                    "flag fix-up - the gate keeps the engine's own bytes and falls through "
                    "to 0x%08X)",
                    ShapeCodeName(shapeCode), g_sites, frameOk ? 1u : 0u, memberCount, session,
                    shape.sessionRead ? 1u : 0u, shape.sessionCount, shape.sessionBase,
                    verdict, kFallThroughVa);
            }
            return 0;
        }
    }

    // ---- THE LOBBY BARRIER (opt-in, second switch) -----------------------
    // ONE test on ONE switch, before the decision is used: while the lobby is not the
    // engine's current screen, this module performs NEITHER of its two actions. The
    // return value 0 is not a new decision - it is "no override", so the emitted stub
    // reproduces the engine's own `cmp [ebp-0x1C],1` and `ja`, and a call whose count
    // really is > 1 still takes the engine's own branch. The flag fix-up is inside the
    // `verdict == 1` block below and therefore cannot run either. `g_barrierWithhold`
    // is read from the file ONCE at install; nothing here touches the disk.
    if (g_barrierWithhold == 1u && !g_lobbied) {
        ++g_barrierHeld;
        if (g_barrierHeld <= 20u || (g_barrierHeld % 2000u) == 0u) {
            Log("REFUSED guard=barrier_held call=%u would_have_verdict=%d members=%u mode=%u "
                "roster=%u latch_calls=%u seen_false=%u hold=%u (BOTH actions withheld: no count "
                "override and no flag fix-up - the gate keeps the engine's own bytes and falls "
                "through to 0x%08X)", g_sites, verdict, memberCount, mode, count, g_latchCalls,
                g_latchFalse, g_barrierHeld, kFallThroughVa);
        }
        return 0;
    }

    if (verdict == 1) {
        ++g_overrides;
        // ---- THE OPT-IN WITHHOLDING (the opt-in variant) -------------------------
        // ONE test on ONE switch, and the DECISION above is untouched: the count
        // override still fires and the branch is still forced by the stub. Only the
        // second action is skipped - the gate's own per-call copy keeps the flag byte
        // the engine built, so the gate's loop refuses at 0x004487C9 exactly as it
        // does without this module. `g_flagFixEnable` is read from the file ONCE at
        // install; nothing here touches the disk. The action is decided BEFORE the
        // throttle below, so the log can never change what this module does.
        FlagFixReport ff;
        int ffCode = kFlagFixWithheldCode;          // < 0: not run, on purpose
        unsigned withheldBegin = 0;
        if (g_flagFixEnable == 0u) {
            ++g_flagFixWithheld;
            if (frame) ReadU32((unsigned)(ULONG_PTR)frame - kFrameVectorBeginOffset, &withheldBegin);
        } else {
            // ---- the second action: the transient per-member flag fix-up ---------
            // ONLY on this path (see the header): the guard is the verdict itself, not
            // a second copy of the predicate, so a call that does not override cannot
            // reach the store at all. Every guard refusal writes nothing and is logged
            // by name, so "the copy was not there yet" is never confused with "we wrote".
            ffCode = FlagFixRun(frame, memberCount, &ff);
        }
        // The action's line is paired with its OVERRIDE line: ONE throttle, the same
        // `call=%u`, printed immediately after it - so FLAGFIX, FLAGFIX_REFUSE or
        // FLAGFIX_WITHHELD can never appear for a call whose override was not logged
        // (or did not happen).
        if (g_overrides <= 20) {
            Log("OVERRIDE call=%u members=%u callerRet=0x%08X arbiter=0x%08X mode=%u roster=%u "
                "session=0x%08X -> ja taken",
                g_sites, memberCount, callerRet, arbiter, mode, count, session);
            if (ffCode == kFlagFixWithheldCode) {
                Log("FLAGFIX_WITHHELD call=%u count=%u begin=0x%08X enable=0 src=%s (only the "
                    "count override ran: the gate keeps the flag byte the engine built)",
                    g_sites, memberCount, withheldBegin, g_flagFixEnableSrc);
            } else if (ffCode == kFlagFixOk) {
                Log("FLAGFIX call=%u count=%u begin=0x%08X wrote=%u first_was=%u",
                    g_sites, ff.count, ff.begin, ff.wrote, ff.firstWas);
            } else {
                Log("FLAGFIX_REFUSE call=%u guard=%s count=%u begin=0x%08X",
                    g_sites, FlagFixCodeName(ffCode), ff.count, ff.begin);
            }
        }
    } else if (g_sites <= 5 || (g_sites % 5000u) == 0u) {
        Log("DECIDE call=%u members=%u callerRet=0x%08X arbiter=0x%08X mode=%u roster=%u "
            "session=0x%08X verdict=%d",
            g_sites, memberCount, callerRet, arbiter, mode, count, session, verdict);
    }
    return verdict;
}

// On unload, report decision, frame-read, caller, and flag-fix counters.
void LogSummary() {
    if (!g_sites && !g_installed) return;
    Log("SUMMARY sites=%u overrides=%u mode3=%u mode_not3=%u members_gt1=%u members_le1=%u "
        "roster0=%u roster1=%u roster_ge2=%u caller_ok=%u caller_bad=%u frame_unreadable=%u "
        "flagfix=%u flagfix_wrote=%u flagfix_refused=%u flagfix_withheld=%u "
        "flagfix_enable=%u installed=%u withhold=%u lobbied=%u latch_calls=%u seen_false=%u "
        "odd_this=%u unreadable=%u barrier_held=%u",
        g_sites, g_overrides, g_mode3, g_modeNot3, g_membersGt1, g_membersLe1,
        g_roster0, g_roster1, g_rosterN, g_callerOk, g_callerBad, g_frameUnreadable,
        g_flagFixOk, g_flagFixWrote, FlagFixRefusals(), g_flagFixWithheld,
        g_flagFixEnable, g_installed ? 1u : 0u, g_barrierWithhold, g_lobbied ? 1u : 0u,
        g_latchCalls, g_latchFalse, g_latchOddThis, g_latchUnreadable, g_barrierHeld);
    // The flag-fix refusals, one field per guard, so "the copy was not there yet"
    // (begin_null), "the count moved under us" (count_changed) and "the span is not
    // writable" (span_unwritable) are never collapsed into one number.
    Log("FLAGFIX_GUARDS calls=%u count_range=%u count_changed=%u begin_null=%u "
        "span_unreadable=%u span_unwritable=%u no_frame=%u",
        g_flagFixCalls, g_flagFixRefuseCount, g_flagFixRefuseChanged, g_flagFixRefuseBegin,
        g_flagFixRefuseSpan, g_flagFixRefuseWritable, g_flagFixRefuseNoFrame);
    // The session-shape guard (section 8c): its own counters, one field per refusal
    // direction, so "the gate's count was not 1" is never collapsed into "the session
    // table was not empty" or into an unreadable field. `session_zero` counts the
    // calls whose BOTH readings were the measured local ones.
    Log("SHAPE_GUARDS calls=%u held=%u gate_member_unreadable=%u gate_member_not_one=%u "
        "session_count_unreadable=%u session_count_not_zero=%u session_zero=%u",
        g_shapeCalls, g_shapeHeld, g_shapeGateUnreadable, g_shapeGateNotOne,
        g_shapeSessionUnreadable, g_shapeSessionNotZero, g_shapeSessionZero);
}

void Uninstall();
bool InstallLatchHook();

bool Install() {
    LogInit();
    // The opt-in withholding switch, read ONCE here - before the identity checks and
    // before the site is patched, so the hook path never touches the disk and the log
    // says which of the two actions this process is about to take either way.
    LoadFlagFixConfig();
    LogFlagFixConfig();
    // The barrier switch, read in the same place and for the same reason.
    LoadBarrierConfig();
    LogBarrierConfig();
    LoadProductSessionConfig();
    Log("PRODUCT_SESSION required=%u src=%s (required product writes need a FROZEN local V1 snapshot)",
        g_productSessionRequired, g_productSessionSource ? g_productSessionSource : "unknown");
    if (!IdentityOk()) {
        ++g_refusals;
        Log("ABORT identity mismatch: moduleBase=0x%08X (want 0x%08X) machine=0x%04X "
            "(want 0x014C) TimeDateStamp=0x%08X (want 0x%08X) SizeOfImage=0x%08X (want 0x%08X)",
            g_seenBase, kImageBase, g_seenMachine, g_seenTimeStamp, kTimeDateStamp,
            g_seenSizeOfImage, kSizeOfImage);
        return false;
    }
    if (!SiteBytesMatch()) {
        ++g_refusals;
        // Print exactly what this process holds, so "something rewrote the bytes
        // at runtime" cannot be confused with "the module read the wrong address".
        char got[kSiteSteal * 3 + 1], cmp[sizeof(kCompareBytes) * 3 + 1];
        char br[sizeof(kBranchBytes) * 3 + 1], win[17 * 3 + 1];
        HexLine(kSiteVa, kSiteSteal, got, sizeof(got));
        HexLine(kCompareVa, sizeof(kCompareBytes), cmp, sizeof(cmp));
        HexLine(kBranchVa, sizeof(kBranchBytes), br, sizeof(br));
        HexLine(kSiteVa & ~0x0Fu, 16u, win, sizeof(win));
        Log("ABORT site bytes differ: base=0x%08X site=0x%08X read=[%s] want=[83 7D E4 01 77 0E]",
            g_seenBase, kSiteVa, got);
        Log("ABORT site detail: cmp@0x%08X read=[%s] want=[83 7D E4 01] ja@0x%08X read=[%s] want=[77 0E]",
            kCompareVa, cmp, kBranchVa, br);
        Log("ABORT page detail: 16 bytes at 0x%08X = [%s]", kSiteVa & ~0x0Fu, win);
        return false;
    }
    if (!ExitsIntact()) {
        ++g_refusals;
        char tk[sizeof(kBranchTakenBytes) * 3 + 1], ft[sizeof(kFallThroughBytes) * 3 + 1];
        HexLine(kBranchTakenVa, sizeof(kBranchTakenBytes), tk, sizeof(tk));
        HexLine(kFallThroughVa, sizeof(kFallThroughBytes), ft, sizeof(ft));
        Log("ABORT exits changed: taken@0x%08X read=[%s] want=[8D 85 BC FE FF FF] "
            "fallthrough@0x%08X read=[%s] want=[83 4D FC FF]",
            kBranchTakenVa, tk, kFallThroughVa, ft);
        return false;
    }
    for (unsigned i = 0; i < kSiteSteal; ++i) g_saved[i] = g_site[i];

    unsigned char* stub = (unsigned char*)AllocNear(kSiteVa, 0x100);
    if (!stub) { ++g_refusals; Log("ABORT could not allocate a stub near the site"); return false; }
    unsigned stubVa = (unsigned)(ULONG_PTR)stub;
    unsigned len = BuildStub(stub, stubVa);
    if (!StubFieldsConsistent(stub, stubVa, len)) {
        VirtualFree(stub, 0, MEM_RELEASE);
        ++g_refusals;
        Log("ABORT stub rel32 fields do not resolve (stub=0x%08X site=0x%08X len=%u)",
            stubVa, kSiteVa, len);
        return false;
    }

    // `jmp stub` over the whole six-byte window. The sixth byte is unreachable
    // padding: control never returns to it, and it exists only because the patch
    // must cover the entire stolen window (whose last two bytes are the `ja` the
    // stub makes for itself).
    unsigned char patch[kSiteSteal];
    patch[0] = 0xE9;
    *(int*)(patch + 1) = (int)((unsigned)(ULONG_PTR)stub - (kSiteVa + 5));
    patch[5] = 0x90;                                     // nop (never executed)
#if defined(LSS_UNIFIED_RUNTIME)
    // Keep executable custody on an ambiguous patch or readback failure.
    g_stub = stub;
    g_installed = true;
#endif
    if (!WriteCode((void*)kSiteVa, patch, kSiteSteal)) {
        ++g_refusals;
        Log("ABORT could not patch the site");
        return false;
    }

    unsigned char back[kSiteSteal];
    for (unsigned i = 0; i < kSiteSteal; ++i) back[i] = g_site[i];
    for (unsigned i = 0; i < kSiteSteal; ++i) {
        if (back[i] != patch[i]) {
            WriteCode((void*)kSiteVa, g_saved, kSiteSteal);
            ++g_refusals;
            Log("ABORT read-back verification failed");
            return false;
        }
    }

    g_stub = stub;
    g_installed = true;
    Log("INSTALLED site=0x%08X steal=%u stub=0x%08X len=%u condition=arbiter_mode3+roster1+members<=1 "
        "flagfix_enable=%u",
        kSiteVa, kSiteSteal, (unsigned)(ULONG_PTR)stub, len, g_flagFixEnable);

    // The barrier hook, only when the operator asked for it. All-or-nothing: a switch
    // that is ON with no working latch would withhold both actions forever with nothing
    // able to open them, so a failed latch install undoes the gate patch instead.
    if (g_barrierWithhold == 1u) {
        if (!InstallLatchHook()) {
            WriteCode((void*)kSiteVa, g_saved, kSiteSteal);
            VirtualFree(stub, 0, MEM_RELEASE);
            g_stub = 0;
            g_installed = false;
            ++g_refusals;
            Log("ABORT barrier_hook_failed: the switch says withhold=1 but the latch could not be "
                "installed at 0x%08X - the gate site was restored and this module is NOT installed "
                "(nothing may run half-barriered)", kLatchSiteVa);
            return false;
        }
    }
    return true;
}

// The latch hook: bytes verified BEFORE anything is written, stub built and
// self-checked, patch read back, and a failure restores nothing it did not write.
bool InstallLatchHook() {
    if (!BytesMatch(kLatchSiteVa, kLatchBytes, kLatchSteal)) {
        char got[kLatchSteal * 3 + 1], win[17 * 3 + 1];
        HexLine(kLatchSiteVa, kLatchSteal, got, sizeof(got));
        HexLine(kLatchSiteVa & ~0x0Fu, 16u, win, sizeof(win));
        Log("ABORT latch site bytes differ: base=0x%08X site=0x%08X read=[%s] "
            "want=[0F B6 44 24 04]", g_seenBase, kLatchSiteVa, got);
        Log("ABORT latch page detail: 16 bytes at 0x%08X = [%s]", kLatchSiteVa & ~0x0Fu, win);
        return false;
    }
    for (unsigned i = 0; i < kLatchSteal; ++i)
        g_latchSaved[i] = ((const unsigned char*)kLatchSiteVa)[i];

    unsigned char* stub = (unsigned char*)AllocNear(kLatchSiteVa, 0x100);
    if (!stub) { Log("ABORT could not allocate a latch stub near 0x%08X", kLatchSiteVa); return false; }
    const unsigned stubVa = (unsigned)(ULONG_PTR)stub;
    const unsigned len = BuildLatchStub(stub, stubVa);
    if (!LatchStubFieldsConsistent(stub, stubVa, len)) {
        VirtualFree(stub, 0, MEM_RELEASE);
        Log("ABORT latch stub does not verify (stub=0x%08X site=0x%08X len=%u)",
            stubVa, kLatchSiteVa, len);
        return false;
    }
    unsigned char patch[kLatchSteal];
    patch[0] = 0xE9;
    *(int*)(patch + 1) = (int)(stubVa - (kLatchSiteVa + 5u));
    if (!WriteCode((void*)kLatchSiteVa, patch, kLatchSteal)) {
        VirtualFree(stub, 0, MEM_RELEASE);
        Log("ABORT could not patch the latch site 0x%08X", kLatchSiteVa);
        return false;
    }
    unsigned char back[kLatchSteal];
    for (unsigned i = 0; i < kLatchSteal; ++i) back[i] = ((const unsigned char*)kLatchSiteVa)[i];
    for (unsigned i = 0; i < kLatchSteal; ++i) {
        if (back[i] != patch[i]) {
            WriteCode((void*)kLatchSiteVa, g_latchSaved, kLatchSteal);
            VirtualFree(stub, 0, MEM_RELEASE);
            Log("ABORT latch read-back verification failed; the site was restored");
            return false;
        }
    }
    g_latchStub = stub;
    g_latchInstalled = true;
    Log("INSTALLED_LATCH site=0x%08X steal=%u resume=0x%08X stub=0x%08X len=%u handler=0x%08X "
        "class=LastStandMatchMakingForm vtbl=0x%08X (both actions are withheld until the engine "
        "reports visible=1)", kLatchSiteVa, kLatchSteal, kLatchResumeVa, stubVa, len,
        (unsigned)(ULONG_PTR)&GcLatchHandler, kLatchClassVtable);
    return true;
}

void Uninstall() {
    if (!g_installed && !g_latchInstalled) { LogSummary(); return; }
    LogSummary();
    if (g_latchInstalled) {
        const bool back = WriteCode((void*)kLatchSiteVa, g_latchSaved, kLatchSteal);
        for (unsigned i = 0; i < kLatchSteal; ++i) g_latchSaved[i] = 0;
        if (g_latchStub) VirtualFree(g_latchStub, 0, MEM_RELEASE);
        g_latchStub = 0;
        g_latchInstalled = false;
        Log("UNINSTALLED_LATCH original bytes restored at 0x%08X exact=%u", kLatchSiteVa,
            back ? 1u : 0u);
    }
    if (!g_installed) return;
    WriteCode((void*)kSiteVa, g_saved, kSiteSteal);
    if (g_stub) VirtualFree(g_stub, 0, MEM_RELEASE);
    g_stub = 0;
    g_installed = false;
    Log("UNINSTALLED original bytes restored");
}

// ===========================================================================
// 9. Model ESP against the emitted stub bytes to verify each operand resolves
// to its actual saved register or argument slot.
//
// The self-test executes the emitted stub using the architectural pushad layout.
//
// Returns 0 when every read names the right slot, or a detail code naming the
// first mismatch.
int StubReadSelfTest(char* detail, unsigned cap) {
    unsigned char code[128];
    const unsigned stubVa = 0x10000000u;      // any address: only the rel32 fields bend to it
    const unsigned len = BuildStub(code, stubVa);
    detail[0] = '\0';

    // The ESP model. The stub is entered at the site with the engine's stack: ESP = E.
    const unsigned entryEsp = 0x00200000u;
    const unsigned blockBase = entryEsp - 4u - 32u;   // pushfd (4) + pushad (32)

    // 1. the skeleton, positionally: a stub whose shape changed must not be walked as if
    //    it had not (a wrong offset here is reported as itself, not as a slot mismatch).
    struct Skeleton { unsigned off; unsigned char bytes[4]; unsigned n; };
    const Skeleton skeleton[] = {
        { 0,                          { 0x9C, 0x00, 0x00, 0x00 }, 1 },   // pushfd
        { 1,                          { 0x60, 0x00, 0x00, 0x00 }, 1 },   // pushad
        { 2,                          { 0x55, 0x00, 0x00, 0x00 }, 1 },   // push ebp
        { kStubOffSavedEsi,           { 0xFF, 0x74, 0x24, (unsigned char)kStubSavedEsiDisp }, 4 },
        { 7,                          { 0xB8, 0x00, 0x00, 0x00 }, 1 },   // mov eax, <adapter>
        { 12,                         { 0xFF, 0xD0, 0x00, 0x00 }, 2 },   // call eax
        { 14,                         { 0x83, 0xC4, 0x08, 0x00 }, 3 },   // add esp, 8
        { kStubOffParkVerdict,        { 0x89, 0x44, 0x24, (unsigned char)kStubParkedVerdictDisp }, 4 },
        { 21,                         { 0x61, 0x00, 0x00, 0x00 }, 1 },   // popad
        { 22,                         { 0x8D, 0x64, 0x24, 0x04 }, 4 },   // lea esp, [esp+4]
        { 26,                         { 0x85, 0xC0, 0x00, 0x00 }, 2 },   // test eax, eax
        { kStubOffJnzForced,          { 0x75, 0x0F, 0x00, 0x00 }, 2 },   // jnz .forced
        { kStubOffCmpMain,            { 0x83, 0x7D, 0xE4, 0x01 }, 4 },   // cmp [ebp-0x1C], 1
        { kStubOffJaRel32,            { 0x0F, 0x87, 0x00, 0x00 }, 2 },   // ja rel32
        { kStubOffJmpFallThrough,     { 0xE9, 0x00, 0x00, 0x00 }, 1 },   // jmp rel32
        { kStubOffCmpForced,          { 0x83, 0x7D, 0xE4, 0x01 }, 4 },   // cmp [ebp-0x1C], 1
        { kStubOffJmpForced,          { 0xE9, 0x00, 0x00, 0x00 }, 1 },   // jmp rel32
    };
    for (unsigned s = 0; s < sizeof(skeleton) / sizeof(skeleton[0]); ++s) {
        for (unsigned b = 0; b < skeleton[s].n; ++b) {
            unsigned off = skeleton[s].off + b;
            if (off >= len || code[off] != skeleton[s].bytes[b]) {
                char t[96];
                wsprintfA(t, "stub_skeleton_wrong[@%u want %02X read %02X]",
                          off, (unsigned)skeleton[s].bytes[b],
                          off < len ? (unsigned)code[off] : 0xFFFFu);
                for (unsigned i = 0; t[i] && i + 1 < cap; ++i) detail[i] = t[i], detail[i + 1] = '\0';
                return 1;
            }
        }
    }

    // 2. the SECOND argument push (the last one) reads the saved ESI out of the
    //    block. At that byte ESP is one push below the block (the first push was
    //    `push ebp`), so the operand must land on block+kIdxEsi*4 - and the value
    //    there is the session the handler is given as cdecl parameter 1.
    {
        const unsigned espAtRead = blockBase - 4u;             // after `push ebp`
        const unsigned disp = code[kStubOffSavedEsi + 3];
        const unsigned target = espAtRead + disp;
        const unsigned want = blockBase + kIdxEsi * 4u;
        if (target != want) {
            char t[96];
            wsprintfA(t, "stub_session_read_wrong[esp+%02X -> base+%02X want base+%02X]",
                      (unsigned)disp, target - blockBase, want - blockBase);
            for (unsigned i = 0; t[i] && i + 1 < cap; ++i) detail[i] = t[i], detail[i + 1] = '\0';
            return 2;
        }
    }

    // 3. the parked verdict: after `add esp, 8` ESP is the block base, so
    //    [esp+disp] must name the saved EAX slot - the slot `popad` restores EAX
    //    from, which is how the verdict reaches the continuation.
    {
        const unsigned espAtStore = blockBase;                 // after `add esp, 8`
        const unsigned disp = code[kStubOffParkVerdict + 3];
        const unsigned target = espAtStore + disp;
        const unsigned want = blockBase + kIdxEax * 4u;
        if (target != want) {
            char t[96];
            wsprintfA(t, "stub_verdict_park_wrong[esp+%02X -> base+%02X want base+%02X]",
                      (unsigned)disp, target - blockBase, want - blockBase);
            for (unsigned i = 0; t[i] && i + 1 < cap; ++i) detail[i] = t[i], detail[i + 1] = '\0';
            return 3;
        }
    }

    // 4. stack neutrality at the exit: popad leaves ESP at block+32 = E-4 and the
    //    `lea` adds 4 without touching the flags, so the continuation sees the
    //    engine's own ESP - and the comparison's ZF is still the one `test eax,eax`
    //    replaced it with... which is exactly why the forced path re-runs the
    //    comparison before it leaves.
    {
        const unsigned espAfterPopad = blockBase + 32u;
        if (espAfterPopad != entryEsp - 4u) {
            char t[96];
            wsprintfA(t, "stub_popad_esp_wrong[%08X want %08X]", espAfterPopad, entryEsp - 4u);
            for (unsigned i = 0; t[i] && i + 1 < cap; ++i) detail[i] = t[i], detail[i + 1] = '\0';
            return 4;
        }
        if (code[22] != 0x8D || code[23] != 0x64 || code[24] != 0x24 || code[25] != 0x04) {
            char t[96];
            wsprintfA(t, "stub_esp_drop_wrong[%02X %02X %02X %02X]",
                      (unsigned)code[22], (unsigned)code[23], (unsigned)code[24], (unsigned)code[25]);
            for (unsigned i = 0; t[i] && i + 1 < cap; ++i) detail[i] = t[i], detail[i + 1] = '\0';
            return 5;
        }
    }
    return 0;
}

// ===========================================================================
// 10. the frame self-test: every verdict path through the real handler
// ===========================================================================
// Two things can be wrong with the stub's arguments and neither is visible in a
// byte dump: the emitted displacement can name the wrong slot (checked above,
// from the bytes), and the handler can read the wrong field of what it is
// handed. This drives the REAL handler - through the REAL ABI entry the stub
// calls - with a synthetic gate frame, and walks every path of the rule:
//
//   1. one member, live arbiter in mode 3, roster 1        -> OVERRIDE (forced taken)
//   2. the same, but the gate's return address belongs to a
//      TRAMPOLINE (the live 0x2F36001E, not 0x004491A2)    -> still OVERRIDE
//   3. count > 1, live arbiter, roster 1                   -> vanilla taken
//   4. count == 1, live arbiter, roster 0                  -> vanilla fall-through
//   5. count == 1, arbiter readable but mode != 3          -> refuse
//   6. count == 1, arbiter slot null/unreadable            -> refuse
//   7. count == 1, live arbiter, roster 1, REAL reader     -> refuse (host process)
//
// Cover both direct and trampoline return addresses; neither changes admission.
// The handler must not write into the supplied frame.
struct FrameBlock { unsigned char b[0x200]; };

void BuildTestFrame(FrameBlock* f, unsigned count, unsigned callerRet, unsigned arbiterVa,
                    unsigned beginVa) {
    for (unsigned i = 0; i < sizeof(f->b); ++i) f->b[i] = 0xCD;   // a byte the handler must not write
    *(unsigned*)(f->b + 0x000) = arbiterVa;                       // [frame-0x14C]
    *(unsigned*)(f->b + 0x128) = beginVa;                         // [frame-0x24]  the copy's begin
    *(unsigned*)(f->b + 0x130) = count;                           // [frame-0x1C]
    *(unsigned*)(f->b + 0x150) = callerRet;                       // [frame+4]
}

unsigned FrameBlockBase(const FrameBlock* f) { return (unsigned)(ULONG_PTR)f->b; }
unsigned FrameBlockFrame(const FrameBlock* f) { return FrameBlockBase(f) + kTestBlockFrameOff; }

// A synthetic arbiter object. Only its [+0x54] is read.
void BuildTestArbiter(FrameBlock* a, unsigned mode) {
    for (unsigned i = 0; i < sizeof(a->b); ++i) a->b[i] = 0;
    *(unsigned*)(a->b + kArbiterModeOffset) = mode;
}

// Fake roster readers: "the party service holds exactly one member" and "the
// party service holds nobody". They replace the real global read for the
// duration of one handler call, so every path is exercised on every build
// instead of only when a fixed address happens to be free.
unsigned __cdecl FakeRosterOne()  { return 1u; }
unsigned __cdecl FakeRosterZero() { return 0u; }

// ---------------------------------------------------------------------------
// The synthetic member copy the flag fix-up writes into.
// ---------------------------------------------------------------------------
// kMaxMembers+2 elements of the engine's own 0x158 stride, filled with a pattern
// and with every element's flag byte zeroed, surrounded by canary runs. "Wrote
// exactly the flags of exactly `count` elements and nothing else" is then
// checkable in BOTH directions: the flag bytes must read 1 for exactly the first
// `count` elements, every other flag byte must still read 0, and every single byte
// outside [begin, begin+count*stride) must still hold the pattern.
const unsigned kTestCopyElems = kMaxMembers + 2u;
const unsigned kTestCanary    = 0x40u;
const unsigned char kCopyPattern = 0xA5u;

struct FlagCopyBuf {
    unsigned char before[kTestCanary];
    unsigned char elements[kTestCopyElems * kMemberStride];
    unsigned char after[kTestCanary];
};
FlagCopyBuf g_testCopy;                       // .bss: no stack pressure, shared by the tests
FlagCopyBuf g_testCopyPristine;               // ... and its "nothing written yet" reference image

void BuildTestCopy(FlagCopyBuf* c) {
    unsigned char* p = (unsigned char*)c;
    for (unsigned i = 0; i < sizeof(*c); ++i) p[i] = kCopyPattern;
    for (unsigned i = 0; i < kTestCopyElems; ++i) {
        *(unsigned char*)(c->elements + i * kMemberStride + kMemberFlagOffset) = 0;
    }
    // The reference image: a freshly built copy has every flag byte at 0, which is
    // NOT the pattern, so "touched" must be measured against this state and not
    // against the fill byte - otherwise every zeroed flag would count as a write.
    g_testCopyPristine = *c;
}
unsigned CopyBase(const FlagCopyBuf* c) { return (unsigned)(ULONG_PTR)c->elements; }
unsigned CopyElem(const FlagCopyBuf* c, unsigned i) { return CopyBase(c) + i * kMemberStride; }
unsigned char CopyFlag(const FlagCopyBuf* c, unsigned i) {
    return *(const unsigned char*)(c->elements + i * kMemberStride + kMemberFlagOffset);
}
// How many bytes differ from the freshly built copy - canaries included.
unsigned CopyTouched(const FlagCopyBuf* c) {
    const unsigned char* a = (const unsigned char*)c;
    const unsigned char* b = (const unsigned char*)&g_testCopyPristine;
    unsigned n = 0;
    for (unsigned i = 0; i < sizeof(*c); ++i) if (a[i] != b[i]) ++n;
    return n;
}

int FrameSelfTest(unsigned* detail) {
    *detail = 0;

    // the synthetic session object (the log's `session`) and the two arbiters
    FrameBlock session;
    for (unsigned i = 0; i < sizeof(session.b); ++i) session.b[i] = 0;
    *(unsigned*)(session.b + kArbiterModeOffset) = kLastStandMode;
    const unsigned sessionVa = FrameBlockBase(&session);
    FrameBlock arbiterLastStand, arbiterOtherMode;
    BuildTestArbiter(&arbiterLastStand, kLastStandMode);
    BuildTestArbiter(&arbiterOtherMode, 0u);                 // e.g. a non-Last-Stand mode
    const unsigned arbiterLastStandVa = FrameBlockBase(&arbiterLastStand);
    const unsigned arbiterOtherModeVa = FrameBlockBase(&arbiterOtherMode);

    FrameBlock frame;
    unsigned (*realReader)() = g_rosterReader;
    unsigned fail = 0;
    BuildTestCopy(&g_testCopy);
    const unsigned copyBegin = CopyElem(&g_testCopy, 1);   // element 1: element 0 and 2+ are canaries

    // ---- 1. the override path: one member, a live mode-3 arbiter, roster 1
    BuildTestFrame(&frame, 1u, kCallerReturnVa, arbiterLastStandVa, copyBegin);
    const unsigned canary = *(unsigned*)(frame.b + 0x1F0);
    unsigned sitesBefore = g_sites, overridesBefore = g_overrides;
    unsigned ffOkBefore = g_flagFixOk, ffWroteBefore = g_flagFixWrote;
    // the session-shape guard's own counters, so "the LOCAL shape proceeds" is
    // asserted rather than assumed (section 8c: the synthetic session's table
    // reads 0 and the gate's count is 1 - the two measured local readings).
    const unsigned shapeHeldBefore = g_shapeHeld, shapeZeroBefore = g_shapeSessionZero;
    g_rosterReader = &FakeRosterOne;
    int verdictOverride = GcGateHandlerAbi(sessionVa, (const unsigned long*)FrameBlockFrame(&frame));
    g_rosterReader = realReader;
    const unsigned overridesAfterOverride = g_overrides;
    if (verdictOverride != 1) fail = 1;
    else if (g_sites != sitesBefore + 1 || g_overrides != overridesBefore + 1 ||
             overridesAfterOverride != overridesBefore + 1) fail = 2;
    else if (*(unsigned*)(frame.b + 0x1F0) != canary ||
             *(unsigned*)(frame.b + 0x130) != 1u ||
             *(unsigned*)(frame.b + 0x150) != kCallerReturnVa) fail = 3;
    // ... and the same call ran the second action: exactly one flag byte set, by
    // the handler, through the real ABI entry.
    else if (g_flagFixOk != ffOkBefore + 1 || g_flagFixWrote != ffWroteBefore + 1 ||
             CopyFlag(&g_testCopy, 1) != 1 || CopyFlag(&g_testCopy, 0) != 0 ||
             CopyFlag(&g_testCopy, 2) != 0 || CopyTouched(&g_testCopy) != 1) fail = 10;
    // ... and the shape guard PROCEEDED on that call: the session table was read
    // and read exactly 0, no refusal counter moved, and nothing was withheld.
    else if (g_shapeSessionZero != shapeZeroBefore + 1 || g_shapeHeld != shapeHeldBefore) fail = 11;

    // ---- 2. THE LIVE REGRESSION: the return address belongs to a trampoline that
    //         replayed the call (the game-state telemetry's, measured at 0x2F36001E). It is
    //         evidence, not a guard: the override must still fire.
    if (!fail) {
        BuildTestFrame(&frame, 1u, kLiveCallerRetVa, arbiterLastStandVa, copyBegin);
        g_rosterReader = &FakeRosterOne;
        int v = GcGateHandlerAbi(sessionVa, (const unsigned long*)FrameBlockFrame(&frame));
        g_rosterReader = realReader;
        if (v != 1) fail = 9;
    }

    // ---- 3. count > 1: the engine's own comparison already takes the branch
    if (!fail) {
        BuildTestFrame(&frame, 2u, kCallerReturnVa, arbiterLastStandVa, copyBegin);
        g_rosterReader = &FakeRosterOne;
        int v = GcGateHandlerAbi(sessionVa, (const unsigned long*)FrameBlockFrame(&frame));
        g_rosterReader = realReader;
        if (v != 0) fail = 4;
    }

    // ---- 4. count == 1 with an empty roster: vanilla fall-through
    if (!fail) {
        BuildTestFrame(&frame, 1u, kCallerReturnVa, arbiterLastStandVa, copyBegin);
        g_rosterReader = &FakeRosterZero;
        int v = GcGateHandlerAbi(sessionVa, (const unsigned long*)FrameBlockFrame(&frame));
        g_rosterReader = realReader;
        if (v != 0) fail = 5;
    }

    // ---- 5. the arbiter is readable but NOT in Last Stand mode: refuse
    if (!fail) {
        BuildTestFrame(&frame, 1u, kCallerReturnVa, arbiterOtherModeVa, copyBegin);
        g_rosterReader = &FakeRosterOne;
        int v = GcGateHandlerAbi(sessionVa, (const unsigned long*)FrameBlockFrame(&frame));
        g_rosterReader = realReader;
        if (v != 0) fail = 6;
    }

    // ---- 6. no arbiter at all (a null/unreadable frame slot): refuse
    if (!fail) {
        BuildTestFrame(&frame, 1u, kCallerReturnVa, 0u, copyBegin);
        g_rosterReader = &FakeRosterOne;
        int v = GcGateHandlerAbi(sessionVa, (const unsigned long*)FrameBlockFrame(&frame));
        g_rosterReader = realReader;
        if (v != 0) fail = 7;
    }

    // ---- 7. fail closed with the REAL reader: in a host process the party-service
    //         global is not mapped, so the roster reads 0 and the handler must
    //         refuse - a module that overrides without a roster would start a match
    //         on nothing.
    if (!fail) {
        BuildTestFrame(&frame, 1u, kCallerReturnVa, arbiterLastStandVa, copyBegin);
        int v = GcGateHandlerAbi(sessionVa, (const unsigned long*)FrameBlockFrame(&frame));
        unsigned realRoster = ReadRosterCountFromGlobal();
        if (v != 0 || realRoster != 0u) fail = 8;
    }

    // ---- 8. THE SESSION-SHAPE GUARD (section 8c), one block per direction ------
    // The rule is an ALLOW-LIST of the two measured LOCAL readings: the gate's own
    // member count == 1 AND the persistent session table's count == 0. Every other
    // case - including an unreadable field - refuses BY NAME and writes NOTHING, so
    // each block below rebuilds the synthetic copy and then requires it untouched
    // (canaries included) and the override counter unmoved.

    // (a) the session table is NOT empty: the matchmade direction. The synthetic
    //     session object gets a base and a count of 3 exactly where the game-state telemetry
    //     reads them (+0x1D8 / +0x1E0).
    if (!fail) {
        FrameBlock sessionBusy;
        for (unsigned i = 0; i < sizeof(sessionBusy.b); ++i) sessionBusy.b[i] = 0;
        *(unsigned*)(sessionBusy.b + kSessionTableBaseOffset) = 0x12345678u;
        *(unsigned*)(sessionBusy.b + kSessionTableCountOffset) = 3u;
        const unsigned busyVa = FrameBlockBase(&sessionBusy);
        BuildTestFrame(&frame, 1u, kCallerReturnVa, arbiterLastStandVa, copyBegin);
        BuildTestCopy(&g_testCopy);
        const unsigned heldNow = g_shapeHeld, nzNow = g_shapeSessionNotZero;
        const unsigned overridesNow = g_overrides;
        g_rosterReader = &FakeRosterOne;
        int v = GcGateHandlerAbi(busyVa, (const unsigned long*)FrameBlockFrame(&frame));
        g_rosterReader = realReader;
        if (v != 0) fail = 12;
        else if (g_shapeHeld != heldNow + 1 || g_shapeSessionNotZero != nzNow + 1) fail = 13;
        else if (g_overrides != overridesNow) fail = 14;
        else if (CopyTouched(&g_testCopy) != 0) fail = 15;
        else if (*(unsigned*)(frame.b + 0x1F0) != canary) fail = 16;
    }

    // (b) the gate's own member count is 0 (not exactly 1): refuse `..._not_one`.
    if (!fail) {
        BuildTestFrame(&frame, 0u, kCallerReturnVa, arbiterLastStandVa, copyBegin);
        BuildTestCopy(&g_testCopy);
        const unsigned heldNow = g_shapeHeld, oneNow = g_shapeGateNotOne;
        const unsigned overridesNow = g_overrides;
        g_rosterReader = &FakeRosterOne;
        int v = GcGateHandlerAbi(sessionVa, (const unsigned long*)FrameBlockFrame(&frame));
        g_rosterReader = realReader;
        if (v != 0) fail = 17;
        else if (g_shapeHeld != heldNow + 1 || g_shapeGateNotOne != oneNow + 1) fail = 18;
        else if (g_overrides != overridesNow) fail = 19;
        else if (CopyTouched(&g_testCopy) != 0) fail = 20;
    }

    // (c) the gate's own member count is 2 - the case the engine's own `ja` already
    //     takes, and the one a matchmade session reaches: the guard refuses first,
    //     so the module's own override counter must NOT move even though vanilla
    //     would proceed.
    if (!fail) {
        BuildTestFrame(&frame, 2u, kCallerReturnVa, arbiterLastStandVa, copyBegin);
        const unsigned oneNow = g_shapeGateNotOne;
        const unsigned overridesNow = g_overrides;
        g_rosterReader = &FakeRosterOne;
        int v = GcGateHandlerAbi(sessionVa, (const unsigned long*)FrameBlockFrame(&frame));
        g_rosterReader = realReader;
        if (v != 0) fail = 21;
        else if (g_shapeGateNotOne != oneNow + 1 || g_overrides != overridesNow) fail = 22;
    }

    // (d) the gate frame is unreadable (a null frame): `gate_member_unreadable`,
    //     never an assumed 0 or 1.
    if (!fail) {
        const unsigned heldNow = g_shapeHeld, unreadNow = g_shapeGateUnreadable;
        const unsigned overridesNow = g_overrides;
        int v = GcGateHandlerAbi(sessionVa, 0);
        if (v != 0) fail = 23;
        else if (g_shapeHeld != heldNow + 1 || g_shapeGateUnreadable != unreadNow + 1) fail = 24;
        else if (g_overrides != overridesNow) fail = 25;
    }

    // (e) the session object is NULL, and (f) it is an address that cannot be read:
    //     both are `session_count_unreadable` - an unreadable field is a refusal,
    //     never an assumed "safe".
    if (!fail) {
        BuildTestFrame(&frame, 1u, kCallerReturnVa, arbiterLastStandVa, copyBegin);
        BuildTestCopy(&g_testCopy);
        const unsigned heldNow = g_shapeHeld, unreadNow = g_shapeSessionUnreadable;
        const unsigned overridesNow = g_overrides;
        g_rosterReader = &FakeRosterOne;
        int v = GcGateHandlerAbi(0u, (const unsigned long*)FrameBlockFrame(&frame));
        if (!fail && (v != 0 || g_shapeHeld != heldNow + 1 ||
                      g_shapeSessionUnreadable != unreadNow + 1 ||
                      g_overrides != overridesNow || CopyTouched(&g_testCopy) != 0)) fail = 26;
        v = GcGateHandlerAbi(0x00000010u, (const unsigned long*)FrameBlockFrame(&frame));
        g_rosterReader = realReader;
        if (!fail && (v != 0 || g_shapeHeld != heldNow + 2 ||
                      g_shapeSessionUnreadable != unreadNow + 2 ||
                      g_overrides != overridesNow || CopyTouched(&g_testCopy) != 0)) fail = 27;
    }

    // (g) the guard's own direction table, driven DIRECTLY (no frame, no ABI), and
    //     its names - the vocabulary Scenario's copy of the same rule uses.
    if (!fail) {
        FrameBlock ses;
        for (unsigned i = 0; i < sizeof(ses.b); ++i) ses.b[i] = 0;
        const unsigned sesVa = FrameBlockBase(&ses);
        ShapeReport rep;
        if (ShapeGuard(true, 1u, sesVa, &rep) != kShapeOk) fail = 28;
        else if (!rep.sessionRead || rep.sessionBase != 0u || rep.sessionCount != 0u) fail = 29;
        else if (ShapeGuard(true, 0u, sesVa, &rep) != kShapeGateMemberNotOne) fail = 30;
        else if (ShapeGuard(true, 2u, sesVa, &rep) != kShapeGateMemberNotOne) fail = 31;
        else if (ShapeGuard(false, 1u, sesVa, &rep) != kShapeGateMemberUnreadable) fail = 32;
        else if (ShapeGuard(true, 1u, 0u, &rep) != kShapeSessionUnreadable) fail = 33;
        else if (ShapeGuard(true, 1u, 0x00000010u, &rep) != kShapeSessionUnreadable) fail = 34;
        else {
            *(unsigned*)(ses.b + kSessionTableBaseOffset) = 0x00ABCDEFu;
            *(unsigned*)(ses.b + kSessionTableCountOffset) = 1u;
            if (ShapeGuard(true, 1u, sesVa, &rep) != kShapeSessionNotZero) fail = 35;
            else if (!rep.sessionRead || rep.sessionBase != 0x00ABCDEFu || rep.sessionCount != 1u) fail = 36;
        }
        if (!fail && (lstrcmpA(ShapeCodeName(kShapeGateMemberUnreadable), "gate_member_unreadable") != 0 ||
                      lstrcmpA(ShapeCodeName(kShapeGateMemberNotOne), "gate_member_not_one") != 0 ||
                      lstrcmpA(ShapeCodeName(kShapeSessionUnreadable), "session_count_unreadable") != 0 ||
                      lstrcmpA(ShapeCodeName(kShapeSessionNotZero), "session_count_not_zero") != 0 ||
                      lstrcmpA(ShapeCodeName(kShapeOk), "ok") != 0)) fail = 37;
    }

    if (fail) {
        Log("FRAMESELFTEST detail=%u count=%u callerRet=0x%08X verdictOverride=%d "
            "realRoster=%u partyGlobal=0x%08X site=0x%08X session=0x%08X sites=%u overrides=%u "
            "flagfix_ok=%u flagfix_wrote=%u shape_calls=%u shape_held=%u gate_unreadable=%u "
            "gate_not_one=%u session_unreadable=%u session_not_zero=%u session_zero=%u",
            fail, *(unsigned*)(frame.b + 0x130), *(unsigned*)(frame.b + 0x150), verdictOverride,
            ReadRosterCountFromGlobal(), (unsigned)(ULONG_PTR)kPartyServiceGlobal,
            (unsigned)(ULONG_PTR)frame.b, sessionVa, sitesBefore, g_sites,
            g_flagFixOk, g_flagFixWrote, g_shapeCalls, g_shapeHeld, g_shapeGateUnreadable,
            g_shapeGateNotOne, g_shapeSessionUnreadable, g_shapeSessionNotZero, g_shapeSessionZero);
    } else {
        Log("FRAMESELFTEST ok: override verdict %d (forced taken) with a mode-3 arbiter AND with "
            "the live trampoline callerRet 0x%08X; count>1 -> 0, roster 0 -> 0, mode 0 -> 0, "
            "arbiter 0 -> 0, real roster reader -> refuse; frame untouched; the same call ran "
            "the flag fix-up (one element flag byte set, nothing else touched); the session-shape "
            "guard PROCEEDED on the measured local shape (gate count 1 + session table 0, "
            "session_zero=%u) and refused by name in every other direction "
            "(held=%u gate_member_unreadable=%u gate_member_not_one=%u "
            "session_count_unreadable=%u session_count_not_zero=%u), writing nothing",
            verdictOverride, kLiveCallerRetVa, g_shapeSessionZero, g_shapeHeld,
            g_shapeGateUnreadable, g_shapeGateNotOne, g_shapeSessionUnreadable,
            g_shapeSessionNotZero);
    }
    *detail = fail;
    return fail ? 0 : 1;
}

// ===========================================================================
// 10b. the flag-fix self-test: the whole second action, without a game
// ===========================================================================
// Drives the REAL fix-up (and, for the write and refusal cases, the REAL handler
// through the real ABI entry) against the synthetic copy, and checks both
// directions of the bound: exactly the `count` element flag bytes are set, and not
// one byte outside [begin, begin + count*0x158) changes - canaries included. Then
// every refusal guard is driven and must (i) return its own code, (ii) leave the
// copy untouched, and (iii) map to its own name, so a refusal in the log can never
// be anonymous. Finally the NEGATIVE case: a call that does not override must leave
// the copy byte-for-byte untouched and must not even enter the fix-up.
extern "C" int __cdecl FlagFixSelfTest(unsigned* detail) {
    *detail = 0;
    FrameBlock frame, sessionBlk, arbiterLs, arbiterOther;
    BuildTestArbiter(&arbiterLs, kLastStandMode);
    BuildTestArbiter(&arbiterOther, 0u);                     // a non-Last-Stand mode
    for (unsigned i = 0; i < sizeof(sessionBlk.b); ++i) sessionBlk.b[i] = 0;
    const unsigned sessionVa = FrameBlockBase(&sessionBlk);
    const unsigned arbiterLastStandVa = FrameBlockBase(&arbiterLs);
    const unsigned arbiterOtherModeVa = FrameBlockBase(&arbiterOther);
    const unsigned copyBegin = CopyElem(&g_testCopy, 1);
    unsigned fail = 0;

    // ---- 1. count == 1 through the fix-up itself: exactly one flag byte, and not
    //         one byte outside the range (FrameSelfTest drives the same path through
    //         the real handler and asserts the write there)
    BuildTestCopy(&g_testCopy);
    BuildTestFrame(&frame, 1u, kCallerReturnVa, 0u, copyBegin);   // arbiter 0: the verdict is 0,
    FlagFixReport r1;                                             // the fix-up is independent
    int c1 = FlagFixRun((const unsigned long*)FrameBlockFrame(&frame), 1u, &r1);
    if (c1 != kFlagFixOk || r1.wrote != 1u || r1.firstWas != 0u || r1.begin != copyBegin) fail = 1;
    else if (CopyFlag(&g_testCopy, 1) != 1 || CopyFlag(&g_testCopy, 0) != 0 ||
             CopyFlag(&g_testCopy, 2) != 0) fail = 1;
    else if (CopyTouched(&g_testCopy) != 1) fail = 2;             // nothing outside the range changed

    // ---- 2. count == 3: exactly three flags, and nothing else
    if (!fail) {
        BuildTestCopy(&g_testCopy);
        FlagFixReport r3;
        BuildTestFrame(&frame, 3u, kCallerReturnVa, 0u, copyBegin);
        int c3 = FlagFixRun((const unsigned long*)FrameBlockFrame(&frame), 3u, &r3);
        if (c3 != kFlagFixOk || r3.wrote != 3u || r3.firstWas != 0u) fail = 3;
        else if (CopyFlag(&g_testCopy, 1) != 1 || CopyFlag(&g_testCopy, 2) != 1 ||
                 CopyFlag(&g_testCopy, 3) != 1) fail = 3;
        else if (CopyFlag(&g_testCopy, 0) != 0 || CopyFlag(&g_testCopy, 4) != 0) fail = 3;
        else if (CopyTouched(&g_testCopy) != 3) fail = 2;
    }

    // ---- 3. a refusal driven through the REAL handler, so the refusal LOG line is
    //         exercised too (it is the first refusal of this test, so the throttle
    //         cannot hide it): a null begin must refuse (guard=begin_null), count
    //         its guard and still let the verdict stand.
    if (!fail) {
        unsigned (*realReader)() = g_rosterReader;
        const unsigned refuseBefore = g_flagFixRefuseBegin;
        BuildTestFrame(&frame, 1u, kCallerReturnVa, arbiterLastStandVa, 0u);  // begin = 0
        g_rosterReader = &FakeRosterOne;
        int v = GcGateHandlerAbi(sessionVa, (const unsigned long*)FrameBlockFrame(&frame));
        g_rosterReader = realReader;
        if (v != 1) fail = 10;                                    // the verdict is unaffected
        else if (g_flagFixRefuseBegin != refuseBefore + 1) fail = 10;
    }

    // ---- 4. THE NEGATIVE CASE THE SCOPING EXISTS FOR: a call that does NOT
    //         override must leave the copy BYTE-FOR-BYTE as the engine built it.
    //         The fix-up is not entered at all, so there is no report, no write and
    //         no refusal either - the three ways of "nothing happened" are told
    //         apart by three separate counters.
    if (!fail) {
        unsigned (*realReader)() = g_rosterReader;
        BuildTestCopy(&g_testCopy);
        const unsigned callsBefore = g_flagFixCalls;
        const unsigned wroteBefore = g_flagFixWrote;
        const unsigned okBefore = g_flagFixOk;
        const unsigned refusalsBefore = FlagFixRefusals();
        struct NoOverrideCase { unsigned count; unsigned arbiterVa; unsigned (*reader)(); unsigned want; };
        const NoOverrideCase noOv[3] = {
            { 2u, arbiterLastStandVa, &FakeRosterOne,  0u },   // count > 1: the engine takes the branch
            { 1u, arbiterOtherModeVa, &FakeRosterOne,  0u },   // mode != 3: not Last Stand
            { 1u, arbiterLastStandVa, &FakeRosterZero, 0u },   // roster != 1: an empty party
        };
        for (unsigned c = 0; c < 3 && !fail; ++c) {
            BuildTestFrame(&frame, noOv[c].count, kCallerReturnVa, noOv[c].arbiterVa, copyBegin);
            g_rosterReader = noOv[c].reader;
            int v = GcGateHandlerAbi(sessionVa, (const unsigned long*)FrameBlockFrame(&frame));
            g_rosterReader = realReader;
            if (v != 0) fail = 14;                       // must not override at all
        }
        if (!fail) {
            if (CopyTouched(&g_testCopy) != 0) fail = 15;            // untouched, canaries included
            else if (g_flagFixCalls != callsBefore || g_flagFixOk != okBefore ||
                     g_flagFixWrote != wroteBefore) fail = 16;       // never entered: no report
            else if (FlagFixRefusals() != refusalsBefore) fail = 16; // and not a refusal either
        }
    }

    // ---- 5. count == 0 and count > kMaxMembers: guard=count_range, nothing written
    if (!fail) {
        BuildTestCopy(&g_testCopy);
        FlagFixReport r;
        BuildTestFrame(&frame, 0u, kCallerReturnVa, 0u, copyBegin);
        if (FlagFixRun((const unsigned long*)FrameBlockFrame(&frame), 0u, &r) != kFlagFixRefuseCountRange)
            fail = 4;
        else if (CopyTouched(&g_testCopy) != 0) fail = 2;
        else {
            BuildTestFrame(&frame, kMaxMembers + 1u, kCallerReturnVa, 0u, copyBegin);
            if (FlagFixRun((const unsigned long*)FrameBlockFrame(&frame), kMaxMembers + 1u, &r) !=
                kFlagFixRefuseCountRange) fail = 5;
            else if (CopyTouched(&g_testCopy) != 0) fail = 2;
        }
    }

    // ---- 6. begin == 0: guard=begin_null, nothing written
    if (!fail) {
        BuildTestCopy(&g_testCopy);
        FlagFixReport r;
        BuildTestFrame(&frame, 1u, kCallerReturnVa, 0u, 0u);
        if (FlagFixRun((const unsigned long*)FrameBlockFrame(&frame), 1u, &r) != kFlagFixRefuseBeginNull)
            fail = 6;
        else if (CopyTouched(&g_testCopy) != 0) fail = 2;
    }

    // ---- 7. an unreadable span: guard=span_unreadable, nothing written. A page is
    //         allocated and released so the probe address really is decommitted;
    //         the probe is verified with the module's own page test first, so the
    //         case cannot silently become "a readable address that we wrote to".
    if (!fail) {
        BuildTestCopy(&g_testCopy);
        void* probe = VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        unsigned probeVa = (unsigned)(ULONG_PTR)probe;
        if (probe) { VirtualFree(probe, 0, MEM_RELEASE); }
        if (!probe || PageCovers(probeVa, kMemberStride)) {
            fail = 11;                                  // no provably unreadable probe available
        } else {
            FlagFixReport r;
            BuildTestFrame(&frame, 1u, kCallerReturnVa, 0u, probeVa);
            if (FlagFixRun((const unsigned long*)FrameBlockFrame(&frame), 1u, &r) !=
                kFlagFixRefuseSpanUnreadable) fail = 7;
        }
    }

    // ---- 8. a readable but NOT writable span: guard=span_unwritable, nothing
    //         written (and no fault - the module checks before it stores)
    if (!fail) {
        void* ro = VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!ro) {
            fail = 11;
        } else {
            const unsigned roVa = (unsigned)(ULONG_PTR)ro;
            // fill it while it is still writable, THEN take the write permission
            // away: a store into a PAGE_READONLY page from this test would be the
            // very fault the guard exists to prevent.
            for (unsigned i = 0; i < 0x1000; ++i) ((unsigned char*)ro)[i] = kCopyPattern;
            DWORD oldProtect = 0;
            if (!VirtualProtect(ro, 0x1000, PAGE_READONLY, &oldProtect)) {
                fail = 11;
            } else {
                FlagFixReport r;
                BuildTestFrame(&frame, 1u, kCallerReturnVa, 0u, roVa);
                if (FlagFixRun((const unsigned long*)FrameBlockFrame(&frame), 1u, &r) !=
                    kFlagFixRefuseSpanUnwritable) fail = 9;
                else if (((const unsigned char*)ro)[kMemberFlagOffset] != kCopyPattern) fail = 9;
            }
            VirtualFree(ro, 0, MEM_RELEASE);
        }
    }

    // ---- 9. the count moved under us: guard=count_changed, nothing written
    if (!fail) {
        BuildTestCopy(&g_testCopy);
        FlagFixReport r;
        BuildTestFrame(&frame, 2u, kCallerReturnVa, 0u, copyBegin);   // the frame says 2 ...
        if (FlagFixRun((const unsigned long*)FrameBlockFrame(&frame), 1u, &r) !=
            kFlagFixRefuseCountChanged) fail = 8;                     // ... the verdict used 1
        else if (CopyTouched(&g_testCopy) != 0) fail = 2;
    }

    // ---- 10. the guard names are the ones the log prints
    if (!fail) {
        if (lstrcmpA(FlagFixCodeName(kFlagFixRefuseCountRange), "count_range") != 0 ||
            lstrcmpA(FlagFixCodeName(kFlagFixRefuseCountChanged), "count_changed") != 0 ||
            lstrcmpA(FlagFixCodeName(kFlagFixRefuseBeginNull), "begin_null") != 0 ||
            lstrcmpA(FlagFixCodeName(kFlagFixRefuseSpanUnreadable), "span_unreadable") != 0 ||
            lstrcmpA(FlagFixCodeName(kFlagFixRefuseSpanUnwritable), "span_unwritable") != 0 ||
            lstrcmpA(FlagFixCodeName(kFlagFixRefuseNoFrame), "no_frame") != 0 ||
            lstrcmpA(FlagFixCodeName(kFlagFixOk), "ok") != 0) fail = 12;
    }

    // ---- 11. the constants are the engine's own numbers, read out of its loop
    if (!fail) {
        if (kMemberStride != 0x158u) fail = 13;
        else if (kMemberFlagOffset != 0x124u) fail = 13;
        else if (kFrameVectorBeginOffset != 0x24u) fail = 13;
        else if (kMaxMembers < 3u || kMaxMembers > 64u) fail = 13;
    }

    if (fail) {
        Log("FLAGFIXSELFTEST detail=%u (1=count1 write, 2=wrote outside the range, 3=count3 write, "
            "4=count0 not refused, 5=count>bound not refused, 6=null begin not refused, "
            "7=unreadable span not refused, 8=count_changed not refused, 9=read-only span not "
            "refused, 10=handler write, 11=no probe available, 12=guard name wrong, "
            "13=constant wrong, 14=a non-override call overrode, 15=a non-override call wrote "
            "into the copy, 16=the fix-up ran on a non-override call) touched=%u ok=%u wrote=%u",
            fail, CopyTouched(&g_testCopy), g_flagFixOk, g_flagFixWrote);
    } else {
        Log("FLAGFIXSELFTEST ok: on the OVERRIDE path count=1 and count=3 set exactly their "
            "element flag bytes and nothing else (canaries intact); a call that does NOT override "
            "- count>1, mode!=3 or roster!=1 - leaves the copy byte-for-byte as built and never "
            "enters the fix-up (no report, no write, no refusal); count=0, count>%u, begin=0, an "
            "unreadable span, a read-only span and a moved count each refused with their own guard "
            "name and wrote nothing; stride=0x%X flag=+0x%X begin=[ebp-0x%X]",
            kMaxMembers, kMemberStride, kMemberFlagOffset, kFrameVectorBeginOffset);
    }
    *detail = fail;
    return fail ? 0 : 1;
}

// ===========================================================================
// 10c. THE OPT-IN WITHHOLDING SWITCH: reachable, and the default is BOTH actions
// ===========================================================================
// Two independent halves, because "the variant works" and "the default did not
// change" are two different claims and a test of one says nothing about the other:
//
// The default enable=1 applies the count override and flag fix-up. With
// enable=0, still decide and force the branch, but leave the copy unchanged
// and count the action as withheld.
//
// Exercise the actual resolver and reader with absent, enabled, disabled, and
// malformed files; distinguish a sibling file. Save and restore any operator
// configuration already present.
unsigned FlagFixOwnModulePath(char* out, unsigned cap) {
    HMODULE self = 0;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)&FlagFixOwnModulePath, &self);
    out[0] = '\0';
    if (!GetModuleFileNameA(self, out, cap)) { out[0] = '\0'; return 0; }
    return (unsigned)lstrlenA(out);
}

// Witness the real carrier before, during and after fixture writes. An absent
// carrier stays absent; a present one keeps its bytes and creation/write times.
const unsigned kGcSha256HexLen = 64u;

// Hash files with the system CryptoAPI SHA-256 provider without engine calls.
bool FileSha256Hex(const char* path, char* hexOut, unsigned cap) {
    hexOut[0] = '\0';
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (f == INVALID_HANDLE_VALUE) return false;
    HCRYPTPROV prov = 0;
    HCRYPTHASH hash = 0;
    bool ok = false;
    if (CryptAcquireContextA(&prov, 0, 0, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) {
        if (CryptCreateHash(prov, CALG_SHA_256, 0, 0, &hash)) {
            unsigned char buf[64 * 1024];
            DWORD read = 0;
            ok = true;
            while (ReadFile(f, buf, sizeof(buf), &read, 0) && read > 0) {
                if (!CryptHashData(hash, buf, read, 0)) { ok = false; break; }
            }
            if (ok) {
                unsigned char digest[32];
                DWORD len = sizeof(digest);
                if (CryptGetHashParam(hash, HP_HASHVAL, digest, &len, 0)) {
                    static const char* d = "0123456789ABCDEF";
                    unsigned o = 0;
                    for (DWORD i = 0; i < len && o + 2u < cap; ++i) {
                        hexOut[o++] = d[(digest[i] >> 4) & 0xF];
                        hexOut[o++] = d[digest[i] & 0xF];
                    }
                    hexOut[o] = '\0';
                } else {
                    ok = false;
                }
            }
            CryptDestroyHash(hash);
        }
        CryptReleaseContext(prov, 0);
    }
    CloseHandle(f);
    return ok;
}

struct GcRealFileWitness {
    bool     present;
    char     sha256[kGcSha256HexLen + 1u];
    unsigned sizeLow, sizeHigh;
    unsigned createdLow, createdHigh;
    unsigned writtenLow, writtenHigh;
};

// false = the file could NOT be witnessed (an unresolved path, a directory, an unreadable file):
// that is its own named failure, never silently read as "absent".
bool CaptureGcRealFile(const char* path, GcRealFileWitness* w) {
    w->present = false;
    w->sha256[0] = '\0';
    w->sizeLow = 0u; w->sizeHigh = 0u;
    w->createdLow = 0u; w->createdHigh = 0u;
    w->writtenLow = 0u; w->writtenHigh = 0u;
    if (!path || !path[0]) return false;
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &fad)) {
        // ABSENT is a state this carrier may legitimately be in, and it must STAY that state. Any
        // other error (a path this process may not read, a device) is NOT "absent".
        const DWORD err = GetLastError();
        return err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND;
    }
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return false;
    if (!FileSha256Hex(path, w->sha256, sizeof(w->sha256))) return false;
    w->sizeLow = fad.nFileSizeLow; w->sizeHigh = fad.nFileSizeHigh;
    w->createdLow = fad.ftCreationTime.dwLowDateTime;
    w->createdHigh = fad.ftCreationTime.dwHighDateTime;
    w->writtenLow = fad.ftLastWriteTime.dwLowDateTime;
    w->writtenHigh = fad.ftLastWriteTime.dwHighDateTime;
    w->present = true;
    return true;
}

// ... EXISTENCE first: the self-test neither created nor deleted the operator's carrier ...
bool SameGcRealFilePresence(const GcRealFileWitness& a, const GcRealFileWitness& b) {
    return a.present == b.present;
}
// ... then the BYTES, i.e. the product state itself (size and SHA-256; vacuous while absent) ...
bool SameGcRealFileBytes(const GcRealFileWitness& a, const GcRealFileWitness& b) {
    if (a.present != b.present) return false;
    if (!a.present) return true;
    return a.sizeLow == b.sizeLow && a.sizeHigh == b.sizeHigh &&
           lstrcmpA(a.sha256, b.sha256) == 0;
}
// ... and the METADATA, which is what tells "untouched" from "deleted and rewritten identically".
bool SameGcRealFileTimes(const GcRealFileWitness& a, const GcRealFileWitness& b) {
    if (a.present != b.present) return false;
    if (!a.present) return true;
    return a.createdLow == b.createdLow && a.createdHigh == b.createdHigh &&
           a.writtenLow == b.writtenLow && a.writtenHigh == b.writtenHigh;
}
// ... and the whole difference between two sightings, as the failure code the legend names:
// 0 = identical, 26 = its EXISTENCE changed (created or deleted), 27 = its BYTES changed while
// present, 28 = its METADATA changed (deleted and rewritten with the same bytes). One rule, used
// both while the fixtures run and after the seam is closed.
unsigned GcRealFileDifference(const GcRealFileWitness& a, const GcRealFileWitness& b) {
    if (!SameGcRealFilePresence(a, b)) return 26u;
    if (!SameGcRealFileBytes(a, b)) return 27u;
    if (!SameGcRealFileTimes(a, b)) return 28u;
    return 0u;
}

extern "C" int __cdecl FlagFixSwitchSelfTest(unsigned* detail, char* text, unsigned cap) {
    *detail = 0;
    text[0] = '\0';
    unsigned fail = 0;
    const unsigned savedEnable = g_flagFixEnable;
    const bool savedSet = g_flagFixEnableSet;
    const char* savedSrc = g_flagFixEnableSrc;
    const unsigned savedWithhold = g_barrierWithhold;
    const bool savedBarrierSet = g_barrierSet;
    const char* savedBarrierSrc = g_barrierSrc;

    // ---- 1. the pinned constants ------------------------------------------
    if (kFlagFixEnableDefault != 1u) fail = 1;
    else if (lstrcmpA(kFlagFixConfigRelPath, "lss\\start_eligibility_config.ini") != 0) fail = 1;
    else if (lstrcmpA(kFlagFixConfigSection, "flagfix") != 0) fail = 1;
    else if (lstrcmpA(kFlagFixConfigKey, "enable") != 0) fail = 1;
    else if (g_flagFixEnable != kFlagFixEnableDefault && !g_flagFixEnableSet) fail = 1;

    // ---- 2. the reader accepts exactly `0` and `1` -------------------------
    if (!fail) {
        unsigned v = 7u;
        struct BoolCase { const char* text; bool ok; unsigned want; };
        const BoolCase cases[] = {
            { "0", true, 0u }, { "1", true, 1u },
            { "", false, 0u }, { "2", false, 0u }, { "01", false, 0u }, { "-0", false, 0u },
            { "true", false, 0u }, { "off", false, 0u }, { "on", false, 0u }, { "0.0", false, 0u },
        };
        for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]) && !fail; ++i) {
            v = 7u;
            const bool got = FlagFixParseBool(cases[i].text, &v);
            if (got != cases[i].ok) fail = 2;
            else if (got && v != cases[i].want) fail = 2;
            else if (!got && v != 7u) fail = 2;      // a refused value must not be written
        }
    }

    // ---- 3. the DEFAULT is both actions, driven through the REAL handler ----
    FrameBlock frame, sessionBlk, arbiterLs;
    BuildTestArbiter(&arbiterLs, kLastStandMode);
    for (unsigned i = 0; i < sizeof(sessionBlk.b); ++i) sessionBlk.b[i] = 0;
    const unsigned sessionVa = FrameBlockBase(&sessionBlk);
    const unsigned arbiterLastStandVa = FrameBlockBase(&arbiterLs);
    const unsigned copyBegin = CopyElem(&g_testCopy, 1);
    unsigned (*realReader)() = g_rosterReader;
    if (!fail) {
        g_flagFixEnable = kFlagFixEnableDefault;      // the default: enable = 1
        BuildTestCopy(&g_testCopy);
        BuildTestFrame(&frame, 1u, kCallerReturnVa, arbiterLastStandVa, copyBegin);
        const unsigned okBefore = g_flagFixOk, wroteBefore = g_flagFixWrote;
        const unsigned withheldBefore = g_flagFixWithheld;
        g_rosterReader = &FakeRosterOne;
        const int v = GcGateHandlerAbi(sessionVa, (const unsigned long*)FrameBlockFrame(&frame));
        g_rosterReader = realReader;
        if (v != 1) fail = 3;                                  // the override still fires
        else if (g_flagFixOk != okBefore + 1 || g_flagFixWrote != wroteBefore + 1) fail = 4;
        else if (g_flagFixWithheld != withheldBefore) fail = 4;
        else if (CopyFlag(&g_testCopy, 1) != 1 || CopyTouched(&g_testCopy) != 1) fail = 4;
    }

    // ---- 4. THE VARIANT: same decision, no write ---------------------------
    if (!fail) {
        g_flagFixEnable = 0u;                          // the withheld variant
        BuildTestCopy(&g_testCopy);
        BuildTestFrame(&frame, 1u, kCallerReturnVa, arbiterLastStandVa, copyBegin);
        const unsigned sitesBefore = g_sites, ovBefore = g_overrides;
        const unsigned okBefore = g_flagFixOk, wroteBefore = g_flagFixWrote;
        const unsigned callsBefore = g_flagFixCalls;
        const unsigned refusalsBefore = FlagFixRefusals();
        const unsigned withheldBefore = g_flagFixWithheld;
        g_rosterReader = &FakeRosterOne;
        const int v = GcGateHandlerAbi(sessionVa, (const unsigned long*)FrameBlockFrame(&frame));
        g_rosterReader = realReader;
        if (v != 1) fail = 5;                                  // the COUNT OVERRIDE still fires
        else if (g_sites != sitesBefore + 1 || g_overrides != ovBefore + 1) fail = 5;
        else if (g_flagFixWithheld != withheldBefore + 1) fail = 6;   // recorded as withheld
        else if (g_flagFixCalls != callsBefore || g_flagFixOk != okBefore ||
                 g_flagFixWrote != wroteBefore) fail = 7;      // the fix-up never entered
        else if (FlagFixRefusals() != refusalsBefore) fail = 7; // ... and not refused either
        else if (CopyTouched(&g_testCopy) != 0) fail = 8;       // NOT ONE BYTE written
    }

    // ---- 5. the variant is not sticky: enable=1 writes again ---------------
    if (!fail) {
        g_flagFixEnable = kFlagFixEnableDefault;
        BuildTestCopy(&g_testCopy);
        BuildTestFrame(&frame, 1u, kCallerReturnVa, arbiterLastStandVa, copyBegin);
        g_rosterReader = &FakeRosterOne;
        const int v = GcGateHandlerAbi(sessionVa, (const unsigned long*)FrameBlockFrame(&frame));
        g_rosterReader = realReader;
        if (v != 1 || CopyTouched(&g_testCopy) != 1) fail = 9;
    }
    g_flagFixEnable = savedEnable;
    g_flagFixEnableSet = savedSet;
    g_flagFixEnableSrc = savedSrc;

    // ---- 6. the REAL resolver, and WHICH file it reads ---------------------
    if (!fail) {
        if (!ResolveFlagFixConfigPath() || !g_flagFixConfigPathOk) {
            fail = 10;
        } else {
            char own[MAX_PATH], expect[MAX_PATH];
            if (!FlagFixOwnModulePath(own, sizeof(own))) {
                fail = 10;
            } else {
                const char* marker = "\\dow2-last-stand\\";
                const unsigned mlen = (unsigned)lstrlenA(marker);
                char* hit = 0;
                for (char* p = own; *p; ++p) {
                    bool match = true;
                    for (unsigned i = 0; i < mlen; ++i) { if (p[i] != marker[i]) { match = false; break; } }
                    if (match) { hit = p + mlen; break; }
                }
                if (!hit) {
                    fail = 10;
                } else {
                    const unsigned rootLen = (unsigned)(hit - own);
                    for (unsigned i = 0; i < rootLen; ++i) expect[i] = own[i];
                    expect[rootLen] = '\0';
                    lstrcatA(expect, kFlagFixConfigRelPath);
                    if (lstrcmpiA(expect, g_flagFixConfigPath) != 0) fail = 10;
                }
            }
        }
    }

    // Exercise the reader on owned fixtures while witnessing the real carrier.
    if (!fail) {
        GcRealFileWitness cfgBefore = { false, "", 0u, 0u, 0u, 0u, 0u, 0u };
        GcRealFileWitness cfgAfter  = { false, "", 0u, 0u, 0u, 0u, 0u, 0u };
        bool cfgWitnessValid = false;
        if (!CaptureGcRealFile(g_flagFixConfigPath, &cfgBefore)) {
            // The path is unresolved, or it is a directory, or the file exists and cannot be
            // read: a failure of the RUN, named as such - and never a reason to create anything.
            fail = 24;
        } else {
            cfgWitnessValid = true;
        }
        // ... and a fixture write with the seam still CLOSED must not be able to reach a file at
        // all: `FlagFixFixturePath()` is 0 here, and the block below arms it explicitly.
        if (!fail && FlagFixFixturePath() != 0) fail = 25;
        if (!fail && !BuildFlagFixFixturePath()) fail = 25;
        if (!fail && !BuildFlagFixTestPath()) fail = 11;
        if (!fail) {
            g_flagFixFixtureOn = true;
            // (a) no file at all -> the default, named `config_absent` - MEASURED ON THE FIXTURE
            //     SEAM, because the real carrier may legitimately be absent or hold anything at
            //     all: it is the operator's file, not this test's.
            DeleteFileA(FlagFixFixturePath());
            DeleteFileA(g_flagFixTestPath);
            LoadFlagFixConfigAt(FlagFixFixturePath());
            if (g_flagFixEnable != kFlagFixEnableDefault || g_flagFixEnableSet) fail = 12;
            else if (lstrcmpA(g_flagFixEnableSrc, "config_absent") != 0) fail = 12;

            // (b) the malformed shapes, at the sibling decoy, with the fixture file absent:
            //     every one of them must leave enable at the DEFAULT
            struct BadCase { const char* body; const char* src; };
            const BadCase bad[] = {
                { "",                                   "config_section_missing" },
                { "[flagfix]\nenable=\n",               "config_malformed" },
                { "[flagfix]\nenable=abc\n",            "config_malformed" },
                { "[flagfix]\nenable=-0\n",             "config_malformed" },
                { "[flagfix]\nenable=2\n",              "config_malformed" },
                { "[flagfix]\nenable=01\n",             "config_malformed" },
                { "[flagfix]\nenable=true\n",           "config_malformed" },
                { "[flagfix]\nenable=off\n",            "config_malformed" },
                { "[flagfix]\nother=0\n",               "config_key_missing" },
                { "[other]\nenable=0\n",                "config_section_missing" },
                { "enable=0\n",                         "config_section_missing" },
            };
            for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]) && !fail; ++i) {
                if (!FlagFixWriteConfigAt(g_flagFixTestPath, bad[i].body)) { fail = 13; break; }
                LoadFlagFixConfigAt(g_flagFixTestPath);
                if (g_flagFixEnable != kFlagFixEnableDefault || g_flagFixEnableSet) fail = 14;
                else if (lstrcmpA(g_flagFixEnableSrc, bad[i].src) != 0) fail = 14;
            }

            // (c) WHICH FILE, in two halves that need NO write to the operator's carrier:
            //     (1) the SEAM's own fixture wins over the sibling decoy - the two path-explicit
            //         readers read exactly the file they are handed and nothing else; and
            //     (2) the PRODUCTION resolvers still read ONLY the resolved production path -
            //         measured as "LoadFlagFixConfig() / LoadBarrierConfig() agree, field for
            //         field, with a direct read of g_flagFixConfigPath", which is the claim, and
            //         never as "a fixture moved the switch", which would need the operator's file.
            if (!fail) {
                if (!FlagFixWriteConfigAt(g_flagFixTestPath, "[flagfix]\nenable=1\n")) fail = 13;
                else if (!FlagFixWriteConfigAt(FlagFixFixturePath(), "[flagfix]\nenable=0\n")) fail = 13;
                else {
                    LoadFlagFixConfigAt(FlagFixFixturePath());
                    if (g_flagFixEnable != 0u || !g_flagFixEnableSet) fail = 15;
                    else if (lstrcmpA(g_flagFixEnableSrc, "config_file_off") != 0) fail = 15;
                    else {
                        LoadFlagFixConfig();                        // ... the production resolver
                        const unsigned prodEnable = g_flagFixEnable;
                        const bool prodSet = g_flagFixEnableSet;
                        const char* prodSrc = g_flagFixEnableSrc;
                        LoadFlagFixConfigAt(g_flagFixConfigPath);    // ... and the resolved path
                        if (g_flagFixEnable != prodEnable || g_flagFixEnableSet != prodSet) fail = 15;
                        else if (lstrcmpA(g_flagFixEnableSrc, prodSrc) != 0) fail = 15;
                        else {
                            LoadBarrierConfig();                     // ... the same, second reader
                            const unsigned prodWithhold = g_barrierWithhold;
                            const bool prodBarrierSet = g_barrierSet;
                            const char* prodBarrierSrc = g_barrierSrc;
                            LoadBarrierConfigAt(g_flagFixConfigPath);
                            if (g_barrierWithhold != prodWithhold ||
                                g_barrierSet != prodBarrierSet) fail = 15;
                            else if (lstrcmpA(g_barrierSrc, prodBarrierSrc) != 0) fail = 15;
                        }
                    }
                }
            }

            // (d) `enable=1` ON THE SEAM -> both actions, named
            if (!fail) {
                if (!FlagFixWriteConfigAt(FlagFixFixturePath(), "[flagfix]\nenable=1\n")) fail = 13;
                else {
                    LoadFlagFixConfigAt(FlagFixFixturePath());
                    if (g_flagFixEnable != 1u || !g_flagFixEnableSet) fail = 16;
                    else if (lstrcmpA(g_flagFixEnableSrc, "config_file_on") != 0) fail = 16;
                }
            }

            // (e) Valid withhold=1 enables the barrier; zero and malformed values do not.
            if (!fail) {
                if (!FlagFixWriteConfigAt(FlagFixFixturePath(), "[barrier]\nwithhold=1\n")) fail = 20;
                else {
                    LoadBarrierConfigAt(FlagFixFixturePath());
                    if (g_barrierWithhold != 1u || !g_barrierSet) fail = 20;
                    else if (lstrcmpA(g_barrierSrc, "config_file_on") != 0) fail = 20;
                }
            }
            if (!fail) {
                if (!FlagFixWriteConfigAt(FlagFixFixturePath(), "[barrier]\nwithhold=0\n")) fail = 20;
                else {
                    LoadBarrierConfigAt(FlagFixFixturePath());
                    if (g_barrierWithhold != 0u || !g_barrierSet) fail = 20;
                    else if (lstrcmpA(g_barrierSrc, "config_file_off") != 0) fail = 20;
                }
            }
            if (!fail) {
                const BadCase badBarrier[] = {
                    { "",                       "config_section_missing" },
                    { "[barrier]\nwithhold=\n", "config_malformed" },
                    { "[barrier]\nwithhold=yes\n", "config_malformed" },
                    { "[barrier]\nwithhold=2\n", "config_malformed" },
                    { "[barrier]\nother=1\n",   "config_key_missing" },
                    { "[flagfix]\nwithhold=1\n", "config_section_missing" },
                };
                for (unsigned i = 0; i < sizeof(badBarrier) / sizeof(badBarrier[0]) && !fail; ++i) {
                    if (!FlagFixWriteConfigAt(g_flagFixTestPath, badBarrier[i].body)) { fail = 21; break; }
                    LoadBarrierConfigAt(g_flagFixTestPath);
                    if (g_barrierWithhold != kBarrierDefault) fail = 22;   // OFF is the default
                    else if (lstrcmpA(g_barrierSrc, badBarrier[i].src) != 0) fail = 22;
                }
            }
            // ... and with the FIXTURE file ABSENT (its own file, its own reader)
            if (!fail) {
                DeleteFileA(FlagFixFixturePath());
                LoadBarrierConfigAt(FlagFixFixturePath());
                if (g_barrierWithhold != kBarrierDefault || g_barrierSet) fail = 23;
                else if (lstrcmpA(g_barrierSrc, "config_absent") != 0) fail = 23;
            }

            // (f) THE OPERATOR'S OWN CARRIER, RE-READ WHILE THE FIXTURES RUN: the same
            //     witness is compared here as well, so a fixture write that had escaped the seam
            //     anywhere in the block above is caught at the point it happened - not only by the
            //     end-of-block comparison. The first failure code found anywhere is kept.
            if (cfgWitnessValid) {
                GcRealFileWitness cfgNow = { false, "", 0u, 0u, 0u, 0u, 0u, 0u };
                unsigned cfgMid = 0u;
                if (!CaptureGcRealFile(g_flagFixConfigPath, &cfgNow)) cfgMid = 24u;
                else cfgMid = GcRealFileDifference(cfgBefore, cfgNow);
                if (cfgMid && !fail) fail = cfgMid;
            }

            // (g) After fixture cleanup, compare real-carrier existence, bytes and metadata.
            // Retain the first failure to identify the original refusal.
            DisarmFlagFixFixture();
            DeleteFileA(g_flagFixTestPath);
            bool fixtureWasArmed = (g_flagFixFixturePath[0] == '\0');   // the disarm cleared it
            unsigned cfgDiff = 0u;
            if (cfgWitnessValid) {
                if (!CaptureGcRealFile(g_flagFixConfigPath, &cfgAfter)) cfgDiff = 24u;
                else cfgDiff = GcRealFileDifference(cfgBefore, cfgAfter);
                if (cfgDiff && !fail) fail = cfgDiff;
            }
            Log("GC_CARRIER_WITNESS self_test=1 path=%s present=%u->%u sha256=%s->%s bytes=%u "
                "existence_same=%u bytes_same=%u times_same=%u fixture=%s\\%s disarmed=%u "
                "(no self-test fixture body was written to the operator's own carrier)",
                g_flagFixConfigPathOk ? g_flagFixConfigPath : "(unresolved)",
                (cfgWitnessValid && cfgBefore.present) ? 1u : 0u,
                (cfgWitnessValid && cfgAfter.present) ? 1u : 0u,
                cfgWitnessValid ? (cfgBefore.present ? cfgBefore.sha256 : "(absent)") : "(unwitnessed)",
                !cfgWitnessValid ? "(unwitnessed)"
                                 : (cfgAfter.present ? cfgAfter.sha256 : "(absent)"),
                cfgWitnessValid ? cfgBefore.sizeLow : 0u,
                (cfgWitnessValid && SameGcRealFilePresence(cfgBefore, cfgAfter)) ? 1u : 0u,
                (cfgWitnessValid && SameGcRealFileBytes(cfgBefore, cfgAfter)) ? 1u : 0u,
                (cfgWitnessValid && SameGcRealFileTimes(cfgBefore, cfgAfter)) ? 1u : 0u,
                kFlagFixFixtureDirLeaf, kFlagFixFixtureLeaf, fixtureWasArmed ? 1u : 0u);
            // The switch state the run found is the state it leaves behind (the module's own values,
            // restored from the snapshot taken before the first fixture).
            g_flagFixEnable = savedEnable;
            g_flagFixEnableSet = savedSet;
            g_flagFixEnableSrc = savedSrc;
            g_barrierWithhold = savedWithhold;
            g_barrierSet = savedBarrierSet;
            g_barrierSrc = savedBarrierSrc;
        }
    }

    if (fail) {
        Log("FLAGFIXSWITCHSELFTEST detail=%u (1=constants, 2=bool parse, 3=default override refused, "
            "4=default did not run both actions, 5=variant did not override, 6=variant not counted as "
            "withheld, 7=the fix-up ran while withheld, 8=the variant wrote into the copy, 9=enable=1 "
            "did not restore the fix-up, 10=resolved path wrong, 11=no test path, 12=absent file not "
            "the default, 13=test file not written, 14=a malformed shape moved the switch, "
            "15=the resolved production file was not the one the production reader read, "
            "16=enable=1 not read from the fixture file, 20=the barrier switch, 21=the barrier "
            "fixture not written, 22=a malformed barrier shape moved it, 23=the barrier's "
            "absent-file case, "
            "24=the operator's own carrier could not be WITNESSED before the block (an unresolved "
            "path, a directory, or an unreadable file), "
            "25=THE CARRIER'S fixture seam (lss\\start_eligibility_selftest\\start_eligibility_config.ini) could not "
            "be armed or was already armed, "
            "26=the operator's carrier's EXISTENCE changed: the self-test CREATED or DELETED "
            "lss\\start_eligibility_config.ini (absence must stay absence), "
            "27=its BYTES changed while present (size or SHA-256), "
            "28=its METADATA changed, i.e. it was deleted and rewritten identically) "
            "enable=%u set=%d src=%s path=%s",
            fail, g_flagFixEnable, g_flagFixEnableSet ? 1 : 0, g_flagFixEnableSrc,
            g_flagFixConfigPathOk ? g_flagFixConfigPath : "(unresolved)");
    } else {
        Log("FLAGFIXSWITCHSELFTEST ok: default enable=%u (BOTH actions - the override call ran the "
            "flag fix-up and wrote exactly one flag byte); enable=0 keeps the DECISION and the count "
            "override (verdict 1, overrides moved) and writes NOTHING (copy byte-for-byte, canaries "
            "included, no fix-up counter and no refusal moved - the call is counted as withheld); "
            "enable=1 restores the fix-up; the reader accepts only `0`/`1`, leaves the default on "
            "absent/malformed input (11 shapes, each named), and reads %s and not its neighbour; "
            "EVERY FIXTURE BODY WENT TO THE SCRATCH SEAM `%s\\%s` AND THE OPERATOR'S OWN CARRIER WAS "
            "NOT TOUCHED: its EXISTENCE, its bytes and its creation/last-write metadata were "
            "witnessed before, during and after the block - never deleted, never created from a "
            "fixture and never written",
            kFlagFixEnableDefault, g_flagFixConfigPathOk ? g_flagFixConfigPath : "(unresolved)",
            kFlagFixFixtureDirLeaf, kFlagFixFixtureLeaf);
    }

    // The resolved path is handed back to the host, so the build output itself proves
    // WHICH file the module reads (a check that only wrote its own file would not).
    if (!fail) {
        const char* p = g_flagFixConfigPathOk ? g_flagFixConfigPath : "(unresolved)";
        const char* m = "config_path=";
        unsigned n = 0;
        for (unsigned i = 0; m[i] && n + 1u < cap; ++i) text[n++] = m[i];
        for (unsigned i = 0; p[i] && n + 1u < cap; ++i) text[n++] = p[i];
        text[n] = '\0';
    } else {
        text[0] = '\0';
    }
    *detail = fail;
    return fail ? 0 : 1;
}

// ===========================================================================
// 10b. THE LOBBY BARRIER: the latch and the withheld actions
// ===========================================================================
// The barrier's own contract, driven through the REAL handler and the REAL latch
// handler with synthetic frames - no game, no engine write. What it must prove:
//
// With the barrier off, both actions run. With it on, both are withheld
// until a valid visible:1 event latches; visible:0 and invalid frames do not
// open it. The next call acts once and later calls do not write again.
extern "C" int __cdecl BarrierSelfTest(unsigned* detail) {
    *detail = 0;
    FrameBlock frame, sessionBlk, arbiterLs;
    BuildTestArbiter(&arbiterLs, kLastStandMode);
    for (unsigned i = 0; i < sizeof(sessionBlk.b); ++i) sessionBlk.b[i] = 0;
    const unsigned sessionVa = FrameBlockBase(&sessionBlk);
    const unsigned arbiterLastStandVa = FrameBlockBase(&arbiterLs);
    const unsigned copyBegin = CopyElem(&g_testCopy, 1);
    unsigned (*realReader)() = g_rosterReader;

    // the synthetic OnVisibilityChanged frame: [frame+0x28] = visible, [frame+0x18] = ECX
    unsigned char formBlock[32], otherBlock[32], lframe[0x40];
    *(unsigned*)formBlock = kLatchClassVtable;
    *(unsigned*)otherBlock = 0xDEADBEEFu;
    for (unsigned i = 0; i < sizeof(lframe); ++i) lframe[i] = 0;
    *(unsigned*)(lframe + kLatchFrameEcxOff) = (unsigned)(ULONG_PTR)formBlock;

    // the module state this test owns, saved and restored (the host may run other
    // checks before and after this one)
    const unsigned savedWithhold = g_barrierWithhold;
    const bool savedBarrierSet = g_barrierSet;
    const char* savedBarrierSrc = g_barrierSrc;
    const bool savedLobbied = g_lobbied;
    const unsigned savedLatchCalls = g_latchCalls, savedLatchFalse = g_latchFalse,
                   savedLatchTrue = g_latchTrue, savedOdd = g_latchOddThis,
                   savedUnreadable = g_latchUnreadable, savedHeld = g_barrierHeld;
    unsigned fail = 0;

    // ---- 1. SWITCH OFF: the very next call does BOTH actions (the baseline) ----
    g_barrierWithhold = 0u;
    g_lobbied = false;
    g_latchCalls = g_latchFalse = g_latchTrue = g_latchOddThis = g_latchUnreadable = 0;
    g_barrierHeld = 0;
    BuildTestCopy(&g_testCopy);
    BuildTestFrame(&frame, 1u, kCallerReturnVa, arbiterLastStandVa, copyBegin);
    {
        const unsigned ovBefore = g_overrides, okBefore = g_flagFixOk, wroteBefore = g_flagFixWrote;
        g_rosterReader = &FakeRosterOne;
        const int v = GcGateHandlerAbi(sessionVa, (const unsigned long*)FrameBlockFrame(&frame));
        g_rosterReader = realReader;
        if (v != 1) fail = 1;                                        // the override ran
        else if (g_overrides != ovBefore + 1) fail = 1;
        else if (g_flagFixOk != okBefore + 1 || g_flagFixWrote != wroteBefore + 1) fail = 2;
        else if (CopyFlag(&g_testCopy, 1) != 1 || CopyTouched(&g_testCopy) != 1) fail = 3;
        else if (g_barrierHeld != 0) fail = 4;                        // nothing was held
    }

    // ---- 2. SWITCH ON, no latch: BOTH actions withheld, not one byte written --
    if (!fail) {
        g_barrierWithhold = 1u;
        BuildTestCopy(&g_testCopy);
        BuildTestFrame(&frame, 1u, kCallerReturnVa, arbiterLastStandVa, copyBegin);
        const unsigned ovBefore = g_overrides, okBefore = g_flagFixOk, callsBefore = g_flagFixCalls;
        const unsigned refBefore = FlagFixRefusals(), heldBefore = g_barrierHeld;
        const unsigned sitesBefore = g_sites;
        g_rosterReader = &FakeRosterOne;
        const int v = GcGateHandlerAbi(sessionVa, (const unsigned long*)FrameBlockFrame(&frame));
        g_rosterReader = realReader;
        if (v != 0) fail = 5;                                        // NO override
        else if (CopyTouched(&g_testCopy) != 0) fail = 6;            // NOT ONE BYTE (canaries too)
        else if (g_overrides != ovBefore || g_flagFixOk != okBefore ||
                 g_flagFixCalls != callsBefore) fail = 7;            // the fix-up never entered
        else if (FlagFixRefusals() != refBefore) fail = 7;           // and not refused either
        else if (g_barrierHeld != heldBefore + 1) fail = 8;          // counted as held
        else if (g_sites != sitesBefore + 1) fail = 8;               // and still a counted call
    }

    // ---- 3. `visible: 0` alone never opens the latch --------------------------
    if (!fail) {
        *(unsigned*)(lframe + kLatchFrameArgOff) = 0u;
        GcLatchHandler(lframe);
        if (g_lobbied || g_latchFalse != 1u || g_latchTrue != 0u) fail = 9;
        BuildTestCopy(&g_testCopy);
        BuildTestFrame(&frame, 1u, kCallerReturnVa, arbiterLastStandVa, copyBegin);
        g_rosterReader = &FakeRosterOne;
        const int v = GcGateHandlerAbi(sessionVa, (const unsigned long*)FrameBlockFrame(&frame));
        g_rosterReader = realReader;
        if (v != 0 || CopyTouched(&g_testCopy) != 0) fail = 9;
    }

    // ---- 4. an odd `this` fails closed ---------------------------------------
    if (!fail) {
        *(unsigned*)(lframe + kLatchFrameEcxOff) = (unsigned)(ULONG_PTR)otherBlock;
        *(unsigned*)(lframe + kLatchFrameArgOff) = 1u;
        GcLatchHandler(lframe);
        if (g_lobbied || g_latchOddThis != 1u || g_latchTrue != 0u) fail = 10;
        *(unsigned*)(lframe + kLatchFrameEcxOff) = (unsigned)(ULONG_PTR)formBlock;
    }

    // ---- 5. an unreadable frame fails closed ---------------------------------
    if (!fail) {
        GcLatchHandler(0);
        if (g_lobbied || g_latchUnreadable != 1u) fail = 11;
    }

    // ---- 6. `visible: 1` latches, and the NEXT call does BOTH actions once ----
    if (!fail) {
        GcLatchHandler(lframe);
        if (!g_lobbied || g_latchTrue != 1u) fail = 12;
        else {
            BuildTestCopy(&g_testCopy);
            BuildTestFrame(&frame, 1u, kCallerReturnVa, arbiterLastStandVa, copyBegin);
            const unsigned ovBefore = g_overrides, okBefore = g_flagFixOk, wroteBefore = g_flagFixWrote;
            const unsigned heldBefore = g_barrierHeld;
            g_rosterReader = &FakeRosterOne;
            const int v = GcGateHandlerAbi(sessionVa, (const unsigned long*)FrameBlockFrame(&frame));
            g_rosterReader = realReader;
            if (v != 1) fail = 13;                                   // BOTH actions ran
            else if (g_overrides != ovBefore + 1) fail = 13;
            else if (g_flagFixOk != okBefore + 1 || g_flagFixWrote != wroteBefore + 1) fail = 14;
            else if (CopyFlag(&g_testCopy, 1) != 1 || CopyTouched(&g_testCopy) != 1) fail = 15;
            else if (g_barrierHeld != heldBefore) fail = 16;          // nothing held any more
        }
    }

    // ---- 7. STICKY: a later `visible: 0` cannot take it back ------------------
    if (!fail) {
        *(unsigned*)(lframe + kLatchFrameArgOff) = 0u;
        GcLatchHandler(lframe);
        if (!g_lobbied || g_latchFalse != 2u) fail = 17;
        BuildTestCopy(&g_testCopy);
        BuildTestFrame(&frame, 1u, kCallerReturnVa, arbiterLastStandVa, copyBegin);
        g_rosterReader = &FakeRosterOne;
        const int v = GcGateHandlerAbi(sessionVa, (const unsigned long*)FrameBlockFrame(&frame));
        g_rosterReader = realReader;
        if (v != 1 || CopyTouched(&g_testCopy) != 1) fail = 17;       // still open, still writing
    }

    // ---- 8. the latch stub's own skeleton and ESP model ----------------------
    if (!fail) {
        char sd[96];
        for (unsigned i = 0; i < sizeof(sd); ++i) sd[i] = '\0';
        if (!LatchStubReadSelfTest(sd, sizeof(sd))) fail = 18;
    }

    g_barrierWithhold = savedWithhold;
    g_barrierSet = savedBarrierSet;
    g_barrierSrc = savedBarrierSrc;
    g_lobbied = savedLobbied;
    g_latchCalls = savedLatchCalls; g_latchFalse = savedLatchFalse; g_latchTrue = savedLatchTrue;
    g_latchOddThis = savedOdd; g_latchUnreadable = savedUnreadable; g_barrierHeld = savedHeld;

    *detail = fail;
    if (fail) {
        Log("BARRIERSELFTEST detail=%u (1=withhold=0 did not override, 2=withhold=0 did not run the "
            "fix-up, 3=withhold=0 did not write its flag, 4=withhold=0 was held, 5=withhold=1 still "
            "overrode, 6=withhold=1 WROTE a byte, 7=the fix-up ran or refused while held, 8=the held "
            "call was not counted, 9=visible:0 opened the latch or a call got through, 10=an odd "
            "`this` opened the latch, 11=an unreadable frame opened the latch, 12=visible:1 did not "
            "latch, 13..16=the call after the latch did not do both actions exactly once, "
            "17=the latch was not sticky, 18=the latch stub's model failed)", fail);
    } else {
        Log("BARRIERSELFTEST ok: withhold=0 - the very next call overrides AND runs the flag fix-up "
            "(one flag byte, one byte touched); withhold=1 - the same call returns NO override, "
            "enters neither action and writes not one byte, visible:0 alone never opens the latch, "
            "an odd `this` and an unreadable frame fail closed, visible:1 latches (sticky), the NEXT "
            "call does both actions exactly once, and a later visible:0 cannot take it back");
    }
    return fail ? 0 : 1;
}

// ===========================================================================
// 11. the executed-stub self-test: the real bytes, on the real CPU
// ===========================================================================
// The strongest check this module can make without a game. A copy of the emitted
// stub is placed in one executable page and its THREE rel32 fields are
// retargeted to landing pads in that same page - those fields are the only bytes
// that differ from what would be installed. The stub is then CALLED with EBP and
// ESI set to a synthetic frame and session, and each pad records in EAX which
// exit was taken (and in memory the flags it was entered with) before it
// returns.
//
// What this proves that no byte dump and no C-level call can:
//   * which cdecl parameter receives the frame and which receives the session -
//     the stub's own two pushes, on the real stack, resolved by the real ABI;
//   * that the handler's verdict really selects the forced exit;
//   * that the reproduced comparison really drives the `ja` when it does not,
//     with the flags the comparison left (checked at the pad);
//   * that every exit is reached with the stack exactly as the engine left it:
//     the pad's own `ret` returns to this test, and would otherwise crash.
const unsigned kPadMarkerTaken  = 0x7A4E0001u;
const unsigned kPadMarkerFall   = 0x7A4E0002u;
const unsigned kPadMarkerForced = 0x7A4E0003u;
unsigned g_stubExecFlags[3] = { 0, 0, 0 };

// pad: pushfd; pop eax; mov [flagsSlot], eax; mov eax, marker; ret
void EmitPad(unsigned char* at, unsigned flagsSlotVa, unsigned marker) {
    unsigned n = 0;
    at[n++] = 0x9C;                                     // pushfd
    at[n++] = 0x58;                                     // pop eax  (POP does not touch the flags)
    at[n++] = 0xA3;                                     // mov [imm32], eax
    *(unsigned*)(at + n) = flagsSlotVa; n += 4;
    at[n++] = 0xB8;                                     // mov eax, marker
    *(unsigned*)(at + n) = marker; n += 4;
    at[n++] = 0xC3;                                     // ret
}

void SetRel32(unsigned char* at, unsigned fieldOff, unsigned fieldEndVa, unsigned targetVa) {
    *(int*)(at + fieldOff) = (int)(targetVa - fieldEndVa);
}

// The call the test makes: EBP and ESI are set to the synthetic frame and
// session, because those are the two registers the stub reads before it saves
// anything (EBP through `push ebp`, ESI out of its own pushad block). Both are
// pushed and popped INSIDE the asm block, so the compiler's own use of either
// register is untouched and it needs no frame-pointer assumption: the stub's
// popad hands EBP back as the value set here, and the two pops restore the
// caller's registers. Nothing else is disturbed except EAX (the pad's marker and
// the compiler's return value) and the flags, which the stub is allowed to
// change - that is the point of the flag check.
unsigned __attribute__((noinline)) __cdecl RunStubWithRegisters(unsigned stubVa, unsigned frameVa,
                                                                unsigned sessionVa) {
    unsigned result = 0;
    __asm__ __volatile__ (
        "pushl %%ebp\n\t"
        "pushl %%esi\n\t"
        "movl %1, %%ebp\n\t"
        "movl %2, %%esi\n\t"
        "call *%3\n\t"
        "popl %%esi\n\t"
        "popl %%ebp\n\t"
        : "=a" (result)
        : "r" (frameVa), "r" (sessionVa), "r" (stubVa)
        : "cc", "memory");
    return result;
}

int StubExecSelfTest(unsigned* detail) {
    *detail = 0;
    unsigned char* page = (unsigned char*)VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE,
                                                       PAGE_EXECUTE_READWRITE);
    if (!page) { *detail = 1; return 0; }
    const unsigned pageVa = (unsigned)(ULONG_PTR)page;
    const unsigned offPadTaken = 0x100u, offPadFall = 0x110u, offPadForced = 0x120u;

    const unsigned len = BuildStub(page, pageVa);
    if (len != kStubLength) { VirtualFree(page, 0, MEM_RELEASE); *detail = 2; return 0; }
    EmitPad(page + offPadTaken,  (unsigned)(ULONG_PTR)&g_stubExecFlags[0], kPadMarkerTaken);
    EmitPad(page + offPadFall,   (unsigned)(ULONG_PTR)&g_stubExecFlags[1], kPadMarkerFall);
    EmitPad(page + offPadForced, (unsigned)(ULONG_PTR)&g_stubExecFlags[2], kPadMarkerForced);

    // Retarget the three rel32 FIELDS (not the instruction starts): the `ja` at
    // 34 (its field at 36), the fall-through `jmp` at 40 (field at 41) and the
    // forced `jmp` at 49 (field at 50). Each field ends at its instruction's end,
    // which is the base the displacement is measured from.
    SetRel32(page, kStubOffJaRel32Field, pageVa + kStubOffJaRel32Field + kStubRelFieldSize, pageVa + offPadTaken);
    SetRel32(page, kStubOffJmpFallField, pageVa + kStubOffJmpFallField + kStubRelFieldSize, pageVa + offPadFall);
    SetRel32(page, kStubOffJmpForcedField, pageVa + kStubOffJmpForcedField + kStubRelFieldSize, pageVa + offPadForced);
    if (!Rel32LandsOn(page, kStubOffJaRel32Field, pageVa, pageVa + offPadTaken) ||
        !Rel32LandsOn(page, kStubOffJmpFallField, pageVa, pageVa + offPadFall) ||
        !Rel32LandsOn(page, kStubOffJmpForcedField, pageVa, pageVa + offPadForced)) {
        VirtualFree(page, 0, MEM_RELEASE);
        *detail = 3;
        return 0;
    }
    FlushInstructionCache(GetCurrentProcess(), page, 0x1000);

    FrameBlock session;
    for (unsigned i = 0; i < sizeof(session.b); ++i) session.b[i] = 0;
    *(unsigned*)(session.b + kArbiterModeOffset) = kLastStandMode;
    const unsigned sessionVa = FrameBlockBase(&session);
    FrameBlock arbiterLastStand, arbiterOtherMode;
    BuildTestArbiter(&arbiterLastStand, kLastStandMode);
    BuildTestArbiter(&arbiterOtherMode, 0u);

    FrameBlock frame;
    unsigned (*realReader)() = g_rosterReader;
    struct Case { unsigned count; unsigned callerRet; unsigned arbiterVa;
                  unsigned (*reader)(); unsigned want; unsigned wantZf; };
    const Case cases[5] = {
        // One local member with a trampoline return address takes the guarded exit.
        { 1u, kLiveCallerRetVa, FrameBlockBase(&arbiterLastStand), &FakeRosterOne,  kPadMarkerForced, 1u },
        { 2u, kCallerReturnVa,  FrameBlockBase(&arbiterLastStand), &FakeRosterOne,  kPadMarkerTaken,  0u },
        { 1u, kCallerReturnVa,  FrameBlockBase(&arbiterLastStand), &FakeRosterZero, kPadMarkerFall,   1u },
        { 1u, kCallerReturnVa,  FrameBlockBase(&arbiterOtherMode), &FakeRosterOne,  kPadMarkerFall,   1u },
        { 1u, kCallerReturnVa,  0u,                                &FakeRosterOne,  kPadMarkerFall,   1u },
    };
    unsigned fail = 0;
    BuildTestCopy(&g_testCopy);
    const unsigned execCopyBegin = CopyElem(&g_testCopy, 1);
    for (unsigned c = 0; c < 5 && !fail; ++c) {
        BuildTestFrame(&frame, cases[c].count, cases[c].callerRet, cases[c].arbiterVa, execCopyBegin);
        g_rosterReader = cases[c].reader;
        g_stubExecFlags[0] = g_stubExecFlags[1] = g_stubExecFlags[2] = 0;
        const unsigned got = RunStubWithRegisters(pageVa, FrameBlockFrame(&frame), sessionVa);
        g_rosterReader = realReader;
        unsigned pad = 0;
        if (got == kPadMarkerTaken) pad = 0;
        else if (got == kPadMarkerFall) pad = 1;
        else if (got == kPadMarkerForced) pad = 2;
        else { fail = 4 + c; break; }                                   // an exit that is not an exit
        if (got != cases[c].want) { fail = 10 + c; break; }              // the wrong side was taken
        const unsigned zf = (g_stubExecFlags[pad] >> 6) & 1u;            // ZF, as the exit saw it
        if (zf != cases[c].wantZf) { fail = 20 + c; break; }             // flags not the comparison's
    }

    if (fail) {
        Log("STUBEXECSELFTEST detail=%u (4=bad exit, 10+c=wrong side, 20+c=wrong flags) "
            "page=0x%08X len=%u site=0x%08X", fail, pageVa, len, kSiteVa);
    } else {
        Log("STUBEXECSELFTEST ok: the emitted %u bytes executed on this CPU - the live trampoline "
            "callerRet overrode through the forced exit, count>1 took the engine's ja, count==1 "
            "fell through, a non-mode-3 arbiter and a null arbiter refused, every exit arrived "
            "with the comparison's flags and the engine's stack",
            len);
    }
    VirtualFree(page, 0, MEM_RELEASE);
    *detail = fail;
    return fail ? 0 : 1;
}

// ---------------------------------------------------------------------------
// THE LATCH STUB, executed on this CPU: the only check that proves the FRAME
// HANDOFF - that the visibility really lands where the latch handler reads it
// ([arg+0x28] = the engine's own [esp+4]) and that `this` really lands at
// [arg+0x18] = ECX. Everything else about this stub is a byte pattern.
// ---------------------------------------------------------------------------
unsigned g_latchFormBlock[8];       // [0] is the class vtable; its address goes in ECX
unsigned g_latchFrameSeen = 0;
unsigned g_latchReplayEax = 0u;

// The call the test makes. EAX carries the argument and ECX the object, both read from
// their operands BEFORE the flags are set, and the argument is pushed LAST so it sits at
// [E+4] exactly as the engine's own caller leaves it. The stub preserves every register
// across its body (pushad/popad), so the operand registers survive to the `call`.
unsigned __attribute__((noinline)) __cdecl RunLatchStub(unsigned stubVa, unsigned arg,
                                                        unsigned thisVa) {
    unsigned result = 0;
    __asm__ __volatile__ (
        "pushl %%ebx\n\t"
        "pushl %%esi\n\t"
        "pushl %%edi\n\t"
        "pushl %%ebp\n\t"
        "movl %%esp, %0\n\t"                   // the engine's ESP at the hook
        "movl %3, %%eax\n\t"                   // the `visible` argument
        "movl $1, %%ecx\n\t"
        "cmpl $1, %%ecx\n\t"                   // ZF = 1 ...
        "stc\n\t"                              // ... and CF = 1
        "movl %4, %%ecx\n\t"                   // ECX = the object (`mov` writes no flags)
        "pushl %%eax\n\t"                      // the argument AT [E+4], as the engine has it
        "call *%2\n\t"                         // the emitted latch stub
        "addl $4, %%esp\n\t"                   // the replayed `movzx` does not pop its argument
        "popl %%ebp\n\t"
        "popl %%edi\n\t"
        "popl %%esi\n\t"
        "popl %%ebx\n\t"
        : "=m" (g_latchFrameSeen), "=a" (result)
        : "r" (stubVa), "r" (arg), "r" (thisVa)
        : "ecx", "edx", "memory", "cc");
    return result;
}

void EmitLatchReplayPad(unsigned char* at, unsigned flagsSlotVa, unsigned marker) {
    at[0] = 0xA3;                                      // mov [g_latchReplayEax], eax
    *(unsigned*)(at + 1u) = (unsigned)(ULONG_PTR)&g_latchReplayEax;
    EmitPad(at + 5u, flagsSlotVa, marker);             // captures flags, then returns a marker
}

int LatchStubExecSelfTest(unsigned* detail) {
    *detail = 0;
    unsigned char* page = (unsigned char*)VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE,
                                                       PAGE_EXECUTE_READWRITE);
    if (!page) { *detail = 1; return 0; }
    const unsigned pageVa = (unsigned)(ULONG_PTR)page;
    const unsigned offPad = 0x200u;
    unsigned fail = 0;

    g_latchFormBlock[0] = kLatchClassVtable;
    const unsigned thisVa = (unsigned)(ULONG_PTR)&g_latchFormBlock[0];
    const unsigned savedWithhold = g_barrierWithhold;
    const bool savedLobbied = g_lobbied;
    const unsigned savedCalls = g_latchCalls, savedFalse = g_latchFalse,
                   savedTrue = g_latchTrue, savedOdd = g_latchOddThis,
                   savedUnread = g_latchUnreadable;
    g_barrierWithhold = 1u;
    g_lobbied = false;
    g_latchCalls = g_latchFalse = g_latchTrue = g_latchOddThis = g_latchUnreadable = 0;

    const unsigned len = BuildLatchStub(page, pageVa);
    if (len != kLatchStubLength) fail = 3;
    EmitLatchReplayPad(page + offPad, (unsigned)(ULONG_PTR)&g_stubExecFlags[0], kPadMarkerTaken);
    SetRel32(page, kLatchStubOffJmpField, pageVa + kLatchStubOffJmpField + 4, pageVa + offPad);
    if (!fail && !Rel32LandsOn(page, kLatchStubOffJmpField, pageVa, pageVa + offPad)) fail = 4;
    FlushInstructionCache(GetCurrentProcess(), page, 0x1000);

    // --- run 1: visible = 0. The handler must see the 0 and NOT latch. ---------
    g_stubExecFlags[0] = 0;
    g_latchReplayEax = 0xFFFFFFFFu;
    unsigned got = RunLatchStub(pageVa, 0u, thisVa);
    if (!fail && got != kPadMarkerTaken) fail = 5;
    if (!fail && g_latchCalls != 1u) fail = 6;                  // the handler really ran
    if (!fail && (g_latchFalse != 1u || g_lobbied)) fail = 7;   // ... and did NOT latch
    if (!fail && ((g_stubExecFlags[0] >> 6) & 1u) != 1u) fail = 8;   // ZF, as set before the call
    if (!fail && (g_stubExecFlags[0] & 1u) != 1u) fail = 9;          // CF
    if (!fail && g_latchReplayEax != 0u) fail = 14;                  // displaced movzx result

    // --- run 2: visible = 1 through the SAME bytes: the latch closes ----------
    if (!fail) {
        g_stubExecFlags[0] = 0;
        g_latchReplayEax = 0xFFFFFFFFu;
        got = RunLatchStub(pageVa, 1u, thisVa);
        if (got != kPadMarkerTaken) fail = 10;
        else if (g_latchCalls != 2u || g_latchTrue != 1u) fail = 11;
        else if (!g_lobbied) fail = 12;
        else if (((g_stubExecFlags[0] >> 6) & 1u) != 1u) fail = 13;
        else if (g_latchReplayEax != 1u) fail = 15;                  // displaced movzx result
    }

    VirtualFree(page, 0, MEM_RELEASE);
    g_barrierWithhold = savedWithhold;
    g_lobbied = savedLobbied;
    g_latchCalls = savedCalls; g_latchFalse = savedFalse; g_latchTrue = savedTrue;
    g_latchOddThis = savedOdd; g_latchUnreadable = savedUnread;
    *detail = fail;
    if (fail) {
        Log("LATCHSTUBEXECSELFTEST detail=%u (3=build, 4=rel32, 5=pad, 6..9=visible:0 must not "
            "latch, 10..13=visible:1 must latch)", fail);
    } else {
        Log("LATCHSTUBEXECSELFTEST ok: the emitted %u latch-stub bytes executed on this CPU with a "
            "real argument on the stack - the handler read `visible` from [E+4] (0 then 1) and `this` "
            "from ECX, visible=0 did not latch, visible=1 did, and the entry flags came back",
            len);
    }
    return fail ? 0 : 1;
}

unsigned g_productGateRosterCalls = 0u;
unsigned ProductGateRosterProbe() { ++g_productGateRosterCalls; return 1u; }

unsigned ProductGateStubExecSelfTest() {
    const unsigned savedRequired = g_productSessionRequired;
    const bool savedOverride = g_productSessionTestOverride;
    const unsigned savedHeld = g_productSessionHeld;
    const LssSessionStateV1 savedProvider = g_lssProductSessionTestStateV1;
    const int savedAnswers = g_lssProductSessionTestQueryAnswersV1;
    unsigned (*savedReader)() = g_rosterReader;
    const unsigned savedRosterCalls = g_productGateRosterCalls;
    const unsigned savedSites = g_sites, savedOverrides = g_overrides;
    const unsigned savedFlagCalls = g_flagFixCalls, savedFlagWrites = g_flagFixWrote;
    const unsigned savedShapeCalls = g_shapeCalls;
    unsigned char* page = (unsigned char*)VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE,
                                                       PAGE_EXECUTE_READWRITE);
    if (!page) return 1u;
    const unsigned pageVa = (unsigned)(ULONG_PTR)page;
    const unsigned offTaken = 0x100u, offFall = 0x110u, offForced = 0x120u;
    const unsigned len = BuildStub(page, pageVa);
    unsigned fail = len == kStubLength ? 0u : 2u;
    EmitPad(page + offTaken, (unsigned)(ULONG_PTR)&g_stubExecFlags[0], kPadMarkerTaken);
    EmitPad(page + offFall, (unsigned)(ULONG_PTR)&g_stubExecFlags[1], kPadMarkerFall);
    EmitPad(page + offForced, (unsigned)(ULONG_PTR)&g_stubExecFlags[2], kPadMarkerForced);
    SetRel32(page, kStubOffJaRel32Field, pageVa + kStubOffJaRel32Field + 4u, pageVa + offTaken);
    SetRel32(page, kStubOffJmpFallField, pageVa + kStubOffJmpFallField + 4u, pageVa + offFall);
    SetRel32(page, kStubOffJmpForcedField, pageVa + kStubOffJmpForcedField + 4u, pageVa + offForced);
    FlushInstructionCache(GetCurrentProcess(), page, 0x1000u);
    FrameBlock session, frame;
    memset(&session, 0, sizeof(session));
    *(unsigned*)(session.b + kArbiterModeOffset) = kLastStandMode;
    const unsigned sessionVa = FrameBlockBase(&session);
    const unsigned cases[3][3] = { { 1u, 0u, 1u }, { 2u, 1u, 1u }, { 1u, 2u, 0u } };
    const unsigned want[3] = { kPadMarkerFall, kPadMarkerTaken, kPadMarkerFall };
    g_productSessionRequired = 1u;
    g_productSessionTestOverride = true;
    g_rosterReader = &ProductGateRosterProbe;
    g_productGateRosterCalls = 0u;
    for (unsigned test = 0u; test < 3u && !fail; ++test) {
        LssSessionStateV1* s = &g_lssProductSessionTestStateV1;
        memset(s, 0, sizeof(*s));
        s->abi_version = LSS_SESSION_STATE_ABI_V1;
        s->struct_size = sizeof(*s);
        s->phase = LSS_SESSION_FROZEN;
        s->start_kind = test == 0u ? LSS_START_VANILLA_SEARCH : LSS_START_LOCAL;
        s->global_mode = test == 0u ? LSS_MODE_VANILLA : LSS_MODE_AI;
        s->generation = 12u;
        s->freeze_generation = test == 1u ? 11u : 12u;
        s->validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
        s->slots[0].kind = LSS_SLOT_AI_RANDOM;
        s->slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
        s->slots[0].level = 10u;
        s->slots[1].kind = LSS_SLOT_EMPTY;
        s->slots[1].fields = LSS_SLOT_HAS_KIND;
        g_lssProductSessionTestQueryAnswersV1 = cases[test][2] ? 1 : 0;
        BuildTestFrame(&frame, cases[test][0], kCallerReturnVa, 0u, 0u);
        g_stubExecFlags[0] = g_stubExecFlags[1] = g_stubExecFlags[2] = 0u;
        const unsigned heldBefore = g_productSessionHeld;
        const unsigned got = RunStubWithRegisters(pageVa, FrameBlockFrame(&frame), sessionVa);
        const unsigned pad = cases[test][0] > 1u ? 0u : 1u;
        const unsigned zf = (g_stubExecFlags[pad] >> 6u) & 1u;
        if (got != want[test] || zf != (cases[test][0] == 1u ? 1u : 0u) ||
            g_productSessionHeld != heldBefore + 1u || g_sites != savedSites ||
            g_overrides != savedOverrides || g_flagFixCalls != savedFlagCalls ||
            g_flagFixWrote != savedFlagWrites || g_shapeCalls != savedShapeCalls ||
            g_productGateRosterCalls != 0u) fail = 3u + test;
    }
    VirtualFree(page, 0, MEM_RELEASE);
    g_productSessionRequired = savedRequired;
    g_productSessionTestOverride = savedOverride;
    g_productSessionHeld = savedHeld;
    g_lssProductSessionTestStateV1 = savedProvider;
    g_lssProductSessionTestQueryAnswersV1 = savedAnswers;
    g_rosterReader = savedReader;
    g_productGateRosterCalls = savedRosterCalls;
    return fail;
}

// ===========================================================================
// 12. the synthetic self-test (no game, no patch of game code)
// ===========================================================================
int SelfTest(char* detail, unsigned cap) {
    unsigned n = 0;
    detail[0] = '\0';
    const char* msg = 0;

    // the decision rule, every path (memberCount, modeOk, rosterCount). modeOk is
    // "a live arbiter whose [+0x54] is 3"; the gate's return address is not an
    // input at all (see the header and FrameSelfTest case 2).
    if (DecideJaTaken(1u, true, 1u) != 1) msg = "rule_one_member_not_taken;";
    else if (DecideJaTaken(0u, true, 1u) != 1) msg = "rule_empty_party_not_taken;";
    else if (DecideJaTaken(2u, true, 1u) != 0) msg = "rule_two_members_taken;";
    else if (DecideJaTaken(1u, false, 1u) != 0) msg = "rule_no_mode3_taken;";
    else if (DecideJaTaken(1u, true, 2u) != 0) msg = "rule_roster_two_taken;";
    else if (DecideJaTaken(1u, true, 0u) != 0) msg = "rule_roster_zero_taken;";
    else if (DecideJaTaken(3u, true, 1u) != 0) msg = "rule_vanilla_gt1_taken;";
    if (msg) {
        for (unsigned i = 0; msg[i] && n + 1 < cap; ++i) detail[n++] = msg[i];
    }

    // the constants the module pins must be the analysed ones
    if (!detail[0]) {
        if (kSiteSteal != 6u) msg = "site_steal_wrong;";
        else if (kSiteVa != 0x0044874Du) msg = "site_va_wrong;";
        else if (kSiteVa != kGameStateWindowEndVa) msg = "site_not_adjacent_to_game_state;";
        else if (kSiteBytes[0] != 0x83 || kSiteBytes[3] != 0x01 ||
                 kSiteBytes[4] != 0x77 || kSiteBytes[5] != 0x0E) msg = "site_bytes_wrong;";
        else if (kBranchBytes[0] != 0x77 || kBranchBytes[1] != 0x0E) msg = "branch_bytes_wrong;";
        else if (kCompareBytes[0] != 0x83 || kCompareBytes[3] != 0x01) msg = "compare_bytes_wrong;";
        else if (kBranchTakenVa != 0x00448761u) msg = "branch_target_wrong;";
        else if (kFallThroughVa != 0x00448753u) msg = "fallthrough_wrong;";
        else if (kArbiterModeOffset != 0x54u) msg = "arbiter_mode_offset_wrong;";
        else if (kLastStandMode != 3u) msg = "last_stand_mode_wrong;";
        else if (kFrameArbiterOffset != 0x14Cu) msg = "frame_arbiter_offset_wrong;";
        else if (kCallerReturnVa != kCallerSiteVa + 5u) msg = "caller_return_not_after_call;";
        else if (kStubLength != 54u) msg = "stub_length_constant_wrong;";
        else if (kMemberStride != 0x158u) msg = "member_stride_wrong;";
        else if (kMemberFlagOffset != 0x124u) msg = "member_flag_offset_wrong;";
        else if (kFrameVectorBeginOffset != 0x24u) msg = "frame_vector_begin_offset_wrong;";
        else if (kMaxMembers < 3u || kMaxMembers > 64u) msg = "max_members_unreasonable;";
        // the lobby barrier's own pins: the site, the steal, the class and the switch
        else if (kLatchSiteVa != 0x004798A1u) msg = "latch_site_va_wrong;";
        else if (kLatchSteal != 5u) msg = "latch_steal_wrong;";
        else if (kLatchBytes[0] != 0x0F || kLatchBytes[1] != 0xB6 || kLatchBytes[2] != 0x44 ||
                 kLatchBytes[3] != 0x24 || kLatchBytes[4] != 0x04) msg = "latch_site_bytes_wrong;";
        else if (kLatchResumeVa != kLatchSiteVa + kLatchSteal) msg = "latch_resume_not_site_plus_steal;";
        else if (kLatchResumeVa != 0x004798A6u) msg = "latch_resume_wrong;";
        else if (kLatchClassVtable != 0x010954ACu) msg = "latch_class_vtable_wrong;";
        else if (kLatchFrameArgOff != 0x28u || kLatchFrameEcxOff != 0x18u) msg = "latch_frame_offsets_wrong;";
        else if (kLatchStubLength != 27u) msg = "latch_stub_length_wrong;";
        else if (kLatchStubOffPushEcx != 4u || kLatchStubOffHandler != 5u ||
                 kLatchStubOffCall != 10u || kLatchStubOffAddEsp != 12u ||
                 kLatchStubOffReplay != 17u || kLatchStubOffJmpField != 23u)
            msg = "latch_stub_offsets_wrong;";
        else if (kBarrierDefault != 0u) msg = "barrier_default_not_off;";
        else if (lstrcmpA(kBarrierConfigSection, "barrier") != 0) msg = "barrier_section_wrong;";
        else if (lstrcmpA(kBarrierConfigKey, "withhold") != 0) msg = "barrier_key_wrong;";
        else if (lstrcmpA(kFlagFixConfigRelPath, "lss\\start_eligibility_config.ini") != 0)
            msg = "barrier_config_path_wrong;";
        if (msg) for (unsigned i = 0; msg[i] && n + 1 < cap; ++i) detail[n++] = msg[i];
    }

    // the stub, in memory: the whole 54-byte skeleton, at the contract's offsets
    if (!detail[0]) {
        unsigned char code[128];
        unsigned codeVa = (unsigned)(ULONG_PTR)code;   // only used for the rel32 fields
        unsigned len = BuildStub(code, codeVa);
        if (len != kStubLength) msg = "stub_length_wrong;";
        else if (code[0] != 0x9C || code[1] != 0x60 || code[2] != 0x55) msg = "stub_prologue_wrong;";
        else if (code[3] != 0xFF || code[4] != 0x74 || code[5] != 0x24 || code[6] != 0x08) msg = "stub_session_push_wrong;";
        else if (code[7] != 0xB8 || code[12] != 0xFF || code[13] != 0xD0) msg = "stub_call_wrong;";
        else if (code[14] != 0x83 || code[15] != 0xC4 || code[16] != 0x08) msg = "stub_cleanup_wrong;";
        else if (code[17] != 0x89 || code[18] != 0x44 || code[19] != 0x24 || code[20] != 0x1C) msg = "stub_park_wrong;";
        else if (code[21] != 0x61) msg = "stub_popad_wrong;";
        else if (code[22] != 0x8D || code[23] != 0x64 || code[24] != 0x24 || code[25] != 0x04) msg = "stub_lea_wrong;";
        else if (code[26] != 0x85 || code[27] != 0xC0) msg = "stub_test_wrong;";
        else if (code[28] != 0x75 || code[29] != 0x0F) msg = "stub_jnz_wrong;";
        else if (code[30] != 0x83 || code[31] != 0x7D || code[32] != 0xE4 || code[33] != 0x01) msg = "stub_cmp_wrong;";
        else if (code[34] != 0x0F || code[35] != 0x87) msg = "stub_ja_wrong;";
        else if (code[40] != 0xE9) msg = "stub_fall_jmp_wrong;";
        else if (code[45] != 0x83 || code[46] != 0x7D || code[47] != 0xE4 || code[48] != 0x01) msg = "stub_forced_cmp_wrong;";
        else if (code[49] != 0xE9) msg = "stub_forced_jmp_wrong;";
        else if (!StubFieldsConsistent(code, codeVa, len)) msg = "stub_fields_wrong;";
        else if (StubFieldsConsistent(code, codeVa + 0x10000u, len)) msg = "stub_fields_not_checked;";
        if (msg) for (unsigned i = 0; msg[i] && n + 1 < cap; ++i) detail[n++] = msg[i];
    }

    // The ESP model of the emitted bytes (see StubReadSelfTest): the block slot
    // each memory operand names, and the stack the continuation is handed.
    if (!detail[0]) {
        char sd[96];
        int rc = StubReadSelfTest(sd, sizeof(sd));
        if (rc != 0) {
            for (unsigned i = 0; sd[i] && n + 1 < cap; ++i) detail[n++] = sd[i];
        }
    }

    // the two slot indices the game-state telemetry's live-validated code depends on must be the ones
    // this module uses, so a future "fix" of one module cannot silently disagree with the
    // other.
    if (!detail[0]) {
        if (kIdxEsi != kIdxCheckEsiExpected) msg = "idx_esi_wrong;";
        else if (kIdxEax != kIdxCheckEaxExpected) msg = "idx_eax_wrong;";
        if (msg) for (unsigned i = 0; msg[i] && n + 1 < cap; ++i) detail[n++] = msg[i];
    }

    // The session-shape guard's pins: the two field offsets are the game-state telemetry's own
    // (`session+0x1D8` base, `session+0x1E0` count - game-state telemetry 1.2.35's
    // `session_table_base_off` / `session_table_count_off`), the allow-list values are
    // the measured local ones, and the four refusal names are the shared vocabulary.
    if (!detail[0]) {
        if (kSessionTableBaseOffset != 0x1D8u) msg = "session_table_base_offset_wrong;";
        else if (kSessionTableCountOffset != 0x1E0u) msg = "session_table_count_offset_wrong;";
        else if (kSessionTableCountOffset != kSessionTableBaseOffset + 8u)
            msg = "session_table_count_not_base_plus_eight;";
        else if (kShapeMemberCount != 1u) msg = "shape_member_count_wrong;";
        else if (kShapeSessionCount != 0u) msg = "shape_session_count_wrong;";
        else if (lstrcmpA(ShapeCodeName(kShapeGateMemberUnreadable), "gate_member_unreadable") != 0)
            msg = "shape_name_gate_member_unreadable;";
        else if (lstrcmpA(ShapeCodeName(kShapeGateMemberNotOne), "gate_member_not_one") != 0)
            msg = "shape_name_gate_member_not_one;";
        else if (lstrcmpA(ShapeCodeName(kShapeSessionUnreadable), "session_count_unreadable") != 0)
            msg = "shape_name_session_unreadable;";
        else if (lstrcmpA(ShapeCodeName(kShapeSessionNotZero), "session_count_not_zero") != 0)
            msg = "shape_name_session_not_zero;";
        if (msg) for (unsigned i = 0; msg[i] && n + 1 < cap; ++i) detail[n++] = msg[i];
    }

    // Verify all three rel32 fields across 32-bit wrap; reject fields built for
    // a different stub address.
    if (!detail[0]) {
        unsigned char wrapped[128];
        const unsigned kFarVa = 0xFFF00000u;
        unsigned wlen = BuildStub(wrapped, kFarVa);
        if (!StubFieldsConsistent(wrapped, kFarVa, wlen)) msg = "wrapped_stub_rejected;";
        else if (StubFieldsConsistent(wrapped, 0x00400000u, wlen)) msg = "wrapped_stub_misverified;";
        if (msg) for (unsigned i = 0; msg[i] && n + 1 < cap; ++i) detail[n++] = msg[i];
    }

    // Exercise log path acceptance inside the module directory and refusal for
    // other Steam paths without creating or arming either path.
    if (!detail[0]) {
        const char* self = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Dawn of War II - "
                           "Retribution\\LSS\\dow2-last-stand\\modules";
        char cand[MAX_PATH];
        wsprintfA(cand, "%s\\start_eligibility_logs\\start_eligibility-1.log", self);
        unsigned refused = 9u, steam = 9u;
        const char* reason = "seed";
        if (!SteamPath(cand)) msg = "log_self_dir_not_steam_shaped;";
        else if (!LogOpenCandidateIn(self, cand, false, &refused, &steam, &reason))
            msg = "log_self_dir_refused;";
        else if (refused != 0u || steam != 1u || lstrcmpA(reason, "dll_dir_steam_allowed") != 0)
            msg = "log_self_dir_reason_wrong;";
        else {
            const char* other = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Dawn of War II - "
                                "Retribution\\artifacts\\game_state\\vanilla\\start_eligibility_logs\\start_eligibility-1.log";
            refused = 0u; steam = 0u; reason = "seed";
            if (LogOpenCandidateIn(self, other, false, &refused, &steam, &reason))
                msg = "log_other_steam_path_accepted;";
            else if (refused != 1u || steam != 1u || lstrcmpA(reason, "refused_steam") != 0)
                msg = "log_other_steam_path_reason_wrong;";
            else if (UnderDirOf(self, "c:\\program files (x86)\\steam\\steamapps\\common\\dawn of "
                                      "war ii - retribution\\lss\\dow2-last-stand\\modules2\\x.log"))
                msg = "log_prefix_not_whole_component;";
        }
        if (msg) for (unsigned i = 0; msg[i] && n + 1 < cap; ++i) detail[n++] = msg[i];
    }

    // PASS requires that no failure text was appended.
    const int passed = (n == 0);
    if (passed) {
        const char* m = "selftest_ok";
        for (unsigned i = 0; m[i] && n + 1 < cap; ++i) detail[n++] = m[i];
    }
    detail[n] = '\0';                    // the host prints this as a string
    return passed;
}
} // namespace gc

// Export synthetic checks to a 32-bit self-test host outside the game.
extern "C" __declspec(dllexport) int GcSelfTest(char* detail, unsigned cap) {
    return gc::SelfTest(detail, cap);
}

// Exported for the loader: install/uninstall on demand, the counters, and the
// fail-closed proof (GcInstall() must refuse in a non-game process).
extern "C" __declspec(dllexport) int GcInstall() { return gc::Install() ? 1 : 0; }
extern "C" __declspec(dllexport) void GcUninstall() { gc::Uninstall(); }
extern "C" __declspec(dllexport) unsigned GcSites() { return gc::g_sites; }
extern "C" __declspec(dllexport) unsigned GcOverrides() { return gc::g_overrides; }
extern "C" __declspec(dllexport) unsigned GcRefusals() { return gc::g_refusals; }
extern "C" __declspec(dllexport) int GcInstalled() { return gc::g_installed ? 1 : 0; }

// THE BOUNDARY'S OWN REPORT : WHY the log path was accepted or refused,
// for a reader that has no log file to read (a refusal writes nothing at all).  "dll_dir" is the
// ordinary case, "dll_dir_steam_allowed" is the module's own directory inside an installation, and
// "refused_steam" is every other Steam path - the branch that is still refused by name.
extern "C" __declspec(dllexport) const char* GcLogReason() { return gc::g_logReason; }
extern "C" __declspec(dllexport) unsigned GcLogRefused() { return gc::g_logRefused; }
// The two predicates, exported so a host can ask the SAME rule the write path obeys.
extern "C" __declspec(dllexport) unsigned GcSteamPath(const char* p) {
    return gc::SteamPath(p) ? 1u : 0u;
}
extern "C" __declspec(dllexport) unsigned GcUnderSelfDir(const char* p) {
    return gc::UnderSelfDir(p) ? 1u : 0u;
}

// Exported for the static verifier's trace: builds the stub into the caller's
// buffer at the caller's address and reports its length, so the emitted bytes
// can be decoded and simulated without a game and without parsing C++.
extern "C" __declspec(dllexport) unsigned GcBuildStub(unsigned char* out, unsigned stubVa) {
    return gc::BuildStub(out, stubVa);
}

extern "C" __declspec(dllexport) unsigned GcProductSessionGateSelfTest() {
    using namespace gc;
    const unsigned policy = LssProductSessionGateSelfTestV1();
    if (policy) return policy;

    const unsigned savedRequired = g_productSessionRequired;
    const bool savedOverride = g_productSessionTestOverride;
    const unsigned savedSites = g_sites;
    const unsigned savedHeld = g_productSessionHeld;
    g_productSessionRequired = 1u;
    g_productSessionTestOverride = true;
    memset(&g_lssProductSessionTestStateV1, 0, sizeof(g_lssProductSessionTestStateV1));
    g_lssProductSessionTestStateV1.abi_version = LSS_SESSION_STATE_ABI_V1;
    g_lssProductSessionTestStateV1.struct_size = sizeof(LssSessionStateV1);
    g_lssProductSessionTestStateV1.phase = LSS_SESSION_EDITABLE;
    g_lssProductSessionTestStateV1.start_kind = LSS_START_NONE;
    const int verdict = GcGateHandler(0, 0u);
    const bool heldBeforeEngineReads = verdict == 0 && g_sites == savedSites &&
                                       g_productSessionHeld == savedHeld + 1u;
    const unsigned nativeStub = ProductGateStubExecSelfTest();
    g_productSessionRequired = savedRequired;
    g_productSessionTestOverride = savedOverride;
    g_productSessionHeld = savedHeld;
    return heldBeforeEngineReads && nativeStub == 0u ? 0u : (nativeStub ? 20u + nativeStub : 11u);
}

// The self-test host exercises the real handler and emitted stub.
extern "C" __declspec(dllexport) int GcFrameSelfTest(unsigned* detail) {
    return gc::FrameSelfTest(detail);
}

extern "C" __declspec(dllexport) int GcStubExecSelfTest(unsigned* detail) {
    return gc::StubExecSelfTest(detail);
}

// Exported for the self-test host: the second action (the transient per-member
// flag fix-up) on a synthetic copy - both directions of the bound and every guard.
extern "C" __declspec(dllexport) int GcFlagFixSelfTest(unsigned* detail) {
    return gc::FlagFixSelfTest(detail);
}

// Exported for the self-test host: the opt-in withholding switch - the default is
// both actions, the variant is reachable and writes nothing, the count override is
// untouched by it, and the reader reads the documented file and only that file.
extern "C" __declspec(dllexport) int GcFlagFixSwitchSelfTest(unsigned* detail, char* text, unsigned cap) {
    return gc::FlagFixSwitchSelfTest(detail, text, cap);
}

// Exported for the self-test host: the lobby barrier - both actions withheld
// until the latch closes, `visible: 0` never opening it, an odd `this` and an
// unreadable frame failing closed, and the latch stub executed on this CPU.
extern "C" __declspec(dllexport) int GcBarrierSelfTest(unsigned* detail) {
    return gc::BarrierSelfTest(detail);
}
extern "C" __declspec(dllexport) int GcLatchStubExecSelfTest(unsigned* detail) {
    return gc::LatchStubExecSelfTest(detail);
}
extern "C" __declspec(dllexport) unsigned GcBuildLatchStub(unsigned char* out, unsigned stubVa) {
    return gc::BuildLatchStub(out, stubVa);
}
extern "C" __declspec(dllexport) unsigned GcLobbied() { return gc::g_lobbied ? 1u : 0u; }
extern "C" __declspec(dllexport) unsigned GcLatchCalls() { return gc::g_latchCalls; }
extern "C" __declspec(dllexport) unsigned GcBarrierHeld() { return gc::g_barrierHeld; }
extern "C" __declspec(dllexport) unsigned GcWithhold() { return gc::g_barrierWithhold; }
extern "C" __declspec(dllexport) const char* GcWithholdSource() { return gc::g_barrierSrc; }
extern "C" __declspec(dllexport) void GcSetBarrierForTest(unsigned withhold) {
    gc::g_barrierWithhold = (withhold == 1u) ? 1u : 0u;
    gc::g_barrierSet = true;
    gc::g_barrierSrc = "selftest";
}

#if defined(LSS_UNIFIED_RUNTIME)
namespace lss { namespace runtime {
ComponentStatus StartLobbyStartEligibility(const RuntimeContext& context) {
    if (!context.runtime_module || !context.startup_settings)
        return {ComponentState::Failed, "lobby_start_eligibility_context_missing"};
    HMODULE self = 0;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            (LPCSTR)(void*)&StartLobbyStartEligibility, &self) || self != context.runtime_module)
        return {ComponentState::Failed, "lobby_start_eligibility_module_mismatch"};

    char flag[8] = {};
    if (GetEnvironmentVariableA("LSS_START_ELIGIBILITY_SELFTEST", flag, sizeof(flag)) > 0)
        return {ComponentState::SelfTestOnly, "lobby_start_eligibility_selftest_only"};
    if (gc::Install()) return {ComponentState::Ready, "lobby_start_eligibility_ready"};
    return {ComponentState::Failed, "lobby_start_eligibility_install_refused"};
}
ComponentStatus StopLobbyStartEligibility() {
    // The legacy uninstaller does not prove restoration or in-flight drain.
    if (gc::g_installed || gc::g_stub || gc::g_latchInstalled || gc::g_latchStub)
        return {ComponentState::Failed, "lobby_start_eligibility_quiescence_unproven"};
    return {ComponentState::Stopped, "lobby_start_eligibility_stopped"};
}
} } // namespace lss::runtime
#else
BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(0);
        char flag[8];
        flag[0] = '\0';
        if (GetEnvironmentVariableA("LSS_START_ELIGIBILITY_SELFTEST", flag, sizeof(flag)) > 0) {
            char detail[160];
            int ok = gc::SelfTest(detail, sizeof(detail));
            gc::LogInit();
            gc::Log("SELFTEST %s detail=%s", ok ? "ok" : "FAILED", detail);
            return TRUE;
        }
        gc::Install();
    } else if (reason == DLL_PROCESS_DETACH) {
        gc::Uninstall();
    }
    return TRUE;
}
#endif
