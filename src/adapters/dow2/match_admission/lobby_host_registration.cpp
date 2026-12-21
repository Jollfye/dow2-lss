// Last Stand lobby host registration and guarded host-job placement.
//
// ===========================================================================
// WHAT IT DOES, AND WHY (all addresses from the analysed image; SHA-256
// 4CE6423D3D97528A784EDE2A16BB9B671AAC221FDDE1FDDEE5BD060CFD38A50E)
//
// The local one-human start path can encounter an empty host-job store and an
// unset session UID. After its guards pass, this component places the host record
// and UID on the engine thread, reads them back and can roll back its own state.
//
// Gate entry 0x004486EE contains a five-byte mov eax,0xF0E74C followed by
// __SEH_prolog at 0x004486F3. The hook runs on the engine frame thread before
// the gate check; its window is disjoint from the game-state telemetry and gate hooks.
//
// THE EMITTED STUB (21 bytes; offsets are part of the contract):
//
//   off  bytes              meaning
//    0   9C                  pushfd                    ; the engine's flags, saved
//    1   60                  pushad                    ; all eight registers
//    2   B8 <handler>        mov eax, <this module's tick handler>
//    7   FF D0               call eax                  ; __cdecl, no arguments
//    9   61                  popad                     ; every register back
//   10   9D                  popfd                     ; ... and the ENTRY flags
//   11   B8 4C E7 F0 00      mov eax, 0xF0E74C         ; the stolen instruction, replayed
//   16   E9 <rel32>          jmp 0x004486F3            ; resume at __SEH_prolog
//
//   total 21 bytes, stack-neutral (pushfd+pushad are undone by popad+popfd) and
//   flag-exact: the `mov` writes no flags, so 0x004486F3 is entered with exactly
//   the flags vanilla's own `mov eax, 0xF0E74C` would have left there. The rel32
//   wraps modulo 2^32, so a stub allocated on the far side of the address space
//   still resolves. HrStubExecSelfTest EXECUTES these bytes on the real CPU (the
//   GcStubExecSelfTest pattern) - a byte dump cannot show the register handoff,
//   the flags or the stack.
//
// THE STATE MACHINE (exactly one write per process):
//
//   IDLE    guards (section 5) evaluated READ-ONLY every tick. When they all
//           hold: (1) write MatchInternal+0x08/+0x0C = the engine's own live
//           roster uid, (2) call the engine's OWN insert FUN_00558E00 for our
//           record, (3) read both back. Success -> PLACED. Any guard failure
//           refuses WITHOUT WRITING (and retries next tick, because the lobby
//           state legitimately changes while loading). A partial failure after a
//           write -> rollback -> FAILED.
//   PLACED  observe only. Our record gone, or the uid pair no longer ours, or a
//           FOREIGN record carrying our key -> FAILED (a key collision also
//           removes our own record, i.e. fails closed).
//   FAILED  observe only. The module never writes again in that process.
//
// THE INSERT is the engine's own function, never a hand-written container update:
//
//   FUN_00558E00 with EAX = our object, EDI = &store (manager+0xB10), EDX = the
//   key, and ONE stack byte = 0 (the record's +0x04 ownership flag; 0 keeps
//   ownership with this module, so no engine path may ever free our object).
//
//   FUN_00558E00's record, decoded (0x00558E00-0x00558E6B, `ret 4`):
//     +0x00 = EAX = the object                       (0x00558E45)
//     +0x04 = the stack byte                         (0x00558E50)
//     +0x08 = the engine timestamp [0x00F87A38]      (0x00558E3A)
//     +0x0C = EDX                                    (0x00558E58)
//     +0x10 = [Obj+0x14]   *** the pump's key ***     (0x00558E49 -> 0x00558E5C)
//     +0x14 = (whatever the stack held)
//   and it writes [Obj+0x10] = &store (0x00558E31) and returns the key (0x00558E65,
//   `mov eax, esi` where ESI was loaded from [Obj+0x14]).
//
// THE OBJECT (module-owned, one page allocation, zero-filled):
//
//   The engine's HostAsync job is a `basic_string`-derived object: its ctor
//   FUN_005ED680 calls the string builder FUN_00558BE0(this, "HostAsync") at
//   0x005ED6B0 and only then overwrites [this+0] with the job vtable 0x010AF9B0
//   (0x005ED6BE). FUN_00558BE0 (0x00558BE0-0x00558D0C, `ret 8`) is the string
//   layout the engine itself builds:
//     +0x00 = 0x010A9124        the string class vtable        (0x00558C00)
//     +0x04 = char* buffer      (the static empty 0x01085CC2 first) (0x00558C09/0x00558CAF)
//     +0x08 = capacity in bytes (max(0x40, next pow2 >= len+1)) (0x00558C61..0x00558CAC)
//     +0x0C = length = strlen(src)                             (0x00558CCC)
//     +0x10 = 0                                                (0x00558CD4)
//     +0x14 = the string id = [0x0133503C]++                   (0x00558CC2/0x00558CD7/0x00558CDA)
//     +0x18 = 0 (byte)                                         (0x00558CE3)
//   and the store's reader compares exactly that layout: FUN_00558F10 passes
//   EDX = Obj+4 and ECX = the key C string to 0x00544120 (0x00558F3D-0x00558F43),
//   which does `strlen(ECX)` (0x00544120-0x0054412D), compares it with [EDX+8]
//   (= Obj+0x0C, the length) at 0x0054412F and byte-compares against [EDX]
//   (= Obj+4, the buffer) at 0x0054413B ff. The key itself is NOT a string
//   object: 0x010A7978 is the bare literal "HostAsync\0" in .rdata.
//
// ===========================================================================
// WHAT THIS MODULE DOES NOT DO:
//
// Only FUN_00558E00 inserts the host record; store reads are page guarded.
// UID and record placement runs on the engine thread, never during attach.
// At most one owner is active per generation; successors wait for exact-owner
// cleanup, and FAILED remains terminal. Before a write, validate the game image,
// hook bytes, stub/readback, manager and party vtables, single roster member,
// unset UID and empty store. Log-path refusal precedes creation or arming.

#include <windows.h>
#include <stdio.h>
#include "../../../core/session/session_state.h"
#if defined(LSS_UNIFIED_RUNTIME)
#include "../runtime/services/diagnostics_sink.h"
#endif
#if defined(LSS_UNIFIED_RUNTIME)
#include "../runtime/game_image/component_contract.h"
#endif

namespace hr {

// ===========================================================================
// 1. the pinned build, the site, and every address this module uses
// ===========================================================================
const unsigned kImageBase     = 0x00400000u;
const unsigned kTimeDateStamp = 0x57080767u;
const unsigned kSizeOfImage   = 0x01375000u;
const unsigned kMachine       = 0x014Cu;

// --- the hook site: five bytes at 0x004486EE --------------------------------
const unsigned kSiteVa    = 0x004486EEu;   // the gate FUN_004486EE
const unsigned kSiteSteal = 5u;            // `mov eax, 0xF0E74C` is exactly 5 bytes
const unsigned char kSiteBytes[kSiteSteal] = { 0xB8, 0x4C, 0xE7, 0xF0, 0x00 };
const unsigned kSehScopeValue = 0x00F0E74Cu;                 // the operand that is replayed
const unsigned kResumeVa  = 0x004486F3u;   // `call 0x00DAAED4` (__SEH_prolog)
// The resume address is the patch site plus the stolen byte count.
const unsigned kResumeVaExpected = kSiteVa + kSiteSteal;

// The lobby-visibility hook at 0x004798A1 reads the native visibility event.
// The receiver is in ECX and the boolean is at [esp+4]. The notification
// supplies the state because the form does not persist the visibility value.
const unsigned kLatchSiteVa    = 0x004798A1u;
const unsigned kLatchSteal     = 5u;       // `movzx eax, byte ptr [esp + 4]`
const unsigned char kLatchBytes[kLatchSteal] = { 0x0F, 0xB6, 0x44, 0x24, 0x04 };
const unsigned kLatchResumeVa  = 0x004798A6u;   // `push eax` (the printf argument)
const unsigned kLatchResumeVaExpected = kLatchSiteVa + kLatchSteal;
const unsigned kLatchClassVtable = 0x010954ACu;  // what [ECX] must read at the site
const unsigned kLatchFrameArgOff = 0x28u;   // E+4 inside the pushfd/pushad block
const unsigned kLatchFrameEcxOff = 0x18u;   // ECX at the site, from the same block

// Engine object access distinguishes embedded objects from pointers.
//
//   [0x01335030]            a GLOBAL dword holding the manager POINTER
//                           (0x005F0403 `mov eax,[0x1335030]`, then `add eax,0xB10`).
//   manager+0xB10           the host-job store is EMBEDDED: the manager ctor stores
//                           the vtable AT that address (0x0054819C `mov eax,0x10A9A68`
//                           -> 0x005481A1 `mov [ebp+0xB10],eax`), and FUN_00558D30 is
//                           entered with ECX = that address (0x0054864C/5C/6C).
//   manager+0x1908          MatchInternal is EMBEDDED: its constructor stores the
//                           vptr AT that address (0x005485B0 `mov [edi+0x1908],ebp`)
//                           and every other use takes the ADDRESS (`add eax,0x1908`
//                           0x00548064, `lea esi,[eax+0x1908]` 0x0055F852,
//                           `lea eax,[edi+0x1908]` 0x005EC50C, and the vtable-read +
//                           address pair at 0x005F9D14/0x005F9D1D). *** The field is
//                           NOT a pointer to a MatchInternal: reading it as one yields
//                           the vtable 0x010AF9DC and then the vtable's slot 0. ***
//   manager+0x1910/+0x1914  the uid pair (MatchInternal+0x08/+0x0C), VALUES inside the
//                           embedded object (0x005F7864 `mov ecx,[eax+8]` with eax = MI).
//   manager+0x1AF8          the party service is EMBEDDED: FUN_005F7860 loads its
//                           vtable (`mov esi,[eax+0x1AF8]` 0x005F7879) and passes the
//                           ADDRESS as `this` (`add eax,0x1AF8` 0x005F787F, `push eax`
//                           0x005F788C).
//   ps+0x40 / ps+0x48       the roster vector header: +0x40 is a POINTER to the element
//                           array, +0x48 the count. FUN_00588C50 walks it with an
//                           EIGHT-byte stride (0x00588C65 `lea edx,[esi+edx*8]`,
//                           0x00588C96 `add eax,8`).
//   [ps+0x40]               an array slot, and its FIRST DWORD is a POINTER to the
//                           member record (0x00588C80 `mov ecx,[eax]`). *** So the
//                           record is [[ps+0x40]], not [ps+0x40]. ***
//   rec+0x78/+0x24/+0x130/+0x134  VALUES inside that record (0x00588C82/0x00588C8C read
//                           the uid at +0x130/+0x134 through the pointer from the array).
//   [0x0133503C]            a GLOBAL value (the string id), not a pointer.
const unsigned kManagerGlobal        = 0x01335030u;   // RLink::NetworkManagerInternal
const unsigned kMatchInternalOffset  = 0x1908u;       // manager -> EMBEDDED MatchInternal
const unsigned kMiVtable             = 0x010AF9DCu;   // .?AVMatchInternal@RLink@@ (its +0x00)
const unsigned kMiUidLo              = 0x08u;         // the session uid pair, inside it
const unsigned kMiUidHi              = 0x0Cu;
const unsigned kPartyServiceOffset   = 0x1AF8u;       // manager -> EMBEDDED WorldwidePartyService
const unsigned kPartyServiceVtable   = 0x010AB324u;   // .?AVWorldwidePartyService@RLink@@ (its +0x00)
const unsigned kRosterBeginOffset    = 0x40u;         // its roster: POINTER to the array ...
const unsigned kRosterCountOffset    = 0x48u;         // ... and the element count
const unsigned kRosterStride         = 0x08u;         // the array's element stride
const unsigned kRosterStateLive      = 3u;            // [rec+0x78] == 3
const unsigned kRecStateOffset       = 0x78u;
const unsigned kRecLinkOffset        = 0x24u;         // the record's link object
const unsigned kLinkFlagOffset       = 0x22u;         // and its flag byte
const unsigned kRecUidLoOffset       = 0x130u;        // the record's own uid
const unsigned kRecUidHiOffset       = 0x134u;

// --- the host-job store and its records -------------------------------------
const unsigned kStoreOffset   = 0xB10u;               // manager+0xB10
const unsigned kStoreVtable   = 0x010A9A68u;          // .?AVAsyncJobDriver@RLink@@
const unsigned kEngineHostAsyncVtable = 0x010AF9B0u;  // FUN_005ED680 assigns it at 0x005ED6BE
const unsigned kStoreBaseOff  = 0x04u;                // record array base
const unsigned kStoreCountOff = 0x0Cu;                // element count
const unsigned kRecordStride  = 0x18u;                // 24-byte records
const unsigned kRecObjOff     = 0x00u;                // record -> the job object
const unsigned kRecOwnOff     = 0x04u;                // the ownership byte
const unsigned kRecTimeOff    = 0x08u;                // the engine timestamp
const unsigned kRecKeyOff     = 0x10u;                // *** the pump's key ***
const unsigned kRecTailOff    = 0x14u;                // never read by any decoded consumer
const unsigned kInsertVa      = 0x00558E00u;          // the engine's own insert

// FUN_00558BE0 reads and increments the engine string-id counter used for job keys.
const unsigned kSerialCounterVa = 0x0133503Cu;
const unsigned kSerialTopHalf   = 0x80000000u;

const unsigned kUnset = 0xFFFFFFFFu;                  // the engine's "unset uid"

// --- the module-owned object ------------------------------------------------
const unsigned kObjSize        = 0x120u;
const unsigned kObjVtableOff   = 0x00u;   // our own vtable: slot 1 must return non-zero
const unsigned kObjNamePtrOff  = 0x04u;   // char* to "HostAsync\0"
const unsigned kObjNameCapOff  = 0x08u;   // capacity in bytes
const unsigned kObjNameLenOff  = 0x0Cu;   // length = 9
const unsigned kObjStoreOff    = 0x10u;   // the insert writes &store here
const unsigned kObjKeyOff      = 0x14u;   // *** the key the insert copies into rec+0x10 ***
const unsigned kObjHiddenOff   = 0x18u;   // byte: non-zero HIDES the record
const unsigned kObjJoinLoOff   = 0x28u;   // live(JoinAsync,U) / live(DisconnectAsync,U)
const unsigned kObjJoinHiOff   = 0x2Cu;
const unsigned kObjBcOff       = 0xBCu;   // the discriminator's return when +0x110 == 0
const unsigned kObjUidByteOff  = 0x110u;  // byte: non-zero claims a uid -> never returns 0
const unsigned kObjHostLoOff   = 0x118u;  // low host UID field
const unsigned kObjHostHiOff   = 0x11Cu;
const unsigned kObjNameCapValue = 0x40u;  // the engine's own minimum capacity
const char     kObjNameText[]  = "HostAsync";
const unsigned kObjNameLenValue = 9u;

// --- the emitted stub -------------------------------------------------------
const unsigned kStubLength       = 21u;
const unsigned kStubOffHandler   = 2u;    // mov eax, <handler>
const unsigned kStubOffCall      = 7u;    // call eax
const unsigned kStubOffPopad     = 9u;
const unsigned kStubOffPopfd     = 10u;
const unsigned kStubOffReplay    = 11u;   // mov eax, 0xF0E74C
const unsigned kStubOffJmp       = 16u;   // jmp rel32
const unsigned kStubOffJmpField  = 17u;
const unsigned kStubRelFieldSize = 4u;

// --- the emitted LATCH stub (27 bytes: the gate stub plus `mov ecx,esp` / `push ecx` /
//     `add esp,4`, because the latch handler needs the frame base to read [E+4]) -----
const unsigned kLatchStubLength        = 27u;
const unsigned kLatchStubOffPushEcx    = 4u;    // push ecx (the frame pointer argument)
const unsigned kLatchStubOffHandler    = 5u;    // mov eax, <handler>
const unsigned kLatchStubOffCall       = 10u;   // call eax
const unsigned kLatchStubOffAddEsp     = 12u;   // add esp, 4
const unsigned kLatchStubOffPopad      = 15u;
const unsigned kLatchStubOffPopfd      = 16u;
const unsigned kLatchStubOffReplay     = 17u;   // movzx eax, byte ptr [esp+4]
const unsigned kLatchStubOffJmp        = 22u;   // jmp rel32
const unsigned kLatchStubOffJmpField   = 23u;

// --- self-test support: a synthetic engine image ----------------------------
// The module's engine access goes through Eng(va) = va + g_bias, so the self-tests
// can relocate a whole fake engine to a host allocation and drive the REAL guard,
// state-machine, insert-ABI and rollback code. In the game g_bias is 0 and every
// address is the analysed one.
//
// The fake engine embeds MatchInternal at manager+0x1908 and party service
// at manager+0x1AF8. The roster header points to an array whose first element
// points to the member record.
const unsigned kFakeAnchor   = 0x01334000u;   // the VA the fake image starts at
const unsigned kFakeSize     = 0x00040000u;
const unsigned kFakeManager  = kFakeAnchor;   // the fake manager object
const unsigned kFakeMiVa     = kFakeManager + kMatchInternalOffset;  // EMBEDDED (0x01335908)
const unsigned kFakeMiFields = 0x20u;         // room for the fields this module reads
const unsigned kFakeRosterArrayVa = 0x01335D00u;  // the roster's element array (stride 8)
const unsigned kFakeRosterVa = 0x01335E00u;   // the member record the element points at
const unsigned kFakeLinkVa   = 0x01335C00u;   // its link object
const unsigned kFakeArrayVa  = 0x01336000u;   // the store's record array
const unsigned kFakeNativeHostVa = 0x01337000u; // successor engine job for the callback fixture
const unsigned kFakeNativeNameVa = 0x01337180u;
const unsigned kFakeSerial   = 0x00200000u;   // a plausible string-id position
const unsigned kFakeUidLo    = 69057745u;     // the live lobby's uid (RT obs 4.43)
const unsigned kFakeUidHi    = 0u;

// ===========================================================================
// 2. tiny helpers (every engine access is page-guarded)
// ===========================================================================
int g_bias = 0;                       // 0 in the game; set by the self-tests
inline unsigned Eng(unsigned va) { return (unsigned)((int)va + g_bias); }

bool PageState(unsigned va, unsigned len, bool needWrite) {
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((const void*)va, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    const unsigned okRead = (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                             PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY);
    if (!(mbi.Protect & okRead)) return false;
    if (needWrite && !(mbi.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE |
                                      PAGE_EXECUTE_WRITECOPY)))
        return false;
    return ((const unsigned char*)va + len) <= ((const unsigned char*)mbi.BaseAddress + mbi.RegionSize);
}

bool ReadU32(unsigned va, unsigned* out) {
    const unsigned a = Eng(va);
    if (!PageState(a, 4, false)) return false;
    *out = *(const unsigned*)a;
    return true;
}

bool ReadU8(unsigned va, unsigned char* out) {
    const unsigned a = Eng(va);
    if (!PageState(a, 1, false)) return false;
    *out = *(const unsigned char*)a;
    return true;
}

// The host registration object is allocated in this module, so its own flag uses a raw
// address (unlike engine objects in the synthetic image, which go through Eng()).
bool RawWriteU8(unsigned va, unsigned char value) {
    if (!PageState(va, 1, true)) return false;
    *(volatile unsigned char*)va = value;
    return true;
}

// The module's ONLY engine-state writer. Its call sites are the three deliberate
// writes (uid lo, uid hi, store count) and the record moves in the rollback; the
// static verifier counts them.
bool WriteU32(unsigned va, unsigned v) {
    const unsigned a = Eng(va);
    if (!PageState(a, 4, true)) return false;
    *(volatile unsigned*)a = v;
    return true;
}

void HexLine(unsigned va, unsigned len, char* out, unsigned cap) {
    unsigned n = 0;
    for (unsigned i = 0; i < len && n + 4 < cap; ++i) {
        unsigned char b = 0;
        if (!ReadU8(va + i, &b)) {
            out[n++] = '?'; out[n++] = '?';
        } else {
            const char* hex = "0123456789ABCDEF";
            out[n++] = hex[(b >> 4) & 0xF];
            out[n++] = hex[b & 0xF];
        }
        if (i + 1 < len && n + 1 < cap) out[n++] = ' ';
    }
    out[n] = '\0';
}

// ===========================================================================
// 3. logging (plain text; this module's OWN directory, every OTHER Steam path refused)
// ===========================================================================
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
    if (g_logged) return;
    char dll[MAX_PATH];
    if (!ModuleDirOf(dll, sizeof(dll))) return;
    // THE CANDIDATE ORDER AND THE FILE NAMING ARE UNCHANGED: one candidate, built from this module's
    // own directory - `<dll dir>\host_registration_logs\host_registration-<pid>.log`.
    char cand[MAX_PATH + 64];
    wsprintfA(cand, "%s\\host_registration_logs\\host_registration-%lu.log", dll, (unsigned long)GetCurrentProcessId());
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

// Bound formatting to the line buffer and write the terminator explicitly;
// msvcrt _vsnprintf does not terminate a truncated result.
#if defined(LSS_UNIFIED_RUNTIME)
void LogToRuntime(const char* fmt, ...) {
    char line[2048u];
    va_list ap;
    va_start(ap, fmt);
    const int length = _vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (length < 0 || (unsigned)length >= sizeof(line)) return;
    lss::runtime::LastStandDiagnostics().TryWriteLine(
        lss::runtime::DiagnosticChannel::Log, lss::runtime::ComponentId::LobbyHostRegistration,
        line, (unsigned)length);
}
#else
void Log(const char* fmt, ...) {
    if (!g_logged || !g_logPath[0]) return;
    char line[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(line, sizeof(line) - 1, fmt, ap);
    va_end(ap);
    line[sizeof(line) - 1] = '\0';
    HANDLE h = CreateFileA(g_logPath, FILE_APPEND_DATA, FILE_SHARE_READ, 0, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, 0);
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
// 3b. Optional lobby barrier.
// When enabled, host placement waits for LastStandMatchMakingForm visibility.
// Missing or malformed configuration leaves the barrier off.
//
// Only an explicit valid setting enables the barrier.
//
// The legacy carrier uses [barrier] withhold=1.
//
// It is read ONCE, at install, before anything is patched; the hook path reads no
// file (the static verifier checks that), and the source is named in the log.
const char*    kBarrierConfigRelPath = "lss\\host_registration_config.ini";
const char*    kBarrierConfigSection = "barrier";
const char*    kBarrierConfigKey     = "withhold";
const unsigned kBarrierDefault       = 0u;      // 0 = barrier disabled
const char*    kProductConfigSection = "product";
const char*    kProductStartKey = "product_start_required";
unsigned g_productStartRequired = 0u;           // unified runtime opts in; standalone keeps defaults
unsigned g_productStartRefusals = 0u;
bool g_sessionProviderTestOverride = false;     // set only by the executable self-test fixture
unsigned g_lastFreshEditableGeneration = 0u;
int __cdecl FakeSessionQuery(LssSessionStateV1* out, LssU32 size);

unsigned    g_withhold      = kBarrierDefault;  // the effective value
bool        g_withholdSet   = false;            // a well-formed value was read
const char* g_withholdSrc   = "unset";          // ... and where it came from
bool        g_barrierLogged = false;

char g_barrierConfigPath[MAX_PATH];
bool g_barrierConfigPathOk = false;
const char* kBarrierTestLeaf = "host_registration_test_config.ini";
char g_barrierTestPath[MAX_PATH] = { 0 };

// The latch itself: sticky per process, set on the engine's thread, read on the
// engine's thread. Never cleared - there is exactly one arming decision per process,
// and a second lobby page in the same process must not be able to re-open the gate
// after this module has already placed.
volatile bool g_lobbied    = false;
unsigned g_latchCalls      = 0;
unsigned g_latchFalse      = 0;   // logged, NOT required (a first notification of `1` must still latch)
unsigned g_latchTrue       = 0;
unsigned g_latchOddThis    = 0;   // ECX did not carry the form's vtable: fail closed, no latch
unsigned g_latchUnreadable = 0;   // the frame or the argument was not readable: no latch
unsigned g_barrierRefusals = 0;

unsigned char g_latchSaved[kLatchSteal];
void* g_latchStub = 0;
bool g_latchInstalled = false;

bool ResolveBarrierConfigPath(void);

// The self-test's own file: the SAME DIRECTORY the production resolver derived, plus
// the test leaf - never a hard-wired relative path, so the check that drives it proves
// the documented path rather than a path of its own.
bool BuildBarrierTestPath(void) {
    if (g_barrierTestPath[0]) return true;
    if (!g_barrierConfigPathOk && !ResolveBarrierConfigPath()) return false;
    if (!g_barrierConfigPath[0]) return false;
    const char* last = 0;
    for (const char* p = g_barrierConfigPath; *p; ++p) if (*p == '\\' || *p == '/') last = p;
    if (!last) return false;
    const unsigned dirLen = (unsigned)(last - g_barrierConfigPath) + 1u;   // keep the separator
    if (dirLen + (unsigned)lstrlenA(kBarrierTestLeaf) + 1u >= sizeof(g_barrierTestPath)) return false;
    for (unsigned i = 0; i < dirLen; ++i) g_barrierTestPath[i] = g_barrierConfigPath[i];
    g_barrierTestPath[dirLen] = '\0';
    lstrcatA(g_barrierTestPath, kBarrierTestLeaf);
    return true;
}

// Resolve the legacy carrier relative to the loaded module. Keep the workspace
// marker trailing separator; the carrier relative path has no leading separator.
bool ResolveBarrierConfigPath(void) {
    if (g_barrierConfigPathOk) return true;
    char dll[MAX_PATH];
    dll[0] = '\0';
    HMODULE self = 0;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)&ResolveBarrierConfigPath, &self);
    if (!GetModuleFileNameA(self, dll, sizeof(dll))) return false;
    const char* marker = "\\dow2-last-stand\\";       // leading AND trailing separator
    const unsigned mlen = (unsigned)lstrlenA(marker); // measure it, never assume it
    char* hit = 0;
    for (char* p = dll; *p; ++p) {
        if (lstrcmpiA(p, marker) == 0) { hit = p + mlen; break; }
        bool match = true;
        for (unsigned i = 0; i < mlen; ++i) { if (p[i] != marker[i]) { match = false; break; } }
        if (match) { hit = p + mlen; break; }
    }
    if (!hit) return false;
    const unsigned rootLen = (unsigned)(hit - dll);   // includes the trailing separator
    if (rootLen + (unsigned)lstrlenA(kBarrierConfigRelPath) + 1u >= sizeof(g_barrierConfigPath))
        return false;
    for (unsigned i = 0; i < rootLen; ++i) g_barrierConfigPath[i] = dll[i];
    g_barrierConfigPath[rootLen] = '\0';
    lstrcatA(g_barrierConfigPath, kBarrierConfigRelPath);
    g_barrierConfigPathOk = true;
    return true;
}

void BarrierTrimInPlace(char* s) {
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

// Only the single characters 0 and 1 are valid; other values keep the default.
bool BarrierParseBool(const char* v, unsigned* out) {
    if (!v || !*v || v[1] != '\0') return false;
    if (v[0] == '0') { *out = 0u; return true; }
    if (v[0] == '1') { *out = 1u; return true; }
    return false;
}

bool BarrierWriteConfigAt(const char* path, const char* text) {
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const unsigned len = (unsigned)lstrlenA(text);
    const BOOL wroteOk = WriteFile(h, text, len, &wrote, 0);
    CloseHandle(h);
    return wroteOk && wrote == len;
}

// Reads one file into the switch. ALWAYS resets to the default first, so a stale value
// can never survive a failed read, and names the source in g_withholdSrc.
void LoadBarrierConfigAt(const char* path) {
    g_withhold = kBarrierDefault;
    g_withholdSet = false;
    g_withholdSrc = "unset";

    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) { g_withholdSrc = "config_absent"; return; }
    char buf[4096];
    DWORD got = 0;
    const BOOL readOk = ReadFile(h, buf, sizeof(buf) - 1u, &got, 0);
    CloseHandle(h);
    if (!readOk) { g_withholdSrc = "config_unreadable"; return; }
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
        BarrierTrimInPlace(line);
        if (line[0] == ';' || line[0] == '#' || line[0] == '\0') continue;
        if (line[0] == '[') {
            char sec[64];
            unsigned k = 0;
            for (unsigned j = 1u; line[j] && line[j] != ']' && k + 1u < sizeof(sec); ++j) sec[k++] = line[j];
            sec[k] = '\0';
            BarrierTrimInPlace(sec);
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
        BarrierTrimInPlace(key);
        if (lstrcmpiA(key, kBarrierConfigKey) != 0) continue;
        sawKey = true;
        char val[64];
        lstrcpynA(val, line + eq + 1u, sizeof(val));
        BarrierTrimInPlace(val);
        if (!BarrierParseBool(val, &value)) { g_withholdSrc = "config_malformed"; return; }
        parsed = true;
        break;
    }

    if (!sawSection) { g_withholdSrc = "config_section_missing"; return; }
    if (!sawKey)     { g_withholdSrc = "config_key_missing"; return; }
    if (!parsed)     { g_withholdSrc = "config_malformed"; return; }

    g_withhold = value;
    g_withholdSet = true;
    g_withholdSrc = (value == 0u) ? "config_file_off" : "config_file_on";
}

void LoadProductStartConfigAt(const char* path) {
    g_productStartRequired = 0u;
    if (!path || !path[0]) return;
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) return; // keep compiled default when absent
    char buf[4096];
    DWORD got = 0;
    const BOOL readOk = ReadFile(h, buf, sizeof(buf) - 1u, &got, 0);
    CloseHandle(h);
    if (!readOk) return;
    buf[got] = '\0';
    bool inSection = false;
    char line[256];
    unsigned ln = 0u;
    for (unsigned i = 0; i <= got; ++i) {
        const char c = (i < got) ? buf[i] : '\n';
        if (c != '\n' && ln + 1u < sizeof(line)) { line[ln++] = c; continue; }
        line[ln] = '\0'; ln = 0u;
        BarrierTrimInPlace(line);
        if (!line[0] || line[0] == ';' || line[0] == '#') continue;
        if (line[0] == '[') {
            char sec[64]; unsigned n = 0u;
            for (unsigned j = 1u; line[j] && line[j] != ']' && n + 1u < sizeof(sec); ++j) sec[n++] = line[j];
            sec[n] = '\0'; BarrierTrimInPlace(sec);
            inSection = (lstrcmpiA(sec, kProductConfigSection) == 0);
            continue;
        }
        if (!inSection) continue;
        unsigned eq = 0u; while (line[eq] && line[eq] != '=') ++eq;
        if (!line[eq]) continue;
        line[eq] = '\0'; char key[64]; lstrcpynA(key, line, sizeof(key)); BarrierTrimInPlace(key);
        if (lstrcmpiA(key, kProductStartKey) != 0) continue;
        char val[64]; lstrcpynA(val, line + eq + 1u, sizeof(val)); BarrierTrimInPlace(val);
        unsigned parsed = 0u;
        if (!BarrierParseBool(val, &parsed)) {
            g_productStartRequired = 1u; // malformed opt-in fails closed
            return;
        }
        g_productStartRequired = parsed;
        return;
    }
}

bool QuerySessionStateV1(LssQuerySessionStateV1Fn query, LssSessionStateV1* out,
                         const char** reason) {
    if (reason) *reason = "provider_missing";
    if (!query || !out) return false;
    memset(out, 0, sizeof(*out));
    if (!query(out, sizeof(*out))) { if (reason) *reason = "query_failed"; return false; }
    if (out->abi_version != LSS_SESSION_STATE_ABI_V1 || out->struct_size < sizeof(*out)) {
        if (reason) *reason = "abi_mismatch";
        return false;
    }
    if (out->phase != LSS_SESSION_EDITABLE && out->phase != LSS_SESSION_FROZEN) {
        if (reason) *reason = "invalid_phase";
        return false;
    }
    if (reason) *reason = "snapshot_readable";
    return true;
}

bool SessionStateAllowsLocalStart(LssQuerySessionStateV1Fn query, LssSessionStateV1* out,
                                 const char** reason) {
    if (!QuerySessionStateV1(query, out, reason)) return false;
    if (out->phase != LSS_SESSION_FROZEN) { if (reason) *reason = "not_started"; return false; }
    if (out->start_kind == LSS_START_VANILLA_SEARCH) { if (reason) *reason = "vanilla_standdown"; return false; }
    if (out->generation == 0u || out->generation != out->freeze_generation) {
        if (reason) *reason = "generation_mismatch";
        return false;
    }
    if (!LssSessionAllowsLocalWritesV1(out)) { if (reason) *reason = "invalid_snapshot"; return false; }
    if (reason) *reason = "local_start";
    return true;
}

class SessionProviderLease {
public:
    bool Resolve(LssPollEditableSessionV1Fn* poll,
                 LssQuerySessionStateV1Fn* query, const char** reason,
                 int (**pollOpenSyncReady)(void) = 0) const {
    if (poll) *poll = 0;
    if (query) *query = 0;
    if (pollOpenSyncReady) *pollOpenSyncReady = 0;
    if (reason) *reason = "provider_missing";
    if (!poll || !query) return false;
#if defined(LSS_UNIFIED_RUNTIME)
    if (!lease_.available()) return false;
    *query = lease_.providers().query_session;
    *poll = lease_.providers().poll_editable;
    if (pollOpenSyncReady) *pollOpenSyncReady = lease_.providers().poll_host_open_sync_ready;
#else
    HMODULE sessionProvider = GetModuleHandleA(LSS_STANDALONE_SESSION_PROVIDER_MODULE);
    if (!sessionProvider) return false;
    *query = (LssQuerySessionStateV1Fn)GetProcAddress(sessionProvider, "LssQuerySessionStateV1");
    *poll = (LssPollEditableSessionV1Fn)GetProcAddress(sessionProvider, "LssPollEditableSessionV1");
    if (pollOpenSyncReady)
        *pollOpenSyncReady = (int (*)(void))GetProcAddress(sessionProvider, "LssPollHostOpenSyncReadyV1");
#endif
    if (!*poll) { if (reason) *reason = "sampler_missing"; return false; }
    if (!*query) { if (reason) *reason = "query_missing"; return false; }
    if (reason) *reason = "provider_ready";
    return true;
    }
private:
#if defined(LSS_UNIFIED_RUNTIME)
    lss::runtime::LastStandInterfaceProviderLease lease_;
#endif
};

bool ProductSessionAllowsLocalStart(const char** reason, LssSessionStateV1* accepted) {
    if (reason) *reason = "product_gate_off";
    if (g_productStartRequired != 1u) return true;
    LssPollEditableSessionV1Fn poll = 0;
    LssQuerySessionStateV1Fn query = 0;
    int (*pollOpenSyncReady)(void) = 0;
    SessionProviderLease providerLease;
    if (g_sessionProviderTestOverride) {
        query = &FakeSessionQuery;
        if (reason) *reason = "selftest_provider";
    } else if (!providerLease.Resolve(&poll, &query, reason, &pollOpenSyncReady)) return false;
    (void)poll; // preview sampling is serviced separately by the engine-thread hook in every phase
    LssSessionStateV1 state;
    if (!SessionStateAllowsLocalStart(query, &state, reason)) return false;
    if (!g_sessionProviderTestOverride &&
        state.global_mode == LSS_MODE_AI && state.slots[0].kind == LSS_SLOT_HUMAN &&
        (!pollOpenSyncReady || pollOpenSyncReady() != 1)) {
        if (reason) *reason = "open_sync_waiting_ack";
        return false;
    }
    if (g_lastFreshEditableGeneration != 0u &&
        state.generation < g_lastFreshEditableGeneration) {
        if (reason) *reason = "stale_generation";
        return false;
    }
    if (accepted) *accepted = state;
    return true;
}

LssSessionStateV1 g_sessionGateFakeState;
int g_sessionGateFakeAnswers = 1;
int __cdecl FakeSessionQuery(LssSessionStateV1* out, LssU32 size) {
    if (!g_sessionGateFakeAnswers || !out || size < sizeof(*out)) return 0;
    *out = g_sessionGateFakeState;
    return 1;
}

unsigned SessionGateSelfTest() {
    LssSessionStateV1 out;
    const char* why = 0;
    memset(&g_sessionGateFakeState, 0, sizeof(g_sessionGateFakeState));
    if (SessionStateAllowsLocalStart(0, &out, &why) || lstrcmpA(why, "provider_missing") != 0) return 1u;
    g_sessionGateFakeState.abi_version = LSS_SESSION_STATE_ABI_V1;
    g_sessionGateFakeState.struct_size = sizeof(g_sessionGateFakeState);
    g_sessionGateFakeState.phase = LSS_SESSION_EDITABLE;
    g_sessionGateFakeState.start_kind = LSS_START_NONE;
    if (SessionStateAllowsLocalStart(&FakeSessionQuery, &out, &why) || lstrcmpA(why, "not_started") != 0) return 2u;
    g_sessionGateFakeState.phase = LSS_SESSION_FROZEN;
    g_sessionGateFakeState.start_kind = LSS_START_VANILLA_SEARCH;
    if (SessionStateAllowsLocalStart(&FakeSessionQuery, &out, &why) || lstrcmpA(why, "vanilla_standdown") != 0) return 3u;
    g_sessionGateFakeState.start_kind = LSS_START_LOCAL;
    g_sessionGateFakeState.global_mode = LSS_MODE_AI;
    g_sessionGateFakeState.generation = 7u;
    g_sessionGateFakeState.freeze_generation = 7u;
    g_sessionGateFakeState.validity = LSS_SNAPSHOT_SELECTION_VALID;
    if (SessionStateAllowsLocalStart(&FakeSessionQuery, &out, &why) || lstrcmpA(why, "invalid_snapshot") != 0) return 4u;
    g_sessionGateFakeState.validity |= LSS_SNAPSHOT_TUPLE_VALID;
    g_sessionGateFakeState.generation = 0u;
    g_sessionGateFakeState.freeze_generation = 0u;
    if (SessionStateAllowsLocalStart(&FakeSessionQuery, &out, &why) ||
        lstrcmpA(why, "generation_mismatch") != 0) return 5u;
    g_sessionGateFakeState.generation = 0u;
    g_sessionGateFakeState.freeze_generation = 7u;
    if (SessionStateAllowsLocalStart(&FakeSessionQuery, &out, &why) ||
        lstrcmpA(why, "generation_mismatch") != 0) return 6u;
    g_sessionGateFakeState.generation = 7u;
    g_sessionGateFakeState.freeze_generation = 0u;
    if (SessionStateAllowsLocalStart(&FakeSessionQuery, &out, &why) ||
        lstrcmpA(why, "generation_mismatch") != 0) return 7u;
    g_sessionGateFakeState.generation = 7u;
    g_sessionGateFakeState.freeze_generation = 6u;
    if (SessionStateAllowsLocalStart(&FakeSessionQuery, &out, &why) ||
        lstrcmpA(why, "generation_mismatch") != 0) return 8u;
    g_sessionGateFakeState.generation = 7u;
    g_sessionGateFakeState.freeze_generation = 7u;
    if (!SessionStateAllowsLocalStart(&FakeSessionQuery, &out, &why) ||
        lstrcmpA(why, "local_start") != 0) return 9u;
    g_sessionGateFakeState.abi_version++;
    if (SessionStateAllowsLocalStart(&FakeSessionQuery, &out, &why) || lstrcmpA(why, "abi_mismatch") != 0) return 10u;
    return 0u;
}

void LoadBarrierConfig(void) {
#if defined(LSS_UNIFIED_RUNTIME)
    g_withhold = 0u;
    g_withholdSet = true;
    g_withholdSrc = "product_default";
    g_productStartRequired = 1u;
    return;
#else
    if (!ResolveBarrierConfigPath()) {
        g_withhold = kBarrierDefault;
        g_withholdSet = false;
        g_withholdSrc = "no_workspace_marker";
        return;
    }
    LoadBarrierConfigAt(g_barrierConfigPath);
    LoadProductStartConfigAt(g_barrierConfigPath);
#endif
}

// One line, once, at install - what was read and what it means, so a run proves which
// behaviour the module is about to take instead of inferring it from the template.
void LogBarrierConfig(void) {
    if (g_barrierLogged) return;
    g_barrierLogged = true;
    const char* path = g_barrierConfigPathOk ? g_barrierConfigPath : "(unresolved)";
    if (g_withhold == 1u) {
        Log("BARRIER_CONFIG withhold=1 product_start_required=%u src=%s path=%s (THE LATCH IS ACTIVE: this module will not "
            "place until 0x%08X reports visible=1; until then the gate's first term stays false)",
            g_productStartRequired, g_withholdSrc, path, kLatchSiteVa);
    } else {
        Log("BARRIER_CONFIG withhold=0 product_start_required=%u src=%s path=%s (placement follows the configured product start gate; "
            "the latch hook is NOT installed at 0x%08X)",
            g_productStartRequired, g_withholdSrc, path, kLatchSiteVa);
    }
}

// A guarded read that does NOT go through Eng(): the latch handler is handed REAL
// addresses (its own stack frame, and ECX from the engine), which no self-test bias
// may relocate.
bool RawReadU32(unsigned va, unsigned* out) {
    if (!PageState(va, 4, false)) return false;
    *out = *(const volatile unsigned*)va;
    return true;
}

bool RawReadU8(unsigned va, unsigned char* out) {
    if (!PageState(va, 1, false)) return false;
    *out = *(const volatile unsigned char*)va;
    return true;
}

// The self-tests set the switch explicitly, so the operator's own config file can
// never change what they prove. The game path never calls this: `Install()` is the
// only reader of the real switch.
void SetBarrierForTest(unsigned withhold) {
    g_withhold = (withhold == 1u) ? 1u : 0u;
    g_withholdSet = true;
    g_withholdSrc = "selftest";
}

// THE LATCH HANDLER. Called by the emitted stub with the pushfd/pushad block base in
// its one cdecl argument, so `visible` is [frame+0x28] (E+4 at the site) and `this` is
// [frame+0x18] (ECX). It WRITES NOTHING to the engine and calls no engine function; it
// only sets module memory. Fail-closed in every direction: an unreadable frame, an
// unreadable argument, or an ECX that does not carry the form's vtable leaves the latch
// exactly as it was.
extern "C" void HrLatchHandler(const unsigned char* frame) {
    ++g_latchCalls;
    unsigned visible = 0;
    if (!frame || !RawReadU32((unsigned)(ULONG_PTR)frame + kLatchFrameArgOff, &visible)) {
        ++g_latchUnreadable;
        if (g_latchUnreadable <= 4u)
            Log("LATCH_UNREADABLE call=%u frame=0x%08X (no value claimed, the latch is unchanged)",
                g_latchCalls, (unsigned)(ULONG_PTR)frame);
        return;
    }
    unsigned ecx = 0, vt = 0;
    const bool ecxOk = RawReadU32((unsigned)(ULONG_PTR)frame + kLatchFrameEcxOff, &ecx);
    const bool vtOk = ecxOk && RawReadU32(ecx, &vt);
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
            Log("LATCH visible=1 call=%u ecx=0x%08X vt=0x%08X -> LOBBIED (sticky; the gate may be "
                "opened from the next tick on; barrier_refusals_so_far=%u)",
                g_latchCalls, ecx, vt, g_barrierRefusals);
        }
    } else {
        ++g_latchFalse;
        if (g_latchFalse <= 4u)
            Log("LATCH visible=0 call=%u ecx=0x%08X vt=0x%08X (logged, NOT required: only "
                "visible=1 opens the latch)", g_latchCalls, ecx, vt);
    }
}

// ===========================================================================
// 4. the module-owned object
// ===========================================================================
// The vtable the pump dispatches. FUN_00559110 calls slot 1 as `__thiscall` with
// `this` in ECX and must see a NON-ZERO EAX (0x00559193-0x0055919E); slot 0 is the
// deleting destructor the engine's remover and the store dtor call with `push 1`
// (0x005590D0-0x005590D6, 0x00558D91-0x00558D97) - it must exist and must NOT free
// anything: the object is this module's.
//
// A pump snapshot can invoke these callbacks after successful unlink and after
// the active state machine has become terminal. HrObjAlive keeps its return
// decision tied to this object's published fields; its one-shot diagnostic scan
// only masks this same object's hidden byte when a native HostAsync successor is
// stably present behind it in the current store.
// `fastcall` with one argument is exactly the thiscall shape (argument in ECX, no
// stack argument, nothing to pop) and with a second, stack-passed argument exactly
// the deleting destructor's shape (`this` in ECX, the `push 1` popped by the
// callee). The self-test calls both through those shapes.
bool TryMaskNativeHostAsyncSuccessor(void* self);
extern "C" __attribute__((fastcall)) int HrObjAlive(void* self) {
    TryMaskNativeHostAsyncSuccessor(self);
    return 1;
}
extern "C" __attribute__((fastcall)) void HrObjDeletingDtor(void* self, unsigned flags) {
    (void)self; (void)flags;
}
extern "C" __attribute__((fastcall)) void HrObjNoop(void* self) { (void)self; }

// Native snapshots and the store destructor can retain our object pointer after
// a verified unlink. Keep this module mapped until process exit before allowing
// any engine-state placement. The pin is requested on the first engine-thread
// tick, outside DllMain/loader-lock execution.
typedef BOOL (WINAPI *GetModuleHandleExAProc)(DWORD, LPCSTR, HMODULE*);
HMODULE g_moduleInstance = 0;
HMODULE g_pinnedModule = 0;
bool g_modulePinned = false;
GetModuleHandleExAProc g_modulePinApi = &GetModuleHandleExA;

bool TryPinModuleForProcessLifetime(GetModuleHandleExAProc pinApi,
                                   HMODULE expectedModule, HMODULE* pinnedOut) {
    if (pinnedOut) *pinnedOut = 0;
    if (!pinApi || !expectedModule) return false;
    HMODULE pinned = 0;
    const DWORD flags = GET_MODULE_HANDLE_EX_FLAG_PIN |
                        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS;
    const LPCSTR ownAddress = (LPCSTR)(ULONG_PTR)&g_modulePinned;
    if (!pinApi(flags, ownAddress, &pinned) || !pinned || pinned != expectedModule)
        return false;
    if (pinnedOut) *pinnedOut = pinned;
    return true;
}

bool EnsureModulePinnedForPlacement() {
    if (g_modulePinned) return true;
    HMODULE pinned = 0;
    if (!TryPinModuleForProcessLifetime(g_modulePinApi, g_moduleInstance, &pinned)) {
        Log("REFUSED guard=module_residency_unavailable expected=0x%08X returned=0x%08X",
            (unsigned)(ULONG_PTR)g_moduleInstance, (unsigned)(ULONG_PTR)pinned);
        return false;
    }
    g_pinnedModule = pinned; // process-lifetime pin: intentionally never FreeLibrary'd
    g_modulePinned = true;
    Log("MODULE_RESIDENCY pinned=1 module=0x%08X lifetime=process",
        (unsigned)(ULONG_PTR)g_pinnedModule);
    return true;
}

const unsigned kVtableSlots = 16u;
void* g_vtable[kVtableSlots];

char  g_nameText[kObjNameLenValue + 1u];
void* g_obj = 0;                 // our object (module memory, page-aligned)
bool g_objQuarantined = false;   // verified-unlinked allocation retained for stale snapshots
unsigned g_key = 0;              // the key the record carries (== (unsigned)g_obj)
unsigned g_uidLo = 0, g_uidHi = 0;

struct RetiredHostRegistrationOwner {
    RetiredHostRegistrationOwner* next;
    unsigned generation;
    unsigned manager, store, storeBase, record, object, key;
    unsigned uidLo, uidHi, inserts, uidWrites, terminalPhase;
};
RetiredHostRegistrationOwner* g_retiredHostRegistrationOwners = 0; // process-lifetime custody ledger
unsigned g_retiredHostRegistrationOwnerCount = 0u;

void InitVtable() {
    for (unsigned i = 0; i < kVtableSlots; ++i) g_vtable[i] = (void*)&HrObjNoop;
    g_vtable[0] = (void*)&HrObjDeletingDtor;
    g_vtable[1] = (void*)&HrObjAlive;
    for (unsigned i = 0; i < kObjNameLenValue; ++i) g_nameText[i] = kObjNameText[i];
    g_nameText[kObjNameLenValue] = '\0';
}

// Builds the object (zero-filled) and its whole field table. Every value comes
// from the addresses named in section 1; the self-test asserts the table back out
// of the built bytes.
void* BuildObjectAt(void* page) {
    unsigned char* o = (unsigned char*)page;
    for (unsigned i = 0; i < kObjSize; ++i) o[i] = 0;
    *(unsigned*)(o + kObjVtableOff)  = (unsigned)(ULONG_PTR)&g_vtable[0];
    *(unsigned*)(o + kObjNamePtrOff) = (unsigned)(ULONG_PTR)&g_nameText[0];
    *(unsigned*)(o + kObjNameCapOff) = kObjNameCapValue;
    *(unsigned*)(o + kObjNameLenOff) = kObjNameLenValue;
    // +0x10 stays 0: the engine's insert writes &store there.
    *(unsigned*)(o + kObjKeyOff)     = (unsigned)(ULONG_PTR)o;   // the key policy, section 5
    o[kObjHiddenOff] = 0;
    *(unsigned*)(o + kObjJoinLoOff)  = kUnset;
    *(unsigned*)(o + kObjJoinHiOff)  = kUnset;
    *(unsigned*)(o + kObjBcOff)      = 0;
    o[kObjUidByteOff] = 0;
    *(unsigned*)(o + kObjHostLoOff)  = kUnset;
    *(unsigned*)(o + kObjHostHiOff)  = kUnset;
    return page;
}

// A high address is preferred so the key policy's margin over the engine's
// string-id counter is real (section 5); a plain allocation is the fallback, and
// the policy then decides - and refuses if the margin is not there.
void* AllocObjectPage() {
    static const unsigned kCandidates[] = { 0x70000000u, 0x60000000u, 0x50000000u,
                                            0x40000000u, 0x30000000u, 0x20000000u,
                                            0x18000000u };
    for (unsigned i = 0; i < sizeof(kCandidates) / sizeof(kCandidates[0]); ++i) {
        void* p = VirtualAlloc((void*)kCandidates[i], 0x1000, MEM_COMMIT | MEM_RESERVE,
                               PAGE_READWRITE);
        if (p) return p;
    }
    return VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
}

bool BuildObject() {
    if (g_obj) return true;
    InitVtable();
    void* page = AllocObjectPage();
    if (!page) return false;
    g_obj = BuildObjectAt(page);
    g_key = (unsigned)(ULONG_PTR)g_obj;
    return true;
}

void FreeObject() {
    if (!g_obj) return;
    VirtualFree(g_obj, 0, MEM_RELEASE);
    g_obj = 0;
    g_key = 0;
    g_objQuarantined = false;
}

// ===========================================================================
// 5. the key policy, and the guard set every value is logged from
// ===========================================================================
// The pump FUN_00559110 searches the LIVE array for the first record whose
// `record+0x10` equals the snapshot record's `record+0x10` (0x00559182 mov
// edx,[edi+0x10] / 0x00559185 cmp [eax+0x10],edx / 0x0055918A add eax,0x18 /
// 0x0055918D cmp / 0x0055918F jne), and that search is only a LIVENESS gate: the
// object it dispatches and removes always comes from the SNAPSHOT record
// (0x00559193 mov ecx,[edi], 0x005591A0 mov ecx,[edi]) and a record whose key is
// not found is skipped without dispatch (0x00559191 -> 0x005591AA).
//
// record+0x10 is NOT a caller-chosen argument: FUN_00558E00 copies [Obj+0x14] into
// it (0x00558E49 `mov esi,[esi+0x14]` -> 0x00558E5C `mov [esp+0x1C],esi`). So the
// module chooses the key by choosing its own object's +0x14, and the engine copies
// it.
//
// A value that can NEVER be produced by the engine's own job objects cannot be
// shown from the code: engine job keys are the string id [0x0133503C]++ taken at
// name-construction time (FUN_00558BE0 0x00558CC2/0x00558CD7/0x00558CDA, called by
// the HostAsync ctor at 0x005ED6B0), the counter is monotonic (its only two
// references in the image are that read and that increment), and it therefore
// walks through every dword. What CAN be established, and is what this module
// does, is:
//
//   * key := the address of our own object page. It is in no record at insert time
//     (the empty-store guard below) and it is a value the engine's key source has
//     not reached: the module reads the counter and REFUSES to insert unless it is
//     readable, in the bottom half, and strictly BELOW the key - so the run's log
//     carries the exact margin.
//   * the PLACED phase re-checks every tick that the store holds exactly one
//     record, that it is ours, and that no record carrying our key points at a
//     different object; a collision removes our own record and fails closed.
bool DecideKey(unsigned objVa, unsigned serial, unsigned* outKey, const char** why) {
    *outKey = 0;
    if (objVa == 0)               { *why = "obj_null"; return false; }
    if (objVa < 0x00010000u)      { *why = "obj_address_implausible"; return false; }
    if (serial == 0u)             { *why = "serial_counter_zero"; return false; }
    if (serial >= kSerialTopHalf) { *why = "serial_counter_top_half"; return false; }
    if (objVa <= serial)          { *why = "obj_not_above_serial"; return false; }
    *outKey = objVa;
    return true;
}

struct View {
    unsigned manager, store, storeVtable, storeBase, storeCount;
    unsigned mi, miVtable, uidLo, uidHi;
    unsigned ps, psVtable, rosterBegin, rosterCount, rosterElement;
    unsigned rec, recState, recLink, linkFlag, recUidLo, recUidHi;
    unsigned serial;
    const char* fail;             // 0 = every guard held
};

// Where the last guard pass saw the two structures, so the self-test can assert the
// EMBEDDED/pointer decisions directly instead of only their consequences.
unsigned g_seenMiVa = 0, g_seenRosterBegin = 0, g_seenRosterElement = 0, g_seenRecordVa = 0;

// Every guard the design names, evaluated READ-ONLY and in this order, before the
// first write. Each field stays 0 when the read that fills it failed, so the
// refusal line always shows what was known.
//
// The embedded/pointer decisions in here are the ones the audit table above names:
// MatchInternal and the party service are EMBEDDED (their vptr is the dword AT
// manager+0x1908 / manager+0x1AF8, which is exactly what the vtable checks read),
// while the roster header at ps+0x40 is a POINTER to an array whose element 0 is a
// POINTER to the record.
bool Guards(View* v) {
    v->manager = v->store = v->storeVtable = v->storeBase = v->storeCount = 0;
    v->mi = v->miVtable = v->uidLo = v->uidHi = 0;
    v->ps = v->psVtable = v->rosterBegin = v->rosterCount = v->rosterElement = 0;
    v->rec = v->recState = v->recLink = v->linkFlag = v->recUidLo = v->recUidHi = 0;
    v->serial = 0;
    v->fail = "manager_unreadable";
    if (!ReadU32(kManagerGlobal, &v->manager)) return false;
    v->fail = "manager_null";
    if (v->manager == 0) return false;

    v->fail = "store_vtable_unreadable";
    if (!ReadU32(v->manager + kStoreOffset, &v->storeVtable)) return false;
    v->store = v->manager + kStoreOffset;
    v->fail = "store_vtable";
    if (v->storeVtable != kStoreVtable) return false;
    v->fail = "store_count_unreadable";
    if (!ReadU32(v->store + kStoreCountOff, &v->storeCount)) return false;
    v->fail = "store_base_unreadable";
    if (!ReadU32(v->store + kStoreBaseOff, &v->storeBase)) return false;
    v->fail = "store_not_empty";
    if (v->storeCount != 0) return false;

    // MatchInternal is EMBEDDED: the object IS manager+0x1908, so the vtable to
    // check is the dword AT that address (0x005485B0 stores it there).
    v->mi = v->manager + kMatchInternalOffset;
    v->fail = "matchinternal_vtable_unreadable";
    if (!ReadU32(v->mi, &v->miVtable)) return false;
    v->fail = "matchinternal_vtable";
    if (v->miVtable != kMiVtable) return false;
    v->fail = "uid_pair_unreadable";
    if (!ReadU32(v->mi + kMiUidLo, &v->uidLo)) return false;
    if (!ReadU32(v->mi + kMiUidHi, &v->uidHi)) return false;
    v->fail = "uid_already_set";
    if (v->uidLo != kUnset || v->uidHi != kUnset) return false;

    v->fail = "party_service_unreadable";
    if (!ReadU32(v->manager + kPartyServiceOffset, &v->psVtable)) return false;
    v->ps = v->manager + kPartyServiceOffset;
    v->fail = "party_service_vtable";
    if (v->psVtable != kPartyServiceVtable) return false;
    v->fail = "roster_count_unreadable";
    if (!ReadU32(v->ps + kRosterCountOffset, &v->rosterCount)) return false;
    v->fail = "roster_count_not_one";
    if (v->rosterCount != 1u) return false;
    // The roster header at +0x40 is the ARRAY base; element 0 is a POINTER to the
    // member record (FUN_00588C50: stride 8 at 0x00588C65, `mov ecx,[eax]` at
    // 0x00588C80, the uid read through it at 0x00588C82).
    v->fail = "roster_begin_unreadable";
    if (!ReadU32(v->ps + kRosterBeginOffset, &v->rosterBegin)) return false;
    v->fail = "roster_begin_null";
    if (v->rosterBegin == 0) return false;
    v->fail = "roster_element_unreadable";
    if (!ReadU32(v->rosterBegin, &v->rosterElement)) return false;
    v->fail = "roster_element_null";
    if (v->rosterElement == 0) return false;

    v->rec = v->rosterElement;
    v->fail = "roster_record_unreadable";
    if (!ReadU32(v->rec + kRecStateOffset, &v->recState)) return false;
    if (!ReadU32(v->rec + kRecLinkOffset, &v->recLink)) return false;
    if (!ReadU32(v->rec + kRecUidLoOffset, &v->recUidLo)) return false;
    if (!ReadU32(v->rec + kRecUidHiOffset, &v->recUidHi)) return false;
    v->fail = "roster_state_not_live";
    if (v->recState != kRosterStateLive) return false;
    v->fail = "roster_link_null";
    if (v->recLink == 0) return false;
    v->fail = "roster_link_flag_unreadable";
    unsigned char flag = 0;
    if (!ReadU8(v->recLink + kLinkFlagOffset, &flag)) return false;
    v->linkFlag = flag;
    v->fail = "roster_link_flag_zero";
    if (flag == 0) return false;

    v->fail = "serial_counter_unreadable";
    if (!ReadU32(kSerialCounterVa, &v->serial)) return false;
    v->fail = 0;
    // What the guards resolved the two structures to, for the self-test's direct
    // assertions (embedded vs pointed to).
    g_seenMiVa = v->mi;
    g_seenRosterBegin = v->rosterBegin;
    g_seenRosterElement = v->rosterElement;
    g_seenRecordVa = v->rec;
    return true;
}

// ===========================================================================
// 6. the insert call: EAX = obj, EDI = &store, EDX = key, one stack byte = 0
// ===========================================================================
// FUN_00558E00 is entered with its three inputs in registers (decoded in section
// 1) and one dword on the stack, which its `ret 4` removes. The helper below is
// the only place this module transfers control to the engine. It saves the
// registers the engine's helper may clobber (it uses EDI as an input and calls the
// push_back and the engine timestamp), loads EAX/EDI/EDX from ITS OWN stack
// arguments - so no compiler register choice can reorder them - pushes the
// ownership byte 0 and calls through `g_insertVa`.
//
// `g_insertVa` is the engine's FUN_00558E00 in the game and the synthetic engine's
// register-convention target in the self-tests, so the SAME helper (and therefore
// the same register ABI) is exercised in both.
unsigned g_insertVa = kInsertVa;

__attribute__((noinline)) unsigned HrCallInsert(unsigned objVa, unsigned storeVa, unsigned keyVa) {
    // Constraints put the three inputs in EAX/EDI/EDX. Do not derive argument
    // addresses from ESP: the compiler prologue pushes registers.
    unsigned result = 0;
    __asm__ __volatile__ (
        "movl %4, %%ecx\n\t"                 // the target, read before ANY stack change
        "pushl %%ebp\n\t"
        "pushl %%ebx\n\t"
        "pushl %%esi\n\t"
        "pushl %%edi\n\t"
        "pushl $0\n\t"                       // record+0x04 = 0: ownership stays with this module
        "call *%%ecx\n\t"
        "popl %%edi\n\t"
        "popl %%esi\n\t"
        "popl %%ebx\n\t"
        "popl %%ebp\n\t"
        : "=a" (result)
        : "a" (objVa), "D" (storeVa), "d" (keyVa), "m" (g_insertVa)
        : "ecx", "esi", "ebx", "ebp", "memory", "cc");
    return result;
}

// ===========================================================================
// 7. the store, as this module reads it
// ===========================================================================
struct StoreScan {
    bool ok;
    unsigned count, base;
    int ourIndex;                // -1 = our record is not in the live array
    unsigned ourKey;             // the key actually stored in our record
    unsigned foreignCount;
    unsigned foreignObj;         // the first FOREIGN record carrying our key
    unsigned foreignKey;
};

enum ConnectProbeEvent {
    CONNECT_PROBE_ARMED = 1u,
    CONNECT_PROBE_NO_SUCCESSOR = 2u,
    CONNECT_PROBE_HIT = 3u,
    CONNECT_PROBE_MASK_REFUSED = 4u,
    CONNECT_PROBE_MASKED = 5u,
    CONNECT_PROBE_OWNER_ABSENT = 6u
};

enum NativeCandidateNearMiss {
    NATIVE_NEAR_NONE = 0u,
    NATIVE_NEAR_BAD_SHAPE = 1u,
    NATIVE_NEAR_BAD_STORE = 2u,
    NATIVE_NEAR_BAD_ID_KEY = 3u,
    NATIVE_NEAR_HIDDEN = 4u,
    NATIVE_NEAR_BAD_NAME = 5u
};

struct ConnectProbeTrace {
    unsigned owner, store, count, base, ownerIndex;
    unsigned candidate, candidateKey, candidateIndex, event, reason;
};
ConnectProbeTrace g_connectProbeLastTrace = {};
unsigned g_connectProbeArmedOwner = 0u;
unsigned g_connectProbeArmedStore = 0u;

void LogConnectProbe(unsigned event, unsigned reason, unsigned owner, unsigned store,
                     unsigned count, unsigned base, unsigned ownerIndex,
                     unsigned candidateIndex, unsigned candidate, unsigned candidateKey) {
    if (g_connectProbeLastTrace.owner == owner && g_connectProbeLastTrace.store == store &&
        g_connectProbeLastTrace.count == count && g_connectProbeLastTrace.base == base &&
        g_connectProbeLastTrace.ownerIndex == ownerIndex &&
        g_connectProbeLastTrace.candidate == candidate &&
        g_connectProbeLastTrace.candidateKey == candidateKey &&
        g_connectProbeLastTrace.candidateIndex == candidateIndex &&
        g_connectProbeLastTrace.event == event && g_connectProbeLastTrace.reason == reason)
        return;
    g_connectProbeLastTrace.owner = owner;
    g_connectProbeLastTrace.store = store;
    g_connectProbeLastTrace.count = count;
    g_connectProbeLastTrace.base = base;
    g_connectProbeLastTrace.ownerIndex = ownerIndex;
    g_connectProbeLastTrace.candidate = candidate;
    g_connectProbeLastTrace.candidateKey = candidateKey;
    g_connectProbeLastTrace.candidateIndex = candidateIndex;
    g_connectProbeLastTrace.event = event;
    g_connectProbeLastTrace.reason = reason;

    const char* status = event == CONNECT_PROBE_ARMED ? "armed" :
                         event == CONNECT_PROBE_NO_SUCCESSOR ? "no_successor" :
                         event == CONNECT_PROBE_HIT ? "ordered_hit" :
                         event == CONNECT_PROBE_MASK_REFUSED ? "mask_refused" :
                         event == CONNECT_PROBE_MASKED ? "masked" : "owner_absent";
    Log("CONNECT_PREDECESSOR status=%s reason=%u owner=0x%08X owner_key=0x%08X "
        "owner_backlink=0x%08X store=0x%08X count=%u base=0x%08X owner_index=%u "
        "candidate_index=%u candidate=0x%08X candidate_key=0x%08X",
        status, reason, owner, owner, store, store, count, base, ownerIndex,
        candidateIndex, candidate, candidateKey);
}

struct NativeSuccessorSnapshot {
    bool ownerPresent;
    bool candidatePresent;
    unsigned store, count, base, ownerIndex, ownerKey;
    unsigned candidateIndex, candidate, candidateKey, nearMiss, nearCandidate, nearKey, nearIndex;
};

// This deliberately reads only the current driver's ordered records and native
// HostAsync identity fields. It does not call an engine method and never writes a
// native job. `self` is a real module address; addresses stored in the engine's
// driver are game VAs and go through ReadU32/ReadU8 so the same path works in the
// synthetic fixture.
bool ReadNativeSuccessorSnapshot(void* self, NativeSuccessorSnapshot* out) {
    if (!self || !out) return false;
    memset(out, 0, sizeof(*out));
    out->ownerIndex = out->candidateIndex = out->nearIndex = 0xFFFFFFFFu;

    const unsigned selfVa = (unsigned)(ULONG_PTR)self;
    if (selfVa > 0xFFFFFFFFu - kObjHiddenOff) return false;
    unsigned ownVtable = 0, ownName = 0, ownNameLen = 0, ownStore = 0, ownKey = 0;
    unsigned char ownHidden = 0;
    if (!RawReadU32(selfVa + kObjVtableOff, &ownVtable) ||
        !RawReadU32(selfVa + kObjNamePtrOff, &ownName) ||
        !RawReadU32(selfVa + kObjNameLenOff, &ownNameLen) ||
        !RawReadU32(selfVa + kObjStoreOff, &ownStore) ||
        !RawReadU32(selfVa + kObjKeyOff, &ownKey) ||
        !RawReadU8(selfVa + kObjHiddenOff, &ownHidden)) return false;
    if (ownVtable != (unsigned)(ULONG_PTR)&g_vtable[0] ||
        ownName != (unsigned)(ULONG_PTR)&g_nameText[0] || ownNameLen != kObjNameLenValue ||
        ownStore == 0u || ownKey != selfVa || ownHidden != 0u) return false;

    unsigned storeVtable = 0;
    if (!ReadU32(ownStore, &storeVtable) || storeVtable != kStoreVtable ||
        !ReadU32(ownStore + kStoreCountOff, &out->count) ||
        !ReadU32(ownStore + kStoreBaseOff, &out->base)) return false;
    out->store = ownStore;
    if (out->count > 0x1000u || (out->count && !out->base)) return false;
    const unsigned arrayBytes = out->count * kRecordStride;
    if (out->count && out->base > 0xFFFFFFFFu - arrayBytes) return false;

    // First anchor the exact module object in the current store. A stale pump
    // snapshot may still call this callback after unlink; that is not permission
    // to act on whatever now occupies the store.
    for (unsigned i = 0; i < out->count; ++i) {
        const unsigned rec = out->base + i * kRecordStride;
        unsigned recObj = 0, recKey = 0;
        if (!ReadU32(rec + kRecObjOff, &recObj) || !ReadU32(rec + kRecKeyOff, &recKey))
            return false;
        if (recObj == selfVa) {
            if (out->ownerPresent) return false; // duplicate owner record is not a safe anchor
            out->ownerPresent = true;
            out->ownerIndex = i;
            out->ownerKey = recKey;
        }
    }
    if (!out->ownerPresent || out->ownerKey != ownKey) return true;

    // Only a validated native HostAsync row ordered after this exact owner can
    // trigger the one-byte mask. The name, vtable, store backlink, hidden flag,
    // and record key/object id must all agree with the analysed engine object.
    for (unsigned i = out->ownerIndex + 1u; i < out->count; ++i) {
        const unsigned rec = out->base + i * kRecordStride;
        unsigned recObj = 0, recKey = 0;
        if (!ReadU32(rec + kRecObjOff, &recObj) || !ReadU32(rec + kRecKeyOff, &recKey))
            return false;
        if (!recObj || recObj > 0xFFFFFFFFu - kObjHiddenOff) continue;
        unsigned nativeVtable = 0;
        if (!ReadU32(recObj + kObjVtableOff, &nativeVtable)) return false;
        if (nativeVtable != kEngineHostAsyncVtable) continue;

        unsigned namePtr = 0, nameCap = 0, nameLen = 0, nativeStore = 0, nativeId = 0;
        unsigned char hidden = 0;
        if (!ReadU32(recObj + kObjNamePtrOff, &namePtr) ||
            !ReadU32(recObj + kObjNameCapOff, &nameCap) ||
            !ReadU32(recObj + kObjNameLenOff, &nameLen) ||
            !ReadU32(recObj + kObjStoreOff, &nativeStore) ||
            !ReadU32(recObj + kObjKeyOff, &nativeId) ||
            !ReadU8(recObj + kObjHiddenOff, &hidden)) return false;

        unsigned nearMiss = NATIVE_NEAR_NONE;
        if (nameLen != kObjNameLenValue || nameCap < kObjNameLenValue + 1u)
            nearMiss = NATIVE_NEAR_BAD_SHAPE;
        else if (nativeStore != ownStore) nearMiss = NATIVE_NEAR_BAD_STORE;
        else if (recKey != nativeId) nearMiss = NATIVE_NEAR_BAD_ID_KEY;
        else if (hidden != 0u) nearMiss = NATIVE_NEAR_HIDDEN;
        else if (!namePtr || namePtr > 0xFFFFFFFFu - kObjNameLenValue) {
            nearMiss = NATIVE_NEAR_BAD_NAME;
        } else {
            static const char kHostAsyncName[] = "HostAsync";
            for (unsigned j = 0; j <= kObjNameLenValue; ++j) {
                unsigned char c = 0;
                if (!ReadU8(namePtr + j, &c)) return false;
                if (c != (unsigned char)kHostAsyncName[j]) {
                    nearMiss = NATIVE_NEAR_BAD_NAME;
                    break;
                }
            }
        }
        if (nearMiss != NATIVE_NEAR_NONE) {
            if (out->nearMiss == NATIVE_NEAR_NONE) {
                out->nearMiss = nearMiss;
                out->nearCandidate = recObj;
                out->nearKey = recKey;
                out->nearIndex = i;
            }
            continue;
        }
        out->candidatePresent = true;
        out->candidateIndex = i;
        out->candidate = recObj;
        out->candidateKey = recKey;
        break;
    }
    return true;
}

bool SameNativeSuccessorSnapshot(const NativeSuccessorSnapshot* a,
                                 const NativeSuccessorSnapshot* b) {
    return a && b && a->ownerPresent && b->ownerPresent &&
        a->candidatePresent && b->candidatePresent && a->store == b->store &&
        a->count == b->count && a->base == b->base &&
        a->ownerIndex == b->ownerIndex && a->ownerKey == b->ownerKey &&
        a->candidateIndex == b->candidateIndex && a->candidate == b->candidate &&
        a->candidateKey == b->candidateKey;
}

bool TryMaskNativeHostAsyncSuccessor(void* self) {
    if (!self) return false;
    const unsigned selfVa = (unsigned)(ULONG_PTR)self;
    if (selfVa > 0xFFFFFFFFu - kObjHiddenOff) return false;
    unsigned char currentHidden = 0;
    if (!RawReadU8(selfVa + kObjHiddenOff, &currentHidden) || currentHidden != 0u)
        return false;

    NativeSuccessorSnapshot first, second;
    if (!ReadNativeSuccessorSnapshot(self, &first)) {
        LogConnectProbe(CONNECT_PROBE_MASK_REFUSED, 1u, selfVa, 0u, 0u, 0u,
                        0xFFFFFFFFu, 0xFFFFFFFFu, 0u, 0u);
        return false;
    }
    if (!first.ownerPresent) {
        LogConnectProbe(CONNECT_PROBE_OWNER_ABSENT, 0u, selfVa, first.store,
                        first.count, first.base, 0xFFFFFFFFu, 0xFFFFFFFFu, 0u, 0u);
        return false;
    }
    if (g_connectProbeArmedOwner != selfVa || g_connectProbeArmedStore != first.store) {
        g_connectProbeArmedOwner = selfVa;
        g_connectProbeArmedStore = first.store;
        LogConnectProbe(CONNECT_PROBE_ARMED, 0u, selfVa, first.store, first.count,
                        first.base, first.ownerIndex, 0xFFFFFFFFu, 0u, 0u);
    }
    if (!first.candidatePresent) {
        LogConnectProbe(CONNECT_PROBE_NO_SUCCESSOR, first.nearMiss, selfVa, first.store,
                        first.count, first.base, first.ownerIndex, first.nearIndex,
                        first.nearCandidate, first.nearKey);
        return false;
    }

    if (!ReadNativeSuccessorSnapshot(self, &second) ||
        !SameNativeSuccessorSnapshot(&first, &second)) {
        LogConnectProbe(CONNECT_PROBE_MASK_REFUSED, 2u, selfVa, first.store,
                        first.count, first.base, first.ownerIndex, first.candidateIndex,
                        first.candidate, first.candidateKey);
        return false;
    }

    LogConnectProbe(CONNECT_PROBE_HIT, 0u, selfVa, first.store, first.count,
                    first.base, first.ownerIndex, first.candidateIndex,
                    first.candidate, first.candidateKey);
    if (!RawWriteU8(selfVa + kObjHiddenOff, 1u)) {
        LogConnectProbe(CONNECT_PROBE_MASK_REFUSED, 3u, selfVa, first.store,
                        first.count, first.base, first.ownerIndex, first.candidateIndex,
                        first.candidate, first.candidateKey);
        return false;
    }
    unsigned char masked = 0;
    if (!RawReadU8(selfVa + kObjHiddenOff, &masked) || masked != 1u) {
        LogConnectProbe(CONNECT_PROBE_MASK_REFUSED, 4u, selfVa, first.store,
                        first.count, first.base, first.ownerIndex, first.candidateIndex,
                        first.candidate, first.candidateKey);
        return false;
    }
    LogConnectProbe(CONNECT_PROBE_MASKED, 0u, selfVa, first.store, first.count,
                    first.base, first.ownerIndex, first.candidateIndex,
                    first.candidate, first.candidateKey);
    Log("CONNECT_PREDECESSOR_FLAG owner=0x%08X offset=0x%02X old=0x00 new=0x%02X "
        "candidate=0x%08X candidate_key=0x%08X owner_index=%u candidate_index=%u",
        selfVa, kObjHiddenOff, (unsigned)masked, first.candidate, first.candidateKey,
        first.ownerIndex, first.candidateIndex);
    return true;
}

bool ScanStore(unsigned store, unsigned obj, StoreScan* s) {
    s->ok = false; s->count = s->base = 0; s->ourIndex = -1; s->ourKey = 0;
    s->foreignCount = 0; s->foreignObj = 0; s->foreignKey = 0;
    if (!ReadU32(store + kStoreCountOff, &s->count)) return false;
    if (!ReadU32(store + kStoreBaseOff, &s->base)) return false;
    if (s->count > 0x1000u) return false;                    // implausible: refuse
    if (s->count && !s->base) return false;
    for (unsigned i = 0; i < s->count; ++i) {
        const unsigned recVa = s->base + i * kRecordStride;
        unsigned recObj = 0, recKey = 0;
        if (!ReadU32(recVa + kRecObjOff, &recObj)) return false;
        if (!ReadU32(recVa + kRecKeyOff, &recKey)) return false;
        if (recObj == obj && s->ourIndex < 0) {
            s->ourIndex = (int)i;
            s->ourKey = recKey;
        } else {
            ++s->foreignCount;
            if (s->foreignObj == 0 && recKey == g_key && g_key != 0) {
                s->foreignObj = recObj;
                s->foreignKey = recKey;
            }
        }
    }
    s->ok = true;
    return true;
}

// A one-shot fault seam for the synthetic engine fixture below. It is inert in the
// game: only EngineSelfTest arms it, and only record-removal writes consult it.
const unsigned kNoRemoveWriteFault = 0xFFFFFFFFu;
unsigned g_testRemoveWriteFaultAt = kNoRemoveWriteFault;
unsigned g_testRemoveWriteAttempts = 0u;

bool WriteRemovedRecordWord(unsigned va, unsigned value) {
    if (g_testRemoveWriteFaultAt != kNoRemoveWriteFault) {
        if (g_testRemoveWriteAttempts == g_testRemoveWriteFaultAt) {
            g_testRemoveWriteFaultAt = kNoRemoveWriteFault;
            return false;
        }
        ++g_testRemoveWriteAttempts;
    }
    return WriteU32(va, value);
}

bool VerifyOurRecordAbsent(unsigned store, unsigned obj) {
    StoreScan after;
    if (!ScanStore(store, obj, &after)) {
        Log("REVERT_REFUSED guard=record_verify_unreadable store=0x%08X obj=0x%08X",
            store, obj);
        return false;
    }
    if (after.ourIndex >= 0) {
        Log("REVERT_REFUSED guard=record_still_live store=0x%08X index=%d count=%u obj=0x%08X",
            store, after.ourIndex, after.count, obj);
        return false;
    }
    Log("REVERT record absence verified store=0x%08X count=%u obj=0x%08X",
        store, after.count, obj);
    return true;
}

// Remove OUR record: locate it by object pointer, move the remaining records down
// with the engine's 24-byte stride, decrement the count - the same effect as the
// engine's own remover FUN_005590A0 (0x005590C0 `mov ecx,[esi]` / 0x005590C2
// `cmp ecx,ebx` / the 0x005590DE..0x005590E7 compaction / the count in store+0x0C),
// but written by hand: this module must call nothing but the insert. The record is
// removed BEFORE the object is freed, and only when it still points at OUR object.
bool RemoveOurRecord(unsigned store, unsigned obj) {
    StoreScan s;
    if (!ScanStore(store, obj, &s)) {
        Log("REVERT_REFUSED guard=record_scan_unreadable store=0x%08X obj=0x%08X",
            store, obj);
        return false;
    }
    if (s.ourIndex < 0) {
        Log("REVERT no record points at our object 0x%08X (count=%u) - nothing to remove",
            obj, s.count);
        return VerifyOurRecordAbsent(store, obj);
    }
    const unsigned idx = (unsigned)s.ourIndex;
    for (unsigned j = idx; j + 1u < s.count; ++j) {
        for (unsigned k = 0; k < kRecordStride / 4u; ++k) {
            unsigned v = 0;
            if (!ReadU32(s.base + (j + 1u) * kRecordStride + k * 4u, &v)) {
                Log("REVERT_REFUSED guard=record_move_read_failed index=%u word=%u",
                    j, k);
                return false;
            }
            if (!WriteRemovedRecordWord(s.base + j * kRecordStride + k * 4u, v)) {
                Log("REVERT_REFUSED guard=record_move_write_failed index=%u word=%u",
                    j, k);
                return false;
            }
        }
    }
    for (unsigned k = 0; k < kRecordStride / 4u; ++k) {
        if (!WriteRemovedRecordWord(s.base + (s.count - 1u) * kRecordStride + k * 4u, 0)) {
            Log("REVERT_REFUSED guard=record_tail_clear_failed word=%u", k);
            return false;
        }
    }
    if (!WriteU32(store + kStoreCountOff, s.count - 1u)) {
        Log("REVERT_REFUSED guard=record_count_write_failed store=0x%08X", store);
        return false;
    }
    Log("REVERT removed our record: index=%u count=%u -> %u store=0x%08X obj=0x%08X",
        idx, s.count, s.count - 1u, store, obj);
    return VerifyOurRecordAbsent(store, obj);
}

// ===========================================================================
// 8. the state machine
// ===========================================================================
enum Phase { PHASE_IDLE = 0, PHASE_PLACED = 1, PHASE_LOST = 2, PHASE_FAILED = 3 };

Phase g_phase = PHASE_IDLE;
unsigned g_ticks = 0;
unsigned g_refusals = 0;        // guard refusals (the fail-closed counter)
unsigned g_inserts = 0;         // must never exceed 1
unsigned g_uidWrites = 0;
unsigned g_lost = 0;
unsigned g_collisions = 0;
unsigned g_partialFailures = 0;
bool g_installed = false;
unsigned g_reverts = 0;
const char* g_terminalFailureReason = "none"; // first terminal cause; lifecycle observation never clears it
unsigned g_authorizedStartGeneration = 0u;
unsigned g_placedGeneration = 0u;
unsigned g_placedManager = 0u, g_placedStore = 0u, g_placedStoreBase = 0u;
unsigned g_placedRecordVa = 0u, g_placedObjectVa = 0u, g_placedKey = 0u;
unsigned g_placedUidLo = 0u, g_placedUidHi = 0u;

// Session provider sampling is a read-only service on this existing engine-thread hook. It
// continues in every host registration phase so an EDITABLE lobby after a match remains
// observable even while this host registration instance is terminal and cannot safely rearm.
const DWORD kSessionPollIntervalMs = 200u;
DWORD g_lastSessionPollTick = 0u;
bool g_sessionPollClockSet = false;
unsigned g_sessionPollCalls = 0u, g_sessionPollRefusals = 0u;
unsigned g_sessionQueryFailures = 0u;
bool g_sessionObservationValid = false;
LssSessionStateV1 g_lastSessionObservation;
const char* g_sessionLastIssue = "none";
unsigned g_freshEditableObservations = 0u;

// ===========================================================================
// The refusal census tracks each guard and reports a changed refusal name
// independently of the rate limit, without changing guard or write behavior.
//
//   * a refusal is ALSO logged when the guard NAME changes since the last logged
//     one, so a run's refusal history is readable by name from end to end;
//   * every refusal is attributed to its guard by name, and `SUMMARY_REFUSALS` /
//     `REFUSAL_CENSUS` print the whole run's tally - `count` (refusals attributed)
//     beside `logged` (lines actually emitted), so the rate limit's own effect is a
//     printed number instead of an inference.
//
// The name is COPIED into the table, so nothing here depends on a caller passing a
// literal, and the table never grows: past `kMaxGuardNames` distinct names the
// overflow is counted in `other`, so a refusal is never lost and never merged.
// `kGuardNameCap` exceeds the longest guard name in this file, and the failure
// direction of the truncation is over-logging (a truncated name never compares equal
// to its full form), never a missed refusal.
const unsigned kGuardNameCap = 48u;
const unsigned kMaxGuardNames = 24u;

struct GuardTally {
    char name[kGuardNameCap];
    unsigned count;      // refusals attributed to this guard
    unsigned logged;     // REFUSED lines actually emitted for it
};

GuardTally g_guardTally[kMaxGuardNames];
unsigned g_guardTallyUsed = 0;
unsigned g_guardTallyOther = 0;             // refusals whose guard had no free row
char g_lastRefusalName[kGuardNameCap];      // the last guard name LOGGED ("" = none)

bool SameName(const char* a, const char* b) {
    if (!a || !b) return false;
    unsigned i = 0;
    for (; a[i] && b[i]; ++i) if (a[i] != b[i]) return false;
    return a[i] == b[i];
}

void CopyName(char* dst, const char* src) {
    unsigned i = 0;
    if (src) for (; src[i] && i + 1u < kGuardNameCap; ++i) dst[i] = src[i];
    dst[i] = '\0';
}

// Attribute one refusal to its guard. Called only from Refuse(), so the census always
// accounts for every refusal the module made.
void NoteRefusal(const char* name) {
    if (!name || !name[0]) name = "?";
    for (unsigned i = 0; i < g_guardTallyUsed; ++i) {
        if (SameName(g_guardTally[i].name, name)) { ++g_guardTally[i].count; return; }
    }
    if (g_guardTallyUsed < kMaxGuardNames) {
        GuardTally& t = g_guardTally[g_guardTallyUsed++];
        CopyName(t.name, name);
        t.count = 1;
        t.logged = 0;
        return;
    }
    ++g_guardTallyOther;
}

unsigned* TallyLogged(const char* name) {
    for (unsigned i = 0; i < g_guardTallyUsed; ++i)
        if (SameName(g_guardTally[i].name, name)) return &g_guardTally[i].logged;
    return 0;
}

// Log a refusal on the rate limit or a name change. Guards and the barrier
// share this decision and pass their refusal counter as n.
bool ShouldLogRefusal(const char* name, unsigned n) {
    if (n <= 5u || (n % 2000u) == 0u) return true;
    return !SameName(g_lastRefusalName, name);
}

void MarkRefusalLogged(const char* name) {
    CopyName(g_lastRefusalName, name);
    unsigned* logged = TallyLogged(name);
    if (logged) ++*logged;
}

// The only way a refusal is counted: the counter and the census move together, so a
// later refusal path cannot record one without the other.
void Refuse(const char* name) {
    ++g_refusals;
    NoteRefusal(name);
}

// A refusal whose line has NO rate limit - these are emitted on every occurrence, and
// that is unchanged: count it, record the line, and let it become the last logged
// name (so a return to a rate-limited guard afterwards is a name change and is seen).
void RefuseLogged(const char* name) {
    Refuse(name);
    MarkRefusalLogged(name);
}

// The census invariant, as a PURE function of a tally: every refusal attributed exactly
// once (the rows plus the overflow sum to the run's total) and no two rows carrying the
// same name (nothing merged). The self-test applies it to the real census, which must
// hold, and to broken tallies, which must NOT - so the check is proved able to fail
// instead of being a check that cannot.
bool CensusConsistent(const GuardTally* t, unsigned used, unsigned other, unsigned total) {
    unsigned sum = other;
    for (unsigned i = 0; i < used; ++i) {
        sum += t[i].count;
        for (unsigned j = i + 1u; j < used; ++j)
            if (SameName(t[i].name, t[j].name)) return false;
    }
    return sum == total;
}

const char* PhaseName(Phase p) {
    switch (p) {
        case PHASE_IDLE:   return "IDLE";
        case PHASE_PLACED: return "PLACED";
        case PHASE_LOST:   return "LOST";
        default:           return "FAILED";
    }
}

const char* SessionPhaseName(unsigned phase) {
    return phase == LSS_SESSION_EDITABLE ? "EDITABLE" :
           phase == LSS_SESSION_FROZEN ? "FROZEN" : "INVALID";
}

void MarkTerminalFailure(const char* reason) {
    if (g_phase != PHASE_FAILED) {
        g_terminalFailureReason = reason ? reason : "unspecified";
        g_phase = PHASE_FAILED;
    }
}

void NoteSessionIssue(const char* reason) {
    if (!reason) reason = "unknown";
    if (!SameName(g_sessionLastIssue, reason)) {
        Log("SESSION_OBSERVE unavailable=1 reason=%s phase=%s ticks=%u",
            reason, PhaseName(g_phase), g_ticks);
        g_sessionLastIssue = reason;
    }
}

void LogFreshEditableLifecycle(const LssSessionStateV1* state) {
    if (!state) return;
    ++g_freshEditableObservations;

    // Never dereference the saved manager/store/record addresses. Read only the
    // current manager and its current store, and compare the previous object as a
    // numeric identity while scanning the current array.
    unsigned manager = 0u, storeVtable = 0u, uidLo = 0u, uidHi = 0u;
    unsigned store = 0u, count = 0u, base = 0u, rowVa = 0u, rowKey = 0u;
    int managerOk = ReadU32(kManagerGlobal, &manager) && manager != 0u;
    int storeOk = 0, uidOk = 0, oldObjectPresent = 0;
    int oldKeyMatches = 0;
    if (managerOk) {
        store = manager + kStoreOffset;
        uidOk = ReadU32(manager + kMatchInternalOffset + kMiUidLo, &uidLo) &&
                ReadU32(manager + kMatchInternalOffset + kMiUidHi, &uidHi);
        storeOk = ReadU32(store, &storeVtable) && storeVtable == kStoreVtable;
        if (storeOk) {
            StoreScan scan;
            memset(&scan, 0, sizeof(scan));
            scan.ourIndex = -1;
            if (ScanStore(store, g_placedObjectVa, &scan)) {
                count = scan.count;
                base = scan.base;
                if (scan.ourIndex >= 0) {
                    oldObjectPresent = 1;
                    rowVa = base + (unsigned)scan.ourIndex * kRecordStride;
                    rowKey = scan.ourKey;
                    oldKeyMatches = rowKey == g_placedKey;
                }
            } else {
                storeOk = 0;
            }
        }
    }

    Log("LIFECYCLE fresh_editable=1 generation=%u previous_frozen_generation=%u "
        "host_registration_phase=%s terminal_reason=%s poll_calls=%u inserts=%u uidwrites=%u",
        state->generation, g_placedGeneration, PhaseName(g_phase),
        g_terminalFailureReason, g_sessionPollCalls, g_inserts, g_uidWrites);
    Log("LIFECYCLE prior manager=0x%08X store=0x%08X base=0x%08X row=0x%08X "
        "object=0x%08X key=0x%08X uid=%08X:%08X; current manager_ok=%d manager=0x%08X "
        "store_ok=%d store=0x%08X store_vt=0x%08X count=%u base=0x%08X "
        "old_object_present=%d old_key_matches=%d row=0x%08X key=0x%08X "
        "uid_ok=%d uid=%08X:%08X uid_matches=%d retirement=exact_owner_guarded",
        g_placedManager, g_placedStore, g_placedStoreBase, g_placedRecordVa,
        g_placedObjectVa, g_placedKey, g_placedUidLo, g_placedUidHi,
        managerOk ? 1 : 0, manager, storeOk, store, storeVtable, count, base,
        oldObjectPresent, oldKeyMatches, rowVa, rowKey, uidOk, uidLo, uidHi,
        uidOk && uidLo == g_placedUidLo && uidHi == g_placedUidHi ? 1 : 0);
}

bool RetireHostRegistrationOwnerForSuccessor(unsigned nextGeneration);

void ObserveSessionSnapshot(const LssSessionStateV1* state, int pollResult) {
    if (!state) return;
    const bool changed = !g_sessionObservationValid ||
        memcmp(&g_lastSessionObservation, state, sizeof(*state)) != 0;
    if (changed) {
        Log("SESSION_OBSERVE phase=%s generation=%u freeze_generation=%u start_kind=%u "
            "global_mode=%u legacy_mode=%u validity=0x%X host_registration_phase=%s "
            "poll_result=%d ticks=%u",
            SessionPhaseName(state->phase), state->generation, state->freeze_generation,
            state->start_kind, state->global_mode, state->legacy_mode, state->validity,
            PhaseName(g_phase), pollResult, g_ticks);
        g_lastSessionObservation = *state;
        g_sessionObservationValid = true;
    }
    g_sessionLastIssue = "none";

    if (state->phase == LSS_SESSION_EDITABLE && g_placedGeneration != 0u &&
        state->generation > g_placedGeneration &&
        state->generation > g_lastFreshEditableGeneration) {
        g_lastFreshEditableGeneration = state->generation;
        LogFreshEditableLifecycle(state);
        RetireHostRegistrationOwnerForSuccessor(state->generation);
    }
}

bool PollAndObserveSession(LssPollEditableSessionV1Fn poll,
                           LssQuerySessionStateV1Fn query) {
    if (!poll || !query) {
        NoteSessionIssue("provider_missing");
        return false;
    }
    ++g_sessionPollCalls;
    const int pollResult = poll(); // guarded provider call; caller owns the engine thread
    if (!pollResult) ++g_sessionPollRefusals;
    LssSessionStateV1 state;
    const char* reason = "query_failed";
    if (!QuerySessionStateV1(query, &state, &reason)) {
        ++g_sessionQueryFailures;
        NoteSessionIssue(reason);
        return false;
    }
    ObserveSessionSnapshot(&state, pollResult);
    return true;
}

bool SessionPollDue(DWORD now) {
    if (g_sessionPollClockSet && (DWORD)(now - g_lastSessionPollTick) < kSessionPollIntervalMs)
        return false;
    g_sessionPollClockSet = true;
    g_lastSessionPollTick = now;
    return true;
}

void ResetSessionPollClock() {
    g_lastSessionPollTick = 0u;
    g_sessionPollClockSet = false;
}

void ObserveSessionProvider() {
    if (g_productStartRequired != 1u) return;
    if (!SessionPollDue(GetTickCount())) return;

    LssPollEditableSessionV1Fn poll = 0;
    LssQuerySessionStateV1Fn query = 0;
    const char* reason = "provider_missing";
    SessionProviderLease providerLease;
    if (!providerLease.Resolve(&poll, &query, &reason)) {
        NoteSessionIssue(reason);
        return;
    }
    PollAndObserveSession(poll, query);
}

void LogRefusal(const View& v) {
    const char* name = v.fail ? v.fail : "?";
    if (!ShouldLogRefusal(name, g_refusals)) return;
    MarkRefusalLogged(name);
    Log("REFUSED guard=%s manager=0x%08X store=0x%08X store_vt=0x%08X count=%u "
        "mi=0x%08X mi_vt=0x%08X uid=%08X:%08X ps=0x%08X ps_vt=0x%08X roster=%u "
        "rbegin=0x%08X relem=0x%08X rec=0x%08X state=%u link=0x%08X linkflag=%u "
        "recuid=%08X:%08X serial=0x%08X refusals=%u",
        name, v.manager, v.store, v.storeVtable, v.storeCount,
        v.mi, v.miVtable, v.uidLo, v.uidHi, v.ps, v.psVtable, v.rosterCount,
        v.rosterBegin, v.rosterElement, v.rec, v.recState, v.recLink, v.linkFlag,
        v.recUidLo, v.recUidHi, v.serial, g_refusals);
}

// The rollback: our record out of the store, the uid pair back to a safe outcome,
// and any published object quarantined because the pump's copied snapshot has no
// proven drain signal. Unpublished allocations remain safe to free.
void Rollback(const char* reason) {
    Log("REVERT begin reason=%s phase=%s inserts=%u uidwrites=%u obj=0x%08X key=0x%08X",
        reason, PhaseName(g_phase), g_inserts, g_uidWrites, (unsigned)(ULONG_PTR)g_obj, g_key);
    if (!g_obj) {
        Log("REVERT no module object remains");
        return;
    }
    if (g_inserts > 0u || g_uidWrites > 0u) {
        unsigned manager = 0;
        if (!g_placedManager || !g_placedStore) {
            Log("REVERT_REFUSED guard=cleanup_owner_missing manager=0x%08X store=0x%08X",
                g_placedManager, g_placedStore);
            return;
        }
        if (!ReadU32(kManagerGlobal, &manager) || manager == 0u) {
            Log("REVERT_REFUSED guard=cleanup_manager_unreadable captured=0x%08X",
                g_placedManager);
            return;
        }
        if (manager != g_placedManager) {
            Log("REVERT_REFUSED guard=cleanup_manager_changed captured=0x%08X current=0x%08X",
                g_placedManager, manager);
            return;
        }
        const unsigned store = manager + kStoreOffset;
        if (store != g_placedStore) {
            Log("REVERT_REFUSED guard=cleanup_store_changed captured=0x%08X current=0x%08X",
                g_placedStore, store);
            return;
        }

        const unsigned obj = (unsigned)(ULONG_PTR)g_obj;
        if (g_inserts > 0u) {
            if (!RemoveOurRecord(store, obj)) {
                Log("REVERT_REFUSED guard=record_removal_unconfirmed store=0x%08X obj=0x%08X; "
                    "retaining allocation and uid state", store, obj);
                return;
            }
        } else if (!VerifyOurRecordAbsent(store, obj)) {
            Log("REVERT_REFUSED guard=record_absence_unconfirmed store=0x%08X obj=0x%08X; "
                "retaining allocation and uid state", store, obj);
            return;
        }

        // MatchInternal is EMBEDDED at manager+0x1908, so the uid pair is at
        // manager+0x1910/+0x1914 - never at a pointer read out of that field. Record
        // absence has been verified above before either the uid or the allocation changes.
        if (g_uidWrites > 0u) {
            const unsigned mi = manager + kMatchInternalOffset;
            unsigned lo = 0, hi = 0;
            if (!ReadU32(mi + kMiUidLo, &lo) || !ReadU32(mi + kMiUidHi, &hi)) {
                Log("REVERT_REFUSED guard=cleanup_uid_unreadable mi=0x%08X; retaining allocation",
                    mi);
                return;
            }
            if (lo == g_uidLo && hi == g_uidHi) {
                if (!WriteU32(mi + kMiUidLo, kUnset) || !WriteU32(mi + kMiUidHi, kUnset)) {
                    Log("REVERT_REFUSED guard=cleanup_uid_restore_failed mi=0x%08X; "
                        "retaining allocation", mi);
                    return;
                }
                unsigned loAfter = 0, hiAfter = 0;
                if (!ReadU32(mi + kMiUidLo, &loAfter) || !ReadU32(mi + kMiUidHi, &hiAfter) ||
                    loAfter != kUnset || hiAfter != kUnset) {
                    Log("REVERT_REFUSED guard=cleanup_uid_restore_unverified mi=0x%08X "
                        "uid=%08X:%08X; retaining allocation", mi, loAfter, hiAfter);
                    return;
                }
                Log("REVERT uid pair restored to -1:-1 (was %08X:%08X)", lo, hi);
            } else {
                // The engine has taken the uid over: leave it alone. Writing -1:-1 over
                // a value this module did not write would undo an engine write.
                Log("REVERT uid pair left as found (%08X:%08X, ours was %08X:%08X)",
                    lo, hi, g_uidLo, g_uidHi);
            }
        }
    } else {
        // With no engine-state write, this allocation has never been published.
        Log("REVERT unpublished object: no engine state was written");
    }

    // The store is clear and the uid reached a safe outcome, but neither proves
    // a pump snapshot already copied our object pointer has drained. Keep a
    // published allocation for process lifetime; callbacks remain stateless so
    // a late native call cannot observe new run state. An object that was never
    // published cannot be present in an engine snapshot and remains safe to free.
    if (g_inserts > 0u || g_uidWrites > 0u) {
        g_objQuarantined = true;
        Log("RETIRED allocation_quarantined=1 obj=0x%08X module_pinned=%u consumer_drain=unproven",
            (unsigned)(ULONG_PTR)g_obj, g_modulePinned ? 1u : 0u);
    } else {
        Log("RETIRED allocation_unpublished=1 obj=0x%08X; freeing unreferenced allocation",
            (unsigned)(ULONG_PTR)g_obj);
        FreeObject();
    }
    ++g_reverts;
    Log("REVERTED reason=%s phase=%s inserts=%u uidwrites=%u",
        reason, PhaseName(g_phase), g_inserts, g_uidWrites);
}

void ResetActiveOwnerForSuccessor(void) {
    g_obj = 0;
    g_objQuarantined = false;
    g_key = 0u;
    g_uidLo = g_uidHi = 0u;
    g_phase = PHASE_IDLE;
    g_ticks = g_refusals = g_inserts = g_uidWrites = 0u;
    g_lost = g_collisions = g_partialFailures = g_reverts = 0u;
    g_terminalFailureReason = "none";
    g_authorizedStartGeneration = g_placedGeneration = 0u;
    g_placedManager = g_placedStore = g_placedStoreBase = 0u;
    g_placedRecordVa = g_placedObjectVa = g_placedKey = 0u;
    g_placedUidLo = g_placedUidHi = 0u;
    memset(&g_connectProbeLastTrace, 0, sizeof(g_connectProbeLastTrace));
    g_connectProbeArmedOwner = g_connectProbeArmedStore = 0u;
    g_productStartRefusals = 0u;
    g_testRemoveWriteFaultAt = kNoRemoveWriteFault;
    g_testRemoveWriteAttempts = 0u;
    g_lastRefusalName[0] = '\0';
    memset(g_guardTally, 0, sizeof(g_guardTally));
    g_guardTallyUsed = g_guardTallyOther = 0u;
}

bool RetireHostRegistrationOwnerForSuccessor(unsigned nextGeneration) {
    if (g_placedGeneration == 0u || nextGeneration <= g_placedGeneration) return true;
    if (!g_obj || g_placedObjectVa != (unsigned)(ULONG_PTR)g_obj) {
        MarkTerminalFailure("retirement_owner_missing");
        Log("GENERATION_RETIRE_REFUSED reason=owner_missing next=%u placed=%u obj=0x%08X "
            "placed_obj=0x%08X; retaining current custody",
            nextGeneration, g_placedGeneration, (unsigned)(ULONG_PTR)g_obj, g_placedObjectVa);
        return false;
    }

    const bool published = g_inserts > 0u || g_uidWrites > 0u;
    RetiredHostRegistrationOwner* entry = 0;
    if (published) {
        entry = (RetiredHostRegistrationOwner*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*entry));
        if (!entry) {
            MarkTerminalFailure("retirement_ledger_unavailable");
            Log("GENERATION_RETIRE_REFUSED reason=ledger_unavailable next=%u placed=%u obj=0x%08X; "
                "retaining current custody",
                nextGeneration, g_placedGeneration, (unsigned)(ULONG_PTR)g_obj);
            return false;
        }
    }

    const unsigned priorGeneration = g_placedGeneration;
    const unsigned priorReverts = g_reverts;
    Rollback("fresh_editable_generation");
    if (g_reverts != priorReverts + 1u || (published && (!g_obj || !g_objQuarantined || !g_modulePinned))) {
        if (entry) HeapFree(GetProcessHeap(), 0, entry);
        MarkTerminalFailure("retirement_unverified");
        Log("GENERATION_RETIRE_REFUSED reason=retirement_unverified next=%u placed=%u "
            "phase=%s obj=0x%08X quarantined=%u; retaining current custody",
            nextGeneration, priorGeneration, PhaseName(g_phase),
            (unsigned)(ULONG_PTR)g_obj, g_objQuarantined ? 1u : 0u);
        return false;
    }

    if (published) {
        entry->generation = priorGeneration;
        entry->manager = g_placedManager;
        entry->store = g_placedStore;
        entry->storeBase = g_placedStoreBase;
        entry->record = g_placedRecordVa;
        entry->object = (unsigned)(ULONG_PTR)g_obj;
        entry->key = g_placedKey;
        entry->uidLo = g_placedUidLo;
        entry->uidHi = g_placedUidHi;
        entry->inserts = g_inserts;
        entry->uidWrites = g_uidWrites;
        entry->terminalPhase = (unsigned)g_phase;
        entry->next = g_retiredHostRegistrationOwners;
        g_retiredHostRegistrationOwners = entry;
        ++g_retiredHostRegistrationOwnerCount;
    }

    Log("GENERATION_RETIRED old=%u next=%u published=%u object=0x%08X key=0x%08X "
        "quarantined=%u retained_owners=%u",
        priorGeneration, nextGeneration, published ? 1u : 0u,
        published ? entry->object : 0u, published ? entry->key : 0u,
        published && g_objQuarantined ? 1u : 0u, g_retiredHostRegistrationOwnerCount);
    ResetActiveOwnerForSuccessor();
    return true;
}

// ---- IDLE: the barrier, the guards, then the two writes --------------------
void TickIdle() {
    // A native pump snapshot or store teardown can call into this object's
    // module-static vtable after its record is unlinked. Refuse before any
    // allocation or engine read/write unless this module is pinned to exit.
    if (!EnsureModulePinnedForPlacement()) {
        MarkTerminalFailure("module_residency_unavailable");
        return;
    }
    if (g_productStartRequired == 1u) {
        const char* reason = "unknown";
        LssSessionStateV1 startState;
        if (!ProductSessionAllowsLocalStart(&reason, &startState)) {
            ++g_productStartRefusals;
            if (ShouldLogRefusal("product_start_required", g_productStartRefusals)) {
                MarkRefusalLogged("product_start_required");
                Log("REFUSED guard=product_start_required reason=%s ticks=%u (session provider must provide a "
                    "valid frozen LOCAL snapshot; no engine state was read or written)",
                    reason ? reason : "unknown", g_ticks);
            }
            return;
        }
        g_authorizedStartGeneration = startState.generation;
    }
    // THE BARRIER FIRST, and before the guards: with the switch on, this module does
    // not even READ the engine until the lobby is the active screen. Nothing is written
    // and nothing is read, so a withheld run cannot leave a trace of its own making.
    if (g_withhold == 1u && !g_lobbied) {
        Refuse("lobby_not_current");
        ++g_barrierRefusals;
        if (ShouldLogRefusal("lobby_not_current", g_barrierRefusals)) {
            MarkRefusalLogged("lobby_not_current");
            Log("REFUSED guard=lobby_not_current phase=PRE ticks=%u latch_calls=%u seen_false=%u "
                "lobbied=0 odd_this=%u unreadable=%u withhold=1 refusals=%u (nothing was read and "
                "nothing was written; the gate stays shut until 0x%08X reports visible=1)",
                g_ticks, g_latchCalls, g_latchFalse, g_latchOddThis, g_latchUnreadable, g_refusals,
                kLatchSiteVa);
        }
        return;
    }
    View v;
    if (!Guards(&v)) {
        Refuse(v.fail);
        LogRefusal(v);
        return;
    }
    if (!BuildObject()) {
        RefuseLogged("object_allocation_failed");
        Log("REFUSED guard=object_allocation_failed");
        return;
    }
    unsigned key = 0;
    const char* why = 0;
    if (!DecideKey((unsigned)(ULONG_PTR)g_obj, v.serial, &key, &why)) {
        RefuseLogged("key_policy");
        Log("REFUSED guard=key_policy reason=%s obj=0x%08X serial=0x%08X refusals=%u",
            why ? why : "?", (unsigned)(ULONG_PTR)g_obj, v.serial, g_refusals);
        return;
    }
    Log("KEY key=0x%08X obj=0x%08X serial=0x%08X margin=0x%08X (the engine's own job keys "
        "are the string id [0x%08X]++, which is monotonic)",
        key, (unsigned)(ULONG_PTR)g_obj, v.serial, key - v.serial, kSerialCounterVa);

    // Re-read the two pre-write facts at the last moment, then write.
    unsigned uidLo = 0, uidHi = 0, count = 0;
    if (!ReadU32(v.mi + kMiUidLo, &uidLo) || !ReadU32(v.mi + kMiUidHi, &uidHi) ||
        !ReadU32(v.store + kStoreCountOff, &count)) {
        RefuseLogged("prewrite_reread_failed");
        Log("REFUSED guard=prewrite_reread_failed mi=0x%08X store=0x%08X", v.mi, v.store);
        return;
    }
    if (uidLo != kUnset || uidHi != kUnset || count != 0u) {
        RefuseLogged("state_changed_before_write");
        Log("REFUSED guard=state_changed_before_write uid=%08X:%08X count=%u", uidLo, uidHi, count);
        return;
    }

    // Pin the exact owner before the first engine write. Rollback refuses to use a
    // replacement manager or a different store if either identity changes later.
    g_placedManager = v.manager;
    g_placedStore = v.store;

    // ---- WRITE 1: the session uid pair --------------------------------------
    if (!WriteU32(v.mi + kMiUidLo, v.recUidLo) || !WriteU32(v.mi + kMiUidHi, v.recUidHi)) {
        RefuseLogged("uid_write_failed");
        Log("REFUSED guard=uid_write_failed mi=0x%08X uid=%08X:%08X", v.mi, v.recUidLo, v.recUidHi);
        return;
    }
    g_uidLo = v.recUidLo;
    g_uidHi = v.recUidHi;
    ++g_uidWrites;

    // ---- WRITE 2: the engine's own insert -----------------------------------
    ++g_inserts;
    const unsigned ret = HrCallInsert((unsigned)(ULONG_PTR)g_obj, v.store, key);

    // ---- read both back -----------------------------------------------------
    StoreScan s;
    unsigned lo2 = 0, hi2 = 0;
    const bool scanOk = ScanStore(v.store, (unsigned)(ULONG_PTR)g_obj, &s);
    const bool uidOk = ReadU32(v.mi + kMiUidLo, &lo2) && ReadU32(v.mi + kMiUidHi, &hi2);
    if (!scanOk || s.ourIndex < 0 || s.count != 1u || s.ourKey != key ||
        !uidOk || lo2 != g_uidLo || hi2 != g_uidHi) {
        ++g_partialFailures;
        Log("PARTIAL_FAILURE scan_ok=%d index=%d count=%u ourkey=0x%08X key=0x%08X "
            "uid_ok=%d uid=%08X:%08X want=%08X:%08X insert_ret=0x%08X",
            scanOk ? 1 : 0, s.ourIndex, s.count, s.ourKey, key, uidOk ? 1 : 0,
            lo2, hi2, g_uidLo, g_uidHi, ret);
        Rollback("partial_failure");
        MarkTerminalFailure("partial_failure");
        return;
    }
    g_placedGeneration = g_authorizedStartGeneration;
    g_placedManager = v.manager;
    g_placedStore = v.store;
    g_placedStoreBase = s.base;
    g_placedRecordVa = s.base + (unsigned)s.ourIndex * kRecordStride;
    g_placedObjectVa = (unsigned)(ULONG_PTR)g_obj;
    g_placedKey = key;
    g_placedUidLo = g_uidLo;
    g_placedUidHi = g_uidHi;
    g_phase = PHASE_PLACED;
    Log("PLACED uid=%08X:%08X store=0x%08X count=%u base=0x%08X obj=0x%08X rec=0x%08X "
        "reckey=0x%08X key=0x%08X insert_ret=0x%08X (the insert returns the key, 0x00558E65)",
        g_uidLo, g_uidHi, v.store, s.count, s.base, (unsigned)(ULONG_PTR)g_obj,
        s.base + (unsigned)s.ourIndex * kRecordStride, s.ourKey, key, ret);
}

// ---- PLACED: observe, and fail closed on any change ------------------------
void TickPlaced() {
    unsigned manager = 0;
    if (!ReadU32(kManagerGlobal, &manager) || manager == 0) {
        ++g_lost;
        Log("LOST reason=manager_unreadable");
        MarkTerminalFailure("manager_unreadable");
        return;
    }
    const unsigned store = manager + kStoreOffset;
    StoreScan s;
    if (!ScanStore(store, (unsigned)(ULONG_PTR)g_obj, &s)) {
        ++g_lost;
        Log("LOST reason=store_unreadable store=0x%08X", store);
        MarkTerminalFailure("store_unreadable");
        return;
    }
    if (s.ourIndex < 0) {
        ++g_lost;
        Log("LOST reason=record_gone store=0x%08X count=%u ourkey=0x%08X key=0x%08X",
            store, s.count, s.ourKey, g_key);
        MarkTerminalFailure("record_gone");
        return;
    }
    if (s.ourKey != g_key) {
        ++g_lost;
        Log("LOST reason=record_key_changed rec_key=0x%08X key=0x%08X", s.ourKey, g_key);
        MarkTerminalFailure("record_key_changed");
        return;
    }
    if (s.foreignObj != 0) {
        ++g_collisions;
        Log("COLLISION another record carries our key 0x%08X: obj=0x%08X (ours 0x%08X, "
            "count=%u) - removing our record and failing closed",
            g_key, s.foreignObj, (unsigned)(ULONG_PTR)g_obj, s.count);
        Rollback("key_collision");
        MarkTerminalFailure("key_collision");
        return;
    }
    if (s.count > 1u) {
        Log("FOREIGN store holds %u records (ours + %u engine record(s)); no key collides "
            "with 0x%08X", s.count, s.foreignCount, g_key);
    }
    unsigned lo = 0, hi = 0;
    if (!ReadU32(manager + kMatchInternalOffset + kMiUidLo, &lo) ||
        !ReadU32(manager + kMatchInternalOffset + kMiUidHi, &hi)) {
        ++g_lost;
        Log("LOST reason=uid_unreadable mi=0x%08X", manager + kMatchInternalOffset);
        MarkTerminalFailure("uid_unreadable");
        return;
    }
    if (lo != g_uidLo || hi != g_uidHi) {
        ++g_lost;
        Log("LOST reason=uid_changed uid=%08X:%08X want=%08X:%08X (leaving it as found)",
            lo, hi, g_uidLo, g_uidHi);
        MarkTerminalFailure("uid_changed");
        return;
    }
    if ((g_ticks % 5000u) == 0u) {
        Log("STATUS phase=PLACED ticks=%u count=%u uid=%08X:%08X obj=0x%08X key=0x%08X",
            g_ticks, s.count, lo, hi, (unsigned)(ULONG_PTR)g_obj, g_key);
    }
}

void TickFailed() {
    if ((g_ticks % 5000u) == 0u) {
        unsigned manager = 0, store = 0, count = 0, lo = 0, hi = 0;
        if (ReadU32(kManagerGlobal, &manager) && manager) {
            store = manager + kStoreOffset;
            ReadU32(store + kStoreCountOff, &count);
            // EMBEDDED MatchInternal: the uid pair is read at manager+0x1910/+0x1914.
            ReadU32(manager + kMatchInternalOffset + kMiUidLo, &lo);
            ReadU32(manager + kMatchInternalOffset + kMiUidHi, &hi);
        }
        Log("STATUS phase=%s terminal_reason=%s ticks=%u store=0x%08X count=%u "
            "uid=%08X:%08X obj=0x%08X (observe only: this module never writes again)",
            PhaseName(g_phase), g_terminalFailureReason, g_ticks, store, count, lo, hi,
            (unsigned)(ULONG_PTR)g_obj);
    }
}

// The hook body. The emitted stub calls exactly this function: `__cdecl`, no
// arguments, and it may clobber everything (the stub restores the registers).
extern "C" void HrTickHandler(void) {
    ++g_ticks;
    ObserveSessionProvider(); // independent of host registration phase; never grants mutation permission
    switch (g_phase) {
        case PHASE_IDLE:   TickIdle();   break;
        case PHASE_PLACED: TickPlaced(); break;
        default:           TickFailed(); break;
    }
}

LssSessionStateV1 g_sessionStateProbeFakeState;
unsigned g_sessionStateProbeFakePollCalls = 0u;
unsigned g_sessionStateProbeFakeQueryCalls = 0u;
int __cdecl FakeSessionStatePoll(void) {
    ++g_sessionStateProbeFakePollCalls;
    return 1;
}
int __cdecl FakeSessionStateQuery(LssSessionStateV1* out, LssU32 size) {
    ++g_sessionStateProbeFakeQueryCalls;
    if (!out || size < sizeof(*out)) return 0;
    *out = g_sessionStateProbeFakeState;
    return 1;
}

unsigned SessionStateProbeSelfTest() {
    const Phase savedPhase = g_phase;
    const unsigned savedInsert = g_inserts, savedUidWrite = g_uidWrites;
    const unsigned savedReverts = g_reverts, savedCollisions = g_collisions;
    const unsigned savedPlacedGeneration = g_placedGeneration;
    const unsigned savedPlacedManager = g_placedManager, savedPlacedStore = g_placedStore;
    const unsigned savedPlacedBase = g_placedStoreBase, savedPlacedRecord = g_placedRecordVa;
    const unsigned savedPlacedObject = g_placedObjectVa, savedPlacedKey = g_placedKey;
    const unsigned savedPlacedUidLo = g_placedUidLo, savedPlacedUidHi = g_placedUidHi;
    const char* savedTerminalReason = g_terminalFailureReason;
    const unsigned savedPollCalls = g_sessionPollCalls;
    const unsigned savedPollRefusals = g_sessionPollRefusals;
    const unsigned savedQueryFailures = g_sessionQueryFailures;
    const DWORD savedLastPollTick = g_lastSessionPollTick;
    const bool savedPollClockSet = g_sessionPollClockSet;
    const bool savedObservationValid = g_sessionObservationValid;
    const LssSessionStateV1 savedObservation = g_lastSessionObservation;
    const char* savedIssue = g_sessionLastIssue;
    const unsigned savedFresh = g_freshEditableObservations;
    const unsigned savedFreshGeneration = g_lastFreshEditableGeneration;
    const LssSessionStateV1 savedFakeState = g_sessionStateProbeFakeState;
    const unsigned savedFakePollCalls = g_sessionStateProbeFakePollCalls;
    const unsigned savedFakeQueryCalls = g_sessionStateProbeFakeQueryCalls;
    const int savedBias = g_bias;

    g_bias = 0;
    g_sessionPollCalls = g_sessionPollRefusals = g_sessionQueryFailures = 0u;
    g_sessionObservationValid = false;
    memset(&g_lastSessionObservation, 0, sizeof(g_lastSessionObservation));
    g_sessionLastIssue = "none";
    g_freshEditableObservations = g_lastFreshEditableGeneration = 0u;
    g_sessionStateProbeFakePollCalls = g_sessionStateProbeFakeQueryCalls = 0u;
    memset(&g_sessionStateProbeFakeState, 0, sizeof(g_sessionStateProbeFakeState));
    g_sessionStateProbeFakeState.abi_version = LSS_SESSION_STATE_ABI_V1;
    g_sessionStateProbeFakeState.struct_size = sizeof(g_sessionStateProbeFakeState);
    g_sessionStateProbeFakeState.phase = LSS_SESSION_EDITABLE;
    g_sessionStateProbeFakeState.generation = 1u;
    g_placedGeneration = 0u;
    g_placedManager = 0x11111111u;
    g_placedStore = 0x22222222u;
    g_placedStoreBase = 0x33333333u;
    g_placedRecordVa = 0x44444444u;
    g_placedObjectVa = 0x55555555u;
    g_placedKey = 0x66666666u;
    g_placedUidLo = 0x77777777u;
    g_placedUidHi = 0x88888888u;
    g_terminalFailureReason = "selftest_terminal";

    unsigned fail = 0u;
    ResetSessionPollClock();
    if (!SessionPollDue(1000u)) fail = 7u;
    if (!fail && SessionPollDue(1199u)) fail = 8u;
    if (!fail && !SessionPollDue(1200u)) fail = 9u;
    ResetSessionPollClock();
    if (!fail && !SessionPollDue(50u)) fail = 10u;

    const LssPollEditableSessionV1Fn poll = &FakeSessionStatePoll;
    const LssQuerySessionStateV1Fn query = &FakeSessionStateQuery;
    g_phase = PHASE_IDLE;
    if (!PollAndObserveSession(poll, query)) fail = 1u;
    if (!fail && (g_sessionStateProbeFakePollCalls != 1u || g_sessionStateProbeFakeQueryCalls != 1u ||
                  g_phase != PHASE_IDLE || g_inserts != savedInsert || g_uidWrites != savedUidWrite))
        fail = 2u;

    if (!fail) {
        g_phase = PHASE_PLACED;
        g_sessionStateProbeFakeState.phase = LSS_SESSION_FROZEN;
        g_sessionStateProbeFakeState.generation = 1u;
        if (!PollAndObserveSession(poll, query)) fail = 3u;
        if (!fail && (g_phase != PHASE_PLACED || g_inserts != savedInsert ||
                      g_uidWrites != savedUidWrite || g_reverts != savedReverts)) fail = 4u;
    }

    if (!fail) {
        g_phase = PHASE_FAILED;
        g_placedGeneration = 1u;
        g_sessionStateProbeFakeState.phase = LSS_SESSION_EDITABLE;
        g_sessionStateProbeFakeState.generation = 2u;
        g_lastFreshEditableGeneration = 2u;
        LogFreshEditableLifecycle(&g_sessionStateProbeFakeState);
        if (!fail && (g_phase != PHASE_FAILED || g_freshEditableObservations != 1u ||
                      g_lastFreshEditableGeneration != 2u || g_inserts != savedInsert ||
                      g_uidWrites != savedUidWrite || g_reverts != savedReverts ||
                      g_collisions != savedCollisions || g_sessionStateProbeFakePollCalls != 2u ||
                      g_sessionStateProbeFakeQueryCalls != 2u || g_sessionPollCalls != 2u ||
                      g_sessionQueryFailures != 0u)) fail = 6u;
    }

    g_phase = savedPhase;
    g_inserts = savedInsert;
    g_uidWrites = savedUidWrite;
    g_reverts = savedReverts;
    g_collisions = savedCollisions;
    g_placedGeneration = savedPlacedGeneration;
    g_placedManager = savedPlacedManager;
    g_placedStore = savedPlacedStore;
    g_placedStoreBase = savedPlacedBase;
    g_placedRecordVa = savedPlacedRecord;
    g_placedObjectVa = savedPlacedObject;
    g_placedKey = savedPlacedKey;
    g_placedUidLo = savedPlacedUidLo;
    g_placedUidHi = savedPlacedUidHi;
    g_terminalFailureReason = savedTerminalReason;
    g_sessionPollCalls = savedPollCalls;
    g_sessionPollRefusals = savedPollRefusals;
    g_sessionQueryFailures = savedQueryFailures;
    g_lastSessionPollTick = savedLastPollTick;
    g_sessionPollClockSet = savedPollClockSet;
    g_sessionObservationValid = savedObservationValid;
    g_lastSessionObservation = savedObservation;
    g_sessionLastIssue = savedIssue;
    g_freshEditableObservations = savedFresh;
    g_lastFreshEditableGeneration = savedFreshGeneration;
    g_sessionStateProbeFakeState = savedFakeState;
    g_sessionStateProbeFakePollCalls = savedFakePollCalls;
    g_sessionStateProbeFakeQueryCalls = savedFakeQueryCalls;
    g_bias = savedBias;
    return fail;
}

// ===========================================================================
// 9. the emitted stub and the patch
// ===========================================================================
unsigned BuildStub(unsigned char* out, unsigned stubVa) {
    unsigned n = 0;
    out[n++] = 0x9C;                                                     //  0 pushfd
    out[n++] = 0x60;                                                     //  1 pushad
    out[n++] = 0xB8;                                                     //  2 mov eax, handler
    *(unsigned*)(out + n) = (unsigned)(ULONG_PTR)&HrTickHandler; n += 4;
    out[n++] = 0xFF; out[n++] = 0xD0;                                    //  7 call eax
    out[n++] = 0x61;                                                     //  9 popad
    out[n++] = 0x9D;                                                     // 10 popfd
    out[n++] = 0xB8;                                                     // 11 mov eax, 0xF0E74C
    *(unsigned*)(out + n) = kSehScopeValue; n += 4;
    out[n++] = 0xE9;                                                     // 16 jmp 0x004486F3
    { const int rel = (int)(kResumeVa - (stubVa + n + 4)); *(int*)(out + n) = rel; n += 4; }
    return n;
}

bool Rel32LandsOn(const unsigned char* stub, unsigned fieldOff, unsigned stubVa, unsigned want) {
    unsigned rel = 0;
    for (unsigned k = 0; k < 4; ++k) rel |= (unsigned)stub[fieldOff + k] << (8 * k);
    return (unsigned)(stubVa + fieldOff + 4 + rel) == want;
}

// The latch stub. Same skeleton as the gate stub, with three extra bytes of handoff so
// the handler receives the frame base (the pushad block) as its one cdecl argument:
//
//   0  9C            pushfd
//   1  60            pushad
//   2  89 E1         mov  ecx, esp
//   4  51            push ecx            <- the handler's argument (the frame base)
//   5  B8 <handler>  mov  eax, <handler>
//  10  FF D0         call eax
//  12  83 C4 04      add  esp, 4
//  15  61            popad
//  16  9D            popfd
//  17  <5 stolen>    movzx eax, byte ptr [esp + 4]   (replayed verbatim)
//  22  E9 <rel32>    jmp 0x004798A6
unsigned BuildLatchStub(unsigned char* out, unsigned stubVa) {
    unsigned n = 0;
    out[n++] = 0x9C;                                                     //  0 pushfd
    out[n++] = 0x60;                                                     //  1 pushad
    out[n++] = 0x89; out[n++] = 0xE1;                                    //  2 mov ecx, esp
    out[n++] = 0x51;                                                     //  4 push ecx
    out[n++] = 0xB8;                                                     //  5 mov eax, handler
    *(unsigned*)(out + n) = (unsigned)(ULONG_PTR)&HrLatchHandler; n += 4;
    out[n++] = 0xFF; out[n++] = 0xD0;                                    // 10 call eax
    out[n++] = 0x83; out[n++] = 0xC4; out[n++] = 0x04;                   // 12 add esp, 4
    out[n++] = 0x61;                                                     // 15 popad
    out[n++] = 0x9D;                                                     // 16 popfd
    for (unsigned i = 0; i < kLatchSteal; ++i) out[n++] = kLatchBytes[i]; // 17 the stolen bytes
    out[n++] = 0xE9;                                                     // 22 jmp rel32
    { const int rel = (int)(kLatchResumeVa - (stubVa + n + 4)); *(int*)(out + n) = rel; n += 4; }
    return n;
}

bool LatchStubFieldsConsistent(const unsigned char* stub, unsigned stubVa, unsigned len) {
    if (!stub || len != kLatchStubLength) return false;
    unsigned i = 0;
    if (stub[i++] != 0x9C) return false;                                   //  0 pushfd
    if (stub[i++] != 0x60) return false;                                   //  1 pushad
    if (stub[i++] != 0x89 || stub[i++] != 0xE1) return false;              //  2 mov ecx, esp
    if (stub[i++] != 0x51) return false;                                   //  4 push ecx
    if (stub[i++] != 0xB8) return false;                                   //  5 mov eax, handler
    unsigned handler = 0;
    for (unsigned k = 0; k < 4; ++k) handler |= (unsigned)stub[i + k] << (8 * k);
    if (handler != (unsigned)(ULONG_PTR)&HrLatchHandler) return false;
    i += 4;
    if (stub[i++] != 0xFF || stub[i++] != 0xD0) return false;              // 10 call eax
    if (stub[i++] != 0x83 || stub[i++] != 0xC4 || stub[i++] != 0x04) return false;  // 12 add esp,4
    if (stub[i++] != 0x61) return false;                                   // 15 popad
    if (stub[i++] != 0x9D) return false;                                   // 16 popfd
    for (unsigned k = 0; k < kLatchSteal; ++k) if (stub[i++] != kLatchBytes[k]) return false;
    if (stub[i++] != 0xE9) return false;                                   // 22 jmp rel32
    const unsigned field = i; i += kStubRelFieldSize;
    if (i != len) return false;
    if (field != kLatchStubOffJmpField) return false;
    return Rel32LandsOn(stub, field, stubVa, kLatchResumeVa);
}

// The ESP model of the latch stub, walked byte by byte: pushfd 4, pushad 32, the `push
// ecx` 4, `call` returns to the same ESP, `add esp,4` takes the argument back off,
// popad 32, popfd 4 - so the continuation sees the engine's own ESP with the engine's
// own flags, and the handler was called with ESP = entry - 40 (its own frame sits BELOW
// the block and cannot touch the engine's).
int LatchStubReadSelfTest(char* detail, unsigned cap) {
    unsigned char code[64];
    const unsigned stubVa = 0x10000000u;
    const unsigned len = BuildLatchStub(code, stubVa);
    const unsigned entryEsp = 0x00200000u;
    unsigned esp = entryEsp;
    unsigned i = 0;
    int rc = 0;
    if (code[i] != 0x9C) rc = 1; else { esp -= 4; i += 1; }               // pushfd
    if (!rc) { if (code[i] != 0x60) rc = 2; else { esp -= 32; i += 1; } } // pushad
    if (!rc) {                                                            // mov ecx, esp
        if (code[i] != 0x89 || code[i + 1] != 0xE1) rc = 3;
        i += 2;
    }
    if (!rc) { if (code[i] != 0x51) rc = 4; else { esp -= 4; i += 1; } }  // push ecx (the argument)
    if (!rc) {
        if (code[i] != 0xB8) rc = 5;
        else {
            unsigned h = 0;
            for (unsigned k = 0; k < 4; ++k) h |= (unsigned)code[i + 1 + k] << (8 * k);
            if (h != (unsigned)(ULONG_PTR)&HrLatchHandler) rc = 6;
            i += 5;
        }
    }
    if (!rc) {
        if (code[i] != 0xFF || code[i + 1] != 0xD0) rc = 7;
        else {
            // `call` pushes its return address INSIDE the handler's own frame: at the
            // handler's first instruction ESP is entry - 40, i.e. 4 below the argument.
            if (esp != entryEsp - 40u) rc = 8;
            i += 2;
        }
    }
    if (!rc) {                                                            // add esp, 4
        if (code[i] != 0x83 || code[i + 1] != 0xC4 || code[i + 2] != 0x04) rc = 9;
        else { esp += 4; i += 3; }
    }
    if (!rc) { if (code[i] != 0x61) rc = 10; else { esp += 32; i += 1; } }  // popad
    if (!rc) { if (code[i] != 0x9D) rc = 11; else { esp += 4; i += 1; } }   // popfd
    if (!rc) {
        for (unsigned k = 0; k < kLatchSteal; ++k) if (code[i + k] != kLatchBytes[k]) rc = 12;
        i += kLatchSteal;
    }
    if (!rc) { if (code[i] != 0xE9) rc = 13; i += 5; }                      // jmp rel32
    if (!rc && i != len) rc = 14;
    if (!rc && esp != entryEsp) rc = 15;                                    // stack-neutral
    if (!rc && !LatchStubFieldsConsistent(code, stubVa, len)) rc = 16;
    // the rel32 field, and a stub built for a different address must NOT verify
    if (!rc && !Rel32LandsOn(code, kLatchStubOffJmpField, stubVa, kLatchResumeVa)) rc = 17;
    if (!rc && LatchStubFieldsConsistent(code, stubVa + 0x1000u, len)) rc = 18;
    if (!rc && LatchStubFieldsConsistent(code, stubVa, len - 1u)) rc = 19;
    if (rc && detail && cap) {
        const char* m = "latch_stub_model_failed;";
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
            case 16: case 17: case 18: case 19: m = "latch_stub_fields;"; break;
            default: break;
        }
        lstrcpynA(detail, m, cap);
    }
    return rc ? 0 : 1;
}

bool StubFieldsConsistent(const unsigned char* stub, unsigned stubVa, unsigned len) {
    if (!stub || len != kStubLength) return false;
    unsigned i = 0;
    if (stub[i++] != 0x9C) return false;                                   //  0 pushfd
    if (stub[i++] != 0x60) return false;                                   //  1 pushad
    if (stub[i++] != 0xB8) return false;                                   //  2 mov eax, handler
    unsigned handler = 0;
    for (unsigned k = 0; k < 4; ++k) handler |= (unsigned)stub[i + k] << (8 * k);
    if (handler != (unsigned)(ULONG_PTR)&HrTickHandler) return false;
    i += 4;
    if (stub[i++] != 0xFF || stub[i++] != 0xD0) return false;              //  7 call eax
    if (stub[i++] != 0x61) return false;                                   //  9 popad
    if (stub[i++] != 0x9D) return false;                                   // 10 popfd
    if (stub[i++] != 0xB8) return false;                                   // 11 replay
    unsigned replay = 0;
    for (unsigned k = 0; k < 4; ++k) replay |= (unsigned)stub[i + k] << (8 * k);
    if (replay != kSehScopeValue) return false;
    i += 4;
    if (stub[i++] != 0xE9) return false;                                   // 16 jmp rel32
    const unsigned field = i; i += kStubRelFieldSize;
    if (i != len) return false;
    if (field != kStubOffJmpField) return false;
    return Rel32LandsOn(stub, field, stubVa, kResumeVa);
}

// An exact ESP/flag model of the emitted bytes: pushfd takes 4, pushad 32, `call`
// returns to the same ESP, popad 32, popfd 4, `mov` nothing, `jmp` nothing - so the
// continuation sees the engine's own ESP, and the entry flags are back on the
// stack directly above the pushad block.
int StubReadSelfTest(char* detail, unsigned cap) {
    unsigned char code[64];
    const unsigned stubVa = 0x10000000u;
    const unsigned len = BuildStub(code, stubVa);
    const unsigned entryEsp = 0x00200000u;
    unsigned esp = entryEsp;
    unsigned i = 0;
    int rc = 0;
    if (code[i] != 0x9C) rc = 1; else { esp -= 4; i += 1; }               // pushfd
    if (!rc) { if (code[i] != 0x60) rc = 2; else { esp -= 32; i += 1; } } // pushad
    if (!rc) {
        if (code[i] != 0xB8) rc = 3;
        else {
            unsigned h = 0;
            for (unsigned k = 0; k < 4; ++k) h |= (unsigned)code[i + 1 + k] << (8 * k);
            if (h != (unsigned)(ULONG_PTR)&HrTickHandler) rc = 4;
            i += 5;
        }
    }
    if (!rc) { if (code[i] != 0xFF || code[i + 1] != 0xD0) rc = 5; else i += 2; }  // call eax
    if (!rc) { if (code[i] != 0x61) rc = 6; else { esp += 32; i += 1; } }          // popad
    if (!rc) { if (code[i] != 0x9D) rc = 7; else { esp += 4; i += 1; } }           // popfd
    if (!rc) {
        if (code[i] != 0xB8) rc = 8;
        else {
            unsigned v = 0;
            for (unsigned k = 0; k < 4; ++k) v |= (unsigned)code[i + 1 + k] << (8 * k);
            if (v != kSehScopeValue) rc = 9;
            i += 5;
        }
    }
    if (!rc) { if (code[i] != 0xE9) rc = 10; else i += 5; }                        // jmp rel32
    if (!rc && i != len) rc = 11;
    if (!rc && esp != entryEsp) rc = 12;
    if (!rc && !StubFieldsConsistent(code, stubVa, len)) rc = 13;
    if (rc) {
        const char* m = "stub_model_failed[";
        unsigned n = 0;
        for (unsigned k = 0; m[k] && n + 6 < cap; ++k) detail[n++] = m[k];
        detail[n++] = (char)('0' + (rc / 10) % 10);
        detail[n++] = (char)('0' + rc % 10);
        detail[n++] = ']';
        detail[n] = '\0';
        return 0;
    }
    detail[0] = '\0';
    return 1;
}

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
    // *** SizeOfImage is at optional-header offset 0x38, i.e. nt+0x50. Reading
    // NT+0x38 instead lands on a data-directory entry and would silently compare
    // the wrong dword.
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

void* AllocNear(unsigned target, unsigned size) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const unsigned gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000u;
    for (unsigned delta = gran; delta < 0x70000000u; delta += gran) {
        void* p = VirtualAlloc((void*)(target - delta), size, MEM_COMMIT | MEM_RESERVE,
                               PAGE_EXECUTE_READWRITE);
        if (p) return p;
        p = VirtualAlloc((void*)(target + delta), size, MEM_COMMIT | MEM_RESERVE,
                         PAGE_EXECUTE_READWRITE);
        if (p) return p;
    }
    return 0;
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

// The latch hook: the same all-or-nothing shape as the gate hook - bytes verified
// BEFORE anything is written, stub built and self-checked, patch read back, and a
// failure restores whatever was already written.
bool InstallLatchHook() {
    if (!BytesMatch(kLatchSiteVa, kLatchBytes, kLatchSteal)) {
        char got[kLatchSteal * 3 + 1], win[17 * 3 + 1];
        HexLine(kLatchSiteVa, kLatchSteal, got, sizeof(got));
        HexLine(kLatchSiteVa & ~0x0Fu, 16u, win, sizeof(win));
        Log("ABORT latch site bytes differ: base=0x%08X site=0x%08X read=[%s] "
            "want=[0F B6 44 24 04]", kImageBase, kLatchSiteVa, got);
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
    *(int*)(patch + 1) = (int)(stubVa - (kLatchSiteVa + 5u));   // exactly the five stolen bytes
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
        "class=LastStandMatchMakingForm vtbl=0x%08X (the latch is the engine's own "
        "`OnVisibilityChanged -- visible: 1`)",
        kLatchSiteVa, kLatchSteal, kLatchResumeVa, stubVa, len,
        (unsigned)(ULONG_PTR)&HrLatchHandler, kLatchClassVtable);
    return true;
}

bool Install() {
    LogInit();
    // The switch is read FIRST, before anything is patched, and it is logged even when
    // the install refuses later: a run must say which behaviour it was going to take.
    LoadBarrierConfig();
    LogBarrierConfig();
    unsigned base = 0, stamp = 0, size = 0, machine = 0;
    if (!IdentityOk(&base, &stamp, &size, &machine)) {
        RefuseLogged("install_identity_mismatch");
        Log("ABORT identity mismatch: moduleBase=0x%08X (want 0x%08X) machine=0x%04X (want 0x%04X) "
            "TimeDateStamp=0x%08X (want 0x%08X) SizeOfImage=0x%08X (want 0x%08X)",
            base, kImageBase, machine, kMachine, stamp, kTimeDateStamp, size, kSizeOfImage);
        return false;
    }
    if (!BytesMatch(kSiteVa, kSiteBytes, kSiteSteal)) {
        RefuseLogged("install_site_bytes");
        char got[kSiteSteal * 3 + 1], win[17 * 3 + 1];
        HexLine(kSiteVa, kSiteSteal, got, sizeof(got));
        HexLine(kSiteVa & ~0x0Fu, 16u, win, sizeof(win));
        Log("ABORT site bytes differ: base=0x%08X site=0x%08X read=[%s] want=[B8 4C E7 F0 00]",
            base, kSiteVa, got);
        Log("ABORT page detail: 16 bytes at 0x%08X = [%s]", kSiteVa & ~0x0Fu, win);
        return false;
    }
    for (unsigned i = 0; i < kSiteSteal; ++i) g_saved[i] = ((const unsigned char*)kSiteVa)[i];

    unsigned char* stub = (unsigned char*)AllocNear(kSiteVa, 0x100);
    if (!stub) { RefuseLogged("install_stub_alloc"); Log("ABORT could not allocate a stub near the site"); return false; }
    const unsigned stubVa = (unsigned)(ULONG_PTR)stub;
    const unsigned len = BuildStub(stub, stubVa);
    if (!StubFieldsConsistent(stub, stubVa, len)) {
        VirtualFree(stub, 0, MEM_RELEASE);
        RefuseLogged("install_stub_verify");
        Log("ABORT stub does not verify (stub=0x%08X site=0x%08X len=%u)", stubVa, kSiteVa, len);
        return false;
    }

    unsigned char patch[kSiteSteal];
    patch[0] = 0xE9;
    *(int*)(patch + 1) = (int)(stubVa - (kSiteVa + 5u));   // exactly the five stolen bytes
#if defined(LSS_UNIFIED_RUNTIME)
    // Keep executable custody on an ambiguous patch or readback failure.
    g_stub = stub;
    g_installed = true;
#endif
    if (!WriteCode((void*)kSiteVa, patch, kSiteSteal)) {
        RefuseLogged("install_patch_failed");
        Log("ABORT could not patch the site");
        return false;
    }
    unsigned char back[kSiteSteal];
    for (unsigned i = 0; i < kSiteSteal; ++i) back[i] = ((const unsigned char*)kSiteVa)[i];
    for (unsigned i = 0; i < kSiteSteal; ++i) {
        if (back[i] != patch[i]) {
            WriteCode((void*)kSiteVa, g_saved, kSiteSteal);
            RefuseLogged("install_readback");
            Log("ABORT read-back verification failed");
            return false;
        }
    }
    g_stub = stub;
    g_installed = true;
    Log("INSTALLED site=0x%08X steal=%u resume=0x%08X stub=0x%08X len=%u handler=0x%08X "
        "(the write path is the engine-thread hook and nothing else)",
        kSiteVa, kSiteSteal, kResumeVa, stubVa, len, (unsigned)(ULONG_PTR)&HrTickHandler);

    // The barrier hook, when (and only when) the operator asked for it. All-or-nothing:
    // a switch that is ON but a latch hook that cannot be installed would refuse forever
    // with nothing able to open it, so the whole install is undone instead and the run
    // says so by name.
    if (g_withhold == 1u) {
        if (!InstallLatchHook()) {
            WriteCode((void*)kSiteVa, g_saved, kSiteSteal);
            VirtualFree(stub, 0, MEM_RELEASE);
            g_stub = 0;
            g_installed = false;
            RefuseLogged("barrier_hook_failed");
            Log("ABORT barrier_hook_failed: the switch says withhold=1 but the latch could not be "
                "installed at 0x%08X - the gate site was restored and this module is NOT installed "
                "(nothing may run half-barriered)", kLatchSiteVa);
            return false;
        }
    }
    return true;
}

void LogSummary() {
    Log("SUMMARY ticks=%u phase=%s inserts=%u uidwrites=%u refusals=%u lost=%u collisions=%u "
        "partial_failures=%u reverts=%u installed=%u obj=0x%08X key=0x%08X withhold=%u "
        "product_start_required=%u product_start_refusals=%u lobbied=%u "
        "latch_calls=%u seen_false=%u odd_this=%u unreadable=%u barrier_refusals=%u guards=%u "
        "terminal_reason=%s start_generation=%u placed_generation=%u session_polls=%u "
        "poll_refusals=%u query_failures=%u fresh_editable=%u",
        g_ticks, PhaseName(g_phase), g_inserts, g_uidWrites, g_refusals, g_lost, g_collisions,
        g_partialFailures, g_reverts, g_installed ? 1u : 0u, (unsigned)(ULONG_PTR)g_obj, g_key,
        g_withhold, g_productStartRequired, g_productStartRefusals, g_lobbied ? 1u : 0u,
        g_latchCalls, g_latchFalse, g_latchOddThis,
        g_latchUnreadable, g_barrierRefusals, g_guardTallyUsed, g_terminalFailureReason,
        g_authorizedStartGeneration, g_placedGeneration, g_sessionPollCalls,
        g_sessionPollRefusals, g_sessionQueryFailures, g_freshEditableObservations);
    // THE REFUSAL CENSUS. One line per guard that refused, in first-refusal
    // order: `count` is how often it refused and `logged` how many REFUSED lines it
    // actually got - so "the log shows five but the run refused 457 times" is a printed
    // fact rather than an inference, and a run that ended IDLE names the guard that was
    // still refusing at the end.
    if (g_refusals) {
        Log("SUMMARY_REFUSALS total=%u distinct=%u other=%u (every refusal this run, by guard)",
            g_refusals, g_guardTallyUsed, g_guardTallyOther);
        for (unsigned i = 0; i < g_guardTallyUsed; ++i)
            Log("REFUSAL_CENSUS guard=%s count=%u logged=%u",
                g_guardTally[i].name, g_guardTally[i].count, g_guardTally[i].logged);
    }
}

void Uninstall() {
    LogSummary();
    const bool anything = (g_phase == PHASE_PLACED) || (g_inserts > 0) || (g_uidWrites > 0) ||
                          (g_obj != 0);
    if (anything) Rollback("unload");
    MarkTerminalFailure("unload");                         // never write again in this process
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
    Log("UNINSTALLED original bytes restored at 0x%08X", kSiteVa);
}

// ===========================================================================
// 10. self-test support: a synthetic engine, and the fake insert target
// ===========================================================================
// Everything below is inert in the game: it runs only from SelfTest /
// EngineSelfTest / StubExecSelfTest, which the self-test host calls. The fake
// engine is a host allocation that the module's own Eng() bias relocates to the
// analysed VAs, and the fake insert target implements FUN_00558E00's decoded
// contract, so the REAL insert helper, the REAL guards and the REAL state machine
// are exercised.
void* g_fake = 0;

unsigned FakeVa(unsigned va) { return (unsigned)(ULONG_PTR)g_fake + (va - kFakeAnchor); }
void FakeWrite32(unsigned va, unsigned v) { *(unsigned*)FakeVa(va) = v; }
void FakeWrite8(unsigned va, unsigned char v) { *(unsigned char*)FakeVa(va) = v; }
unsigned FakeRead32(unsigned va) { return *(unsigned*)FakeVa(va); }

void ClearFakeOwnerForTest() {
    FakeWrite32(kManagerGlobal, kFakeManager);
    FakeWrite32(kFakeManager + kStoreOffset + kStoreCountOff, 0u);
    FakeWrite32(kFakeManager + kMatchInternalOffset + kMiUidLo, kUnset);
    FakeWrite32(kFakeManager + kMatchInternalOffset + kMiUidHi, kUnset);
}

// What the fake target received, so the register ABI can be asserted.
unsigned g_fakeCalls = 0, g_fakeObj = 0, g_fakeStore = 0, g_fakeKey = 0, g_fakeOwn = 0xFFFFFFFFu;
unsigned g_fakeAbiOk = 0;

// The fake FUN_00558E00, in C. The engine's own rule is the important part:
// record+0x10 := [obj+0x14] (0x00558E49 -> 0x00558E5C).
// `extern "C"` so the register-convention thunk below can name it: the asm's
// `call _HrFakeInsertCWrapper` needs the undecorated symbol.
extern "C" unsigned HrFakeInsertCWrapper(unsigned obj, unsigned storeVa, unsigned key, unsigned own) {
    ++g_fakeCalls;
    g_fakeOwn = own;
    if (g_fakeObj == 0) { g_fakeObj = obj; g_fakeStore = storeVa; g_fakeKey = key; }
    else if (g_fakeObj != obj || g_fakeStore != storeVa || g_fakeKey != key) g_fakeAbiOk = 1;
    unsigned* store = (unsigned*)FakeVa(storeVa);
    const unsigned base = store[kStoreBaseOff / 4u];
    const unsigned count = store[kStoreCountOff / 4u];
    unsigned char* rec = (unsigned char*)FakeVa(base + count * kRecordStride);
    *(unsigned*)(rec + kRecObjOff) = obj;
    rec[kRecOwnOff] = (unsigned char)own;
    *(unsigned*)(rec + kRecTimeOff) = 0x12345678u;                       // the engine timestamp
    *(unsigned*)(rec + 0x0C) = key;                                      // EDX in the real function
    *(unsigned*)(rec + kRecKeyOff) = *(unsigned*)(obj + kObjKeyOff);     // *** the engine's rule
    *(unsigned*)(rec + kRecTailOff) = 0;
    store[kStoreCountOff / 4u] = count + 1u;
    *(unsigned*)(obj + kObjStoreOff) = storeVa;                          // 0x00558E31
    return *(unsigned*)(obj + kObjKeyOff);                               // 0x00558E65
}

// The same function with FUN_00558E00's register convention: EAX = obj, EDI = &store,
// EDX = key, one stack byte. This is the target the real HrCallInsert calls in the
// self-tests, so the helper's own register handoff is what is under test.
extern "C" unsigned HrFakeInsertTarget(void);
__asm__(
    ".text\n"
    ".globl _HrFakeInsertTarget\n"
    "_HrFakeInsertTarget:\n"
    "    movl 4(%esp), %ecx\n"        // the ownership byte
    "    pushl %ecx\n"
    "    pushl %edx\n"                // the key
    "    pushl %edi\n"                // &store
    "    pushl %eax\n"                // obj
    "    call _HrFakeInsertCWrapper\n"
    "    addl $16, %esp\n"
    "    ret $4\n"
);

void PrimeFakeEngine() {
    for (unsigned i = 0; i < kFakeSize; ++i) ((unsigned char*)g_fake)[i] = 0;
    FakeWrite32(kManagerGlobal, kFakeManager);
    // the host-job store: EMBEDDED at manager+0xB10
    FakeWrite32(kFakeManager + kStoreOffset, kStoreVtable);
    FakeWrite32(kFakeManager + kStoreOffset + kStoreBaseOff, kFakeArrayVa);
    FakeWrite32(kFakeManager + kStoreOffset + 0x08u, 16u);        // capacity (elements)
    FakeWrite32(kFakeManager + kStoreOffset + kStoreCountOff, 0u);
    FakeWrite32(kFakeManager + kStoreOffset + 0x10u, kFakeArrayVa);
    // MatchInternal: EMBEDDED at manager+0x1908 - its vptr is the dword THERE
    FakeWrite32(kFakeManager + kMatchInternalOffset, kMiVtable);
    FakeWrite32(kFakeManager + kMatchInternalOffset + kMiUidLo, kUnset);
    FakeWrite32(kFakeManager + kMatchInternalOffset + kMiUidHi, kUnset);
    // the party service: EMBEDDED at manager+0x1AF8
    FakeWrite32(kFakeManager + kPartyServiceOffset, kPartyServiceVtable);
    // the roster: header -> ARRAY (stride 8) -> element 0 -> the record
    FakeWrite32(kFakeRosterArrayVa, kFakeRosterVa);
    FakeWrite32(kFakeManager + kPartyServiceOffset + kRosterBeginOffset, kFakeRosterArrayVa);
    FakeWrite32(kFakeManager + kPartyServiceOffset + kRosterCountOffset, 1u);
    FakeWrite32(kFakeRosterVa + kRecStateOffset, kRosterStateLive);
    FakeWrite32(kFakeRosterVa + kRecLinkOffset, kFakeLinkVa);
    FakeWrite8(kFakeLinkVa + kLinkFlagOffset, 1u);
    FakeWrite32(kFakeRosterVa + kRecUidLoOffset, kFakeUidLo);
    FakeWrite32(kFakeRosterVa + kRecUidHiOffset, kFakeUidHi);
    FakeWrite32(kSerialCounterVa, kFakeSerial);
}

unsigned g_fakeModulePinCalls = 0u;
DWORD g_fakeModulePinFlags = 0u;
LPCSTR g_fakeModulePinAddress = 0;
HMODULE g_fakeModulePinReturned = 0;
bool g_fakeModulePinResult = false;
bool g_fakeModulePinArgsOk = false;

BOOL WINAPI FakeModuleHandleExPin(DWORD flags, LPCSTR address, HMODULE* out) {
    ++g_fakeModulePinCalls;
    g_fakeModulePinFlags = flags;
    g_fakeModulePinAddress = address;
    g_fakeModulePinArgsOk = out != 0 &&
        flags == (GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS) &&
        address == (LPCSTR)(ULONG_PTR)&g_modulePinned;
    if (out) *out = g_fakeModulePinReturned;
    return g_fakeModulePinResult ? TRUE : FALSE;
}

void ClearRetiredHostRegistrationOwnersForSelfTest(void) {
    if (!g_fake) return;
    RetiredHostRegistrationOwner* owner = g_retiredHostRegistrationOwners;
    while (owner) {
        RetiredHostRegistrationOwner* next = owner->next;
        if (owner->object) VirtualFree((void*)(ULONG_PTR)owner->object, 0, MEM_RELEASE);
        HeapFree(GetProcessHeap(), 0, owner);
        owner = next;
    }
    g_retiredHostRegistrationOwners = 0;
    g_retiredHostRegistrationOwnerCount = 0u;
}

void ResetModuleState() {
    ClearRetiredHostRegistrationOwnersForSelfTest();
    if (g_obj) FreeObject();
    g_phase = PHASE_IDLE;
    g_ticks = 0;
    g_refusals = 0;
    g_inserts = 0;
    g_uidWrites = 0;
    g_testRemoveWriteFaultAt = kNoRemoveWriteFault;
    g_testRemoveWriteAttempts = 0u;
    g_lost = 0;
    g_collisions = 0;
    g_partialFailures = 0;
    g_reverts = 0;
    g_uidLo = g_uidHi = 0;
    g_terminalFailureReason = "none";
    g_authorizedStartGeneration = g_placedGeneration = 0u;
    g_placedManager = g_placedStore = g_placedStoreBase = 0u;
    g_placedRecordVa = g_placedObjectVa = g_placedKey = 0u;
    g_placedUidLo = g_placedUidHi = 0u;
    memset(&g_connectProbeLastTrace, 0, sizeof(g_connectProbeLastTrace));
    g_connectProbeArmedOwner = g_connectProbeArmedStore = 0u;
    ResetSessionPollClock();
    g_sessionPollCalls = g_sessionPollRefusals = g_sessionQueryFailures = 0u;
    g_sessionObservationValid = false;
    memset(&g_lastSessionObservation, 0, sizeof(g_lastSessionObservation));
    g_sessionLastIssue = "none";
    g_freshEditableObservations = g_lastFreshEditableGeneration = 0u;
    g_seenMiVa = g_seenRosterBegin = g_seenRosterElement = g_seenRecordVa = 0;
    g_fakeCalls = g_fakeObj = g_fakeStore = g_fakeKey = 0;
    g_fakeOwn = 0xFFFFFFFFu;
    g_fakeAbiOk = 0;
    // The latch state is RUN state, so it resets; `g_withhold` is CONFIG state and is
    // deliberately NOT touched here - the self-test sets it explicitly per scenario, so
    // the operator's own config file cannot change what the self-test proves.
    g_lobbied = false;
    g_latchCalls = 0;
    g_latchFalse = 0;
    g_latchTrue = 0;
    g_latchOddThis = 0;
    g_latchUnreadable = 0;
    g_barrierRefusals = 0;
    g_productStartRefusals = 0;
    // Reset the refusal census and last-logged name with the run state.
    g_guardTallyUsed = 0;
    g_guardTallyOther = 0;
    g_lastRefusalName[0] = '\0';
    for (unsigned i = 0; i < kMaxGuardNames; ++i) {
        g_guardTally[i].name[0] = '\0';
        g_guardTally[i].count = 0;
        g_guardTally[i].logged = 0;
    }
}

bool FakeAlloc() {
    if (g_fake) return true;
    g_fake = VirtualAlloc(0, kFakeSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    return g_fake != 0;
}

void FakeFree() {
    if (g_fake) VirtualFree(g_fake, 0, MEM_RELEASE);
    g_fake = 0;
    g_bias = 0;
    g_insertVa = kInsertVa;
}

void SetGenerationSession(LssSessionStateV1* state, unsigned phase,
                          unsigned generation, unsigned freezeGeneration) {
    memset(state, 0, sizeof(*state));
    state->abi_version = LSS_SESSION_STATE_ABI_V1;
    state->struct_size = sizeof(*state);
    state->phase = phase;
    state->start_kind = phase == LSS_SESSION_FROZEN ? LSS_START_LOCAL : LSS_START_NONE;
    state->global_mode = LSS_MODE_AI;
    state->generation = generation;
    state->freeze_generation = freezeGeneration;
    state->validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
}

unsigned GenerationCustodySelfTest(void) {
    const unsigned savedProductRequired = g_productStartRequired;
    const bool savedProviderOverride = g_sessionProviderTestOverride;
    const LssSessionStateV1 savedGateState = g_sessionGateFakeState;
    const int savedGateAnswers = g_sessionGateFakeAnswers;
    const HMODULE savedInstance = g_moduleInstance;
    const HMODULE savedPinnedModule = g_pinnedModule;
    const bool savedPinned = g_modulePinned;
    const GetModuleHandleExAProc savedPinApi = g_modulePinApi;
    const HMODULE testModule = (HMODULE)(ULONG_PTR)0x12340000u;

    unsigned fail = 0u;
    ResetModuleState();
    PrimeFakeEngine();
    g_moduleInstance = testModule;
    g_pinnedModule = 0;
    g_modulePinned = false;
    g_modulePinApi = &FakeModuleHandleExPin;
    g_fakeModulePinReturned = testModule;
    g_fakeModulePinResult = true;
    g_fakeModulePinArgsOk = false;
    g_productStartRequired = 1u;
    g_sessionProviderTestOverride = true;
    g_sessionGateFakeAnswers = 1;

    // Same manager/store, generation 41 -> EDITABLE 42 -> a distinct successor.
    SetGenerationSession(&g_sessionGateFakeState, LSS_SESSION_FROZEN, 41u, 41u);
    TickIdle();
    if (g_phase != PHASE_PLACED || g_placedGeneration != 41u || g_inserts != 1u ||
        g_uidWrites != 1u || g_retiredHostRegistrationOwnerCount != 0u ||
        !g_fakeModulePinArgsOk || !g_modulePinned || g_pinnedModule != testModule) fail = 1u;
    const unsigned oldObject = (unsigned)(ULONG_PTR)g_obj;
    const unsigned oldKey = g_key;
    if (!fail) {
        LssSessionStateV1 editable;
        SetGenerationSession(&editable, LSS_SESSION_EDITABLE, 42u, 0u);
        ObserveSessionSnapshot(&editable, 1);
        if (g_phase != PHASE_IDLE || g_obj != 0 || g_retiredHostRegistrationOwnerCount != 1u ||
            !g_retiredHostRegistrationOwners || g_retiredHostRegistrationOwners->generation != 41u ||
            g_retiredHostRegistrationOwners->object != oldObject || g_retiredHostRegistrationOwners->key != oldKey ||
            !g_modulePinned || FakeRead32(kFakeManager + kStoreOffset + kStoreCountOff) != 0u ||
            FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidLo) != kUnset ||
            FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidHi) != kUnset ||
            g_lastFreshEditableGeneration != 42u) fail = 2u;
    }
    if (!fail) {
        const unsigned beforeCount = FakeRead32(kFakeManager + kStoreOffset + kStoreCountOff);
        const unsigned beforeLo = FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidLo);
        const unsigned beforeHi = FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidHi);
        SetGenerationSession(&g_sessionGateFakeState, LSS_SESSION_FROZEN, 41u, 41u);
        TickIdle();
        if (g_phase != PHASE_IDLE || g_obj != 0 || g_inserts != 0u ||
            FakeRead32(kFakeManager + kStoreOffset + kStoreCountOff) != beforeCount ||
            FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidLo) != beforeLo ||
            FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidHi) != beforeHi) fail = 3u;
        SetGenerationSession(&g_sessionGateFakeState, LSS_SESSION_FROZEN, 0u, 0u);
        TickIdle();
        if (!fail && (g_phase != PHASE_IDLE || g_obj != 0 || g_inserts != 0u)) fail = 4u;
        SetGenerationSession(&g_sessionGateFakeState, LSS_SESSION_FROZEN, 42u, 41u);
        TickIdle();
        if (!fail && (g_phase != PHASE_IDLE || g_obj != 0 || g_inserts != 0u)) fail = 5u;
    }
    if (!fail) {
        SetGenerationSession(&g_sessionGateFakeState, LSS_SESSION_FROZEN, 42u, 42u);
        TickIdle();
        const unsigned freshObject = (unsigned)(ULONG_PTR)g_obj;
        const unsigned freshKey = g_key;
        const unsigned freshInserts = g_inserts;
        const unsigned freshUidLo = g_uidLo, freshUidHi = g_uidHi;
        if (g_phase != PHASE_PLACED || g_placedGeneration != 42u || !freshObject ||
            freshObject == oldObject || freshKey == oldKey || g_retiredHostRegistrationOwnerCount != 1u)
            fail = 6u;
        else {
            void* retired = (void*)(ULONG_PTR)g_retiredHostRegistrationOwners->object;
            void** retiredVtable = *(void***)retired;
            if (retiredVtable[0] != (void*)&HrObjDeletingDtor ||
                retiredVtable[1] != (void*)&HrObjAlive || HrObjAlive(retired) != 1) fail = 7u;
            HrObjDeletingDtor(retired, 1u);
            if (!fail && ((unsigned)(ULONG_PTR)g_obj != freshObject || g_key != freshKey ||
                          g_inserts != freshInserts || g_uidLo != freshUidLo ||
                          g_uidHi != freshUidHi ||
                          FakeRead32(kFakeManager + kStoreOffset + kStoreCountOff) != 1u)) fail = 8u;
        }
    }

    // A replaced manager refuses retirement and keeps the old owner bound.
    if (!fail) {
        ResetModuleState();
        PrimeFakeEngine();
        SetGenerationSession(&g_sessionGateFakeState, LSS_SESSION_FROZEN, 51u, 51u);
        TickIdle();
        const unsigned oldObject = (unsigned)(ULONG_PTR)g_obj;
        FakeWrite32(kManagerGlobal, kFakeManager + 0x10000u);
        LssSessionStateV1 editable;
        SetGenerationSession(&editable, LSS_SESSION_EDITABLE, 52u, 0u);
        ObserveSessionSnapshot(&editable, 1);
        if (g_phase != PHASE_FAILED || g_obj != (void*)(ULONG_PTR)oldObject ||
            g_placedGeneration != 51u || g_retiredHostRegistrationOwnerCount != 0u ||
            FakeRead32(kFakeManager + kStoreOffset + kStoreCountOff) != 1u) fail = 9u;
    }

    // An unlink failure remains terminal with the published object and owner intact.
    if (!fail) {
        ResetModuleState();
        PrimeFakeEngine();
        SetGenerationSession(&g_sessionGateFakeState, LSS_SESSION_FROZEN, 61u, 61u);
        TickIdle();
        const unsigned oldObject = (unsigned)(ULONG_PTR)g_obj;
        g_testRemoveWriteFaultAt = 0u;
        LssSessionStateV1 editable;
        SetGenerationSession(&editable, LSS_SESSION_EDITABLE, 62u, 0u);
        ObserveSessionSnapshot(&editable, 1);
        if (g_phase != PHASE_FAILED || g_obj != (void*)(ULONG_PTR)oldObject ||
            g_placedGeneration != 61u || g_retiredHostRegistrationOwnerCount != 0u ||
            FakeRead32(kFakeManager + kStoreOffset + kStoreCountOff) != 1u ||
            FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidLo) != g_uidLo ||
            FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidHi) != g_uidHi) fail = 10u;
    }

    // A foreign uid survives safe unlink; the successor refuses before it can write.
    if (!fail) {
        ResetModuleState();
        PrimeFakeEngine();
        SetGenerationSession(&g_sessionGateFakeState, LSS_SESSION_FROZEN, 71u, 71u);
        TickIdle();
        FakeWrite32(kFakeManager + kMatchInternalOffset + kMiUidLo, 0x11112222u);
        FakeWrite32(kFakeManager + kMatchInternalOffset + kMiUidHi, 0x33334444u);
        LssSessionStateV1 editable;
        SetGenerationSession(&editable, LSS_SESSION_EDITABLE, 72u, 0u);
        ObserveSessionSnapshot(&editable, 1);
        if (g_phase != PHASE_IDLE || g_obj != 0 || g_retiredHostRegistrationOwnerCount != 1u ||
            FakeRead32(kFakeManager + kStoreOffset + kStoreCountOff) != 0u ||
            FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidLo) != 0x11112222u ||
            FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidHi) != 0x33334444u) fail = 11u;
        SetGenerationSession(&g_sessionGateFakeState, LSS_SESSION_FROZEN, 72u, 72u);
        TickIdle();
        if (!fail && (g_phase != PHASE_IDLE || g_obj != 0 || g_inserts != 0u ||
                      FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidLo) != 0x11112222u ||
                      FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidHi) != 0x33334444u)) fail = 12u;
    }

    ResetModuleState();
    PrimeFakeEngine();
    g_productStartRequired = savedProductRequired;
    g_sessionProviderTestOverride = savedProviderOverride;
    g_sessionGateFakeState = savedGateState;
    g_sessionGateFakeAnswers = savedGateAnswers;
    g_moduleInstance = savedInstance;
    g_pinnedModule = savedPinnedModule;
    g_modulePinned = savedPinned;
    g_modulePinApi = savedPinApi;
    return fail;
}

unsigned FakeFirstVisibleHostAsync(void) {
    const unsigned store = kFakeManager + kStoreOffset;
    const unsigned count = FakeRead32(store + kStoreCountOff);
    const unsigned base = FakeRead32(store + kStoreBaseOff);
    for (unsigned i = 0; i < count; ++i) {
        const unsigned rec = base + i * kRecordStride;
        const unsigned obj = FakeRead32(rec + kRecObjOff);
        unsigned namePtr = 0, nameLen = 0;
        unsigned char hidden = 0;
        const bool moduleObject = obj == (unsigned)(ULONG_PTR)g_obj;
        const bool readable = obj &&
            (moduleObject ? (RawReadU32(obj + kObjNamePtrOff, &namePtr) &&
                             RawReadU32(obj + kObjNameLenOff, &nameLen) &&
                             RawReadU8(obj + kObjHiddenOff, &hidden)) :
                            (ReadU32(obj + kObjNamePtrOff, &namePtr) &&
                             ReadU32(obj + kObjNameLenOff, &nameLen) &&
                             ReadU8(obj + kObjHiddenOff, &hidden)));
        if (!readable || hidden ||
            nameLen != kObjNameLenValue) continue;
        static const char kHostAsyncName[] = "HostAsync";
        bool match = true;
        for (unsigned j = 0; j <= kObjNameLenValue; ++j) {
            unsigned char c = 0;
            if (!ReadU8(namePtr + j, &c) || c != (unsigned char)kHostAsyncName[j]) {
                match = false;
                break;
            }
        }
        if (match) return obj;
    }
    return 0u;
}

// A single-purpose fixture for the scheduler callback path. It proves that a
// native HostAsync row ordered behind the retained module owner causes only the
// module object's hidden byte to change; the ordinary newer-EDITABLE rollback
// still owns store/UID cleanup and quarantines the old allocation.
unsigned ConnectPredecessorSelfTest(void) {
    const unsigned savedProductRequired = g_productStartRequired;
    const bool savedProviderOverride = g_sessionProviderTestOverride;
    const LssSessionStateV1 savedGateState = g_sessionGateFakeState;
    const int savedGateAnswers = g_sessionGateFakeAnswers;
    const HMODULE savedInstance = g_moduleInstance;
    const HMODULE savedPinnedModule = g_pinnedModule;
    const bool savedPinned = g_modulePinned;
    const GetModuleHandleExAProc savedPinApi = g_modulePinApi;
    const unsigned savedPinReturned = (unsigned)(ULONG_PTR)g_fakeModulePinReturned;
    const bool savedPinResult = g_fakeModulePinResult;
    const int savedBias = g_bias;
    const unsigned savedInsert = g_insertVa;
    const HMODULE testModule = (HMODULE)(ULONG_PTR)0x12340000u;

    unsigned fail = 0u;
    if (!FakeAlloc()) return 1u;
    g_bias = (int)((unsigned)(ULONG_PTR)g_fake - kFakeAnchor);
    g_insertVa = (unsigned)(ULONG_PTR)&HrFakeInsertTarget;
    ResetModuleState();
    PrimeFakeEngine();
    g_moduleInstance = testModule;
    g_pinnedModule = 0;
    g_modulePinned = false;
    g_modulePinApi = &FakeModuleHandleExPin;
    g_fakeModulePinReturned = testModule;
    g_fakeModulePinResult = true;
    g_fakeModulePinArgsOk = false;
    g_productStartRequired = 1u;
    g_sessionProviderTestOverride = true;
    g_sessionGateFakeAnswers = 1;
    SetGenerationSession(&g_sessionGateFakeState, LSS_SESSION_FROZEN, 41u, 41u);

    TickIdle();
    if (g_phase != PHASE_PLACED || g_placedGeneration != 41u || !g_obj ||
        g_inserts != 1u || g_uidWrites != 1u || !g_modulePinned) fail = 1u;

    const unsigned oldObject = (unsigned)(ULONG_PTR)g_obj;
    const unsigned oldKey = g_key;
    const unsigned oldUidLo = g_uidLo, oldUidHi = g_uidHi;
    const unsigned fakeStore = kFakeManager + kStoreOffset;
    if (!fail) {
        unsigned char* nativeObj = (unsigned char*)FakeVa(kFakeNativeHostVa);
        for (unsigned i = 0; i < 0x120u; ++i) nativeObj[i] = 0;
        const char nativeName[] = "HostAsync";
        for (unsigned i = 0; i <= kObjNameLenValue; ++i)
            *(unsigned char*)FakeVa(kFakeNativeNameVa + i) = (unsigned char)nativeName[i];
        FakeWrite32(kFakeNativeHostVa + kObjVtableOff, kEngineHostAsyncVtable);
        FakeWrite32(kFakeNativeHostVa + kObjNamePtrOff, kFakeNativeNameVa);
        FakeWrite32(kFakeNativeHostVa + kObjNameCapOff, kObjNameCapValue);
        FakeWrite32(kFakeNativeHostVa + kObjNameLenOff, kObjNameLenValue);
        FakeWrite32(kFakeNativeHostVa + kObjStoreOff, fakeStore);
        FakeWrite32(kFakeNativeHostVa + kObjKeyOff, 0x5Fu);
        FakeWrite8(kFakeNativeHostVa + kObjHiddenOff, 0u);

        const unsigned count = FakeRead32(fakeStore + kStoreCountOff);
        const unsigned base = FakeRead32(fakeStore + kStoreBaseOff);
        const unsigned rec = base + count * kRecordStride;
        FakeWrite32(rec + kRecObjOff, kFakeNativeHostVa);
        FakeWrite32(rec + kRecOwnOff, 1u);
        FakeWrite32(rec + kRecTimeOff, 0x87654321u);
        FakeWrite32(rec + 0x0Cu, 0x60u);
        FakeWrite32(rec + kRecKeyOff, 0x60u); // near miss: row key does not match object id
        FakeWrite32(rec + kRecTailOff, 0u);
        FakeWrite32(fakeStore + kStoreCountOff, count + 1u);

        if (HrObjAlive(g_obj) != 1 ||
            ((unsigned char*)g_obj)[kObjHiddenOff] != 0u ||
            FakeRead32(fakeStore + kStoreCountOff) != 2u) fail = 2u;
    }

    if (!fail) {
        const unsigned nativeRec = kFakeArrayVa + kRecordStride;
        FakeWrite32(nativeRec + 0x0Cu, 0x5Fu);
        FakeWrite32(nativeRec + kRecKeyOff, 0x5Fu);
        unsigned ownerBacklink = 0u, ownerObjectKey = 0u;
        const bool ownerAnchors = RawReadU32(oldObject + kObjStoreOff, &ownerBacklink) &&
                                  RawReadU32(oldObject + kObjKeyOff, &ownerObjectKey);
        if (HrObjAlive(g_obj) != 1 ||
            ((unsigned char*)g_obj)[kObjHiddenOff] != 1u ||
            g_obj != (void*)(ULONG_PTR)oldObject || g_key != oldKey ||
            !ownerAnchors || ownerBacklink != fakeStore || ownerObjectKey != oldKey ||
            g_inserts != 1u || g_uidWrites != 1u || g_reverts != 0u ||
            g_retiredHostRegistrationOwnerCount != 0u || g_objQuarantined ||
            FakeRead32(fakeStore + kStoreCountOff) != 2u ||
            FakeRead32(kFakeArrayVa + kRecObjOff) != oldObject ||
            FakeRead32(kFakeArrayVa + kRecKeyOff) != oldKey ||
            FakeRead32(nativeRec + kRecObjOff) != kFakeNativeHostVa ||
            FakeRead32(nativeRec + kRecKeyOff) != 0x5Fu ||
            FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidLo) != oldUidLo ||
            FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidHi) != oldUidHi ||
            FakeFirstVisibleHostAsync() != kFakeNativeHostVa) fail = 3u;
        if (!fail && (FakeRead32(kFakeNativeHostVa + kObjVtableOff) != kEngineHostAsyncVtable ||
                      FakeRead32(kFakeNativeHostVa + kObjKeyOff) != 0x5Fu ||
                      FakeRead32(kFakeNativeHostVa + kObjStoreOff) != fakeStore ||
                      *(unsigned char*)FakeVa(kFakeNativeHostVa + kObjHiddenOff) != 0u)) fail = 4u;
    }

    if (!fail) {
        HrTickHandler();
        if (g_phase != PHASE_PLACED || g_inserts != 1u || g_uidWrites != 1u ||
            ((unsigned char*)g_obj)[kObjHiddenOff] != 1u) fail = 5u;
    }

    if (!fail) {
        LssSessionStateV1 editable;
        SetGenerationSession(&editable, LSS_SESSION_EDITABLE, 42u, 0u);
        ObserveSessionSnapshot(&editable, 1);
        unsigned retiredBacklink = 0u, retiredObjectKey = 0u;
        const bool retiredAnchors = RawReadU32(oldObject + kObjStoreOff, &retiredBacklink) &&
                                    RawReadU32(oldObject + kObjKeyOff, &retiredObjectKey);
        if (g_phase != PHASE_IDLE || g_obj != 0 || g_retiredHostRegistrationOwnerCount != 1u ||
            !g_retiredHostRegistrationOwners || g_retiredHostRegistrationOwners->generation != 41u ||
            g_retiredHostRegistrationOwners->object != oldObject ||
            g_retiredHostRegistrationOwners->store != fakeStore ||
            g_retiredHostRegistrationOwners->key != oldKey ||
            !retiredAnchors || retiredBacklink != fakeStore || retiredObjectKey != oldKey ||
            ((unsigned char*)oldObject)[kObjHiddenOff] != 1u ||
            !PageState(oldObject, kObjSize, false) || HrObjAlive((void*)(ULONG_PTR)oldObject) != 1 ||
            FakeRead32(fakeStore + kStoreCountOff) != 1u ||
            FakeRead32(kFakeArrayVa + kRecObjOff) != kFakeNativeHostVa ||
            FakeRead32(kFakeArrayVa + kRecKeyOff) != 0x5Fu ||
            FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidLo) != kUnset ||
            FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidHi) != kUnset) fail = 6u;
    }

    if (!fail) {
        SetGenerationSession(&g_sessionGateFakeState, LSS_SESSION_FROZEN, 42u, 42u);
        TickIdle(); // the native job remains first visible; host registration must wait for store empty
        if (g_phase != PHASE_IDLE || g_inserts != 0u || g_uidWrites != 0u ||
            FakeRead32(fakeStore + kStoreCountOff) != 1u) fail = 7u;
        else {
            FakeWrite32(fakeStore + kStoreCountOff, 0u); // synthetic native job completion
            TickIdle();
            if (g_phase != PHASE_PLACED || !g_obj ||
                (unsigned)(ULONG_PTR)g_obj == oldObject || g_placedGeneration != 42u ||
                g_inserts != 1u || g_uidWrites != 1u ||
                g_retiredHostRegistrationOwnerCount != 1u ||
                g_retiredHostRegistrationOwners->object != oldObject) fail = 8u;
        }
    }

    ResetModuleState();
    FakeFree();
    g_bias = savedBias;
    g_insertVa = savedInsert;
    g_productStartRequired = savedProductRequired;
    g_sessionProviderTestOverride = savedProviderOverride;
    g_sessionGateFakeState = savedGateState;
    g_sessionGateFakeAnswers = savedGateAnswers;
    g_moduleInstance = savedInstance;
    g_pinnedModule = savedPinnedModule;
    g_modulePinned = savedPinned;
    g_modulePinApi = savedPinApi;
    g_fakeModulePinReturned = (HMODULE)(ULONG_PTR)savedPinReturned;
    g_fakeModulePinResult = savedPinResult;
    return fail;
}

void SetDetail(unsigned* detail, unsigned code) { if (detail) *detail = code; }

// ===========================================================================
// 11. the self-tests
// ===========================================================================
// (1) the pure checks: pinned constants, the object's field table, the key policy,
//     the stub's 21-byte skeleton and its ESP model.
int SelfTest(char* detail, unsigned cap) {
    unsigned n = 0;
    detail[0] = '\0';
    const char* msg = 0;
    const unsigned sessionGateTest = SessionGateSelfTest();
    const unsigned sessionStateProbeTest = SessionStateProbeSelfTest();

    if (sessionGateTest != 0u) msg = "session_gate_selftest_failed;";
    else if (sessionStateProbeTest != 0u) msg = "session_state_probe_selftest_failed;";
    else if (kProductConfigSection == 0 || lstrcmpA(kProductConfigSection, "product") != 0 ||
             lstrcmpA(kProductStartKey, "product_start_required") != 0) msg = "product_start_config_pin_wrong;";
    else if (kSiteVa != 0x004486EEu) msg = "site_va_wrong;";
    else if (kSiteSteal != 5u) msg = "site_steal_wrong;";
    else if (kSiteBytes[0] != 0xB8 || kSiteBytes[1] != 0x4C || kSiteBytes[2] != 0xE7 ||
             kSiteBytes[3] != 0xF0 || kSiteBytes[4] != 0x00) msg = "site_bytes_wrong;";
    else if (kSehScopeValue != 0x00F0E74Cu) msg = "seh_scope_value_wrong;";
    else if (kResumeVa != kResumeVaExpected) msg = "resume_not_site_plus_steal;";
    else if (kResumeVa != 0x004486F3u) msg = "resume_wrong;";
    else if (kSizeOfImage != 0x01375000u) msg = "sizeofimage_wrong;";
    else if (kTimeDateStamp != 0x57080767u) msg = "timestamp_wrong;";
    else if (kImageBase != 0x00400000u) msg = "imagebase_wrong;";
    else if (kMachine != 0x014Cu) msg = "machine_wrong;";
    else if (kInsertVa != 0x00558E00u) msg = "insert_va_wrong;";
    else if (kStoreOffset != 0xB10u || kStoreVtable != 0x010A9A68u) msg = "store_pin_wrong;";
    else if (kMatchInternalOffset != 0x1908u || kMiVtable != 0x010AF9DCu) msg = "matchinternal_pin_wrong;";
    else if (kPartyServiceOffset != 0x1AF8u || kPartyServiceVtable != 0x010AB324u) msg = "party_pin_wrong;";
    else if (kSerialCounterVa != 0x0133503Cu) msg = "serial_counter_pin_wrong;";
    else if (kManagerGlobal != 0x01335030u) msg = "manager_global_wrong;";
    else if (kRecKeyOff != 0x10u || kRecObjOff != 0x00u || kRecOwnOff != 0x04u) msg = "record_pin_wrong;";
    else if (kRecordStride != 0x18u) msg = "record_stride_wrong;";
    else if (kObjNameLenValue != 9u) msg = "name_len_wrong;";
    else if (kObjKeyOff != 0x14u) msg = "obj_key_offset_wrong;";
    else if (kStubLength != 21u) msg = "stub_length_wrong;";
    else if (kStubOffJmpField != 17u || kStubOffReplay != 11u || kStubOffPopfd != 10u)
        msg = "stub_offsets_wrong;";
    // --- the lobby barrier: the latch site, the switch and the latch stub ---------
    else if (kLatchSiteVa != 0x004798A1u) msg = "latch_site_va_wrong;";
    else if (kLatchSteal != 5u) msg = "latch_steal_wrong;";
    else if (kLatchBytes[0] != 0x0F || kLatchBytes[1] != 0xB6 || kLatchBytes[2] != 0x44 ||
             kLatchBytes[3] != 0x24 || kLatchBytes[4] != 0x04) msg = "latch_site_bytes_wrong;";
    else if (kLatchResumeVa != kLatchResumeVaExpected) msg = "latch_resume_not_site_plus_steal;";
    else if (kLatchResumeVa != 0x004798A6u) msg = "latch_resume_wrong;";
    else if (kLatchClassVtable != 0x010954ACu) msg = "latch_class_vtable_wrong;";
    else if (kLatchFrameArgOff != 0x28u || kLatchFrameEcxOff != 0x18u) msg = "latch_frame_offsets_wrong;";
    else if (kLatchStubLength != 27u) msg = "latch_stub_length_wrong;";
    else if (kLatchStubOffHandler != 5u || kLatchStubOffCall != 10u ||
             kLatchStubOffReplay != 17u || kLatchStubOffJmpField != 23u ||
             kLatchStubOffPushEcx != 4u || kLatchStubOffAddEsp != 12u)
        msg = "latch_stub_offsets_wrong;";
    else if (kBarrierDefault != 0u) msg = "barrier_default_not_off;";
    else if (lstrcmpA(kBarrierConfigRelPath, "lss\\host_registration_config.ini") != 0) msg = "barrier_config_path_wrong;";
    else if (lstrcmpA(kBarrierConfigSection, "barrier") != 0) msg = "barrier_config_section_wrong;";
    else if (lstrcmpA(kBarrierConfigKey, "withhold") != 0) msg = "barrier_config_key_wrong;";

    // (2) the object's field table, read back out of the built bytes.
    if (!msg) {
        unsigned char page[kObjSize + 16];
        InitVtable();
        void* o = BuildObjectAt(page);
        const unsigned ov = (unsigned)(ULONG_PTR)o;
        if (g_vtable[0] != (void*)&HrObjDeletingDtor) msg = "obj_slot0_wrong;";
        else if (g_vtable[1] != (void*)&HrObjAlive) msg = "obj_slot1_wrong;";
        else if (HrObjAlive(0) != 1) msg = "obj_slot1_not_nonzero;";
        else if (*(unsigned*)(page + kObjVtableOff) != (unsigned)(ULONG_PTR)&g_vtable[0]) msg = "obj_vtable_wrong;";
        else if (*(unsigned*)(page + kObjNamePtrOff) != (unsigned)(ULONG_PTR)&g_nameText[0]) msg = "obj_nameptr_wrong;";
        else if (g_nameText[0] != 'H' || g_nameText[8] != 'c' || g_nameText[9] != '\0') msg = "obj_name_text_wrong;";
        else if (*(unsigned*)(page + kObjNameCapOff) != kObjNameCapValue) msg = "obj_capacity_wrong;";
        else if (*(unsigned*)(page + kObjNameLenOff) != 9u) msg = "obj_length_wrong;";
        else if (*(unsigned*)(page + kObjStoreOff) != 0u) msg = "obj_store_backlink_not_zero;";
        else if (*(unsigned*)(page + kObjKeyOff) != ov) msg = "obj_key_is_not_object_address;";
        else if (page[kObjHiddenOff] != 0) msg = "obj_hidden_not_zero;";
        else if (*(unsigned*)(page + kObjJoinLoOff) != kUnset ||
                 *(unsigned*)(page + kObjJoinHiOff) != kUnset) msg = "obj_join_uid_not_unset;";
        else if (*(unsigned*)(page + kObjBcOff) != 0u) msg = "obj_bc_not_zero;";
        else if (page[kObjUidByteOff] != 0) msg = "obj_110_not_zero;";
        else if (*(unsigned*)(page + kObjHostLoOff) != kUnset ||
                 *(unsigned*)(page + kObjHostHiOff) != kUnset) msg = "obj_host_uid_not_unset;";
    }

    // (3) the key policy, every path.
    if (!msg) {
        unsigned key = 0; const char* why = 0;
        if (!DecideKey(0x70000000u, 0x00200000u, &key, &why) || key != 0x70000000u) msg = "key_policy_rejects_valid;";
        else if (DecideKey(0x00100000u, 0x00200000u, &key, &why)) msg = "key_policy_accepts_below_serial;";
        else if (DecideKey(0x70000000u, 0u, &key, &why)) msg = "key_policy_accepts_zero_serial;";
        else if (DecideKey(0x70000000u, 0x90000000u, &key, &why)) msg = "key_policy_accepts_top_half_serial;";
        else if (DecideKey(0u, 0x10u, &key, &why)) msg = "key_policy_accepts_null_object;";
    }

    // (4) the emitted stub, its rel32 field, and its stack/ESP model.
    if (!msg) {
        unsigned char code[64];
        const unsigned stubVa = 0x10000000u;
        const unsigned len = BuildStub(code, stubVa);
        if (len != kStubLength) msg = "stub_length_wrong;";
        else if (code[0] != 0x9C || code[1] != 0x60) msg = "stub_prologue_wrong;";
        else if (code[2] != 0xB8 || code[7] != 0xFF || code[8] != 0xD0) msg = "stub_call_wrong;";
        else if (code[9] != 0x61 || code[10] != 0x9D) msg = "stub_restore_wrong;";
        else if (code[11] != 0xB8 || code[12] != 0x4C || code[13] != 0xE7 ||
                 code[14] != 0xF0 || code[15] != 0x00) msg = "stub_replay_wrong;";
        else if (code[16] != 0xE9) msg = "stub_jmp_wrong;";
        else if (!StubFieldsConsistent(code, stubVa, len)) msg = "stub_fields_wrong;";
        else if (StubFieldsConsistent(code, stubVa + 0x1000u, len)) msg = "stub_fields_not_checked;";
    }
    if (!msg) {
        unsigned char wrapped[64];
        const unsigned farVa = 0xFFF00000u;
        const unsigned wlen = BuildStub(wrapped, farVa);
        if (!StubFieldsConsistent(wrapped, farVa, wlen)) msg = "wrapped_stub_rejected;";
        else if (StubFieldsConsistent(wrapped, 0x00400000u, wlen)) msg = "wrapped_stub_misverified;";
    }
    if (!msg) {
        char sd[96];
        for (unsigned i = 0; i < sizeof(sd); ++i) sd[i] = '\0';
        if (!StubReadSelfTest(sd, sizeof(sd))) {
            const char* m = sd[0] ? sd : "stub_model_failed;";            for (unsigned i = 0; m[i] && n + 1 < cap; ++i) detail[n++] = m[i];
            detail[n] = '\0';
            return 0;
        }
    }

    // (4b) the LATCH stub: skeleton, handler operand, rel32 field, stolen bytes and
    //      the frame math (the handler is called with ESP = entry-40 and the block base
    //      as its argument, so [B+0x28] is the engine's own [esp+4]).
    if (!msg) {
        char sd[96];
        for (unsigned i = 0; i < sizeof(sd); ++i) sd[i] = '\0';
        if (!LatchStubReadSelfTest(sd, sizeof(sd))) {
            const char* m = sd[0] ? sd : "latch_stub_model_failed;";
            for (unsigned i = 0; m[i] && n + 1 < cap; ++i) detail[n++] = m[i];
            detail[n] = '\0';
            return 0;
        }
    }

    // (5) the phase names the log prints.
    if (!msg) {
        if (lstrcmpiA(PhaseName(PHASE_IDLE), "IDLE") != 0) msg = "phase_name_idle;";
        else if (lstrcmpiA(PhaseName(PHASE_PLACED), "PLACED") != 0) msg = "phase_name_placed;";
        else if (lstrcmpiA(PhaseName(PHASE_FAILED), "FAILED") != 0) msg = "phase_name_failed;";
    }

    // Exercise log path acceptance inside the module directory and refusal for
    // other Steam paths without creating or arming either path.
    if (!msg) {
        const char* selfR = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Dawn of War II - "
                            "Retribution\\LSS\\dow2-last-stand\\modules";
        char candR[MAX_PATH];
        wsprintfA(candR, "%s\\host_registration_logs\\host_registration-1.log", selfR);
        unsigned refusedR = 9u, steamR = 9u;
        const char* reasonR = "seed";
        if (!SteamPath(candR)) msg = "log_self_dir_not_steam_shaped;";
        else if (!LogOpenCandidateIn(selfR, candR, false, &refusedR, &steamR, &reasonR))
            msg = "log_self_dir_refused;";
        else if (refusedR != 0u || steamR != 1u ||
                 lstrcmpA(reasonR, "dll_dir_steam_allowed") != 0)
            msg = "log_self_dir_reason_wrong;";
        else {
            const char* otherR = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Dawn of War II - "
                                 "Retribution\\artifacts\\game_state\\vanilla\\host_registration_logs\\host_registration-1.log";
            refusedR = 0u; steamR = 0u; reasonR = "seed";
            if (LogOpenCandidateIn(selfR, otherR, false, &refusedR, &steamR, &reasonR))
                msg = "log_other_steam_path_accepted;";
            else if (refusedR != 1u || steamR != 1u || lstrcmpA(reasonR, "refused_steam") != 0)
                msg = "log_other_steam_path_reason_wrong;";
            else if (UnderDirOf(selfR, "c:\\program files (x86)\\steam\\steamapps\\common\\dawn of "
                                       "war ii - retribution\\lss\\dow2-last-stand\\modules2\\x.log"))
                msg = "log_prefix_not_whole_component;";
        }
    }

    if (!msg) {
        const char* m = "selftest_ok";
        for (unsigned i = 0; m[i] && n + 1 < cap; ++i) detail[n++] = m[i];
        detail[n] = '\0';
        return 1;
    }
    for (unsigned i = 0; msg[i] && n + 1 < cap; ++i) detail[n++] = msg[i];
    detail[n] = '\0';
    return 0;
}

// (2) the synthetic-engine check: the REAL handler, the REAL guards, the REAL
//     insert ABI and the REAL rollback, driven through the state machine.
int EngineSelfTest(unsigned* detail) {
    SetDetail(detail, 0);
    if (!FakeAlloc()) { SetDetail(detail, 1); return 0; }
    g_bias = (int)((unsigned)(ULONG_PTR)g_fake - kFakeAnchor);
    g_insertVa = (unsigned)(ULONG_PTR)&HrFakeInsertTarget;
    ResetModuleState();
    PrimeFakeEngine();

    unsigned fail = 0;

    // ---- 0. placement refuses before allocation or engine writes if the
    //          process-lifetime module pin cannot be acquired
    {
        const HMODULE savedInstance = g_moduleInstance;
        const HMODULE savedPinnedModule = g_pinnedModule;
        const bool savedPinned = g_modulePinned;
        const GetModuleHandleExAProc savedPinApi = g_modulePinApi;
        const HMODULE expected = (HMODULE)(ULONG_PTR)0x12340000u;
        g_moduleInstance = expected;
        g_pinnedModule = 0;
        g_modulePinned = false;
        g_modulePinApi = &FakeModuleHandleExPin;
        g_fakeModulePinCalls = 0u;
        g_fakeModulePinFlags = 0u;
        g_fakeModulePinAddress = 0;
        g_fakeModulePinReturned = 0;
        g_fakeModulePinResult = false;
        g_fakeModulePinArgsOk = false;
        TickIdle();
        if (g_fakeModulePinCalls != 1u || !g_fakeModulePinArgsOk ||
            g_fakeModulePinFlags != (GET_MODULE_HANDLE_EX_FLAG_PIN |
                                     GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS)) fail = 400;
        else if (g_phase != PHASE_FAILED ||
                 !SameName(g_terminalFailureReason, "module_residency_unavailable")) fail = 401;
        else if (g_obj != 0 || g_inserts != 0u || g_uidWrites != 0u ||
                 g_fakeCalls != 0u || FakeRead32(kFakeManager + kStoreOffset + kStoreCountOff) != 0u)
            fail = 402;
        else if (FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidLo) != kUnset ||
                 FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidHi) != kUnset) fail = 403;

        ResetModuleState();
        PrimeFakeEngine();
        g_moduleInstance = expected;
        g_pinnedModule = 0;
        g_modulePinned = false;
        g_modulePinApi = &FakeModuleHandleExPin;
        g_fakeModulePinCalls = 0u;
        g_fakeModulePinReturned = expected;
        g_fakeModulePinResult = true;
        g_fakeModulePinArgsOk = false;
        if (fail == 0 && !EnsureModulePinnedForPlacement()) fail = 404;
        else if (fail == 0 && (g_fakeModulePinCalls != 1u || !g_fakeModulePinArgsOk ||
                 !g_modulePinned || g_pinnedModule != expected)) fail = 405;

        g_moduleInstance = savedInstance;
        g_pinnedModule = savedPinnedModule;
        g_modulePinned = savedPinned;
        g_modulePinApi = savedPinApi;
        ResetModuleState();
        PrimeFakeEngine();
    }

    // ---- 1. no engine state at all: the handler must REFUSE and write nothing
    {
        const int keepBias = g_bias;
        g_bias = 0;                       // the real host addresses: nothing is mapped there
        HrTickHandler();
        g_bias = keepBias;
        if (g_inserts != 0 || g_uidWrites != 0 || g_obj != 0) fail = 100;
        else if (g_refusals == 0) fail = 101;
        else if (g_phase != PHASE_IDLE) fail = 102;
    }

    // ---- 2. full IDLE -> PLACED, with the register ABI asserted by the target
    ResetModuleState();
    PrimeFakeEngine();
    HrTickHandler();
    if (fail == 0) {
        if (g_phase != PHASE_PLACED) fail = 2;
        else if (g_inserts != 1 || g_uidWrites != 1) fail = 3;
        else if (g_fakeCalls != 1) fail = 4;
        else if (g_fakeAbiOk != 0) fail = 5;
        else if (g_fakeOwn != 0u) fail = 6;                       // ownership stays with us
        else if (g_fakeStore != kFakeManager + kStoreOffset) fail = 7;
        else if (g_fakeObj != (unsigned)(ULONG_PTR)g_obj) fail = 8;
        else if (g_fakeKey != g_key) fail = 9;
        // MatchInternal is embedded at manager+0x1908; the roster header points to
        // an array of member pointers. Assert both levels before using the fixture.
        else if (g_seenMiVa != kFakeManager + kMatchInternalOffset) fail = 80;
        else if (g_seenMiVa == kMiVtable) fail = 81;              // embedded object is not its vtable
        else if (g_seenRosterBegin != kFakeRosterArrayVa) fail = 82;
        else if (g_seenRosterElement != kFakeRosterVa) fail = 83;
        else if (g_seenRecordVa != kFakeRosterVa) fail = 84;
        else if (g_seenRecordVa == g_seenRosterBegin) fail = 85;  // one-level reading
        else if (FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidLo) != kFakeUidLo) fail = 10;
        else if (FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidHi) != kFakeUidHi) fail = 11;
        else if (FakeRead32(kFakeManager + kStoreOffset + kStoreCountOff) != 1u) fail = 12;
        else if (FakeRead32(kFakeArrayVa + kRecObjOff) != (unsigned)(ULONG_PTR)g_obj) fail = 13;
        else if (FakeRead32(kFakeArrayVa + kRecKeyOff) != g_key) fail = 14;
        else if (g_key != (unsigned)(ULONG_PTR)g_obj) fail = 15;
        else if (*(unsigned*)((unsigned char*)g_obj + kObjNameLenOff) != 9u) fail = 16;
        else if (*(char*)(*(unsigned*)((unsigned char*)g_obj + kObjNamePtrOff) + 0) != 'H') fail = 17;
        else if (*(unsigned*)((unsigned char*)g_obj + kObjStoreOff) != kFakeManager + kStoreOffset) fail = 18;
    }

    // ---- 3. later ticks must not write again
    if (fail == 0) {
        const unsigned objBefore = (unsigned)(ULONG_PTR)g_obj;
        HrTickHandler();
        HrTickHandler();
        if (g_inserts != 1 || g_uidWrites != 1 || g_fakeCalls != 1) fail = 20;
        else if ((unsigned)(ULONG_PTR)g_obj != objBefore) fail = 21;
        else if (g_phase != PHASE_PLACED) fail = 22;
    }

    // ---- 4. the record disappears -> LOST, and still no second insert
    if (fail == 0) {
        FakeWrite32(kFakeArrayVa + kRecObjOff, 0xDEADBEEFu);
        FakeWrite32(kFakeManager + kStoreOffset + kStoreCountOff, 0u);
        HrTickHandler();
        if (g_phase != PHASE_FAILED) fail = 30;
        else if (g_lost == 0) fail = 31;
        else if (g_inserts != 1 || g_fakeCalls != 1) fail = 32;
    }

    // ---- 5. the unload rollback: record out, uid back to -1:-1, object quarantined
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        HrTickHandler();
        if (g_phase != PHASE_PLACED) fail = 40;
        else {
            Uninstall();
            if (FakeRead32(kFakeManager + kStoreOffset + kStoreCountOff) != 0u) fail = 41;
            else if (FakeRead32(kFakeMiVa + kMiUidLo) != kUnset) fail = 42;
            else if (FakeRead32(kFakeMiVa + kMiUidHi) != kUnset) fail = 43;
            else if (!g_obj || !g_objQuarantined || !g_modulePinned ||
                     g_pinnedModule != g_moduleInstance) fail = 44;
            else if (g_reverts == 0) fail = 45;
            else if (g_phase != PHASE_FAILED) fail = 46;
            else {
                void* const retired = g_obj;
                void* const retiredVtable = *(void**)retired;
                const unsigned retiredName = *(unsigned*)((unsigned char*)retired + kObjNamePtrOff);
                const unsigned ticksBefore = g_ticks;
                const unsigned insertsBefore = g_inserts;
                const unsigned uidWritesBefore = g_uidWrites;
                const unsigned revertsBefore = g_reverts;
                if (retiredVtable != (void*)g_vtable ||
                    ((void**)retiredVtable)[0] != (void*)&HrObjDeletingDtor ||
                    ((void**)retiredVtable)[1] != (void*)&HrObjAlive ||
                    retiredName != (unsigned)(ULONG_PTR)g_nameText)
                    fail = 47;
                else if (HrObjAlive(retired) != 1) fail = 48;
                else {
                    HrObjDeletingDtor(retired, 1u);
                    if (g_obj != retired || !g_objQuarantined || *(void**)retired != retiredVtable ||
                        *(char*)(ULONG_PTR)retiredName != 'H') fail = 49;
                    else if (g_ticks != ticksBefore || g_inserts != insertsBefore ||
                             g_uidWrites != uidWritesBefore || g_reverts != revertsBefore ||
                             g_phase != PHASE_FAILED) fail = 410;
                }
            }
        }
    }

    // ---- 6. a FOREIGN record carrying our key: fail closed and remove ours
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        HrTickHandler();
        if (g_phase != PHASE_PLACED) fail = 50;
        else {
            const unsigned store = kFakeManager + kStoreOffset;
            unsigned* s = (unsigned*)FakeVa(store);
            const unsigned count = s[kStoreCountOff / 4u];
            unsigned char* rec = (unsigned char*)FakeVa(kFakeArrayVa + count * kRecordStride);
            *(unsigned*)(rec + kRecObjOff) = 0xF00DF00Du;         // a foreign object
            *(unsigned*)(rec + kRecKeyOff) = g_key;               // carrying OUR key
            s[kStoreCountOff / 4u] = count + 1u;
            HrTickHandler();
            if (g_collisions == 0) fail = 51;
            else if (g_phase != PHASE_FAILED) fail = 52;
            else if (FakeRead32(store + kStoreCountOff) != 1u) fail = 53;   // ours was removed
            else if (!g_obj || !g_objQuarantined) fail = 54;
        }
    }

    // ---- 7. a foreign record with a DIFFERENT key must not be touched
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        HrTickHandler();
        if (g_phase != PHASE_PLACED) fail = 60;
        else {
            const unsigned store = kFakeManager + kStoreOffset;
            unsigned* s = (unsigned*)FakeVa(store);
            const unsigned count = s[kStoreCountOff / 4u];
            unsigned char* rec = (unsigned char*)FakeVa(kFakeArrayVa + count * kRecordStride);
            *(unsigned*)(rec + kRecObjOff) = 0xF00DF00Du;
            *(unsigned*)(rec + kRecKeyOff) = g_key + 4u;
            s[kStoreCountOff / 4u] = count + 1u;
            HrTickHandler();
            if (g_phase != PHASE_PLACED) fail = 61;
            else if (g_collisions != 0) fail = 62;
            else if (FakeRead32(store + kStoreCountOff) != 2u) fail = 63;
        }
    }

    // ---- 8. the uid pair changed under us -> LOST; rollback removes the record,
    //         keeps the engine's value, and quarantines after verified unlink
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        HrTickHandler();
        if (g_phase != PHASE_PLACED) fail = 70;
        else {
            FakeWrite32(kFakeManager + kMatchInternalOffset + kMiUidLo, 0x11111111u);
            HrTickHandler();
            if (g_phase != PHASE_FAILED) fail = 71;
            else if (FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidLo) != 0x11111111u) fail = 72;
            else {
                Uninstall();
                if (FakeRead32(kFakeManager + kStoreOffset + kStoreCountOff) != 0u) fail = 73;
                else if (FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidLo) !=
                         0x11111111u) fail = 74;
                else if (!g_obj || !g_objQuarantined) fail = 75;
            }
        }
    }

    // ---- 8b. a missing current manager refuses cleanup and retains ownership
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        HrTickHandler();
        if (g_phase != PHASE_PLACED) fail = 300;
        else {
            const unsigned obj = (unsigned)(ULONG_PTR)g_obj;
            FakeWrite32(kManagerGlobal, 0u);
            Uninstall();
            if (g_obj != (void*)(ULONG_PTR)obj) fail = 301;
            else if (FakeRead32(kFakeManager + kStoreOffset + kStoreCountOff) != 1u) fail = 302;
            else if (FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidLo) != g_uidLo) fail = 303;
            else if (g_reverts != 0u || g_phase != PHASE_FAILED) fail = 304;
            ClearFakeOwnerForTest();
            ResetModuleState();
        }
    }

    // ---- 8c. a replacement manager is not the captured placement owner
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        HrTickHandler();
        if (g_phase != PHASE_PLACED) fail = 310;
        else {
            const unsigned obj = (unsigned)(ULONG_PTR)g_obj;
            FakeWrite32(kManagerGlobal, kFakeManager + 0x2000u);
            Uninstall();
            if (g_obj != (void*)(ULONG_PTR)obj) fail = 311;
            else if (FakeRead32(kFakeManager + kStoreOffset + kStoreCountOff) != 1u) fail = 312;
            else if (FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidLo) != g_uidLo) fail = 313;
            else if (g_reverts != 0u || g_phase != PHASE_FAILED) fail = 314;
            ClearFakeOwnerForTest();
            ResetModuleState();
        }
    }

    // ---- 8d. a changed captured store also refuses cleanup
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        HrTickHandler();
        if (g_phase != PHASE_PLACED) fail = 320;
        else {
            const unsigned obj = (unsigned)(ULONG_PTR)g_obj;
            g_placedStore += 4u;
            Uninstall();
            if (g_obj != (void*)(ULONG_PTR)obj) fail = 321;
            else if (FakeRead32(kFakeManager + kStoreOffset + kStoreCountOff) != 1u) fail = 322;
            else if (FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidLo) != g_uidLo) fail = 323;
            else if (g_reverts != 0u || g_phase != PHASE_FAILED) fail = 324;
            ClearFakeOwnerForTest();
            ResetModuleState();
        }
    }

    // ---- 8e. a partial compaction failure must retain the allocation and uid
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        HrTickHandler();
        if (g_phase != PHASE_PLACED) fail = 330;
        else {
            const unsigned obj = (unsigned)(ULONG_PTR)g_obj;
            const unsigned store = kFakeManager + kStoreOffset;
            FakeWrite32(kFakeArrayVa + kRecordStride + kRecObjOff, 0xF00DF00Du);
            FakeWrite32(kFakeArrayVa + kRecordStride + kRecKeyOff, g_key + 4u);
            FakeWrite32(store + kStoreCountOff, 2u);
            g_testRemoveWriteFaultAt = 1u; // first compaction word succeeds; second fails
            g_testRemoveWriteAttempts = 0u;
            Uninstall();
            if (g_obj != (void*)(ULONG_PTR)obj) fail = 331;
            else if (g_phase != PHASE_FAILED || g_reverts != 0u) fail = 332;
            else if (FakeRead32(store + kStoreCountOff) != 2u) fail = 333;
            else if (FakeRead32(kFakeArrayVa + kRecObjOff) != 0xF00DF00Du) fail = 334;
            else if (FakeRead32(kFakeMiVa + kMiUidLo) != g_uidLo) fail = 335;
            else if (g_testRemoveWriteFaultAt != kNoRemoveWriteFault) fail = 336;
            ClearFakeOwnerForTest();
            ResetModuleState();
        }
    }

    // Refuse a fixture that stores a separate MatchInternal pointer at +0x1908;
    // the native layout embeds the object and no write is allowed on refusal.
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        const unsigned separate = kFakeMiVa + 0x1000u;            // a block of its own
        FakeWrite32(separate, kMiVtable);
        FakeWrite32(kFakeManager + kMatchInternalOffset, separate);   // POINTER, not vptr
        HrTickHandler();
        if (g_inserts != 0 || g_uidWrites != 0 || g_obj != 0) fail = 90;
        else if (g_phase != PHASE_IDLE) fail = 91;
        else if (g_refusals == 0) fail = 92;
    }

    // ---- 10. NEGATIVE LAYOUT TEST: if the roster header pointed straight at the
    //          record (the one-level reading) the guards must refuse and write nothing.
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        FakeWrite32(kFakeManager + kPartyServiceOffset + kRosterBeginOffset, kFakeRosterVa);
        FakeWrite32(kFakeRosterVa, 0u);                           // element 0 of a "record"
        HrTickHandler();
        if (g_inserts != 0 || g_uidWrites != 0 || g_obj != 0) fail = 95;
        else if (g_phase != PHASE_IDLE) fail = 96;
        else if (g_refusals == 0) fail = 97;
    }

    // Exercise refusal totals and changed-name reporting with counterfactuals.
    if (fail == 0) {
        SetBarrierForTest(0u);

        // (i) eleven refusals of ONE guard: the census counts 11, the rate limit
        //     emitted exactly 5, and no second row was created.
        ResetModuleState();
        PrimeFakeEngine();
        FakeWrite32(kFakeManager + kStoreOffset + kStoreCountOff, 3u);   // the store is busy
        for (unsigned i = 0; i < 11u; ++i) HrTickHandler();
        if (g_phase != PHASE_IDLE) fail = 200;
        else if (g_refusals != 11u) fail = 201;
        else if (g_guardTallyUsed != 1u) fail = 202;
        else if (!SameName(g_guardTally[0].name, "store_not_empty")) fail = 203;
        else if (g_guardTally[0].count != 11u) fail = 204;
        else if (g_guardTally[0].logged != 5u) fail = 205;    // the old blindness, as a number
        else if (g_guardTallyOther != 0u) fail = 206;
        // THE COUNTERFACTUAL, evaluated on the same n the new guard sees below: the
        // OLD rule (the rate limit alone) says NO at n = 6. If that ever stops being
        // true, the name-change assertion stops testing the clause it exists for.
        else if ((6u <= 5u) || ((6u % 2000u) == 0u)) fail = 207;
        else if (ShouldLogRefusal("store_not_empty", 6u)) fail = 208;        // same name: no line
        else if (!ShouldLogRefusal("roster_state_not_live", 6u)) fail = 209; // NEW name: a line

        // (ii) THE NAME CHANGE, through the real guards: the store drains but the
        //      roster is no longer live, so the refusing guard CHANGES at tick 12.
        if (fail == 0) {
            FakeWrite32(kFakeManager + kStoreOffset + kStoreCountOff, 0u);
            FakeWrite32(kFakeRosterVa + kRecStateOffset, 0u);
            HrTickHandler();
            if (g_phase != PHASE_IDLE || g_refusals != 12u) fail = 210;
            else if (g_guardTallyUsed != 2u) fail = 211;
            else if (!SameName(g_guardTally[1].name, "roster_state_not_live")) fail = 212;
            else if (g_guardTally[1].count != 1u) fail = 213;
            // *** THE POINT: the new guard IS logged at n = 12, far past the limit ***
            else if (g_guardTally[1].logged != 1u) fail = 214;
            else if (g_guardTally[0].count != 11u || g_guardTally[0].logged != 5u) fail = 215;
            // ... and the census still accounts for every refusal the module made.
            else if (g_guardTally[0].count + g_guardTally[1].count + g_guardTallyOther !=
                     g_refusals) fail = 216;
        }

        // (iii) the periodic sample survives: the 2000th refusal of one name is logged.
        if (fail == 0) {
            ResetModuleState();
            PrimeFakeEngine();
            FakeWrite32(kFakeManager + kStoreOffset + kStoreCountOff, 1u);
            for (unsigned i = 0; i < 2000u; ++i) HrTickHandler();
            if (g_refusals != 2000u) fail = 220;
            else if (g_guardTallyUsed != 1u) fail = 221;
            else if (g_guardTally[0].count != 2000u) fail = 222;
            else if (g_guardTally[0].logged != 6u) fail = 223;   // the first five + the 2000th
            else if (!ShouldLogRefusal("store_not_empty", 2000u)) fail = 224;
            else if (ShouldLogRefusal("store_not_empty", 1999u)) fail = 225;
        }

        // (iv) the table can neither overflow nor lose a refusal: past kMaxGuardNames
        //      distinct names the overflow goes to `other`, and nothing is merged.
        if (fail == 0) {
            ResetModuleState();
            char nm[8];
            for (unsigned i = 0; i < kMaxGuardNames + 5u; ++i) {
                nm[0] = 'g';
                nm[1] = (char)('a' + (i % 26u));
                nm[2] = (char)('0' + (i / 26u));
                nm[3] = '\0';
                Refuse(nm);                       // a STACK buffer: the name must be copied
            }
            unsigned sum = g_guardTallyOther;
            for (unsigned i = 0; i < g_guardTallyUsed; ++i) sum += g_guardTally[i].count;
            if (g_guardTallyUsed != kMaxGuardNames) fail = 230;
            else if (g_guardTallyOther != 5u) fail = 231;
            else if (g_refusals != kMaxGuardNames + 5u) fail = 232;
            else if (sum != g_refusals) fail = 233;
            // THE COUNTERFACTUAL for a MERGED census: an implementation that put every
            // refusal in one bucket would report row 0 with the run's whole total, so
            // this assertion - and the `sum` one above - cannot pass on that mutant.
            else if (g_guardTally[0].count == g_refusals) fail = 234;
        }

        // (v) THE TWO NEGATIVE FIXTURES. Both defects this block exists to catch are
        //     SIMULATED here and the checks are required to reject them, so neither
        //     assertion above can be vacuous.
        if (fail == 0) {
            // Rate limiting alone is silent here; a changed refusal name must be logged,
            // while the unchanged name remains silent.
            if ((12u <= 5u) || ((12u % 2000u) == 0u)) fail = 240;   // rate limit alone is silent here
            MarkRefusalLogged("neg_guard_a");
            if (ShouldLogRefusal("neg_guard_a", 12u)) fail = 241;   // unchanged name: silent
            if (!ShouldLogRefusal("neg_guard_b", 12u)) fail = 242;  // changed name: LOGGED

            // (b) "THE CENSUS MISCOUNTS." The invariant is applied to three broken
            //     tallies - a LOST refusal, a DOUBLE-counted one, and two rows MERGED
            //     under one name - and to the good one, and it must separate them.
            GuardTally bad[2];
            CopyName(bad[0].name, "neg_x"); bad[0].count = 4u; bad[0].logged = 0u;
            CopyName(bad[1].name, "neg_y"); bad[1].count = 4u; bad[1].logged = 0u;
            if (!CensusConsistent(bad, 2u, 0u, 8u)) fail = 243;     // the sound tally passes
            if (CensusConsistent(bad, 2u, 0u, 9u)) fail = 244;      // a LOST refusal is rejected
            if (CensusConsistent(bad, 2u, 0u, 7u)) fail = 245;      // a DOUBLE count is rejected
            CopyName(bad[1].name, "neg_x");                         // the same name twice
            if (CensusConsistent(bad, 2u, 0u, 8u)) fail = 246;      // MERGED rows are rejected
            else if (!CensusConsistent(g_guardTally, g_guardTallyUsed, g_guardTallyOther,
                                       g_refusals)) fail = 247;      // and the REAL census passes
        }
    }

    // Exercise the lobby barrier with an explicit fixture setting.
    if (fail == 0) {
        unsigned char formBlock[32];
        unsigned char otherBlock[32];
        unsigned char frame[0x40];
        *(unsigned*)formBlock = kLatchClassVtable;      // [ECX] == the form's vtable
        *(unsigned*)otherBlock = 0xDEADBEEFu;           // some other object
        for (unsigned i = 0; i < sizeof(frame); ++i) frame[i] = 0;
        *(unsigned*)(frame + kLatchFrameEcxOff) = (unsigned)(ULONG_PTR)formBlock;

        // 11. the switch ON, no notification yet: the handler refuses by name, writes
        //     nothing and does not even enter the guards.
        ResetModuleState();
        PrimeFakeEngine();
        SetBarrierForTest(1u);
        HrTickHandler();
        if (g_lobbied) fail = 110;
        else if (g_inserts != 0 || g_uidWrites != 0 || g_obj != 0) fail = 111;
        else if (g_phase != PHASE_IDLE) fail = 112;
        else if (g_barrierRefusals != 1u) fail = 113;
        else if (FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidLo) != kUnset) fail = 114;

        // 12. `visible: 0` alone NEVER opens the latch, and the tick keeps refusing.
        if (fail == 0) {
            *(unsigned*)(frame + kLatchFrameArgOff) = 0u;
            HrLatchHandler(frame);
            HrTickHandler();
            if (g_lobbied || g_latchFalse != 1u || g_latchTrue != 0u) fail = 120;
            else if (g_inserts != 0 || g_barrierRefusals != 2u) fail = 121;
        }

        // 13. a `visible: 1` whose ECX does NOT carry the form's vtable fails closed.
        if (fail == 0) {
            *(unsigned*)(frame + kLatchFrameEcxOff) = (unsigned)(ULONG_PTR)otherBlock;
            *(unsigned*)(frame + kLatchFrameArgOff) = 1u;
            HrLatchHandler(frame);
            if (g_lobbied || g_latchOddThis != 1u || g_latchTrue != 0u) fail = 130;
        }

        // 14. an unreadable frame also fails closed.
        if (fail == 0) {
            HrLatchHandler(0);
            *(unsigned*)(frame + kLatchFrameEcxOff) = (unsigned)(ULONG_PTR)formBlock;
            if (g_lobbied || g_latchUnreadable != 1u) fail = 135;
        }

        // 15. THE notification: `visible: 1` with the form's own vtable closes the
        //     latch, and the NEXT tick places, exactly once, through the real ABI.
        if (fail == 0) {
            *(unsigned*)(frame + kLatchFrameArgOff) = 1u;
            HrLatchHandler(frame);
            if (!g_lobbied || g_latchTrue != 1u) fail = 140;
            else {
                HrTickHandler();
                if (g_phase != PHASE_PLACED) fail = 141;
                else if (g_inserts != 1u || g_uidWrites != 1u) fail = 142;
                else if (g_fakeCalls != 1u || g_fakeAbiOk != 0) fail = 143;
                else if (g_barrierRefusals != 2u) fail = 144;   // the barrier did not refuse again
                else {
                    // 16. STICKY: a later `visible: 0` cannot take it back, and later
                    //     ticks still never write a second time.
                    *(unsigned*)(frame + kLatchFrameArgOff) = 0u;
                    HrLatchHandler(frame);
                    HrTickHandler();
                    HrTickHandler();
                    if (!g_lobbied || g_latchFalse != 2u) fail = 150;
                    else if (g_inserts != 1u || g_uidWrites != 1u || g_fakeCalls != 1u) fail = 151;
                    else if (g_phase != PHASE_PLACED) fail = 152;
                }
            }
        }

        // 17. THE BASELINE: with the switch OFF the barrier never refuses, and the
        //     placement happens on the first tick.
        if (fail == 0) {
            ResetModuleState();
            PrimeFakeEngine();
            SetBarrierForTest(0u);
            HrTickHandler();
            if (g_phase != PHASE_PLACED) fail = 160;
            else if (g_inserts != 1u || g_uidWrites != 1u) fail = 161;
            else if (g_barrierRefusals != 0u) fail = 162;
            else if (g_latchCalls != 0u || g_lobbied) fail = 163;
        }
        SetBarrierForTest(0u);
    }

    // Retire the exact owner before a new frozen generation places its owner;
    // stale or malformed generations and uncertain cleanup cannot rearm.
    if (fail == 0) {
        const unsigned generationFail = GenerationCustodySelfTest();
        if (generationFail != 0u) fail = 430u + generationFail;
    }

    Uninstall();
    ResetModuleState();
    FakeFree();
    SetDetail(detail, fail);
    if (fail) {
        Log("ENGINESELFTEST detail=%u (400..405 module pin refusal/success, 100..102 no-engine refusal, "
            "2..18 placed + layout 80..85, "
            "20..22 one-write, 30..32 lost, 40..46 rollback, 50..54 collision, 60..63 foreign key, "
            "47..49 quarantined callback safety, 410 callback state isolation, "
            "70..75 changed uid preserved through verified cleanup and quarantine, 300..304 missing manager "
            "retains owner, 310..314 changed manager retains owner, 320..324 changed store retains "
            "owner, 330..336 partial compaction failure retains allocation and uid, "
            "90..92 pointer-MatchInternal rejected, 95..97 one-level roster rejected, "
            "110..114 barrier refuses with nothing written, 120..121 visible=0 never opens, "
            "130 odd-this fails closed, 135 unreadable frame fails closed, 140..144 visible=1 "
            "latches then places exactly once, 150..152 sticky + one-write, 160..163 switch off "
            "= the baseline placement, 200..209 census counts 11 but logs 5 + the name-change "
            "counterfactual, 210..216 the guard NAME changes and IS logged at n=12, 220..225 the "
            "2000th sample survives, 230..234 the table caps and no refusal is merged or lost, "
            "240..242 the name-change defect simulated (the old rule is silent where the new one "
            "logs), 243..247 the census invariant rejects a lost, a double-counted and a merged "
            "tally while the real census passes, 431..442 generation custody, stale and "
            "malformed generation refusal, manager replacement, failed unlink, foreign UID and "
            "stateless retired callbacks)",
            fail);
    } else {
        Log("ENGINESELFTEST ok: missing process-lifetime module pin refuses before allocation or "
            "engine writes and a valid pin is accepted; with no engine mapped the handler refuses and writes nothing; "
            "IDLE->PLACED through the real insert ABI (EAX=obj, EDI=&store, EDX=key, stack byte 0) "
            "with record+0x10 == [obj+0x14]; the EMBEDDED layouts are asserted directly "
            "(mi == manager+0x1908 and != its vtable; roster begin == the element array, "
            "record == *[begin], record != begin); later ticks never write again; a vanished "
            "record is LOST; the unload rollback removes our record, restores -1:-1 and quarantines "
            "the published object while stateless callbacks remain safe; a key collision fails closed; "
            "a foreign key is left alone; a POINTER "
            "where MatchInternal is embedded, or a one-level roster, is refused without writing; "
            "and with withhold=1 the barrier refuses with nothing read and nothing written, "
            "visible=0 never opens the latch, an odd `this` and an unreadable frame fail closed, "
            "visible=1 latches (sticky) and the NEXT tick places exactly once - while withhold=0 "
            "still places on the first tick; and the refusal census counts every refusal by guard "
            "name beside the lines it actually logged - 11 refusals of one guard log 5, and a "
            "guard whose NAME changes is logged immediately at n=12, while a full table counts "
            "its overflow instead of merging or losing a refusal; generation custody retires only the verified "
            "generation-41 owner, rejects stale/zero/mismatched generations, places a distinct "
            "generation-42 object, leaves old callbacks stateless, and retains old custody on a "
            "replacement manager or failed unlink while preserving a foreign uid");
    }
    return fail ? 0 : 1;
}

// (3) the executed-stub check: the emitted bytes, on this CPU.
const unsigned kPadMarker = 0x7A4E0001u;
const unsigned kRegEbx = 0xB1B1B1B1u, kRegEsi = 0x51515151u,
               kRegEdi = 0xD1D1D1D1u, kRegEbp = 0xE1E1E1E1u, kRegEax = 0x12345678u;
unsigned g_padEax = 0, g_padEbx = 0, g_padEsi = 0, g_padEdi = 0, g_padEbp = 0;
unsigned g_padEsp = 0, g_padFlags = 0, g_runStubTarget = 0, g_entryEsp = 0;

// pad: store every register the stub restored, then the flags and ESP, then return
// the marker. The `pushfd`/`pop eax` pair nets zero on ESP.
void EmitPad(unsigned char* at) {
    unsigned n = 0;
    const unsigned slots[7] = { (unsigned)(ULONG_PTR)&g_padEax,  (unsigned)(ULONG_PTR)&g_padEbx,
                                (unsigned)(ULONG_PTR)&g_padEsi,  (unsigned)(ULONG_PTR)&g_padEdi,
                                (unsigned)(ULONG_PTR)&g_padEbp,  (unsigned)(ULONG_PTR)&g_padEsp,
                                (unsigned)(ULONG_PTR)&g_padFlags };
    at[n++] = 0xA3; *(unsigned*)(at + n) = slots[0]; n += 4;      // mov [eaxSlot], eax
    at[n++] = 0x89; at[n++] = 0x1D; *(unsigned*)(at + n) = slots[1]; n += 4;
    at[n++] = 0x89; at[n++] = 0x35; *(unsigned*)(at + n) = slots[2]; n += 4;
    at[n++] = 0x89; at[n++] = 0x3D; *(unsigned*)(at + n) = slots[3]; n += 4;
    at[n++] = 0x89; at[n++] = 0x2D; *(unsigned*)(at + n) = slots[4]; n += 4;
    at[n++] = 0x89; at[n++] = 0x25; *(unsigned*)(at + n) = slots[5]; n += 4;
    at[n++] = 0x9C;                                               // pushfd
    at[n++] = 0x58;                                               // pop eax
    at[n++] = 0xA3; *(unsigned*)(at + n) = slots[6]; n += 4;      // mov [flagsSlot], eax
    at[n++] = 0xB8; *(unsigned*)(at + n) = kPadMarker; n += 4;    // mov eax, marker
    at[n++] = 0xC3;                                               // ret
}

unsigned __attribute__((noinline)) __cdecl RunStub() {
    unsigned result = 0;
    __asm__ __volatile__ (
        "movl %2, %%edx\n\t"                 // the stub's address, read before any push
        "pushl %%ebx\n\t"
        "pushl %%esi\n\t"
        "pushl %%edi\n\t"
        "pushl %%ebp\n\t"
        "movl %%esp, %0\n\t"                 // the engine's ESP at the hook
        "movl $0xB1B1B1B1, %%ebx\n\t"
        "movl $0x51515151, %%esi\n\t"
        "movl $0xD1D1D1D1, %%edi\n\t"
        "movl $0xE1E1E1E1, %%ebp\n\t"
        "movl $0x12345678, %%eax\n\t"
        "movl $1, %%ecx\n\t"
        "cmpl $1, %%ecx\n\t"                 // ZF = 1, CF = 0 ...
        "stc\n\t"                            // ... and CF = 1: an unmistakable entry state
        "call *%%edx\n\t"
        "popl %%ebp\n\t"
        "popl %%edi\n\t"
        "popl %%esi\n\t"
        "popl %%ebx\n\t"
        : "=m" (g_entryEsp), "=a" (result)
        : "m" (g_runStubTarget)
        : "ecx", "edx", "memory", "cc");
    return result;
}

int StubExecSelfTest(unsigned* detail) {
    SetDetail(detail, 0);
    if (!FakeAlloc()) { SetDetail(detail, 1); return 0; }
    g_bias = (int)((unsigned)(ULONG_PTR)g_fake - kFakeAnchor);
    g_insertVa = (unsigned)(ULONG_PTR)&HrFakeInsertTarget;
    ResetModuleState();
    PrimeFakeEngine();

    unsigned char* page = (unsigned char*)VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE,
                                                       PAGE_EXECUTE_READWRITE);
    if (!page) { SetDetail(detail, 2); return 0; }
    const unsigned pageVa = (unsigned)(ULONG_PTR)page;
    const unsigned offPad = 0x100u;
    unsigned fail = 0;

    const unsigned len = BuildStub(page, pageVa);
    if (len != kStubLength) fail = 3;
    EmitPad(page + offPad);
    // retarget ONLY the rel32 field, exactly as the installed stub resolves the
    // resume address - the instruction bytes themselves stay untouched.
    const unsigned fieldVa = pageVa + kStubOffJmpField;
    *(int*)(page + kStubOffJmpField) = (int)((pageVa + offPad) - (fieldVa + 4));
    if (!fail && !Rel32LandsOn(page, kStubOffJmpField, pageVa, pageVa + offPad)) fail = 4;
    FlushInstructionCache(GetCurrentProcess(), page, 0x1000);

    g_padEax = g_padEbx = g_padEsi = g_padEdi = g_padEbp = 0;
    g_padEsp = g_padFlags = 0;
    g_entryEsp = 0;
    g_runStubTarget = pageVa;
    const unsigned got = RunStub();
    if (!fail && got != kPadMarker) fail = 5;                     // the pad ran and returned
    if (!fail && g_padEax != kSehScopeValue) fail = 6;            // the stolen instruction replayed
    if (!fail && ((g_padFlags >> 6) & 1u) != 1u) fail = 7;        // ZF, as set before the call
    if (!fail && (g_padFlags & 1u) != 1u) fail = 8;               // CF, as set before the call
    if (!fail && g_padEbx != kRegEbx) fail = 9;
    if (!fail && g_padEsi != kRegEsi) fail = 10;
    if (!fail && g_padEdi != kRegEdi) fail = 11;
    if (!fail && g_padEbp != kRegEbp) fail = 12;
    if (!fail && g_padEsp != g_entryEsp - 4u) fail = 13;          // stack-neutral (the return address)
    if (!fail && g_ticks != 1) fail = 14;                         // the handler really ran
    if (!fail && g_phase != PHASE_PLACED) fail = 15;              // ... and did the whole job
    if (!fail && g_inserts != 1) fail = 16;
    if (!fail && FakeRead32(kFakeArrayVa + kRecKeyOff) != g_key) fail = 17;

    VirtualFree(page, 0, MEM_RELEASE);
    Uninstall();
    ResetModuleState();
    FakeFree();
    SetDetail(detail, fail);
    if (fail) {
        Log("STUBEXECSELFTEST detail=%u (3 build, 4 rel32, 5 marker, 6 replay, 7 ZF, 8 CF, "
            "9..12 registers, 13 stack, 14..17 handler)", fail);
    } else {
        Log("STUBEXECSELFTEST ok: the emitted %u bytes executed on this CPU with CF=ZF=1 set - EAX "
             "came back as 0x%08X (the stolen `mov eax, 0xF0E74C`), EBX/ESI/EDI/EBP were restored, "
             "the entry flags and the engine's ESP came back unchanged, and the handler ran the "
             "whole IDLE->PLACED path through the real insert ABI", len, kSehScopeValue);
    }
    return fail ? 0 : 1;
}

// ---------------------------------------------------------------------------
// The LATCH stub, executed on this CPU: the same run as above, one site over. It is
// the only test that proves the FRAME HANDOFF - that `visible` really lands where the
// handler reads it ([B+0x28] = E+4) and that `this` really lands at [B+0x18] = ECX -
// because it is the only one that executes the emitted bytes rather than modelling
// them.
// ---------------------------------------------------------------------------
unsigned g_latchFormBlock[8];      // [0] is the class vtable; its address goes in ECX
unsigned g_latchArgSeen = 0;
// The asm below modifies ESP, so every operand it READS must be ESP-independent: these
// are absolute-address globals (the same reason the gate test reads g_runStubTarget), and
// GCC expands the "m" operands below to their absolute addresses. A parameter would be
// ESP-relative and is not usable there.
unsigned g_latchArgForTest = 0;
unsigned g_latchThisForTest = 0;

unsigned __attribute__((noinline)) __cdecl RunLatchStub(void) {
    unsigned result = 0;
    __asm__ __volatile__ (
        "movl %2, %%edx\n\t"                   // the stub's address (a global)
        "movl %3, %%eax\n\t"                   // the `visible` argument (a global), in EAX
        "pushl %%ebx\n\t"
        "pushl %%esi\n\t"
        "pushl %%edi\n\t"
        "pushl %%ebp\n\t"
        "movl %%esp, %0\n\t"                   // the engine's ESP at the hook
        "movl $0xB1B1B1B1, %%ebx\n\t"
        "movl $0x51515151, %%esi\n\t"
        "movl $0xD1D1D1D1, %%edi\n\t"
        "movl $0xE1E1E1E1, %%ebp\n\t"
        "movl $1, %%ecx\n\t"
        "cmpl $1, %%ecx\n\t"                   // ZF = 1 ...
        "stc\n\t"                              // ... and CF = 1
        "movl %4, %%ecx\n\t"                   // ECX = the object (a `mov`: writes no flags)
        "pushl %%eax\n\t"                      // the argument AT [E+4], as the engine has it
        "call *%%edx\n\t"
        "addl $4, %%esp\n\t"                   // the replayed `movzx` does not pop its argument
        "popl %%ebp\n\t"
        "popl %%edi\n\t"
        "popl %%esi\n\t"
        "popl %%ebx\n\t"
        : "=m" (g_entryEsp), "=a" (result)
        : "m" (g_runStubTarget), "m" (g_latchArgForTest), "m" (g_latchThisForTest)
        : "ecx", "edx", "memory", "cc");
    return result;
}

int LatchStubExecSelfTest(unsigned* detail) {
    SetDetail(detail, 0);
    unsigned char* page = (unsigned char*)VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE,
                                                       PAGE_EXECUTE_READWRITE);
    if (!page) { SetDetail(detail, 1); return 0; }
    const unsigned pageVa = (unsigned)(ULONG_PTR)page;
    const unsigned offPad = 0x200u;
    unsigned fail = 0;

    ResetModuleState();
    SetBarrierForTest(1u);                      // the barrier is ON: only the latch may place
    if (!FakeAlloc()) { VirtualFree(page, 0, MEM_RELEASE); SetDetail(detail, 2); return 0; }
    g_bias = (int)((unsigned)(ULONG_PTR)g_fake - kFakeAnchor);
    g_insertVa = (unsigned)(ULONG_PTR)&HrFakeInsertTarget;
    PrimeFakeEngine();
    g_latchFormBlock[0] = kLatchClassVtable;

    const unsigned len = BuildLatchStub(page, pageVa);
    if (len != kLatchStubLength) fail = 3;
    EmitPad(page + offPad);
    const unsigned fieldVa = pageVa + kLatchStubOffJmpField;
    *(int*)(page + kLatchStubOffJmpField) = (int)((pageVa + offPad) - (fieldVa + 4));
    if (!fail && !Rel32LandsOn(page, kLatchStubOffJmpField, pageVa, pageVa + offPad)) fail = 4;
    FlushInstructionCache(GetCurrentProcess(), page, 0x1000);

    g_padEax = g_padEbx = g_padEsi = g_padEdi = g_padEbp = 0;
    g_padEsp = g_padFlags = 0;
    g_entryEsp = 0;
    g_runStubTarget = pageVa;
    const unsigned thisVa = (unsigned)(ULONG_PTR)&g_latchFormBlock[0];
    g_latchThisForTest = thisVa;

    // --- run 1: visible = 0. The handler must see the 0 and NOT latch. ---------
    g_latchArgForTest = 0u;
    g_latchArgSeen = 0u;
    unsigned got = RunLatchStub();
    if (!fail && got != kPadMarker) fail = 5;                     // the pad ran and returned
    if (!fail && g_padEax != 0u) fail = 6;                        // the replayed `movzx` -> EAX = arg
    if (!fail && g_latchCalls != 1u) fail = 7;                    // the handler really ran
    if (!fail && (g_latchFalse != 1u || g_lobbied)) fail = 8;     // ... and did NOT latch
    if (!fail && g_ticks != 0u) fail = 9;                         // it is NOT the tick handler

    // --- run 2: visible = 1. Same stub, same frame shape: the latch closes. ----
    if (!fail) {
        g_latchArgForTest = 1u;
        g_latchArgSeen = 1u;
        got = RunLatchStub();
        if (got != kPadMarker) fail = 10;
        else if (g_padEax != 1u) fail = 11;                       // EAX = the replayed argument
        else if (g_latchCalls != 2u || g_latchTrue != 1u) fail = 12;
        else if (!g_lobbied) fail = 13;
        else if (FakeRead32(kFakeManager + kMatchInternalOffset + kMiUidLo) != kUnset) fail = 14;
    }

    // --- the register/flag/stack model, on the run that latched ---------------
    if (!fail && ((g_padFlags >> 6) & 1u) != 1u) fail = 15;       // ZF, as set before the call
    if (!fail && (g_padFlags & 1u) != 1u) fail = 16;              // CF
    if (!fail && g_padEbx != kRegEbx) fail = 17;
    if (!fail && g_padEsi != kRegEsi) fail = 18;
    if (!fail && g_padEdi != kRegEdi) fail = 19;
    if (!fail && g_padEbp != kRegEbp) fail = 20;
    if (!fail && g_padEsp != g_entryEsp - 8u) fail = 21;          // the return address + the argument
    if (!fail && g_latchArgSeen != 1u) fail = 22;

    // --- and with the latch closed, ONE tick places (through the real ABI) ----
    if (!fail) {
        HrTickHandler();
        if (g_phase != PHASE_PLACED) fail = 23;
        else if (g_inserts != 1u || g_uidWrites != 1u || g_fakeCalls != 1u) fail = 24;
        else if (g_barrierRefusals != 0u) fail = 25;
    }

    VirtualFree(page, 0, MEM_RELEASE);
    SetBarrierForTest(0u);
    Uninstall();
    ResetModuleState();
    FakeFree();
    SetDetail(detail, fail);
    if (fail) {
        Log("LATCHSTUBEXECSELFTEST detail=%u (3 build, 4 rel32, 5 marker, 6..9 visible=0 must not "
            "latch, 10..14 visible=1 must latch, 15..22 registers/flags/stack/arg, 23..25 the next "
            "tick places exactly once)", fail);
    } else {
        Log("LATCHSTUBEXECSELFTEST ok: the emitted %u latch-stub bytes executed on this CPU - the "
            "handler received the FRAME (visible read from [E+4] as %u and %u), `this` from ECX, "
            "visible=0 did not latch, visible=1 latched, EBX/ESI/EDI/EBP and the entry flags came "
            "back unchanged, the stub is stack-neutral, and the next tick placed exactly once "
            "through the real insert ABI", len, 0u, g_latchArgSeen);
    }
    return fail ? 0 : 1;
}

} // namespace hr

// ===========================================================================
// exports
// ===========================================================================
// THE BOUNDARY'S OWN REPORT : WHY the log path was accepted or refused,
// for a reader that has no log file to read (a refusal writes nothing at all).  "dll_dir" is the
// ordinary case, "dll_dir_steam_allowed" is the module's own directory inside an installation, and
// "refused_steam" is every other Steam path - the branch that is still refused by name.
extern "C" __declspec(dllexport) const char* HrLogReason() { return hr::g_logReason; }
extern "C" __declspec(dllexport) unsigned HrLogRefused() { return hr::g_logRefused; }
// The two predicates, exported so a host can ask the SAME rule the write path obeys.
extern "C" __declspec(dllexport) unsigned HrSteamPath(const char* p) {
    return hr::SteamPath(p) ? 1u : 0u;
}
extern "C" __declspec(dllexport) unsigned HrUnderSelfDir(const char* p) {
    return hr::UnderSelfDir(p) ? 1u : 0u;
}

extern "C" __declspec(dllexport) int HrSelfTest(char* detail, unsigned cap) {
    return hr::SelfTest(detail, cap);
}
extern "C" __declspec(dllexport) int HrEngineSelfTest(unsigned* detail) {
    return hr::EngineSelfTest(detail);
}
extern "C" __declspec(dllexport) unsigned HrConnectPredecessorSelfTest(void) {
    return hr::ConnectPredecessorSelfTest();
}
extern "C" __declspec(dllexport) int HrStubExecSelfTest(unsigned* detail) {
    return hr::StubExecSelfTest(detail);
}
extern "C" __declspec(dllexport) int HrLatchStubExecSelfTest(unsigned* detail) {
    return hr::LatchStubExecSelfTest(detail);
}
extern "C" __declspec(dllexport) int HrInstall() { return hr::Install() ? 1 : 0; }
extern "C" __declspec(dllexport) void HrUninstall() { hr::Uninstall(); }
extern "C" __declspec(dllexport) unsigned HrRefusals() { return hr::g_refusals; }
extern "C" __declspec(dllexport) unsigned HrBarrierRefusals() { return hr::g_barrierRefusals; }
extern "C" __declspec(dllexport) unsigned HrLobbied() { return hr::g_lobbied ? 1u : 0u; }
extern "C" __declspec(dllexport) unsigned HrLatchCalls() { return hr::g_latchCalls; }
extern "C" __declspec(dllexport) unsigned HrWithhold() { return hr::g_withhold; }
extern "C" __declspec(dllexport) const char* HrWithholdSource() { return hr::g_withholdSrc; }
extern "C" __declspec(dllexport) void HrSetBarrierForTest(unsigned withhold) {
    hr::SetBarrierForTest(withhold);
}
// Builds the LATCH stub into the caller's buffer at the caller's address and reports
// its length, so the static verifier's trace runs on the real bytes.
extern "C" __declspec(dllexport) unsigned HrBuildLatchStub(unsigned char* out, unsigned stubVa) {
    return hr::BuildLatchStub(out, stubVa);
}
extern "C" __declspec(dllexport) unsigned HrTicks() { return hr::g_ticks; }
extern "C" __declspec(dllexport) unsigned HrInserts() { return hr::g_inserts; }
extern "C" __declspec(dllexport) int HrInstalled() { return hr::g_installed ? 1 : 0; }
extern "C" __declspec(dllexport) unsigned HrPhase() { return (unsigned)hr::g_phase; }
extern "C" __declspec(dllexport) unsigned HrKey() { return hr::g_key; }
// Builds the stub into the caller's buffer at the caller's address and reports its
// length, so the static verifier's trace runs on the real bytes.
extern "C" __declspec(dllexport) unsigned HrBuildStub(unsigned char* out, unsigned stubVa) {
    return hr::BuildStub(out, stubVa);
}

#if defined(LSS_UNIFIED_RUNTIME)
namespace lss { namespace runtime {
ComponentStatus StartLobbyHostRegistration(const RuntimeContext& context) {
    if (!context.runtime_module || !context.startup_settings)
        return {ComponentState::Failed, "lobby_host_registration_context_missing"};
    HMODULE self = 0;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            (LPCSTR)(void*)&StartLobbyHostRegistration, &self) || self != context.runtime_module)
        return {ComponentState::Failed, "lobby_host_registration_module_mismatch"};

    char flag[8] = {};
    if (GetEnvironmentVariableA("LSS_HOST_REGISTRATION_SELFTEST", flag, sizeof(flag)) > 0)
        return {ComponentState::SelfTestOnly, "lobby_host_registration_selftest_only"};
    hr::g_moduleInstance = context.runtime_module;
    if (hr::Install()) return {ComponentState::Ready, "lobby_host_registration_ready"};
    return {ComponentState::Failed, "lobby_host_registration_install_refused"};
}
ComponentStatus StopLobbyHostRegistration() {
    // The legacy uninstaller does not prove restoration or in-flight drain.
    if (hr::g_installed || hr::g_stub || hr::g_latchInstalled || hr::g_latchStub)
        return {ComponentState::Failed, "lobby_host_registration_quiescence_unproven"};
    return {ComponentState::Stopped, "lobby_host_registration_stopped"};
}
} } // namespace lss::runtime
#else
BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        hr::g_moduleInstance = module;
        DisableThreadLibraryCalls(0);
        char flag[8];
        flag[0] = '\0';
        if (GetEnvironmentVariableA("LSS_HOST_REGISTRATION_SELFTEST", flag, sizeof(flag)) > 0) {
            char detail[160];
            const int ok = hr::SelfTest(detail, sizeof(detail));
            hr::LogInit();
            hr::Log("SELFTEST %s detail=%s", ok ? "ok" : "FAILED", detail);
            return TRUE;
        }
        hr::Install();
    } else if (reason == DLL_PROCESS_DETACH) {
        hr::Uninstall();
    }
    return TRUE;
}
#endif
