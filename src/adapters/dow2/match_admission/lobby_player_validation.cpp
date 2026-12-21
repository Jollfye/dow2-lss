// Last Stand lobby validation of the arbiter's local UID.
//
// ===========================================================================
// WHAT IT DOES, AND WHY (all addresses from the analysed image; SHA-256
// 4CE6423D3D97528A784EDE2A16BB9B671AAC221FDDE1FDDEE5BD060CFD38A50E)
//
// In a one-human Last Stand lobby the countdown reaches 0 and never completes
// because the predicate the arbiter tick calls at 0x004497B9 - FUN_00449544, whose
// AL the game-state telemetry's rt21_a_frame probe and the engine's own trace both report as 0
// on every one of 107,750 samples - cannot return 1 while the arbiter's
// validated-uid vector at arbiter+0x5C/+0x60/+0x64 is EMPTY. Decoded:
//
//   0044958F  mov ecx,[0x01335014]   ; the local-player source (a global POINTER)
//   00449595  mov eax,[ecx]          ; its vtable
//   00449597  call [eax+4]           ; slot 1 -> the manager object
//   0044959A  mov ecx,[eax]          ; its vtable
//   0044959C  lea edx,[ebp-0x104]    ; &out  (the local player's {lo,hi})
//   004495A2  push edx / push eax    ; &out, this  (the callee pops BOTH: ret 8)
//   004495A4  call [ecx+0x54]        ; writes the pair, failure paths write nothing
//   ...
//   004495B9  mov ecx,[esi+0x5C]     ; the validated-uid vector, BEGIN
//   004495BF  mov ecx,[esi+0x60]     ; END
//   004495C5  mov ecx,[ebp-0x1C] / cmp ecx,[ebp-0x18] / je 0x004495FA
//   004495FA  mov byte [ebp-0x11], bl                    ; AL := 0
//   ...
//   004495DD  mov esi,[edx] / cmp esi,[ebp-0x104] ...    ; the LOCAL-PLAYER disjunct
//   0044962A  add edx,0x158 / cmp edx,eax / jne 0x004495C5 ; member validated
//   00449634  mov byte [ebp-0x11], 1                     ; AL := 1
//   0044961B  mov al,[ebp-0x11]                           ; the return value
//
// The native local-player comparison is inside the UID-vector loop. An empty
// vector cannot satisfy it; one validated roster UID permits the normal check.
//
// ===========================================================================
// Stub allocation must reject a zero requested base, since VirtualAlloc treats
// it as an unconstrained request. Accept only this module's committed executable
// allocation when the emitted rel32 jump can reach it; reject other candidates.
//
// The hook reads the roster UID directly, makes no engine calls or allocations,
// and writes only after its engagement and state guards pass. The vector element
// is allocated before installing the hook. Candidate selection and readback are
// separate from the engine-thread placement and rollback paths.
//
// THE HOOK. The predicate's entry 0x00449544 holds `B8 CF 73 EF 00`
// (`mov eax, 0xEF73CF`, the RTC/SEH scope record) - a five-byte, instruction-aligned
// steal - followed by `call 0x00DAAED4` (__SEH_prolog) at resume 0x00449549. The site
// has exactly ONE direct caller in the whole image (0x004497B9), preceded by
// `mov ecx,esi` (0x004497B7), so at the stub entry ECX IS the arbiter, and the
// predicate is the per-tick arbiter call.
//
// THE EMITTED STUB (25 bytes; offsets are the contract):
//
//   off  bytes              meaning
//    0   9C                  pushfd                    ; the engine's flags, saved
//    1   60                  pushad                    ; all eight registers
//    2   51                  push ecx                  ; ARGUMENT 1 = the arbiter
//    3   B8 <handler>        mov eax, <AvTickHandler>
//    8   FF D0               call eax                  ; __cdecl handler(unsigned)
//   10   83 C4 04            add esp, 4                ; the argument back off
//   13   61                  popad                     ; every register back
//   14   9D                  popfd                     ; ... and the ENTRY flags
//   15   B8 CF 73 EF 00      mov eax, 0xEF73CF         ; the stolen instruction, replayed
//   20   E9 <rel32>          jmp 0x00449549            ; resume at __SEH_prolog
//
//   total 25 bytes, stack-neutral (pushfd/pushad/the argument are undone by
//   popad/popfd/add) and flag-exact: the `add esp,4` writes flags but the `popfd`
//   after it restores the entry flags, and the replayed `mov` writes no flags, so
//   0x00449549 is entered with exactly the flags vanilla's own `mov eax,0xEF73CF`
//   would have left there. The rel32 wraps modulo 2^32, so a stub allocated on the
//   far side of the address space still resolves. AvStubExecSelfTest EXECUTES these
//   bytes on the real CPU (the Hr/GcStubExecSelfTest pattern) - a byte dump cannot
//   show the register handoff, the argument, the flags or the stack.
//
// THE STATE MACHINE (one counting phase, then exactly one engage attempt):
//
//   COUNTING  the hook increments a counter and logs `COUNT n=<n>` heartbeats. It
//             reads NOTHING and writes NOTHING: the arbiter the stub pushed is not
//             even touched. This is the phase that proves the entry mechanics in the
//             real game. In the dry-run build (AV_DRY=1) it stays here for ever.
//   ARMED     the first execution at or past kEngageCount logs `ARMED count=<n>` and
//             runs the guards (section 6) READ-ONLY. Every guard that does not hold
//             is a named REFUSE, or - for a vector the engine already owns - a SKIP.
//             There is exactly ONE attempt: a refusal moves the phase to FAILED.
//   PLACED    a cheap check each tick: still our arbiter, header still exactly ours.
//             If the engine has replaced the list (a push_back past our capacity ==
//             end reallocates and frees OUR block with the matching deallocate) this
//             module becomes terminal and retains its pointer record; copied snapshots
//             may still name the old pair, so player validation never frees it after publication.
//   FAILED    observe only. The module never writes again in that process.
//
// ===========================================================================
// GUARDED DIAGNOSTIC CANDIDATE BOUNDARIES:
//
// No gameplay method runs in the hook; the matching STLPort allocator is used
// only during guarded preparation. The tick never allocates or deallocates.
// Reserve publication and vector-header writes occur on the engine thread after
// owner, mode, vtable, callback, thread, reentrancy and state checks. Native
// destruction owns published pairs. Creation metadata is bounded and fails closed.
// Game identity, hook bytes, stub reachability and readback are checked first;
// logger path checks precede any standalone log creation.

#include <windows.h>
#include "../runtime/game_image/product_session_gate.h"
#if defined(LSS_UNIFIED_RUNTIME)
#include "../runtime/services/diagnostics_sink.h"
#endif
#include <stdarg.h>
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

// ===========================================================================
// AV_DRY=1 uses the same hook and handler but remains in the counting phase;
// it never reads or writes engine state.
#ifndef AV_DRY
#define AV_DRY 0
#endif

namespace av {
// *** THE mode constant is a COMPILE-TIME #if, never a runtime comparison: with
// AV_DRY=1 the counting branch is decided by the preprocessor, so a dry build has no
// data path from its handler to the engage pass at all. The static verifier reads this
// #if rather than trusting a variable. ***
#if AV_DRY
const int kDryMode = 1;
#else
const int kDryMode = 0;
#endif

// ===========================================================================
// 1. the pinned build, the site, and every address this module uses
// ===========================================================================
const unsigned kImageBase     = 0x00400000u;
const unsigned kTimeDateStamp = 0x57080767u;
const unsigned kSizeOfImage   = 0x01375000u;
const unsigned kMachine       = 0x014Cu;

// --- the hook site: five bytes at 0x00449544 --------------------------------
const unsigned kSiteVa    = 0x00449544u;   // the predicate FUN_00449544
const unsigned kSiteSteal = 5u;            // `mov eax, 0xEF73CF` is exactly 5 bytes
const unsigned char kSiteBytes[kSiteSteal] = { 0xB8, 0xCF, 0x73, 0xEF, 0x00 };
const unsigned kRtcValue  = 0x00EF73CFu;   // the operand that is replayed
const unsigned kResumeVa  = 0x00449549u;   // `call 0x00DAAED4` (__SEH_prolog)
const unsigned kSehPrologVa = 0x00DAAED4u;
// The resume address is the patch site plus the stolen byte count.
const unsigned kResumeVaExpected = kSiteVa + kSiteSteal;
const unsigned kResumeBytesLen = 5u;
const unsigned char kResumeBytes[kResumeBytesLen] = { 0xE8, 0x86, 0x19, 0x96, 0x00 };

// Native Last Stand arbiter creation has already allocated the object, replaced the
// owner's +0xA0 link, called the previous deleting destructor, and installed the
// delegate context/callback when this six-byte load is reached. This candidate observes
// only that boundary; the original load is replayed by the second stub.
const unsigned kCreationSiteVa = 0x00478E69u;
const unsigned kCreationSiteSteal = 6u;
const unsigned char kCreationSiteBytes[kCreationSiteSteal] =
    { 0x8B, 0xBE, 0xA0, 0x00, 0x00, 0x00 }; // mov edi,[esi+0xA0]
const unsigned kCreationResumeVa = 0x00478E6Fu;
const unsigned kOwnerArbiterOff = 0xA0u;
const unsigned kArbiterOwnerOff = 0x14u;
const unsigned kArbiterCallbackOff = 0x18u;
const unsigned kNativeArbiterCallback = 0x00475EE3u;
const unsigned kCreationStubLength = 32u;
const unsigned kCreationRecordCapacity = 16u; // fail closed at capacity; no unlimited claim

extern "C" void __cdecl AvCreationHandler(unsigned owner, unsigned arbiter);

// --- the arbiter object -----------------------------------------------------
// Arbiter constructors store vtable 0x0108F878; the tick reads mode at
// object +0x54 and compares it with 1 and 3.
const unsigned kArbiterVtable = 0x0108F878u;
const unsigned kArbiterModeOff = 0x54u;
const unsigned kModeLastStand  = 3u;

// The validated-uid vector: begin/end/capacity at +0x5C/+0x60/+0x64, 8-byte
// elements `{lo,hi}` (FUN_00449544 walks it with `add ecx,8` at 0x004495F2), and
// the arbiter ctor zeroes all three fields (0x004490AC-0x004490B2) - which is why
// begin == end == 0 with a non-zero capacity is treated as an inconsistent header
// and refused rather than written over.
const unsigned kVecBeginOff = 0x5Cu;
const unsigned kVecEndOff   = 0x60u;
const unsigned kVecCapOff   = 0x64u;
const unsigned kVecElemSize = 8u;          // {lo,hi}
const unsigned kVecElemCount = 2u;         // two elements (16B) support 1..3 human party members
const unsigned kVecFieldSize = 4u;         // each header field is one dword

// The sentinel the engine's own uid fields carry when they are unset (-1:-1).
const unsigned kUnset = 0xFFFFFFFFu;

// ===========================================================================
// 1.5 the local uid pair: A PLAIN ENGINE FIELD, never a call
// ===========================================================================
// Read the roster UID through guarded memory loads; the hook makes no engine
// getter calls. The native ownership chain is:
//
//   [0x01335030]            a GLOBAL dword holding the manager POINTER
//                           (0x005F0403 `mov eax,[0x1335030]`, then `add eax,0xB10`).
//   manager+0x1AF8          the party service is EMBEDDED: FUN_005F7860 loads its
//                           vtable (`mov esi,[eax+0x1AF8]` 0x005F7879) and passes the
//                           ADDRESS as `this` (`add eax,0x1AF8` 0x005F787F).
//   ps+0x40 / ps+0x48       the roster header: +0x40 is a POINTER to the element
//                           array, +0x48 the count (FUN_00588C50 walks it with an
//                           EIGHT-byte stride: 0x00588C65 `lea edx,[esi+edx*8]`).
//   [ps+0x40]               an array slot whose FIRST DWORD is a POINTER to the
//                           member record (0x00588C80 `mov ecx,[eax]`). *** So the
//                           record is [[ps+0x40]], not [ps+0x40]. ***
//   rec+0x130/+0x134        the record's own uid pair (0x00588C82/0x00588C8C read it
//                           through the pointer from the array).
//
// A nonempty UID vector lets the native arbiter evaluate its normal roster and
// local-player comparisons. The roster UID comes from the checked record above.
const unsigned kManagerGlobal      = 0x01335030u;   // RLink::NetworkManagerInternal
const unsigned kPartyServiceOff    = 0x1AF8u;       // manager -> EMBEDDED party service
const unsigned kPartyServiceVtable = 0x010AB324u;   // its +0x00, .?AVWorldwidePartyService@RLink@@
const unsigned kRosterBeginOff     = 0x40u;         // POINTER to the element array
const unsigned kRosterCountOff     = 0x48u;         // element count
const unsigned kRosterStride       = 0x08u;         // the array's element stride
const unsigned kRecUidLoOff        = 0x130u;        // the record's own uid pair
const unsigned kRecUidHiOff        = 0x134u;

// Resolve the engine STLPort allocator at attach for private vector storage.
// Prefer the allocate/deallocate import slots 0x00F87F3C/0x00F87F30; resolve
// the same STLPort names as fallback. Matching allocation and deallocation
// makes the arbiter destructor's 8-byte vector release valid.
//
// *** The arbiter OBJECT itself is MSVCR80 `operator new`/`delete` (0x00DAA9B6 /
// 0x00DAA8E8) - a DIFFERENT runtime - so this module must never use its own
// new/malloc/VirtualAlloc for these 8 bytes. ***
const char kStlPortName[]   = "STLPort.dll";
const char kAllocExport[]   = "?allocate@__new_alloc@_STL@@SGPAXI@Z";
const char kDeallocExport[] = "?deallocate@__new_alloc@_STL@@SGXPAXI@Z";
const unsigned kAllocSize   = 16u;         // two 8-byte {lo,hi} pairs
// DOW2.exe's own import slots for those two exports (the engine's call sites above).
const unsigned kAllocIatVa   = 0x00F87F3Cu;
const unsigned kDeallocIatVa = 0x00F87F30u;

// --- the emitted stub -------------------------------------------------------
const unsigned kStubLength       = 25u;
const unsigned kStubOffArg       = 2u;    // push ecx (the arbiter)
const unsigned kStubOffHandler   = 3u;    // mov eax, <handler>
const unsigned kStubOffCall      = 8u;    // call eax
const unsigned kStubOffAddEsp    = 10u;   // add esp, 4
const unsigned kStubOffPopad     = 13u;
const unsigned kStubOffPopfd     = 14u;
const unsigned kStubOffReplay    = 15u;   // mov eax, 0xEF73CF
const unsigned kStubOffJmp       = 20u;   // jmp rel32
const unsigned kStubOffJmpField  = 21u;
const unsigned kStubArgBytes     = 4u;
const unsigned kStubRelFieldSize = 4u;

// --- the stub's own window (section 8.1), SHARED by the walk and the acceptance -----
// *** The candidate walk and the acceptance rule must use the SAME window, or the walk
// could generate a request the acceptance rule would then refuse. Both use this one
// constant (the verifier asserts that), and it is strictly inside the +-2 GB rel32
// window of the site so the emitted `E9 rel32` has a margin at both ends. ***
const unsigned kStubSearchSpan = 0x70000000u;   // 1.75 GB: < 2 GB, the rel32 window
// The lowest base the module ever asks for: one allocation granule. 0 is not an address
// (it means "anywhere" to VirtualAlloc), and the first 64 KiB is never a stub page.
const unsigned kStubLowestBase = 0x00010000u;

// Count hook hits before engagement so placement cannot occur immediately.
const unsigned kEngageCount = 512u;

// Legacy comparison builds can delay engagement by a bounded duration. Missing,
// invalid or zero configuration leaves no delay; the unified runtime selects zero.
const char*  kEngageConfigRelPath = "lss\\player_validation_config.ini";
const char*  kEngageConfigSection = "engage";
const char*  kEngageConfigKey     = "delay_ms";
unsigned g_productSessionRequired = 0u;
const char* g_productSessionSource = "unset";
bool g_productSessionTestOverride = false;
unsigned g_productSessionHeld = 0u;
const unsigned kEngageDelayMaxMs  = 600000u;   // 10 minutes: past it the value is refused

unsigned g_engageDelayMs    = 0;      // effective delay; 0 disables it
DWORD    g_engageReadyAt    = 0;      // GetTickCount() + delay, computed at load
DWORD    g_engageLoadedAt   = 0;
bool     g_engageDelaySet   = false;  // a delay was read AND accepted
const char* g_engageDelaySrc = "unset";   // "unset" | "file" | a named refusal
bool     g_engageDelayLogged = false;
bool     g_engageDelaySatisfied = false;
// Test-only: when non-zero, TickNow() returns it instead of calling GetTickCount(), so
// the gate can be driven without sleeping. The game never sets it.
DWORD    g_engageNowOverride = 0;

DWORD TickNow(void) {
    return g_engageNowOverride ? g_engageNowOverride : (DWORD)GetTickCount();
}

// The gate. Called ONLY when g_engageDelayMs != 0, so the default path never reaches it.
// The signed difference is deliberate: `GetTickCount()` wraps every ~49.7 days, and a
// signed compare is correct across the wrap for a delay this short.
bool EngageDelaySatisfiedAt(DWORD now) {
    if (g_engageDelayMs == 0u) return true;
    return (long)(now - g_engageReadyAt) >= 0;
}
bool EngageDelaySatisfied(void) { return EngageDelaySatisfiedAt(TickNow()); }

// Derive test paths from the same resolver as the production carrier.
//
// The resolved absolute path, decided ONCE at load, and whether that resolution succeeded.
// Declared here because the test-path helpers below build on it and the reader at the end of
// this section fills it in.
char g_engageConfigPath[MAX_PATH];
bool g_engageConfigPathOk = false;
const char* kTestConfigLeaf = "player_validation_test_config.ini";
char g_testConfigPath[MAX_PATH] = { 0 };            // built once, on demand

// Self-test fixtures and both decoys stay under the fixture root. The real
// carrier is read-only and is never renamed, replaced or removed by the test.
const char* kEngageFixtureBaseLeaf = "lss\\player_validation_selftest";
const char* kEngageFixtureSubLeaf  = "cfg";
const char* kEngageFixtureLeaf     = "player_validation_config.ini";
const char* kEngageSiblingLeaf     = "player_validation_sibling_config.ini";
char g_engageFixturePath[MAX_PATH] = { 0 };
bool g_engageFixtureOn = false;

// Defined further down this section; the test-path builder needs it to guarantee that the
// test directory and the production directory are the same string.
bool ResolveEngageConfigPath(void);

// Builds the path to the self-test's own file: ** the SAME DIRECTORY the production resolver
// derived, plus the test leaf ** - never a hard-wired relative path. Kept in ONE place because
// the checks, the reader and the host's report all depend on it.
bool BuildTestConfigPath(void) {
    if (g_testConfigPath[0]) return true;
    if (!g_engageConfigPathOk && !ResolveEngageConfigPath()) return false;
    if (!g_engageConfigPath[0]) return false;
    const char* last = 0;
    for (const char* p = g_engageConfigPath; *p; ++p) if (*p == '\\' || *p == '/') last = p;
    if (!last) return false;                          // no directory to share
    const unsigned dirLen = (unsigned)(last - g_engageConfigPath) + 1u;   // keep the separator
    if (dirLen + (unsigned)lstrlenA(kTestConfigLeaf) + 1u >= sizeof(g_testConfigPath))
        return false;
    for (unsigned i = 0; i < dirLen; ++i) g_testConfigPath[i] = g_engageConfigPath[i];
    g_testConfigPath[dirLen] = '\0';
    lstrcatA(g_testConfigPath, kTestConfigLeaf);
    return true;
}

bool WriteTestConfigAt(const char* path, const char* text) {
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const unsigned len = (unsigned)lstrlenA(text);
    const BOOL ok = WriteFile(h, text, len, &wrote, 0);
    CloseHandle(h);
    return ok && wrote == len;
}

bool WriteTestConfig(const char* text) {
    if (!BuildTestConfigPath()) return false;
    return WriteTestConfigAt(g_testConfigPath, text);
}

// Create and verify one fixture-directory level.
bool SelfTestDirReady(const char* dir) {
    CreateDirectoryA(dir, 0);                      // already there is not an error
    const DWORD attrs = GetFileAttributesA(dir);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY);
}

// THE SELF-TEST'S OWN WRITE TARGET - see `kEngageFixtureBaseLeaf`.
// `EngageFixturePath()` is 0 until the self-test ARMS it, so no fixture write can reach a file
// outside the self-test (a 0 path simply fails to open, which is a named failure in the check that
// asked for it); while it is armed it names the scratch leaf, never the operator's carrier. The path
// is derived from the SAME resolved production path (`g_engageConfigPath` minus its documented
// relative path), so the two can never disagree about which workspace they are in.
const char* EngageFixturePath(void) { return g_engageFixtureOn ? g_engageFixturePath : 0; }

bool BuildEngageFixturePath(void) {
    if (g_engageFixturePath[0]) return true;
    if (!g_engageConfigPathOk && !ResolveEngageConfigPath()) return false;
    const unsigned fullLen = (unsigned)lstrlenA(g_engageConfigPath);
    const unsigned relLen = (unsigned)lstrlenA(kEngageConfigRelPath);
    if (fullLen <= relLen) return false;          // no workspace root in front of the relative path
    const unsigned rootLen = fullLen - relLen;    // the root, INCLUDING its trailing separator
    char base[MAX_PATH];
    if (rootLen + (unsigned)lstrlenA(kEngageFixtureBaseLeaf) + 1u >= sizeof(base)) return false;
    for (unsigned i = 0; i < rootLen; ++i) base[i] = g_engageConfigPath[i];
    base[rootLen] = '\0';
    lstrcatA(base, kEngageFixtureBaseLeaf);
    if (!SelfTestDirReady(base)) return false;
    char dir[MAX_PATH];
    if ((unsigned)lstrlenA(base) + 1u + (unsigned)lstrlenA(kEngageFixtureSubLeaf) + 1u >=
        sizeof(dir))
        return false;
    lstrcpynA(dir, base, sizeof(dir));
    lstrcatA(dir, "\\");
    lstrcatA(dir, kEngageFixtureSubLeaf);
    if (!SelfTestDirReady(dir)) return false;
    if ((unsigned)lstrlenA(dir) + 1u + (unsigned)lstrlenA(kEngageFixtureLeaf) + 1u >=
        sizeof(g_engageFixturePath))
        return false;
    lstrcpynA(g_engageFixturePath, dir, sizeof(g_engageFixturePath));
    lstrcatA(g_engageFixturePath, "\\");
    lstrcatA(g_engageFixturePath, kEngageFixtureLeaf);
    return true;
}

// Remove the isolated scratch fixture and close the test seam on cleanup.
void DisarmEngageFixture(void) {
    if (g_engageFixturePath[0]) DeleteFileA(g_engageFixturePath);
    g_engageFixtureOn = false;
    g_engageFixturePath[0] = '\0';
}

// Derive both decoy paths from the isolated seam: one sibling and one parent.
// Neither can escape the fixture tree or replace the operator carrier.
bool BuildEngageDecoyPaths(char* sibling, unsigned siblingCap, char* parent, unsigned parentCap) {
    const char* seam = EngageFixturePath();
    if (!seam) return false;
    const char* last = 0;
    for (const char* p = seam; *p; ++p) if (*p == '\\' || *p == '/') last = p;
    if (!last) return false;
    const unsigned dirLen = (unsigned)(last - seam) + 1u;      // "...\cfg\"
    if (dirLen + (unsigned)lstrlenA(kEngageSiblingLeaf) + 1u >= siblingCap) return false;
    for (unsigned i = 0; i < dirLen; ++i) sibling[i] = seam[i];
    sibling[dirLen] = '\0';
    lstrcatA(sibling, kEngageSiblingLeaf);
    // ... and the same leaf one directory up: the seam's leaf and its own directory are stripped,
    // then the leaf is appended again.
    const char* up = 0;
    for (const char* p = seam; p < last; ++p) if (*p == '\\' || *p == '/') up = p;
    if (!up) return false;
    const unsigned upDirLen = (unsigned)(up - seam) + 1u;      // "...\player_validation_selftest\"
    if (upDirLen + (unsigned)lstrlenA(kEngageFixtureLeaf) + 1u >= parentCap) return false;
    for (unsigned i = 0; i < upDirLen; ++i) parent[i] = seam[i];
    parent[upDirLen] = '\0';
    lstrcatA(parent, kEngageFixtureLeaf);
    return true;
}

// `COUNT n=<n>` heartbeats: cheap and rare. 512 covers the counting phase, 20000 the
// PLACED phase's STATUS line.
const unsigned kCountHeartbeat  = 512u;
const unsigned kPlacedStatusEvery = 20000u;
// The engage path is not rate-limited: it runs once, and its refusal is logged once
// (ShouldLogTransition's own rule). The dry build names the phase it stopped in.
const unsigned kDryRefuseLimit  = 1u;

// --- self-test support: a synthetic engine image ----------------------------
// The module's engine access goes through Eng(va) = va + g_bias, so the self-tests
// can relocate a whole fake engine to a host allocation and drive the REAL guard,
// state-machine, uid-read and rollback code. In the game g_bias is 0 and every
// address is the analysed one.
//
// The fake image holds a manager pointer at 0x01335030. Its party service is
// embedded at manager+0x1AF8; the roster header at +0x40 points to an array
// of member pointers, and each member record contains the UID value.
const unsigned kFakeAnchor     = 0x00F80000u;   // the VA the fake image starts at
const unsigned kFakeSize       = 0x00400000u;   // covers the IAT slots AND 0x01335030
const unsigned kFakeMgrVa      = kFakeAnchor + 0x00100000u;   // the manager object
const unsigned kFakePsVa       = kFakeMgrVa + kPartyServiceOff;   // its EMBEDDED party service
const unsigned kFakeRosterArrayVa = kFakeAnchor + 0x00102000u; // the roster's element array
const unsigned kFakeRecVa      = kFakeAnchor + 0x00103000u;   // the member record
const unsigned kFakeArbiterVa  = kFakeAnchor + 0x00200000u;   // the arbiter block
const unsigned kFakeArbiter2Va = kFakeAnchor + 0x00201000u;   // a second, foreign arbiter
const unsigned kFakeForeignVa  = kFakeAnchor + 0x00202000u;   // a foreign allocation value
const unsigned kFakeOwnerVa    = kFakeAnchor + 0x00203000u;   // native owner link/context
const unsigned kFakeArbiter3Va = kFakeAnchor + 0x00204000u;   // third observed creation
const unsigned kFakeUidLo      = 0x041DBCD1u;  // the roster record's UID
const unsigned kFakeUidHi      = 0u;
// The live one-human lobby's member element carried the LOCAL pair instead; the guard
// must accept both, and case 6b of the engine check drives this value.
const unsigned kFakeLocalUidLo = 0x009C4132u;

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

// The module's ONLY engine-state writer. Its call sites are the three deliberate
// header writes of the placement and the three field repairs of the rollback; the
// static verifier counts them and proves nothing else is ever written.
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
// SteamPath is a pure component query. ModuleDirOf resolves the loaded module;
// UnderDirOf checks whole components case-insensitively. LogOpenCandidate uses
// the same walk for query and write, refusing before file creation or state changes.
// Standalone Log appends and closes each line without a persistent file handle.
char g_logPath[MAX_PATH];
bool g_logged = false;
// Bound formatted messages to this buffer.
const unsigned kLogLineBytes = 2048u;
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
    // Optional logging belongs to the common runtime diagnostics owner.
    return;
#else
    if (g_logged) return;
    char dll[MAX_PATH];
    if (!ModuleDirOf(dll, sizeof(dll))) return;
    // THE CANDIDATE ORDER AND THE FILE NAMING ARE UNCHANGED: one candidate, built from this module's
    // own directory - `<dll dir>\player_validation_logs\player_validation-<pid>.log`.
    char cand[MAX_PATH + 64];
    wsprintfA(cand, "%s\\player_validation_logs\\player_validation-%lu.log", dll, (unsigned long)GetCurrentProcessId());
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
        lss::runtime::DiagnosticChannel::Log, lss::runtime::ComponentId::LobbyPlayerValidation,
        line, (unsigned)length);
}
#else
void Log(const char* fmt, ...) {
    if (!g_logged || !g_logPath[0]) return;
    char line[2048];
    va_list ap;
    va_start(ap, fmt);
    // Bound formatting and explicitly terminate the buffer: msvcrt _vsnprintf
    // does not guarantee a terminator after truncation.
    _vsnprintf(line, kLogLineBytes - 1u, fmt, ap);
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
// 3b. Legacy engagement-delay configuration.
// Resolve the carrier from the module path. Missing, malformed, negative or
// out-of-range values leave the delay at zero and record the refusal source.
// The value is checked before use.
const unsigned kEngageConfigLineMax = 256u;

bool ResolveEngageConfigPath(void) {
    if (g_engageConfigPathOk) return true;
    char dll[MAX_PATH];
    dll[0] = '\0';
    HMODULE self = 0;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)&ResolveEngageConfigPath, &self);
    if (!GetModuleFileNameA(self, dll, sizeof(dll))) return false;
    // Keep the marker's trailing separator when deriving the workspace root;
    // the relative carrier path has no leading separator.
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
    unsigned rootLen = (unsigned)(hit - dll);         // includes the trailing separator
    if (rootLen + (unsigned)lstrlenA(kEngageConfigRelPath) + 1u >= sizeof(g_engageConfigPath))
        return false;
    for (unsigned i = 0; i < rootLen; ++i) g_engageConfigPath[i] = dll[i];
    g_engageConfigPath[rootLen] = '\0';
    lstrcatA(g_engageConfigPath, kEngageConfigRelPath);
    g_engageConfigPathOk = true;
    return true;
}

// A bounded trim of a line, in place: leading/trailing spaces and CR/LF removed.
void TrimInPlace(char* s) {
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

// Strict decimal parse: digits only, no sign, no suffix, at least one digit. Anything
// else is a refusal, so "15s", "1.5" and "-1" can never be read as a delay.
bool ParseDecimal(const char* v, unsigned* out) {
    if (!v || !*v) return false;
    unsigned acc = 0;
    for (const char* p = v; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
        acc = acc * 10u + (unsigned)(*p - '0');
        if (acc > kEngageDelayMaxMs) return false;      // refuse rather than wrap
    }
    *out = acc;
    return true;
}

// Reads the file. Sets g_engageDelayMs/g_engageDelaySet/g_engageDelaySrc and logs what it
// read, exactly once. Every failure leaves the delay at 0.
void LoadEngageDelayAt(const char* path);

void LoadEngageDelay(void) {
#if defined(LSS_UNIFIED_RUNTIME)
    // The supported product carrier uses no artificial engage delay.
    g_engageDelayMs = 0;
    g_engageDelaySet = false;
    g_engageDelaySrc = "product_default";
    g_engageLoadedAt = (DWORD)GetTickCount();
    g_engageReadyAt = 0;
    return;
#else
    if (!ResolveEngageConfigPath()) {
        g_engageDelayMs = 0;
        g_engageDelaySet = false;
        g_engageDelaySrc = "no_workspace_marker";
        g_engageLoadedAt = (DWORD)GetTickCount();
        g_engageReadyAt = 0;
        return;
    }
    LoadEngageDelayAt(g_engageConfigPath);
#endif
}

void LoadProductSessionConfigAt(const char* path) {
    if (!path || !path[0]) {
        g_productSessionRequired = 0u;
        g_productSessionSource = "config_path_unresolved";
        return;
    }
    LssReadProductSessionRequiredV1(path, &g_productSessionRequired,
                                    &g_productSessionSource);
}

void LoadProductSessionConfig(void) {
#if defined(LSS_UNIFIED_RUNTIME)
    g_productSessionRequired = 1u;
    g_productSessionSource = "runtime_product";
    return;
#else
    if (!ResolveEngageConfigPath()) {
        LoadProductSessionConfigAt(0);
        g_productSessionSource = "no_workspace_marker";
        return;
    }
    LoadProductSessionConfigAt(g_engageConfigPath);
#endif
}

bool ProductSessionAllowsWrites(LssSessionStateV1* snapshot, const char** reason) {
    if (!snapshot) {
        if (reason) *reason = "snapshot_missing";
        return false;
    }
    memset(snapshot, 0, sizeof(*snapshot));
    if (g_productSessionRequired == 0u)
        return LssProductSessionDecisionV1(0u, 0, snapshot, reason) != 0;
    const char* providerReason = 0;
    LssSessionStateProviderLeaseV1 providerLease;
    LssQuerySessionStateV1Fn query = g_productSessionTestOverride
                                         ? &LssProductSessionFakeQueryV1
                                         : providerLease.Find(&providerReason);
    if (!query) {
        if (reason) *reason = providerReason;
        return false;
    }
    if (!LssProductSessionDecisionV1(g_productSessionRequired, query, snapshot, reason))
        return false;
    if (!g_productSessionTestOverride &&
        snapshot->global_mode == LSS_MODE_AI && snapshot->slots[0].kind == LSS_SLOT_HUMAN) {
        int (*pollOpenSyncReady)(void) = 0;
#if defined(LSS_UNIFIED_RUNTIME)
        lss::runtime::LastStandInterfaceProviderLease openLease;
        if (openLease.available())
            pollOpenSyncReady = openLease.providers().poll_host_open_sync_ready;
#else
        HMODULE sessionProvider = GetModuleHandleA(LSS_STANDALONE_SESSION_PROVIDER_MODULE);
        if (sessionProvider)
            pollOpenSyncReady = (int (*)(void))GetProcAddress(sessionProvider, "LssPollHostOpenSyncReadyV1");
#endif
        if (!pollOpenSyncReady || pollOpenSyncReady() != 1) {
            if (reason) *reason = "open_sync_not_host_acked";
            return false;
        }
    }
    return true;
}

bool QueryTwoHumanOpenAckedGuestUid(unsigned* loOut, unsigned* hiOut) {
    if (!loOut || !hiOut) return false;
    *loOut = 0u;
    *hiOut = 0u;
    unsigned lo = 0u, hi = 0u;
#if defined(LSS_UNIFIED_RUNTIME)
    lss::runtime::LastStandInterfaceProviderLease openLease;
    if (!openLease.available() || !openLease.providers().query_open_acked_guest_uid ||
        openLease.providers().query_open_acked_guest_uid(&lo, &hi) != 1) {
        return false;
    }
#else
    return false;
#endif
    if ((lo == 0u && hi == 0u) || (lo == 0xFFFFFFFFu && hi == 0xFFFFFFFFu)) return false;
    *loOut = lo;
    *hiOut = hi;
    return true;
}

bool QueryMultiHumanOpenAckedGuestUids(unsigned loOut[2], unsigned hiOut[2], unsigned* countOut) {
    if (!loOut || !hiOut || !countOut) return false;
    loOut[0] = loOut[1] = 0u;
    hiOut[0] = hiOut[1] = 0u;
    *countOut = 0u;
#if defined(LSS_UNIFIED_RUNTIME)
    lss::runtime::LastStandInterfaceProviderLease openLease;
    if (openLease.available() && openLease.providers().query_open_acked_guest_uids) {
        unsigned count = 0u;
        if (openLease.providers().query_open_acked_guest_uids(loOut, hiOut, &count) != 1 ||
            count == 0u || count > 2u) {
            return false;
        }
        for (unsigned i = 0u; i < count; ++i) {
            if ((loOut[i] == 0u && hiOut[i] == 0u) ||
                (loOut[i] == 0xFFFFFFFFu && hiOut[i] == 0xFFFFFFFFu)) {
                return false;
            }
        }
        *countOut = count;
        return true;
    }
#endif
    if (!QueryTwoHumanOpenAckedGuestUid(&loOut[0], &hiOut[0])) return false;
    *countOut = 1u;
    return true;
}

void LoadEngageDelayAt(const char* path) {
    g_engageDelayMs = 0;
    g_engageDelaySet = false;
    g_engageDelaySrc = "unset";
    g_engageLoadedAt = (DWORD)GetTickCount();
    g_engageReadyAt = 0;

    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) {
        g_engageDelaySrc = "config_absent";
        return;
    }
    char buf[4096];
    DWORD got = 0;
    const BOOL readOk = ReadFile(h, buf, sizeof(buf) - 1u, &got, 0);
    CloseHandle(h);
    if (!readOk) { g_engageDelaySrc = "config_unreadable"; return; }
    buf[got] = '\0';

    // A deliberately tiny INI reader: find `[engage]`, then the first `delay_ms=` in it.
    bool inSection = false;
    bool sawSection = false;
    bool sawKey = false;
    bool parsed = false;
    unsigned value = 0;
    char line[kEngageConfigLineMax];
    unsigned ln = 0;
    for (unsigned i = 0; i <= got; ++i) {
        const char c = (i < got) ? buf[i] : '\n';
        if (c != '\n' && ln + 1u < sizeof(line)) { line[ln++] = c; continue; }
        line[ln] = '\0';
        ln = 0;
        TrimInPlace(line);
        if (line[0] == ';' || line[0] == '#' || line[0] == '\0') continue;
        if (line[0] == '[') {
            char sec[64];
            unsigned k = 0;
            for (unsigned j = 1u; line[j] && line[j] != ']' && k + 1u < sizeof(sec); ++j)
                sec[k++] = line[j];
            sec[k] = '\0';
            TrimInPlace(sec);
            inSection = (lstrcmpiA(sec, kEngageConfigSection) == 0);
            if (inSection) sawSection = true;
            continue;
        }
        if (!inSection) continue;
        // key=value
        unsigned eq = 0;
        while (line[eq] && line[eq] != '=') ++eq;
        if (!line[eq]) continue;
        line[eq] = '\0';
        char key[64];
        lstrcpynA(key, line, sizeof(key));
        TrimInPlace(key);
        if (lstrcmpiA(key, kEngageConfigKey) != 0) continue;
        sawKey = true;
        char val[64];
        lstrcpynA(val, line + eq + 1u, sizeof(val));
        TrimInPlace(val);
        if (!ParseDecimal(val, &value)) { g_engageDelaySrc = "config_malformed"; return; }
        parsed = true;
        break;
    }

    if (!sawSection) { g_engageDelaySrc = "config_section_missing"; return; }
    if (!sawKey)     { g_engageDelaySrc = "config_key_missing"; return; }
    if (!parsed)     { g_engageDelaySrc = "config_malformed"; return; }
    if (value > kEngageDelayMaxMs) { g_engageDelaySrc = "config_out_of_range"; return; }

    g_engageDelayMs = value;
    g_engageDelaySet = (value != 0u);
    g_engageDelaySrc = (value != 0u) ? "config_file" : "config_zero";
    if (value != 0u) g_engageReadyAt = g_engageLoadedAt + (DWORD)value;
}

// One line, once, at load: what was read and what it means. A run proves from this that
// the delay took effect instead of assuming it.
void LogEngageDelay(void) {
    if (g_engageDelayLogged) return;
    g_engageDelayLogged = true;
    if (g_engageDelayMs == 0u) {
        Log("ENGAGE_DELAY_LOAD ms=0 src=%s path=%s readyat=0 (NO DELAY: today's behaviour, "
            "the delayed branch is never entered)", g_engageDelaySrc,
            g_engageConfigPathOk ? g_engageConfigPath : "(unresolved)");
    } else {
        Log("ENGAGE_DELAY_LOAD ms=%u src=%s path=%s readyat=%lu loadedat=%lu (SCAFFOLD: the "
            "engage pass waits for the delay; nothing else about the module changes)",
            g_engageDelayMs, g_engageDelaySrc, g_engageConfigPath,
            (unsigned long)g_engageReadyAt, (unsigned long)g_engageLoadedAt);
    }
}

// ===========================================================================
// 4. the state: phases and the counters the SUMMARY carries
// ===========================================================================
enum Phase { PHASE_COUNTING = 0, PHASE_ARMED = 1, PHASE_PLACED = 2, PHASE_FAILED = 3 };

Phase g_phase = PHASE_COUNTING;
unsigned g_entries = 0;          // hook entries (every execution of the stub)
unsigned g_counted = 0;          // entries that did nothing but count
LONG g_lastCountLog = 0;         // the n of the last COUNT line (LONG: %d)
unsigned g_placed = 0;           // successful vector placements across this module lifetime
unsigned g_skipped = 0;          // guard 5: the engine already owns a list
unsigned g_refused = 0;          // guard refusals (the fail-closed counter)
unsigned g_lost = 0;             // PLACED -> FAILED transitions
unsigned g_reverts = 0;
unsigned g_replaced = 0;         // REPLACE events: the engine's clear() wiped our element
unsigned g_allocCalls = 0;
unsigned g_deallocCalls = 0;
unsigned g_dryRefusals = 0;      // the dry build's one "never engages" line
unsigned g_candidatesRejected = 0;   // per-candidate rejections (NEVER install refusals)
unsigned g_lastCandidateWant = 0;    // the last rejected candidate: what was asked for ...
unsigned g_lastCandidateGot = 0;     // ... and what came back
const char* g_refuseReason = "none";   // the guard name of the most recent refusal
const char* g_skipReason = "none";     // the name of the most recent skip
const char* g_allocSrc = "unresolved"; // "iat" | "stlport_export" | "forced" | "unresolved"
bool g_installed = false;
bool g_creationInstalled = false;
unsigned g_arbiter = 0;          // the arbiter this module wrote to
unsigned g_ptr = 0;              // our 8-byte pair (0 = this module holds no custody)
unsigned g_uidLo = 0, g_uidHi = 0;   // first pair this module placed
unsigned g_uid2Lo = 0, g_uid2Hi = 0; // second pair (guest 2 in 3-human AI, else mirrors pair 0)
bool g_placedTwoHumanGuest = false;
bool g_tickTwoHumanGuestValid = false;
unsigned g_tickTwoHumanGuestLo = 0u, g_tickTwoHumanGuestHi = 0u;
bool g_tickTwoHumanSecondValid = false;
unsigned g_tickTwoHumanSecondLo = 0u, g_tickTwoHumanSecondHi = 0u;
bool g_pairReady = false;        // the attach-time block remains in player validation's custody
bool g_pairEverPublished = false; // sticky once the arbiter may have retained the pair
unsigned g_placedGeneration = 0; // product freeze generation bound to the current placement
unsigned g_successorPtr = 0;     // legacy R2 fallback reserve; production creator path leaves it unused
bool g_successorReady = false;
unsigned g_retiredPtr = 0;       // prior published block: quarantined, never reused or freed
unsigned g_retiredArbiter = 0;
unsigned g_retiredGeneration = 0;
enum CreationReserveState {
    CREATION_UNUSED = 0, CREATION_RESERVED = 1, CREATION_FAILED = 2,
    CREATION_PUBLISHING = 3, CREATION_PUBLISHED = 4, CREATION_RETIRED = 5,
    CREATION_RELEASED = 6
};
struct CreationReserve {
    unsigned owner, arbiter, pair, serial, generation;
    DWORD creatorThread;
    CreationReserveState state;
};
CreationReserve g_creationRecords[kCreationRecordCapacity];
unsigned g_creationCount = 0u;
unsigned g_creationSerial = 0u;
unsigned g_activeCreationSerial = 0u;
int g_activeCreationIndex = -1;
unsigned g_activeOwner = 0u;
unsigned g_unpublishedAttachPtr = 0u;
DWORD g_firstCreatorThread = 0u;
volatile LONG g_callbacksEnabled = 0;
volatile LONG g_callbackBusy = 0;
volatile LONG g_callbacksInFlight = 0;
volatile LONG g_shutdownStarted = 0;
bool g_uninstallComplete = false;
typedef BOOL (WINAPI *GetModuleHandleExAProc)(DWORD, LPCSTR, HMODULE*);
HMODULE g_moduleInstance = 0;
HMODULE g_pinnedModule = 0;
bool g_modulePinned = false;
GetModuleHandleExAProc g_modulePinApi = &GetModuleHandleExA;
// Test-only override of the engage threshold (AvTestSetEngageCount). The game path
// always uses kEngageCount; the self-tests would otherwise have to spend 512 calls on
// the counting phase in every case that needs the engage path.
unsigned g_engageCount = kEngageCount;

const char* PhaseName(Phase p) {
    switch (p) {
        case PHASE_COUNTING: return "COUNTING";
        case PHASE_ARMED:    return "ARMED";
        case PHASE_PLACED:   return "PLACED";
        default:             return "FAILED";
    }
}

// Once either detour can reach this module, callback code and custody metadata must
// remain mapped through process exit. Install pins before patching either site; the
// placement call remains as a fail-closed defense for the direct self-test/lab path.
bool TryPinModuleForProcessLifetime(GetModuleHandleExAProc pinApi,
                                   HMODULE expectedModule, HMODULE* pinnedOut) {
    if (pinnedOut) *pinnedOut = 0;
    if (!pinApi || !expectedModule) return false;
    HMODULE pinned = 0;
    const DWORD flags = GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS;
    const LPCSTR ownAddress = (LPCSTR)(ULONG_PTR)&g_modulePinned;
    if (!pinApi(flags, ownAddress, &pinned) || !pinned || pinned != expectedModule) return false;
    if (pinnedOut) *pinnedOut = pinned;
    return true;
}

bool EnsureModulePinnedForPlacement() {
    if (g_modulePinned) return true;
    HMODULE pinned = 0;
    if (!TryPinModuleForProcessLifetime(g_modulePinApi, g_moduleInstance, &pinned)) {
        Log("REFUSE guard=module_residency_unavailable expected=0x%08X returned=0x%08X",
            (unsigned)(ULONG_PTR)g_moduleInstance, (unsigned)(ULONG_PTR)pinned);
        return false;
    }
    g_pinnedModule = pinned;
    g_modulePinned = true;
    Log("MODULE_RESIDENCY pinned=1 module=0x%08X lifetime=process",
        (unsigned)(ULONG_PTR)g_pinnedModule);
    return true;
}

void SetRefuse(const char* why) { g_refuseReason = why ? why : "unknown"; }

// Every refusal names its guard. The first five and every 2000th are logged, plus
// every CHANGE of guard name, so a run's transitions are visible in the log.
const char* g_lastLoggedReason = 0;
bool ShouldLogTransition(const char* why) {
    if (!why) why = "unknown";
    if (g_refused <= 5u || g_lastLoggedReason == 0 ||
        lstrcmpiA(g_lastLoggedReason, why) != 0 || (g_refused % 2000u) == 0u) {
        g_lastLoggedReason = why;
        return true;
    }
    return false;
}

// ===========================================================================
// 5. guard 6 (allocator resolution at attach) and guard 7 (the roster uid)
// ===========================================================================
// The allocator pair. FIRST CHOICE is the pointer the ENGINE ITSELF calls, read out
// of DOW2.exe's own import slots - `[0x00F87F3C]` for the vector's grow path
// (0x0044AB48) and `[0x00F87F30]` for the arbiter destructor's free (0x0044915C) and
// that same grow path (0x0044ABA3). Reading the slot cannot drift from the engine's
// runtime. The SECOND choice is the same two mangled names resolved from the loaded
// STLPort.dll. Neither resolving is a refusal: a module must never guess an
// allocation. Both functions are resolved at attach. The allocator prepares the initial
// fallback there and a private reserve at the guarded creator seam; AvTickHandler never
// invokes either function.
typedef void* (__stdcall *AllocFn)(unsigned);
typedef void (__stdcall *DeallocFn)(void*, unsigned);

AllocFn   g_allocFn = 0;
DeallocFn g_deallocFn = 0;
bool      g_allocForced = false;   // set only by AvTestSetAllocator (self-test only)
unsigned  g_seenAllocIat = 0, g_seenDeallocIat = 0;

bool ResolveAllocators(const char** why, unsigned* seenModule) {
    *seenModule = 0;
    if (!g_allocForced) {
        // ---- first choice: the engine's own import slot ----------------------
        unsigned slot = 0;
        *why = "allocate_unresolved";
        if (g_seenAllocIat == 0 && ReadU32(kAllocIatVa, &slot) && slot != 0) g_seenAllocIat = slot;
        if (g_seenAllocIat != 0) {
            g_allocFn = (AllocFn)(void*)g_seenAllocIat;
            g_allocSrc = "iat";
        } else {
            // ---- second choice: the export name, from the loaded module ------
            *why = "stlport_not_loaded";
            HMODULE stl = GetModuleHandleA(kStlPortName);
            *seenModule = (unsigned)(ULONG_PTR)stl;
            if (!stl) return false;
            *why = "allocate_unresolved";
            g_allocFn = (AllocFn)(void*)GetProcAddress(stl, kAllocExport);
            if (!g_allocFn) return false;
            g_allocSrc = "stlport_export";
        }
        unsigned dslot = 0;
        *why = "deallocate_unresolved";
        if (g_seenDeallocIat == 0 && ReadU32(kDeallocIatVa, &dslot) && dslot != 0) g_seenDeallocIat = dslot;
        if (g_seenDeallocIat != 0) {
            g_deallocFn = (DeallocFn)(void*)g_seenDeallocIat;
        } else {
            *why = "stlport_not_loaded";
            HMODULE stl = GetModuleHandleA(kStlPortName);
            *seenModule = (unsigned)(ULONG_PTR)stl;
            if (!stl) return false;
            *why = "deallocate_unresolved";
            g_deallocFn = (DeallocFn)(void*)GetProcAddress(stl, kDeallocExport);
            if (!g_deallocFn) return false;
            g_allocSrc = (g_allocSrc && lstrcmpiA(g_allocSrc, "iat") == 0) ? "iat+export"
                                                                          : "stlport_export";
        }
        return true;
    }
    g_allocSrc = "forced";
    *why = "allocate_unresolved";
    if (!g_allocFn) return false;
    *why = "deallocate_unresolved";
    if (!g_deallocFn) return false;
    return true;
}

bool EnterCallback(const char* kind, unsigned owner, unsigned arbiter) {
    InterlockedIncrement(&g_callbacksInFlight);
    if (InterlockedCompareExchange(&g_callbacksEnabled, 0, 0) == 0) {
        InterlockedDecrement(&g_callbacksInFlight);
        return false;
    }
    if (InterlockedCompareExchange(&g_callbackBusy, 1, 0) != 0) {
        if (kind && lstrcmpiA(kind, "creation") == 0)
            Log("CREATION_REFUSE reason=callback_reentrant owner=0x%08X arbiter=0x%08X recursion=1",
                owner, arbiter);
        else
            Log("TICK_REFUSE reason=callback_reentrant arbiter=0x%08X recursion=1", arbiter);
        InterlockedDecrement(&g_callbacksInFlight);
        return false;
    }
    return true;
}

void LeaveCallback() {
    InterlockedExchange(&g_callbackBusy, 0);
    InterlockedDecrement(&g_callbacksInFlight);
}

int LatestCreationRecord(unsigned arbiter) {
    for (int i = (int)g_creationCount - 1; i >= 0; --i)
        if (g_creationRecords[i].arbiter == arbiter) return i;
    return -1;
}

int NewCreationRecord() {
    if (g_creationCount >= kCreationRecordCapacity) return -1;
    const int index = (int)g_creationCount++;
    memset(&g_creationRecords[index], 0, sizeof(g_creationRecords[index]));
    return index;
}

bool ValidateCreationLinks(unsigned owner, unsigned arbiter, unsigned* currentOwner) {
    unsigned vtable = 0u, mode = 0u, context = 0u, callback = 0u, ownerArbiter = 0u;
    if (currentOwner) *currentOwner = 0u;
    if (!owner || !arbiter ||
        !ReadU32(arbiter, &vtable) || vtable != kArbiterVtable ||
        !ReadU32(arbiter + kArbiterModeOff, &mode) || mode != kModeLastStand ||
        !ReadU32(arbiter + kArbiterOwnerOff, &context) || context != owner ||
        !ReadU32(arbiter + kArbiterCallbackOff, &callback) || callback != kNativeArbiterCallback ||
        !ReadU32(owner + kOwnerArbiterOff, &ownerArbiter) || ownerArbiter != arbiter)
        return false;
    if (currentOwner) *currentOwner = ownerArbiter;
    return true;
}

// The second hook only prepares a private reserve and metadata. It never writes the
// native object. Every record has one observed owner/arbiter/serial/thread identity;
// the finite metadata table refuses closed at capacity and does not imply unlimited
// native creations or prove that queued same-address calls have drained.
void CreationHandlerImpl(unsigned owner, unsigned arbiter) {
    if (!g_productSessionRequired) return;
    const DWORD thread = GetCurrentThreadId();
    unsigned currentOwner = 0u;
    if (!ValidateCreationLinks(owner, arbiter, &currentOwner)) {
        Log("CREATION_REFUSE reason=owner_arbiter_guard owner=0x%08X arbiter=0x%08X "
            "current_owner=0x%08X thread=%lu recursion=0", owner, arbiter, currentOwner,
            (unsigned long)thread);
        return;
    }
    if (g_phase == PHASE_PLACED && g_activeOwner == owner && g_arbiter != 0u) {
        // The native creator changed owner+0xA0 before this seam and ran the prior
        // deleting destructor. Mark its record from saved metadata only; never read the
        // prior arbiter or pair after this point.
        if (g_activeCreationIndex >= 0 &&
            (unsigned)g_activeCreationIndex < g_creationCount &&
            g_creationRecords[g_activeCreationIndex].state == CREATION_PUBLISHED)
            g_creationRecords[g_activeCreationIndex].state = CREATION_RETIRED;
        if (g_retiredPtr == 0u) {
            g_retiredPtr = g_ptr;
            g_retiredArbiter = g_arbiter;
            g_retiredGeneration = g_placedGeneration;
        }
    }
    if (g_firstCreatorThread && g_firstCreatorThread != thread) {
        Log("CREATION_REFUSE reason=creator_thread_changed owner=0x%08X arbiter=0x%08X "
            "thread=%lu first_thread=%lu recursion=0", owner, arbiter,
            (unsigned long)thread, (unsigned long)g_firstCreatorThread);
        return;
    }
    if (LatestCreationRecord(arbiter) >= 0) {
        const CreationReserve& prior = g_creationRecords[LatestCreationRecord(arbiter)];
        if (prior.owner == owner &&
            (prior.state == CREATION_RESERVED || prior.state == CREATION_FAILED ||
             prior.state == CREATION_PUBLISHING)) {
            Log("CREATION_REFUSE reason=duplicate_observation owner=0x%08X arbiter=0x%08X "
                "serial=%u thread=%lu recursion=0", owner, arbiter, prior.serial,
                (unsigned long)thread);
            return;
        }
    }
    const int index = NewCreationRecord();
    if (index < 0) {
        Log("CREATION_REFUSE reason=registry_exhausted owner=0x%08X arbiter=0x%08X "
            "capacity=%u thread=%lu recursion=0", owner, arbiter,
            kCreationRecordCapacity, (unsigned long)thread);
        return;
    }
    CreationReserve& record = g_creationRecords[index];
    record.owner = owner;
    record.arbiter = arbiter;
    record.serial = ++g_creationSerial;
    record.creatorThread = thread;
    record.state = CREATION_FAILED;
    g_firstCreatorThread = thread;

    // This is telemetry only: query through the existing V1 provider route without
    // making a creation-time write decision. A successful EDITABLE snapshot is useful
    // identity evidence even though the tick's write gate correctly refuses it.
    LssSessionStateV1 creationSession;
    const char* sessionDecision = nullptr;
    memset(&creationSession, 0, sizeof(creationSession));
    bool sessionSnapshotValid = false;
#if defined(LSS_UNIFIED_RUNTIME)
    if (lss::runtime::LastStandDiagnostics().ShouldLog()) {
#endif
    const char* providerReason = 0;
    LssSessionStateProviderLeaseV1 providerLease;
    LssQuerySessionStateV1Fn query = g_productSessionTestOverride
                                         ? &LssProductSessionFakeQueryV1
                                         : providerLease.Find(&providerReason);
    if (!query) {
        sessionDecision = providerReason ? providerReason : "provider_missing";
    } else if (!query(&creationSession, (LssU32)sizeof(creationSession))) {
        sessionDecision = "query_failed";
        memset(&creationSession, 0, sizeof(creationSession));
    } else if (creationSession.abi_version != LSS_SESSION_STATE_ABI_V1 ||
               creationSession.struct_size < (LssU32)sizeof(creationSession) ||
               (creationSession.phase != LSS_SESSION_EDITABLE &&
                creationSession.phase != LSS_SESSION_FROZEN)) {
        sessionDecision = creationSession.abi_version != LSS_SESSION_STATE_ABI_V1 ||
                          creationSession.struct_size < (LssU32)sizeof(creationSession)
                              ? "abi_mismatch" : "phase_unknown";
        memset(&creationSession, 0, sizeof(creationSession));
    } else {
        sessionSnapshotValid = true;
        sessionDecision = creationSession.phase == LSS_SESSION_EDITABLE ? "not_frozen" :
                                                                         "not_evaluated";
    }
#if defined(LSS_UNIFIED_RUNTIME)
    } else {
        sessionDecision = "diagnostics_disabled";
    }
#endif
    const unsigned sessionPhase = sessionSnapshotValid ? creationSession.phase : 0u;
    const unsigned sessionGeneration = sessionSnapshotValid ? creationSession.generation : 0u;
    const char* sessionCapture = sessionSnapshotValid ? "observed" : "unavailable";
    const char* sessionQuery = g_productSessionTestOverride ? "test_override" : "provider";
    if (!sessionDecision) sessionDecision = "unknown";

    Log("CREATION_BEGIN serial=%u owner=0x%08X arbiter=0x%08X current_owner=0x%08X "
        "thread=%lu allocator=0x%08X recursion=0 session_capture=%s session_query=%s "
        "session_phase=%u session_generation=%u session_decision=%s", record.serial,
        owner, arbiter, currentOwner, (unsigned long)thread,
        (unsigned)(ULONG_PTR)g_allocFn, sessionCapture, sessionQuery, sessionPhase,
        sessionGeneration, sessionDecision);
    if (!g_allocFn) {
        Log("CREATION_RESERVE serial=%u owner=0x%08X arbiter=0x%08X thread=%lu "
            "pair=unavailable session_capture=%s session_phase=%u session_generation=%u "
            "result=0 reason=allocator_unresolved", record.serial, owner, arbiter,
            (unsigned long)thread, sessionCapture, sessionPhase, sessionGeneration);
        return;
    }
    void* allocation = g_allocFn(kAllocSize);
    if (!allocation) {
        Log("CREATION_RESERVE serial=%u owner=0x%08X arbiter=0x%08X thread=%lu "
            "allocation_return=0 pair=unavailable session_capture=%s session_phase=%u "
            "session_generation=%u recursion=0 result=failed", record.serial, owner,
            arbiter, (unsigned long)thread, sessionCapture, sessionPhase, sessionGeneration);
        return;
    }
    ++g_allocCalls;
    const unsigned pair = (unsigned)(ULONG_PTR)allocation;
    if (!PageState(pair, kAllocSize, true)) {
        record.pair = pair;
        Log("CREATION_RESERVE serial=%u owner=0x%08X arbiter=0x%08X thread=%lu "
            "allocation_return=0x%08X pair=0x%08X session_capture=%s session_phase=%u "
            "session_generation=%u result=failed reason=pair_unwritable recursion=0 "
            "(retained; allocator contract failed)", record.serial, owner, arbiter,
            (unsigned long)thread, pair, pair, sessionCapture, sessionPhase, sessionGeneration);
        return;
    }
    ((volatile unsigned*)pair)[0] = 0u;
    ((volatile unsigned*)pair)[1] = 0u;
    ((volatile unsigned*)pair)[2] = 0u;
    ((volatile unsigned*)pair)[3] = 0u;
    record.pair = pair;
    record.state = CREATION_RESERVED;
    Log("CREATION_RESERVE serial=%u owner=0x%08X arbiter=0x%08X thread=%lu "
        "allocation_return=0x%08X pair=0x%08X session_capture=%s session_phase=%u "
        "session_generation=%u result=reserved recursion=0 alloc_src=%s",
        record.serial, owner, arbiter, (unsigned long)thread, pair, pair, sessionCapture,
        sessionPhase, sessionGeneration, g_allocSrc);
}

extern "C" void __cdecl AvCreationHandler(unsigned owner, unsigned arbiter) {
    if (!EnterCallback("creation", owner, arbiter)) return;
    CreationHandlerImpl(owner, arbiter);
    LeaveCallback();
}

bool ValidateCreationRecordForTick(int index, unsigned arbiter, bool needReserve) {
    if (index < 0 || (unsigned)index >= g_creationCount) return false;
    const CreationReserve& record = g_creationRecords[index];
    if (record.arbiter != arbiter || record.creatorThread != GetCurrentThreadId() ||
        !ValidateCreationLinks(record.owner, arbiter, 0)) return false;
    if (needReserve && (record.state != CREATION_RESERVED || record.pair == 0u)) return false;
    return true;
}

unsigned CaptureCurrentOwner(unsigned arbiter) {
    unsigned owner = 0u;
    return ReadU32(arbiter + kArbiterOwnerOff, &owner) &&
           ValidateCreationLinks(owner, arbiter, 0) ? owner : 0u;
}

struct Pair { unsigned lo, hi; };

// ===========================================================================
// 5.2 the header classifier and the View: what one guard pass saw
// ===========================================================================
enum GuardResult { GR_FAIL = 0, GR_SKIP = 1, GR_OK = 2 };

// What the arbiter's vector header looks like, against what this module placed.
//   HS_EMPTY         {0,0,0}                -> place
//   HS_OURS_FULL     {p,p+8,p+8}            -> it is already ours (adopt, no write)
//   HS_OURS_CLEARED  {p,p,p+8}              -> the engine's own clear() ran: re-install
//   HS_FOREIGN       anything else non-zero -> the engine owns a list: never touch
//   HS_INCONSISTENT  begin 0 with end != 0  -> a shape the ctor cannot produce: refuse
//   HS_CAP_ONLY      {0,0,cap!=0}           -> begin == end == 0 but a buffer is held
//
// FUN_0044924E resets the vector end to begin without freeing its buffer.
// Recognize this owned cleared state so the live header can be restored safely.
enum HeaderState { HS_EMPTY = 0, HS_OURS_FULL = 1, HS_OURS_CLEARED = 2, HS_FOREIGN = 3,
                   HS_INCONSISTENT = 4, HS_CAP_ONLY = 5 };
HeaderState ClassifyHeader(unsigned begin, unsigned end, unsigned cap);

struct View {
    unsigned arbiter, vtable, mode;
    unsigned vecBegin, vecEnd, vecCap;
    HeaderState header;
    unsigned mgr, ps, psVt, rosterBegin, rosterCount, rec, uidLo, uidHi;   // guard 7
    const char* fail;                                  // 0 = every guard held
};

// ===========================================================================
// Read the roster UID as a field. Guard each dereference and report null,
// vtable, empty roster, missing member, and unset UID as distinct refusals;
// the hook path enters no engine code.
bool ReadRosterPair(Pair* out, View* v);

// ===========================================================================
// 7. the guards: every one of them, read-only, before the first write
// ===========================================================================
HeaderState ClassifyHeader(unsigned begin, unsigned end, unsigned cap) {
    if (begin == 0u) {
        if (end != 0u) return HS_INCONSISTENT;
        return (cap == 0u) ? HS_EMPTY : HS_CAP_ONLY;
    }
    if (g_ptr != 0u && begin == g_ptr) {
        const unsigned pe = g_ptr + kVecElemSize * kVecElemCount;
        if (end == pe && cap == pe) return HS_OURS_FULL;
        if (end == g_ptr && cap == pe) return HS_OURS_CLEARED;
    }
    return HS_FOREIGN;
}

// Guard 5's empty case leads to the placement; the two malformed shapes are refused
// because the arbiter ctor zeroes all three fields (0x004490AC-0x004490B2), so neither
// is a state the engine itself produces, and writing over one would orphan the buffer
// the destructor still frees. A NON-EMPTY, not-ours header is the engine's own list:
// a SKIP, never a refusal and never a write.
GuardResult Guards(unsigned arbiter, View* v) {
    v->arbiter = arbiter;
    v->vtable = v->mode = 0;
    v->vecBegin = v->vecEnd = v->vecCap = 0;
    v->header = HS_EMPTY;
    v->mgr = v->ps = v->psVt = v->rosterBegin = v->rosterCount = v->rec = 0;
    v->uidLo = v->uidHi = 0;
    v->fail = "arbiter_null";
    if (arbiter == 0) return GR_FAIL;
    v->fail = "arbiter_unreadable";
    if (!ReadU32(arbiter, &v->vtable)) return GR_FAIL;
    v->fail = "arbiter_vtable";
    if (v->vtable != kArbiterVtable) return GR_FAIL;
    v->fail = "mode_unreadable";
    if (!ReadU32(arbiter + kArbiterModeOff, &v->mode)) return GR_FAIL;
    v->fail = "mode_not_last_stand";
    if (v->mode != kModeLastStand) return GR_FAIL;
    v->fail = "vec_unreadable";
    if (!ReadU32(arbiter + kVecBeginOff, &v->vecBegin)) return GR_FAIL;
    if (!ReadU32(arbiter + kVecEndOff, &v->vecEnd)) return GR_FAIL;
    if (!ReadU32(arbiter + kVecCapOff, &v->vecCap)) return GR_FAIL;
    v->header = ClassifyHeader(v->vecBegin, v->vecEnd, v->vecCap);
    if (v->header == HS_OURS_FULL || v->header == HS_OURS_CLEARED) {
        // Only reachable if the header is ours while nothing is placed.
        v->fail = 0;
        return GR_OK;
    }
    if (v->header == HS_EMPTY) {
        v->fail = 0;
        return GR_OK;
    }
    if (v->header == HS_CAP_ONLY) {
        v->fail = "vec_capacity_nonzero";
        return GR_FAIL;
    }
    if (v->header == HS_INCONSISTENT) {
        v->fail = "vec_inconsistent";
        return GR_FAIL;
    }
    v->fail = "foreign_vector";
    return GR_SKIP;
}

// The field walk of section 1.5. Read-only, page-guarded, no call.
bool ReadRosterPair(Pair* out, View* v) {
    out->lo = kUnset;
    out->hi = kUnset;
    v->fail = "manager_unreadable";
    unsigned mgr = 0;
    if (!ReadU32(kManagerGlobal, &mgr)) return false;
    v->mgr = mgr;
    v->fail = "manager_null";
    if (mgr == 0) return false;
    v->ps = mgr + kPartyServiceOff;
    v->fail = "party_service_vtable_unreadable";
    if (!ReadU32(v->ps, &v->psVt)) return false;
    v->fail = "party_service_vtable";
    if (v->psVt != kPartyServiceVtable) return false;
    v->fail = "roster_count_unreadable";
    if (!ReadU32(mgr + kPartyServiceOff + kRosterCountOff, &v->rosterCount)) return false;
    v->fail = "roster_empty";
    if (v->rosterCount == 0u) return false;
    v->fail = "roster_begin_unreadable";
    if (!ReadU32(mgr + kPartyServiceOff + kRosterBeginOff, &v->rosterBegin)) return false;
    v->fail = "roster_begin_null";
    if (v->rosterBegin == 0u) return false;
    v->fail = "member_not_found";
    if (!ReadU32(v->rosterBegin, &v->rec)) return false;
    if (v->rec == 0u) return false;
    v->fail = "member_uid_unreadable";
    if (!ReadU32(v->rec + kRecUidLoOff, &v->uidLo)) return false;
    if (!ReadU32(v->rec + kRecUidHiOff, &v->uidHi)) return false;
    out->lo = v->uidLo;
    out->hi = v->uidHi;
    v->fail = "member_uid_unset";
    if (out->lo == kUnset && out->hi == kUnset) return false;
    v->fail = 0;
    return true;
}

// ===========================================================================
// 7. the placement: the three header dwords, and nothing else
// ===========================================================================
bool RollbackVector(const char* reason);      // defined below; used by the partial failure

void LogRefusal(const View& v) {
    if (!ShouldLogTransition(v.fail)) return;
    Log("REFUSE guard=%s arbiter=0x%08X vtable=0x%08X mode=%u vec=0x%08X/0x%08X/0x%08X "
        "mgr=0x%08X ps=0x%08X ps_vt=0x%08X roster=0x%08X rec=0x%08X uid=%08X:%08X entries=%u "
        "refused=%u",
        v.fail ? v.fail : "?", v.arbiter, v.vtable, v.mode, v.vecBegin, v.vecEnd, v.vecCap,
        v.mgr, v.ps, v.psVt, v.rosterBegin, v.rec, v.uidLo, v.uidHi, g_entries, g_refused);
}

// The skip line carries BOTH names on purpose: the named skip is `foreign_vector`, and
// `vec_nonempty` is the pre-registered condition it describes.
void LogSkip(const View& v, const char* phase) {
    if (g_skipped <= 5u || (g_skipped % 2000u) == 0u) {
        Log("SKIP %s vec_nonempty=%u arbiter=0x%08X vec=0x%08X/0x%08X/0x%08X entries=%u "
            "skipped=%u phase=%s (the engine already owns a validated-uid list: this module never "
            "clobbers engine-owned container state)",
            v.fail ? v.fail : "foreign_vector", (v.vecBegin != 0u || v.vecEnd != 0u) ? 1u : 0u,
            v.arbiter, v.vecBegin, v.vecEnd, v.vecCap, g_entries, g_skipped, phase);
    }
}

// REPLACE: the engine's own clear() (`FUN_0044924E` at 0x00449311, `end := begin`, no
// free) wiped our element while the buffer is still OURS. Re-installing means writing
// ONE dword - `end = begin + 8` - and, if anything ever changed the two dwords in our
// own block, putting the pair back. It must NEVER allocate again: a second allocation
// would leak the block the arbiter destructor still frees, and would break the
// allocator pairing that makes that free legitimate.
bool ReinstallEnd(const char* reason) {
    const unsigned pv = g_ptr;
    const unsigned pe = pv + kVecElemSize * kVecElemCount;
    unsigned lo = 0, hi = 0;
    unsigned bytesFixed = 0;
    // *** Our own block is NOT an engine VA: it is read and written DIRECTLY (with the
    // page guard), never through Eng(), which would relocate a host pointer in the
    // self-tests and a real pointer is not an analysed address in either world. ***
    if (PageState(pv, kVecElemSize, false) &&
        PageState(pv + kVecElemSize, kVecElemSize, false)) {
        const unsigned* q = (const unsigned*)pv;
        lo = q[0];
        hi = q[1];
        if (lo != g_uidLo || hi != g_uidHi) {
            ((volatile unsigned*)pv)[0] = g_uidLo;
            ((volatile unsigned*)pv)[1] = g_uidHi;
            bytesFixed = 1;
        }
        if (q[2] != g_uid2Lo || q[3] != g_uid2Hi) {
            ((volatile unsigned*)pv)[2] = g_uid2Lo;
            ((volatile unsigned*)pv)[3] = g_uid2Hi;
            bytesFixed = 1;
        }
    } else {
        Log("REPLACE reason=%s our own block 0x%08X is not readable: re-installing the end pointer "
            "anyway and NOT re-reading the pair", reason, pv);
    }
    const bool wrote = WriteU32(g_arbiter + kVecEndOff, pe);
    unsigned b = 0, e = 0, c = 0;
    const bool back = ReadU32(g_arbiter + kVecBeginOff, &b) && ReadU32(g_arbiter + kVecEndOff, &e) &&
                      ReadU32(g_arbiter + kVecCapOff, &c);
    const bool ok = wrote && back && b == pv && e == pe && c == pe;
    if (ok) ++g_replaced;
    Log("REPLACE reason=%s arbiter=0x%08X ptr=0x%08X uid=%08X:%08X bytes_fixed=%u wrote=%u "
        "vec=0x%08X/0x%08X/0x%08X ok=%u replaced=%u alloc_src=%s (ONE dword rewritten: the clear "
        "keeps our buffer and never frees it, so a second allocation would leak it)",
        reason, g_arbiter, pv, g_uidLo, g_uidHi, bytesFixed, wrote ? 1u : 0u, b, e, c, ok ? 1u : 0u,
        g_replaced, g_allocSrc);
    return ok;
}

// ===========================================================================
// 7.1 attach-time pairs: resolve and prepare before the site is patched
// ===========================================================================
// The initial fallback, and the retained legacy R2 successor where requested by old
// fixtures, are allocated here on the attaching thread before a site is patched. The
// production creator-observation path passes prepareSuccessor=false: its per-object
// reserves are allocated only after the native creator seam validates reciprocal links.
// Every published vector uses an independent 8-byte allocation from the engine allocator.
bool PreparePair(const char** why, unsigned* seenModule, bool prepareSuccessor = true) {
    if (g_pairReady && g_ptr != 0) return true;
    *why = "allocate_unresolved";
    unsigned m = 0;
    if (!ResolveAllocators(why, &m)) { *seenModule = m; return false; }
    *seenModule = m;
    unsigned char* p = (unsigned char*)g_allocFn(kAllocSize);
    if (!p) {
        *why = "allocation_failed";
        return false;
    }
    ++g_allocCalls;
    // The two dwords of the element stay ZERO until the engage pass has a uid to put
    // in them: a helper writing a uid here would be writing engine-derived state from
    // the attach thread.
    ((volatile unsigned*)p)[0] = 0u;
    ((volatile unsigned*)p)[1] = 0u;
    ((volatile unsigned*)p)[2] = 0u;
    ((volatile unsigned*)p)[3] = 0u;
    g_ptr = (unsigned)(ULONG_PTR)p;
    g_pairReady = true;

    if (g_productSessionRequired != 0u && prepareSuccessor) {
        unsigned char* next = (unsigned char*)g_allocFn(kAllocSize);
        if (!next) {
            g_deallocFn(p, kAllocSize);
            ++g_deallocCalls;
            g_ptr = 0u;
            g_pairReady = false;
            *why = "successor_allocation_failed";
            return false;
        }
        ++g_allocCalls;
        ((volatile unsigned*)next)[0] = 0u;
        ((volatile unsigned*)next)[1] = 0u;
        ((volatile unsigned*)next)[2] = 0u;
        ((volatile unsigned*)next)[3] = 0u;
        g_successorPtr = (unsigned)(ULONG_PTR)next;
        g_successorReady = true;
    }
    return true;
}

// Production attachment and its focused fixture share this exact order: load the product
// setting, log the resolved decision, then prepare the required pair capacity before the
// hook site is patched. A non-null path is only the self-test's workspace fixture seam.
bool PrepareAttachPairs(const char* configPath, const char** why, unsigned* seenModule,
                        bool prepareSuccessor = true) {
    if (configPath) LoadProductSessionConfigAt(configPath);
    else LoadProductSessionConfig();
    Log("PRODUCT_SESSION required=%u src=%s (required writes need a FROZEN local V1 snapshot)",
        g_productSessionRequired, g_productSessionSource ? g_productSessionSource : "unknown");
    return PreparePair(why, seenModule, prepareSuccessor);
}

void ReleaseSuccessorPair(const char* reason) {
    if (!g_successorReady || g_successorPtr == 0u) return;
    g_deallocFn((void*)g_successorPtr, kAllocSize);
    ++g_deallocCalls;
    Log("PAIR reason=%s ptr=0x%08X released=1 published=0 alloc_src=%s",
        reason, g_successorPtr, g_allocSrc);
    g_successorPtr = 0u;
    g_successorReady = false;
}

void ReleaseCreationReserves(const char* reason) {
    for (unsigned i = 0u; i < g_creationCount; ++i) {
        CreationReserve& record = g_creationRecords[i];
        if (record.state != CREATION_RESERVED || record.pair == 0u) continue;
        if (!g_deallocFn) {
            Log("CREATION_RESERVE_RELEASE reason=%s serial=%u ptr=0x%08X released=0 "
                "guard=deallocator_unresolved", reason ? reason : "unknown",
                record.serial, record.pair);
            continue;
        }
        const unsigned pair = record.pair;
        g_deallocFn((void*)pair, kAllocSize);
        ++g_deallocCalls;
        record.state = CREATION_RELEASED;
        if (g_ptr == pair) { g_ptr = 0u; g_pairReady = false; }
        Log("CREATION_RESERVE_RELEASE reason=%s serial=%u ptr=0x%08X released=1 "
            "published=0", reason ? reason : "unknown", record.serial, pair);
    }
}

void ReleaseUnpublishedAttachPair(const char* reason) {
    if (!g_unpublishedAttachPtr) return;
    if (!g_deallocFn) {
        Log("PAIR reason=%s ptr=0x%08X released=0 guard=deallocator_unresolved",
            reason ? reason : "unknown", g_unpublishedAttachPtr);
        return;
    }
    const unsigned pair = g_unpublishedAttachPtr;
    g_deallocFn((void*)pair, kAllocSize);
    ++g_deallocCalls;
    g_unpublishedAttachPtr = 0u;
    Log("PAIR reason=%s ptr=0x%08X released=1 published=0 source=attach_initial",
        reason ? reason : "unknown", pair);
}

// The attach-time block is released only when no engine header write could have
// published it. Once publication is possible, an engine consumer may retain a copied
// pointer even after the vector header is unlinked, so the pair stays allocated.
void ReleasePair(const char* reason) {
    ReleaseSuccessorPair(reason);
    ReleaseUnpublishedAttachPair(reason);
    if (!g_pairReady || g_ptr == 0) return;
    if (g_pairEverPublished) {
        Log("PAIR reason=%s ptr=0x%08X retained=1 publication_possible=1 module_pinned=%u",
            reason, g_ptr, g_modulePinned ? 1u : 0u);
        return;
    }
    g_deallocFn((void*)g_ptr, kAllocSize);
    ++g_deallocCalls;
    Log("PAIR reason=%s ptr=0x%08X released=1 alloc_src=%s (the attach-time block never became the "
        "arbiter's vector: deallocated with the engine's own deallocate)", reason, g_ptr, g_allocSrc);
    g_ptr = 0;
    g_pairReady = false;
}

// ===========================================================================
// 7.2 the staged handler
// ===========================================================================
// COUNTING: counters and a rate-limited log. NOTHING ELSE - no engine read (not even
// the arbiter the stub pushed), no allocation, no write, no call. This is the phase
// the dry build (kDryMode) never leaves.
void TickCounting(void) {
    ++g_counted;
    if (kDryMode) {
        if (g_dryRefusals < kDryRefuseLimit) {
            ++g_dryRefusals;
            SetRefuse("dry_run_never_engages");
            Log("DRY n=%u (the dry build counts and does NOT engage: no engine read beyond the "
                "arbiter the stub carried, no allocator call, no header write - the stub mechanics "
                "are what this build measures)", g_counted);
        }
        return;
    }
    if (g_counted == 1u || (g_counted % kCountHeartbeat) == 0u) {
        Log("COUNT n=%u", g_counted);
        g_lastCountLog = (LONG)g_counted;
    }
}

bool RefreshAdoptedPairForActiveMode(void) {
    if (!g_ptr || !PageState(g_ptr, kAllocSize, true)) return false;
    if (g_tickTwoHumanGuestValid) {
        const unsigned want2Lo = g_tickTwoHumanSecondValid ? g_tickTwoHumanSecondLo : g_tickTwoHumanGuestLo;
        const unsigned want2Hi = g_tickTwoHumanSecondValid ? g_tickTwoHumanSecondHi : g_tickTwoHumanGuestHi;
        if (g_uidLo != g_tickTwoHumanGuestLo || g_uidHi != g_tickTwoHumanGuestHi ||
            g_uid2Lo != want2Lo || g_uid2Hi != want2Hi ||
            !g_placedTwoHumanGuest) {
            g_uidLo = g_tickTwoHumanGuestLo;
            g_uidHi = g_tickTwoHumanGuestHi;
            g_uid2Lo = want2Lo;
            g_uid2Hi = want2Hi;
            ((volatile unsigned*)g_ptr)[0] = g_uidLo;
            ((volatile unsigned*)g_ptr)[1] = g_uidHi;
            ((volatile unsigned*)g_ptr)[2] = g_uid2Lo;
            ((volatile unsigned*)g_ptr)[3] = g_uid2Hi;
        }
        g_placedTwoHumanGuest = true;
        return true;
    }
    if (g_placedTwoHumanGuest) {
        Pair rosterPair;
        View rv;
        rv.fail = 0;
        if (!ReadRosterPair(&rosterPair, &rv)) return false;
        g_uidLo = rosterPair.lo;
        g_uidHi = rosterPair.hi;
        g_uid2Lo = rosterPair.lo;
        g_uid2Hi = rosterPair.hi;
        ((volatile unsigned*)g_ptr)[0] = g_uidLo;
        ((volatile unsigned*)g_ptr)[1] = g_uidHi;
        ((volatile unsigned*)g_ptr)[2] = g_uid2Lo;
        ((volatile unsigned*)g_ptr)[3] = g_uid2Hi;
        g_placedTwoHumanGuest = false;
    }
    return true;
}

// The placement. A creator-observed reserve may be selected before guards; native writes
// remain ordered after guards -> roster uid -> last-moment re-read -> header write/readback.
// Nothing is written before a guard passes, and nothing is allocated in this tick path.
void TickArmed(unsigned arbiter, unsigned generation) {
    int creationIndex = -1;
    if (g_productSessionRequired != 0u && g_activeCreationSerial == 0u)
        creationIndex = LatestCreationRecord(arbiter);
    if (creationIndex >= 0) {
        CreationReserve& creation = g_creationRecords[creationIndex];
        if (creation.state != CREATION_RESERVED || creation.pair == 0u) {
            ++g_refused;
            SetRefuse("creation_reserve_unavailable");
            Log("REFUSE guard=creation_reserve_unavailable arbiter=0x%08X serial=%u state=%u "
                "pair=0x%08X (the attach pair is retained; no native header write)", arbiter,
                creation.serial, (unsigned)creation.state, creation.pair);
            g_phase = PHASE_FAILED;
            return;
        }
        if (!ValidateCreationRecordForTick(creationIndex, arbiter, true)) {
            ++g_refused;
            SetRefuse("creation_owner_thread_guard");
            Log("REFUSE guard=creation_owner_thread_guard arbiter=0x%08X owner=0x%08X "
                "serial=%u creator_thread=%lu tick_thread=%lu (no native header write)",
                arbiter, creation.owner, creation.serial, (unsigned long)creation.creatorThread,
                (unsigned long)GetCurrentThreadId());
            g_phase = PHASE_FAILED;
            return;
        }
        if (g_ptr != creation.pair) {
            if (!g_unpublishedAttachPtr && g_ptr && !g_pairEverPublished)
                g_unpublishedAttachPtr = g_ptr;
            g_ptr = creation.pair;
            g_pairReady = true;
        }
    }
    View v;
    v.fail = "unknown";
    const GuardResult gr = Guards(arbiter, &v);
    if (gr == GR_SKIP) {
        ++g_skipped;
        g_skipReason = v.fail;
        LogSkip(v, PhaseName(g_phase));
        g_phase = PHASE_FAILED;
        return;
    }
    if (gr != GR_OK) {
        ++g_refused;
        SetRefuse(v.fail);
        LogRefusal(v);
        g_phase = PHASE_FAILED;
        return;
    }

    // A header that is already ours while nothing is placed: adopt it (and repair the
    // end pointer if the engine's clear() emptied it) instead of allocating a second
    // block, which would leak the one the destructor still owns.
    if (v.header == HS_OURS_FULL) {
        g_pairEverPublished = true;
        g_arbiter = arbiter;
        g_activeOwner = creationIndex >= 0 ? g_creationRecords[creationIndex].owner :
                        CaptureCurrentOwner(arbiter);
        if (creationIndex >= 0) {
            g_creationRecords[creationIndex].state = CREATION_PUBLISHED;
            g_activeCreationIndex = creationIndex;
            g_activeCreationSerial = g_creationRecords[creationIndex].serial;
        }
        if (!EnsureModulePinnedForPlacement()) {
            g_phase = PHASE_FAILED;
            return;
        }
        (void)RefreshAdoptedPairForActiveMode();
        g_placedGeneration = g_productSessionRequired != 0u ? generation : 0u;
        if (creationIndex >= 0) g_creationRecords[creationIndex].generation = generation;
        g_phase = PHASE_PLACED;
        Log("PLACE arbiter=0x%08X ptr=0x%08X uid=%08X:%08X reason=already_ours vec=0x%08X/"
            "0x%08X/0x%08X (adopted: no allocation, no write)", arbiter, g_ptr, g_uidLo, g_uidHi,
            v.vecBegin, v.vecEnd, v.vecCap);
        return;
    }
    if (v.header == HS_OURS_CLEARED) {
        g_pairEverPublished = true;
        g_arbiter = arbiter;
        g_activeOwner = creationIndex >= 0 ? g_creationRecords[creationIndex].owner :
                        CaptureCurrentOwner(arbiter);
        if (creationIndex >= 0) {
            g_creationRecords[creationIndex].state = CREATION_PUBLISHED;
            g_activeCreationIndex = creationIndex;
            g_activeCreationSerial = g_creationRecords[creationIndex].serial;
        }
        if (!EnsureModulePinnedForPlacement()) {
            g_phase = PHASE_FAILED;
            return;
        }
        (void)RefreshAdoptedPairForActiveMode();
        if (ReinstallEnd("cleared_while_idle")) {
            g_placedGeneration = g_productSessionRequired != 0u ? generation : 0u;
            if (creationIndex >= 0) g_creationRecords[creationIndex].generation = generation;
            g_phase = PHASE_PLACED;
        }
        else g_phase = PHASE_FAILED;
        return;
    }

    // ---- guard 6's validated private reserve -------------------------------
    if (!g_pairReady || g_ptr == 0) {
        ++g_refused;
        SetRefuse("pair_not_prepared");
        v.fail = "pair_not_prepared";
        LogRefusal(v);
        g_phase = PHASE_FAILED;
        return;
    }

    // ---- guard 7: the roster record's uid pair, read as a FIELD -------------
    Pair out;
    if (!ReadRosterPair(&out, &v)) {
        ++g_refused;
        SetRefuse(v.fail);
        LogRefusal(v);
        g_phase = PHASE_FAILED;
        return;
    }
    if (g_tickTwoHumanGuestValid) {
        out.lo = g_tickTwoHumanGuestLo;
        out.hi = g_tickTwoHumanGuestHi;
    }
    const Pair out2 = g_tickTwoHumanSecondValid
        ? Pair{ g_tickTwoHumanSecondLo, g_tickTwoHumanSecondHi }
        : out;
    g_placedTwoHumanGuest = g_tickTwoHumanGuestValid;
    g_uidLo = out.lo;
    g_uidHi = out.hi;
    g_uid2Lo = out2.lo;
    g_uid2Hi = out2.hi;
    // The pair is OURS and already allocated: write both UID pairs directly.
    ((volatile unsigned*)g_ptr)[0] = out.lo;
    ((volatile unsigned*)g_ptr)[1] = out.hi;
    ((volatile unsigned*)g_ptr)[2] = out2.lo;
    ((volatile unsigned*)g_ptr)[3] = out2.hi;

    // Pin before the final header read. Keep that last guarded read adjacent to the
    // publication writes; the pin API itself may yield to another engine thread.
    if (!EnsureModulePinnedForPlacement()) {
        ++g_refused;
        SetRefuse("module_residency_unavailable");
        v.fail = "module_residency_unavailable";
        LogRefusal(v);
        g_phase = PHASE_FAILED;
        return;
    }

    // ---- the last-moment re-read: the state may have changed while we worked ---
    unsigned b = 0, e = 0, c = 0;
    if (!ReadU32(arbiter + kVecBeginOff, &b) || !ReadU32(arbiter + kVecEndOff, &e) ||
        !ReadU32(arbiter + kVecCapOff, &c)) {
        ++g_refused;
        SetRefuse("prewrite_reread_failed");
        Log("REFUSE guard=prewrite_reread_failed arbiter=0x%08X ptr=0x%08X (the attach-time block "
            "was NOT written to the engine and is still ours)", arbiter, g_ptr);
        g_phase = PHASE_FAILED;
        return;
    }
    if (b != 0u || e != 0u || c != 0u) {
        // The header changed between the guard and the write. Nothing of the engine's is
        // touched; our own block stays ours (it is not yet referenced by anything).
        ++g_skipped;
        v.fail = (b != 0u || e != 0u) ? "foreign_vector" : "vec_capacity_nonzero";
        g_skipReason = v.fail;
        {
            View v2 = v;
            v2.vecBegin = b; v2.vecEnd = e; v2.vecCap = c;
            LogSkip(v2, PhaseName(g_phase));
        }
        Log("SKIP %s arbiter=0x%08X vec=0x%08X/0x%08X/0x%08X ptr=0x%08X kept=1 (the header changed "
            "between the guard and the write: the engine never saw the block)", v.fail, arbiter,
            b, e, c, g_ptr);
        g_phase = PHASE_FAILED;
        return;
    }

    // ---- THE WRITE: three dwords of the arbiter's vector header --------------
    const unsigned pv = g_ptr;
    const unsigned pe = pv + kVecElemSize * kVecElemCount;      // the one element
    g_pairEverPublished = true; // set before the first dword: even a partial write may publish it
    if (creationIndex >= 0) {
        g_creationRecords[creationIndex].state = CREATION_PUBLISHING;
        g_activeCreationIndex = creationIndex;
        g_activeCreationSerial = g_creationRecords[creationIndex].serial;
    }
    const bool wrote = WriteU32(arbiter + kVecBeginOff, pv) &&
                       WriteU32(arbiter + kVecEndOff, pe) &&
                       WriteU32(arbiter + kVecCapOff, pe);
    unsigned b2 = 0, e2 = 0, c2 = 0;
    const bool back = ReadU32(arbiter + kVecBeginOff, &b2) &&
                      ReadU32(arbiter + kVecEndOff, &e2) &&
                      ReadU32(arbiter + kVecCapOff, &c2);
    if (!wrote || !back || b2 != pv || e2 != pe || c2 != pe) {
        Log("PARTIAL_FAILURE wrote=%u readback=%u vec=0x%08X/0x%08X/0x%08X want=0x%08X/0x%08X",
            wrote ? 1u : 0u, back ? 1u : 0u, b2, e2, c2, pv, pe);
        g_arbiter = arbiter;
        g_activeOwner = creationIndex >= 0 ? g_creationRecords[creationIndex].owner :
                        CaptureCurrentOwner(arbiter);
        RollbackVector("partial_failure");
        g_phase = PHASE_FAILED;
        return;
    }

    // ---- PLACED -------------------------------------------------------------
    g_arbiter = arbiter;
    g_activeOwner = creationIndex >= 0 ? g_creationRecords[creationIndex].owner :
                    CaptureCurrentOwner(arbiter);
    ++g_placed;
    g_placedGeneration = g_productSessionRequired != 0u ? generation : 0u;
    if (creationIndex >= 0) {
        g_creationRecords[creationIndex].state = CREATION_PUBLISHED;
        g_creationRecords[creationIndex].generation = generation;
    }
    g_phase = PHASE_PLACED;
    Log("PLACE arbiter=0x%08X uid=%08X:%08X ptr=0x%08X size=%u bytes=%08X%08X "
        "vec=0x%08X/0x%08X/0x%08X mgr=0x%08X ps=0x%08X rec=0x%08X alloc_src=%s entries=%u "
        "counted=%u placed=%u (the one element the loop at 0x004495C5 needs)",
        arbiter, out.lo, out.hi, pv, kAllocSize, out.hi, out.lo, b2, e2, c2, v.mgr, v.ps, v.rec,
        g_allocSrc, g_entries, g_counted, g_placed);
}

// The header can be unlinked only field by field while it still contains our exact
// values. A copied engine snapshot may retain the pointer after unlink, so this module
// never frees or drops custody of a pair whose publication was possible.
bool RollbackVector(const char* reason) {
    if (g_ptr == 0) {
        Log("REVERT reason=%s nothing placed by this module", reason);
        g_pairReady = false;
        return false;
    }
    const unsigned pv = g_ptr;
    const unsigned pe = pv + kVecElemSize * kVecElemCount;
    unsigned b = 0, e = 0, c = 0, vt = 0;
    const bool readable = g_arbiter != 0 &&
                          ReadU32(g_arbiter, &vt) && vt == kArbiterVtable &&
                          ReadU32(g_arbiter + kVecBeginOff, &b) &&
                          ReadU32(g_arbiter + kVecEndOff, &e) &&
                          ReadU32(g_arbiter + kVecCapOff, &c);
    if (!readable) {
        Log("REVERT reason=%s arbiter unreadable or its vtable changed (0x%08X): touching "
            "nothing; retaining published pointer=0x%08X arbiter=0x%08X pair_ready=%u",
            reason, vt, pv, g_arbiter, g_pairReady ? 1u : 0u);
        return false;
    }
    const bool whole = (b == pv && e == pe && c == pe);
    unsigned zeroed = 0;
    if (b == pv) { if (WriteU32(g_arbiter + kVecBeginOff, 0)) ++zeroed; }
    if (e == pe) { if (WriteU32(g_arbiter + kVecEndOff, 0)) ++zeroed; }
    if (c == pe) { if (WriteU32(g_arbiter + kVecCapOff, 0)) ++zeroed; }
    Log("REVERT reason=%s whole=%u header_fields_unlinked=%u ptr=0x%08X arbiter=0x%08X "
        "pair_ready=%u allocation_retained=1 module_pinned=%u consumer_drain=unproven",
        reason, whole ? 1u : 0u, zeroed, pv, g_arbiter, g_pairReady ? 1u : 0u,
        g_modulePinned ? 1u : 0u);
    ++g_reverts;
    Log("REVERTED reason=%s whole=%u header_fields_unlinked=%u ptr_retained=1 placed=%u",
        reason, whole ? 1u : 0u, zeroed, g_placed);
    return whole;
}

// PLACED is a cheap check, and a no-op while the header is still exactly ours. The
// engine's clear() (`end := begin`) keeps our buffer, so the existing one-dword repair
// remains safe. Any other owner/header transition is terminal and keeps our recorded
// pointer because a native snapshot may still have copied it.
void TickPlaced(unsigned arbiter) {
    if (arbiter != g_arbiter) {
        ++g_lost;
        Log("LOST reason=other_arbiter arbiter=0x%08X ours=0x%08X ptr=0x%08X pair_ready=%u "
            "(terminal; retaining published custody through process exit)",
            arbiter, g_arbiter, g_ptr, g_pairReady ? 1u : 0u);
        g_phase = PHASE_FAILED;
        return;
    }
    const unsigned pv = g_ptr;
    unsigned b = 0, e = 0, c = 0;
    if (!ReadU32(arbiter + kVecBeginOff, &b) || !ReadU32(arbiter + kVecEndOff, &e) ||
        !ReadU32(arbiter + kVecCapOff, &c)) {
        ++g_lost;
        Log("LOST reason=header_unreadable arbiter=0x%08X ptr=0x%08X pair_ready=%u "
            "(terminal; retaining published custody through process exit)",
            arbiter, pv, g_pairReady ? 1u : 0u);
        g_phase = PHASE_FAILED;
        return;
    }
    const HeaderState hs = ClassifyHeader(b, e, c);
    if (hs == HS_OURS_CLEARED) {
        if (!ReinstallEnd("cleared_while_placed")) {
            ++g_lost;
            g_phase = PHASE_FAILED;
        }
        return;
    }
    if (hs != HS_OURS_FULL) {
        ++g_lost;
        Log("LOST reason=header_changed_by_engine arbiter=0x%08X vec=0x%08X/0x%08X/0x%08X "
            "ours 0x%08X/0x%08X ptr=0x%08X pair_ready=%u "
            "(terminal; retaining published custody through process exit)",
            arbiter, b, e, c, pv, pv + kVecElemSize * kVecElemCount, pv,
            g_pairReady ? 1u : 0u);
        g_phase = PHASE_FAILED;
        return;
    }
    if ((g_entries % kPlacedStatusEvery) == 0u) {
        Log("STATUS phase=PLACED entries=%u vec=0x%08X/0x%08X/0x%08X ptr=0x%08X replaced=%u "
            "(no-op: the header is still ours)", g_entries, b, e, c, pv, g_replaced);
    }
}

// A new frozen generation may reuse this placement only while every identity and
// ownership fact still matches the owner captured at its first placement. The block
// remains the current published native-owned pair; this path never allocates, frees, or
// changes custody on a failed check.
void FailGenerationReconcile(const char* reason, unsigned incomingArbiter, unsigned generation) {
    g_phase = PHASE_FAILED;
    Log("GENERATION_REFUSE reason=%s generation=%u placed_generation=%u incoming_arbiter=0x%08X "
        "owned_arbiter=0x%08X ptr=0x%08X successor=0x%08X pair_ready=%u "
        "(terminal; player validation custody retained)", reason ? reason : "unknown", generation,
        g_placedGeneration, incomingArbiter, g_arbiter, g_ptr, g_successorPtr,
        g_pairReady ? 1u : 0u);
}

void TickReconcile(unsigned arbiter, unsigned generation) {
    if (generation <= g_placedGeneration) return;
    if (arbiter == 0u || arbiter != g_arbiter) {
        FailGenerationReconcile("arbiter_changed", arbiter, generation);
        return;
    }
    if (!g_pairReady || g_ptr == 0u) {
        FailGenerationReconcile("pair_not_owned", arbiter, generation);
        return;
    }

    View v;
    v.fail = "unknown";
    const GuardResult gr = Guards(arbiter, &v);
    if (gr != GR_OK || (v.header != HS_OURS_FULL && v.header != HS_OURS_CLEARED)) {
        FailGenerationReconcile(gr == GR_SKIP ? "foreign_header" :
                                (v.fail ? v.fail : "header_not_ours"), arbiter, generation);
        return;
    }

    Pair current;
    if (!ReadRosterPair(&current, &v)) {
        FailGenerationReconcile(v.fail ? v.fail : "roster_uid_unreadable", arbiter, generation);
        return;
    }
    if (!g_tickTwoHumanGuestValid && !g_placedTwoHumanGuest &&
        (current.lo != g_uidLo || current.hi != g_uidHi)) {
        FailGenerationReconcile("owner_uid_changed", arbiter, generation);
        return;
    }
    if (g_tickTwoHumanGuestValid) {
        current.lo = g_tickTwoHumanGuestLo;
        current.hi = g_tickTwoHumanGuestHi;
    }
    const Pair current2 = g_tickTwoHumanSecondValid
        ? Pair{ g_tickTwoHumanSecondLo, g_tickTwoHumanSecondHi }
        : current;
    if (!PageState(g_ptr, kVecElemSize, true) ||
        !PageState(g_ptr + kVecElemSize, kVecElemSize, true)) {
        FailGenerationReconcile("owned_pair_unreadable", arbiter, generation);
        return;
    }

    // Recheck the exact header after the roster walk, before changing our element.
    unsigned b = 0u, e = 0u, c = 0u;
    if (!ReadU32(arbiter + kVecBeginOff, &b) ||
        !ReadU32(arbiter + kVecEndOff, &e) ||
        !ReadU32(arbiter + kVecCapOff, &c)) {
        FailGenerationReconcile("header_unreadable", arbiter, generation);
        return;
    }
    const HeaderState beforeWrite = ClassifyHeader(b, e, c);
    if (beforeWrite != HS_OURS_FULL && beforeWrite != HS_OURS_CLEARED) {
        FailGenerationReconcile("header_changed", arbiter, generation);
        return;
    }

    ((volatile unsigned*)g_ptr)[0] = current.lo;
    ((volatile unsigned*)g_ptr)[1] = current.hi;
    ((volatile unsigned*)g_ptr)[2] = current2.lo;
    ((volatile unsigned*)g_ptr)[3] = current2.hi;
    unsigned pairLo = 0u, pairHi = 0u;
    if (!PageState(g_ptr, kVecElemSize, false) ||
        !PageState(g_ptr + kVecElemSize, kVecElemSize, false)) {
        FailGenerationReconcile("owned_pair_readback_unreadable", arbiter, generation);
        return;
    }
    pairLo = ((const unsigned*)g_ptr)[0];
    pairHi = ((const unsigned*)g_ptr)[1];
    const unsigned pair2Lo = ((const unsigned*)g_ptr)[2];
    const unsigned pair2Hi = ((const unsigned*)g_ptr)[3];
    if (pairLo != current.lo || pairHi != current.hi ||
        pair2Lo != current2.lo || pair2Hi != current2.hi) {
        FailGenerationReconcile("owned_pair_readback_mismatch", arbiter, generation);
        return;
    }

    if (beforeWrite == HS_OURS_CLEARED) {
        if (!ReinstallEnd("generation_reconcile_cleared")) {
            FailGenerationReconcile("cleared_header_reinstall_failed", arbiter, generation);
            return;
        }
    } else {
        unsigned rb = 0u, re = 0u, rc = 0u;
        if (!ReadU32(arbiter + kVecBeginOff, &rb) ||
            !ReadU32(arbiter + kVecEndOff, &re) ||
            !ReadU32(arbiter + kVecCapOff, &rc) ||
            ClassifyHeader(rb, re, rc) != HS_OURS_FULL) {
            FailGenerationReconcile("full_header_readback_failed", arbiter, generation);
            return;
        }
    }

    g_uidLo = current.lo;
    g_uidHi = current.hi;
    g_uid2Lo = current2.lo;
    g_uid2Hi = current2.hi;
    g_placedTwoHumanGuest = g_tickTwoHumanGuestValid;
    g_placedGeneration = generation;
    Log("GENERATION_RECONCILE generation=%u arbiter=0x%08X ptr=0x%08X uid=%08X:%08X "
        "header=%s (same attach-time pair retained; readback verified)", generation, g_arbiter,
        g_ptr, g_uidLo, g_uidHi,
        beforeWrite == HS_OURS_CLEARED ? "cleared_reinstalled" : "ours_full");
}

void FailSuccessorPlacement(const char* reason, unsigned incomingArbiter, unsigned generation,
                            const View* view) {
    g_phase = PHASE_FAILED;
    Log("GENERATION_REFUSE reason=%s generation=%u placed_generation=%u incoming_arbiter=0x%08X "
        "owned_arbiter=0x%08X owned_ptr=0x%08X successor=0x%08X successor_ready=%u "
        "header=%s (terminal; old published custody retained)",
        reason ? reason : "unknown", generation, g_placedGeneration, incomingArbiter,
        g_arbiter, g_ptr, g_successorPtr, g_successorReady ? 1u : 0u,
        view && view->fail ? view->fail : "not_read");
}

// A changed or reconstructed arbiter is accepted only for one current, higher frozen
// product generation, with a fresh empty vector and its observed creation reserve. The
// previous published pair is recorded and quarantined before publishing the reserve. No
// allocator or deallocator runs on this path, and a foreign, stale, or unreadable object
// remains terminal.
void TickSuccessorPlacement(unsigned arbiter, unsigned generation) {
    if (generation <= g_placedGeneration) return;
    if (arbiter == 0u) {
        FailSuccessorPlacement("arbiter_not_new", arbiter, generation, 0);
        return;
    }
    const int creationIndex = LatestCreationRecord(arbiter);
    const bool perCreation = creationIndex >= 0 &&
        g_creationRecords[creationIndex].serial > g_activeCreationSerial;
    if (perCreation) {
        const CreationReserve& creation = g_creationRecords[creationIndex];
        if (creation.state != CREATION_RESERVED || creation.pair == 0u) {
            FailSuccessorPlacement("creation_reserve_unavailable", arbiter, generation, 0);
            return;
        }
        if (!ValidateCreationRecordForTick(creationIndex, arbiter, true)) {
            FailSuccessorPlacement("creation_owner_thread_guard", arbiter, generation, 0);
            return;
        }
    } else {
        // Keep the accepted R2 first distinct successor path for callers that attach
        // after creation observation is unavailable. Its original one-successor bound
        // remains explicit; later placements require a matching creation record.
        if (g_creationInstalled || arbiter == g_arbiter ||
            !g_successorReady || g_successorPtr == 0u) {
            FailSuccessorPlacement(g_creationInstalled ? "creation_record_missing" :
                                   "successor_capacity_unavailable", arbiter, generation, 0);
            return;
        }
        if (g_retiredPtr != 0u) {
            FailSuccessorPlacement("successor_capacity_exhausted", arbiter, generation, 0);
            return;
        }
    }

    View v;
    v.fail = "unknown";
    const GuardResult gr = Guards(arbiter, &v);
    if (gr != GR_OK || v.header != HS_EMPTY) {
        FailSuccessorPlacement(gr == GR_SKIP ? "foreign_header" :
                               (gr != GR_OK ? (v.fail ? v.fail : "successor_guard_failed") :
                                               "header_not_empty"),
                               arbiter, generation, &v);
        return;
    }

    Pair current;
    if (!ReadRosterPair(&current, &v)) {
        FailSuccessorPlacement(v.fail ? v.fail : "roster_uid_unreadable", arbiter,
                               generation, &v);
        return;
    }
    if (g_tickTwoHumanGuestValid) {
        current.lo = g_tickTwoHumanGuestLo;
        current.hi = g_tickTwoHumanGuestHi;
    }
    const Pair current2 = g_tickTwoHumanSecondValid
        ? Pair{ g_tickTwoHumanSecondLo, g_tickTwoHumanSecondHi }
        : current;
    const unsigned nextPtr = perCreation ? g_creationRecords[creationIndex].pair : g_successorPtr;
    if (!PageState(nextPtr, kAllocSize, true)) {
        FailSuccessorPlacement("successor_pair_unwritable", arbiter, generation, &v);
        return;
    }
    ((volatile unsigned*)nextPtr)[0] = current.lo;
    ((volatile unsigned*)nextPtr)[1] = current.hi;
    ((volatile unsigned*)nextPtr)[2] = current2.lo;
    ((volatile unsigned*)nextPtr)[3] = current2.hi;
    if (!PageState(nextPtr, kAllocSize, false) ||
        ((const unsigned*)nextPtr)[0] != current.lo ||
        ((const unsigned*)nextPtr)[1] != current.hi ||
        ((const unsigned*)nextPtr)[2] != current2.lo ||
        ((const unsigned*)nextPtr)[3] != current2.hi) {
        FailSuccessorPlacement("successor_pair_readback_failed", arbiter, generation, &v);
        return;
    }
    if (!EnsureModulePinnedForPlacement()) {
        FailSuccessorPlacement("module_residency_unavailable", arbiter, generation, &v);
        return;
    }

    // Final validation stays adjacent to the header write. A concurrent native
    // container creation is observed and refused without changing its fields.
    unsigned b = 0u, e = 0u, c = 0u;
    if (!ReadU32(arbiter + kVecBeginOff, &b) ||
        !ReadU32(arbiter + kVecEndOff, &e) ||
        !ReadU32(arbiter + kVecCapOff, &c)) {
        FailSuccessorPlacement("header_unreadable", arbiter, generation, &v);
        return;
    }
    if (b != 0u || e != 0u || c != 0u) {
        v.vecBegin = b; v.vecEnd = e; v.vecCap = c;
        v.fail = "header_changed";
        FailSuccessorPlacement("header_changed", arbiter, generation, &v);
        return;
    }

    // Preserve the first published owner before making the successor active. If any
    // header write partially succeeds, the active fields now name the candidate so
    // the established field-by-field rollback can unlink only exact candidate values.
    if (g_activeCreationIndex >= 0 &&
        (unsigned)g_activeCreationIndex < g_creationCount &&
        g_creationRecords[g_activeCreationIndex].state == CREATION_PUBLISHED)
        g_creationRecords[g_activeCreationIndex].state = CREATION_RETIRED;
    if (g_retiredPtr == 0u) {
        g_retiredPtr = g_ptr;
        g_retiredArbiter = g_arbiter;
        g_retiredGeneration = g_placedGeneration;
    }
    if (perCreation) {
        g_creationRecords[creationIndex].state = CREATION_PUBLISHING;
        g_activeCreationIndex = creationIndex;
        g_activeCreationSerial = g_creationRecords[creationIndex].serial;
    } else {
        g_activeCreationIndex = -1;
        g_activeCreationSerial = 0u;
    }
    g_ptr = nextPtr;
    if (!perCreation) {
        g_successorPtr = 0u;
        g_successorReady = false;
    }
    g_pairReady = true;
    g_pairEverPublished = true;
    g_arbiter = arbiter;
    g_activeOwner = perCreation ? g_creationRecords[creationIndex].owner :
                    CaptureCurrentOwner(arbiter);
    g_uidLo = current.lo;
    g_uidHi = current.hi;
    g_uid2Lo = current2.lo;
    g_uid2Hi = current2.hi;
    g_placedTwoHumanGuest = g_tickTwoHumanGuestValid;

    const unsigned pe = nextPtr + kVecElemSize * kVecElemCount;
    const bool wrote = WriteU32(arbiter + kVecBeginOff, nextPtr) &&
                       WriteU32(arbiter + kVecEndOff, pe) &&
                       WriteU32(arbiter + kVecCapOff, pe);
    unsigned rb = 0u, re = 0u, rc = 0u;
    const bool back = ReadU32(arbiter + kVecBeginOff, &rb) &&
                      ReadU32(arbiter + kVecEndOff, &re) &&
                      ReadU32(arbiter + kVecCapOff, &rc);
    if (!wrote || !back || rb != nextPtr || re != pe || rc != pe) {
        Log("SUCCESSOR_PARTIAL_FAILURE generation=%u incoming_arbiter=0x%08X ptr=0x%08X "
            "vec=0x%08X/0x%08X/0x%08X wrote=%u readback=%u prior_ptr=0x%08X "
            "prior_arbiter=0x%08X (candidate retained; prior publication remains quarantined)",
            generation, arbiter, nextPtr, rb, re, rc, wrote ? 1u : 0u, back ? 1u : 0u,
            g_retiredPtr, g_retiredArbiter);
        RollbackVector("successor_partial_failure");
        g_phase = PHASE_FAILED;
        return;
    }

    ++g_placed;
    g_placedGeneration = generation;
    if (perCreation) {
        g_creationRecords[creationIndex].state = CREATION_PUBLISHED;
        g_creationRecords[creationIndex].generation = generation;
    }
    g_phase = PHASE_PLACED;
    Log("SUCCESSOR_PLACE generation=%u prior_generation=%u arbiter=0x%08X ptr=0x%08X "
        "prior_arbiter=0x%08X prior_ptr=0x%08X uid=%08X:%08X serial=%u "
        "vec=0x%08X/0x%08X/0x%08X reserve=%s (prior pair quarantined; published pairs remain native-owned)",
        generation, g_retiredGeneration, arbiter, g_ptr, g_retiredArbiter, g_retiredPtr,
        g_uidLo, g_uidHi, perCreation ? g_creationRecords[creationIndex].serial : 0u,
        rb, re, rc, perCreation ? "creation" : "attach");
}

void TickFailed(void) {
    if ((g_entries % kPlacedStatusEvery) == 0u) {
        unsigned arbiter = 0, b = 0, e = 0, c = 0;
        if (g_arbiter != 0 && ReadU32(g_arbiter, &arbiter)) {
            ReadU32(g_arbiter + kVecBeginOff, &b);
            ReadU32(g_arbiter + kVecEndOff, &e);
            ReadU32(g_arbiter + kVecCapOff, &c);
        }
        Log("STATUS phase=%s entries=%u counted=%u placed=%u skipped=%u refused=%u lost=%u "
            "vec=0x%08X/0x%08X/0x%08X (observe only: this module never writes again)",
            PhaseName(g_phase), g_entries, g_counted, g_placed, g_skipped, g_refused, g_lost, b, e, c);
    }
}

// The hook body. The emitted stub calls exactly this function: `__cdecl`, one
// argument (the arbiter the stub pushed out of ECX), and it may clobber everything
// (the stub restores the registers and the entry flags).
//
// *** The COUNTING phase is deliberately the whole of the first kEngageCount
// executions and it does not even look at `arbiter`: a fault there can only be in the
// entry mechanics. The engage pass happens exactly once, at kEngageCount, and it logs
// `ARMED count=<n>` BEFORE it evaluates anything - so a log that ends at ARMED proves
// the engage path was entered. ***
void TickHandlerImpl(unsigned arbiter) {
    LssSessionStateV1 productSnapshot;
    const char* productReason = 0;
    if (!ProductSessionAllowsWrites(&productSnapshot, &productReason)) {
        ++g_productSessionHeld;
        if (g_productSessionHeld <= 8u || (g_productSessionHeld % 2000u) == 0u)
            Log("PRODUCT_SESSION_HOLD reason=%s (native predicate is replayed; engagement count is untouched)",
                productReason ? productReason : "unknown");
        return;
    }
    if (g_productSessionRequired != 0u && g_placedGeneration != 0u &&
        productSnapshot.generation < g_placedGeneration) {
        ++g_productSessionHeld;
        if (g_productSessionHeld <= 8u || (g_productSessionHeld % 2000u) == 0u)
            Log("PRODUCT_SESSION_HOLD reason=stale_generation generation=%u placed_generation=%u "
                "(arbiter untouched)", productSnapshot.generation, g_placedGeneration);
        return;
    }
    g_tickTwoHumanGuestValid = false;
    g_tickTwoHumanGuestLo = 0u;
    g_tickTwoHumanGuestHi = 0u;
    g_tickTwoHumanSecondValid = false;
    g_tickTwoHumanSecondLo = 0u;
    g_tickTwoHumanSecondHi = 0u;
    if (g_productSessionRequired != 0u && !g_productSessionTestOverride &&
        productSnapshot.global_mode == LSS_MODE_AI &&
        productSnapshot.slots[0].kind == LSS_SLOT_HUMAN) {
        const unsigned wantGuests = (productSnapshot.slots[1].kind == LSS_SLOT_HUMAN) ? 2u : 1u;
        unsigned guestLos[2] = { 0u, 0u }, guestHis[2] = { 0u, 0u };
        unsigned guestCount = 0u;
        if (!QueryMultiHumanOpenAckedGuestUids(guestLos, guestHis, &guestCount) ||
            guestCount != wantGuests) {
            ++g_productSessionHeld;
            if (g_productSessionHeld <= 8u || (g_productSessionHeld % 2000u) == 0u)
                Log("PRODUCT_SESSION_HOLD reason=waiting_open_sync_guest_uid (arbiter untouched)");
            return;
        }
        g_tickTwoHumanGuestValid = true;
        g_tickTwoHumanGuestLo = guestLos[0];
        g_tickTwoHumanGuestHi = guestHis[0];
        if (wantGuests == 2u) {
            g_tickTwoHumanSecondValid = true;
            g_tickTwoHumanSecondLo = guestLos[1];
            g_tickTwoHumanSecondHi = guestHis[1];
        }
    }
    ++g_entries;
    // Dry mode cannot enter the engage branch. In live mode the counting branch
    // reads no engine state until kEngageCount executions have occurred.
#if AV_DRY
    TickCounting();
    (void)arbiter;
    return;
#else
    switch (g_phase) {
        case PHASE_PLACED:
            {
                const int callbackCreation = LatestCreationRecord(arbiter);
                if (arbiter != g_arbiter && callbackCreation >= 0 &&
                    g_creationRecords[callbackCreation].state == CREATION_RETIRED) {
                    Log("RETIRED_CALLBACK_HOLD arbiter=0x%08X owner=0x%08X serial=%u "
                        "generation=%u current_arbiter=0x%08X (no retired object or pair access)",
                        arbiter, g_creationRecords[callbackCreation].owner,
                        g_creationRecords[callbackCreation].serial, productSnapshot.generation,
                        g_arbiter);
                    break;
                }
            }
            if (g_productSessionRequired != 0u &&
                productSnapshot.generation > g_placedGeneration) {
                const int creationIndex = LatestCreationRecord(arbiter);
                const bool observedReconstruction = creationIndex >= 0 &&
                    g_creationRecords[creationIndex].serial > g_activeCreationSerial;
                if (arbiter == g_arbiter && !observedReconstruction)
                    TickReconcile(arbiter, productSnapshot.generation);
                else
                    TickSuccessorPlacement(arbiter, productSnapshot.generation);
            }
            else
                TickPlaced(arbiter);
            break;
        case PHASE_FAILED: TickFailed();        break;
        default:
            if (g_entries < g_engageCount) {
                TickCounting();
            } else {
                ++g_counted;
                // A configured delay postpones engagement; zero keeps the immediate path.
                // Continue counting until the delay is satisfied.
                if (g_engageDelayMs != 0u && !EngageDelaySatisfied()) {
                    if (!g_engageDelayLogged || (g_counted % kCountHeartbeat) == 0u) {
                        Log("ENGAGE_DELAY_HOLD counted=%u entries=%u delay_ms=%u readyat=%lu "
                            "now=%lu (waiting: the module deliberately has not engaged)",
                            g_counted, g_entries, g_engageDelayMs,
                            (unsigned long)g_engageReadyAt, (unsigned long)TickNow());
                    }
                    return;
                }
                g_phase = PHASE_ARMED;
                if (g_engageDelayMs != 0u && !g_engageDelaySatisfied) {
                    g_engageDelaySatisfied = true;
                    Log("ENGAGE_DELAY_ELAPSED delay_ms=%u waited_ms=%lu now=%lu counted=%u "
                        "(the delay is satisfied: engaging NOW - this is the line that proves the "
                        "delay took effect)",
                        g_engageDelayMs,
                        (unsigned long)(TickNow() - g_engageLoadedAt),
                        (unsigned long)TickNow(), g_counted);
                }
                Log("ARMED count=%u (the stub ran %u times: the entry mechanics hold, the guarded "
                    "engage pass starts now)", g_counted, g_entries);
                TickArmed(arbiter, productSnapshot.generation);
            }
            break;
    }
#endif
}

extern "C" void AvTickHandler(unsigned arbiter) {
    if (!EnterCallback("tick", 0u, arbiter)) return;
    TickHandlerImpl(arbiter);
    LeaveCallback();
}

// ===========================================================================
// 8. the emitted stub, the patch, and the stub PAGE
// ===========================================================================
unsigned BuildStub(unsigned char* out, unsigned stubVa) {
    unsigned n = 0;
    out[n++] = 0x9C;                                                     //  0 pushfd
    out[n++] = 0x60;                                                     //  1 pushad
    out[n++] = 0x51;                                                     //  2 push ecx
    out[n++] = 0xB8;                                                     //  3 mov eax, handler
    *(unsigned*)(out + n) = (unsigned)(ULONG_PTR)&AvTickHandler; n += 4;
    out[n++] = 0xFF; out[n++] = 0xD0;                                    //  8 call eax
    out[n++] = 0x83; out[n++] = 0xC4; out[n++] = (unsigned char)kStubArgBytes;   // 10 add esp,4
    out[n++] = 0x61;                                                     // 13 popad
    out[n++] = 0x9D;                                                     // 14 popfd
    out[n++] = 0xB8;                                                     // 15 mov eax, 0xEF73CF
    *(unsigned*)(out + n) = kRtcValue; n += 4;
    out[n++] = 0xE9;                                                     // 20 jmp 0x00449549
    { const int rel = (int)(kResumeVa - (stubVa + n + 4)); *(int*)(out + n) = rel; n += 4; }
    return n;
}

unsigned BuildCreationStub(unsigned char* out, unsigned stubVa) {
    unsigned n = 0u;
    out[n++] = 0x9C;                                                     // pushfd
    out[n++] = 0x60;                                                     // pushad
    out[n++] = 0xFF; out[n++] = 0xB6;                                    // push dword ptr [esi+0xA0]
    *(unsigned*)(out + n) = kOwnerArbiterOff; n += 4u;                  // arg 2: loaded owner link
    out[n++] = 0x56;                                                     // push esi: owner, arg 1
    out[n++] = 0xB8;                                                     // mov eax, handler
    *(unsigned*)(out + n) = (unsigned)(ULONG_PTR)&AvCreationHandler; n += 4u;
    out[n++] = 0xFF; out[n++] = 0xD0;                                    // call eax
    out[n++] = 0x83; out[n++] = 0xC4; out[n++] = 0x08;                   // add esp,8
    out[n++] = 0x61;                                                     // popad
    out[n++] = 0x9D;                                                     // popfd
    for (unsigned i = 0; i < kCreationSiteSteal; ++i)
        out[n++] = kCreationSiteBytes[i];                                // replay mov edi,[esi+A0]
    out[n++] = 0xE9;                                                     // jmp 0x00478E6F
    { const int rel = (int)(kCreationResumeVa - (stubVa + n + 4u));
      *(int*)(out + n) = rel; n += 4u; }
    return n;
}

bool CreationStubFieldsConsistent(const unsigned char* stub, unsigned stubVa, unsigned len) {
    if (!stub || len != kCreationStubLength) return false;
    unsigned i = 0u;
    if (stub[i++] != 0x9C || stub[i++] != 0x60 ||
        stub[i++] != 0xFF || stub[i++] != 0xB6) return false;
    unsigned ownerArbiterOff = 0u;
    for (unsigned k = 0; k < 4u; ++k) ownerArbiterOff |= (unsigned)stub[i + k] << (8u * k);
    if (ownerArbiterOff != kOwnerArbiterOff) return false;
    i += 4u;
    if (stub[i++] != 0x56) return false;
    if (stub[i++] != 0xB8) return false;
    unsigned handler = 0u;
    for (unsigned k = 0; k < 4u; ++k) handler |= (unsigned)stub[i + k] << (8u * k);
    if (handler != (unsigned)(ULONG_PTR)&AvCreationHandler) return false;
    i += 4u;
    if (stub[i++] != 0xFF || stub[i++] != 0xD0 || stub[i++] != 0x83 ||
        stub[i++] != 0xC4 || stub[i++] != 0x08 || stub[i++] != 0x61 || stub[i++] != 0x9D)
        return false;
    for (unsigned k = 0; k < kCreationSiteSteal; ++k)
        if (stub[i++] != kCreationSiteBytes[k]) return false;
    if (stub[i++] != 0xE9) return false;
    unsigned rel = 0u;
    for (unsigned k = 0; k < 4u; ++k) rel |= (unsigned)stub[i + k] << (8u * k);
    return i + 4u == len && (unsigned)(stubVa + i + 4u + rel) == kCreationResumeVa;
}

bool Rel32LandsOn(const unsigned char* stub, unsigned fieldOff, unsigned stubVa, unsigned want) {
    unsigned rel = 0;
    for (unsigned k = 0; k < 4; ++k) rel |= (unsigned)stub[fieldOff + k] << (8 * k);
    return (unsigned)(stubVa + fieldOff + 4 + rel) == want;
}

bool StubFieldsConsistent(const unsigned char* stub, unsigned stubVa, unsigned len) {
    if (!stub || len != kStubLength) return false;
    unsigned i = 0;
    if (stub[i++] != 0x9C) return false;                                   //  0 pushfd
    if (stub[i++] != 0x60) return false;                                   //  1 pushad
    if (stub[i++] != 0x51) return false;                                   //  2 push ecx
    if (stub[i++] != 0xB8) return false;                                   //  3 mov eax, handler
    unsigned handler = 0;
    for (unsigned k = 0; k < 4; ++k) handler |= (unsigned)stub[i + k] << (8 * k);
    if (handler != (unsigned)(ULONG_PTR)&AvTickHandler) return false;
    i += 4;
    if (stub[i++] != 0xFF || stub[i++] != 0xD0) return false;              //  8 call eax
    if (stub[i++] != 0x83 || stub[i++] != 0xC4 ||
        stub[i++] != (unsigned char)kStubArgBytes) return false;           // 10 add esp, 4
    if (stub[i++] != 0x61) return false;                                   // 13 popad
    if (stub[i++] != 0x9D) return false;                                   // 14 popfd
    if (stub[i++] != 0xB8) return false;                                   // 15 replay
    unsigned replay = 0;
    for (unsigned k = 0; k < 4; ++k) replay |= (unsigned)stub[i + k] << (8 * k);
    if (replay != kRtcValue) return false;
    i += 4;
    if (stub[i++] != 0xE9) return false;                                   // 20 jmp rel32
    const unsigned field = i; i += kStubRelFieldSize;
    if (i != len) return false;
    if (field != kStubOffJmpField) return false;
    return Rel32LandsOn(stub, field, stubVa, kResumeVa);
}

// An exact ESP/flag model of the emitted bytes: pushfd 4, pushad 32, push ecx 4,
// `call` returns to the same ESP, `add esp,4` gives the argument back, popad 32,
// popfd 4, `mov` and `jmp` nothing - so the continuation sees the engine's own ESP
// and the entry flags are back on the stack.
int StubReadSelfTest(char* detail, unsigned cap) {
    unsigned char code[64];
    const unsigned stubVa = 0x10000000u;
    const unsigned len = BuildStub(code, stubVa);
    const unsigned entryEsp = 0x00200000u;
    unsigned esp = entryEsp;
    unsigned i = 0;
    int rc = 0;
    unsigned char creation[64];
    const unsigned creationVa = 0x10001000u;
    const unsigned creationLen = BuildCreationStub(creation, creationVa);
    if (!CreationStubFieldsConsistent(creation, creationVa, creationLen)) rc = 16;
    if (code[i] != 0x9C) rc = 1; else { esp -= 4; i += 1; }               // pushfd
    if (!rc) { if (code[i] != 0x60) rc = 2; else { esp -= 32; i += 1; } } // pushad
    if (!rc) { if (code[i] != 0x51) rc = 3; else { esp -= 4; i += 1; } }  // push ecx
    if (!rc) {
        if (code[i] != 0xB8) rc = 4;
        else {
            unsigned h = 0;
            for (unsigned k = 0; k < 4; ++k) h |= (unsigned)code[i + 1 + k] << (8 * k);
            if (h != (unsigned)(ULONG_PTR)&AvTickHandler) rc = 5;
            i += 5;
        }
    }
    if (!rc) { if (code[i] != 0xFF || code[i + 1] != 0xD0) rc = 6; else i += 2; }   // call eax
    if (!rc) {
        if (code[i] != 0x83 || code[i + 1] != 0xC4 ||
            code[i + 2] != (unsigned char)kStubArgBytes) rc = 7;
        else { esp += 4; i += 3; }
    }
    if (!rc) { if (code[i] != 0x61) rc = 8; else { esp += 32; i += 1; } }          // popad
    if (!rc) { if (code[i] != 0x9D) rc = 9; else { esp += 4; i += 1; } }           // popfd
    if (!rc) {
        if (code[i] != 0xB8) rc = 10;
        else {
            unsigned v = 0;
            for (unsigned k = 0; k < 4; ++k) v |= (unsigned)code[i + 1 + k] << (8 * k);
            if (v != kRtcValue) rc = 11;
            i += 5;
        }
    }
    if (!rc) { if (code[i] != 0xE9) rc = 12; else i += 5; }                        // jmp rel32
    if (!rc && i != len) rc = 13;
    if (!rc && esp != entryEsp) rc = 14;
    if (!rc && !StubFieldsConsistent(code, stubVa, len)) rc = 15;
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
    // the wrong dword. ***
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

// ===========================================================================
// 8.1. The candidate range must be free before allocation and the returned
// executable page must be owned and reachable by the site rel32 jump.
//
// *** The check is deliberately about the REGION, not about allocation granularity:
// VirtualAlloc ROUNDS A REQUESTED BASE DOWN to the 64 KiB granularity and returns the
// rounded address, so demanding a granule-aligned request would refuse free addresses
// VirtualAlloc would have honoured, and demanding the region to start exactly at the
// request would refuse a range that is entirely free but not granule-aligned. The
// candidates themselves ARE granule-aligned (StubCandidate), and the answer is judged by
// the acceptance rule below - never by equality with the request. ***
bool StubPageFree(unsigned va, unsigned size) {
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((const void*)va, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_FREE) return false;             // occupied: never clobber it
    const unsigned char* end = (const unsigned char*)va + size;
    const unsigned char* regionEnd = (const unsigned char*)mbi.BaseAddress + mbi.RegionSize;
    return end <= regionEnd;
}

// *** THE REACH TEST: half of the acceptance rule. The site's five bytes become
// `E9 rel32`, so what the module needs of a stub address is that the emitted
// displacement reaches it. Three conditions, all of them about the RETURNED address:
//   (i)   it is not below the lowest base: 0 is not an address and is what a base of 0
//         to VirtualAlloc ("anywhere") can never return anyway;
//   (ii)  the CPU's own landing test - sign-extend the displacement the emitter writes
//         and add it to the resume address; the result must BE the stub. The
//         displacement wraps modulo 2^32 on purpose: that is how a stub on the far side
//         of the address space is reached (the live success, 0xFFCD0000, is one of
//         those);
//   (iii) the module's own window: |displacement| <= kStubSearchSpan. The walk only ever
//         looks inside that window, so an answer outside it is not something this module
//         will patch a jump to.
bool StubInRel32Range(unsigned stubVa) {
    if (stubVa < kStubLowestBase) return false;
    const unsigned resume = kSiteVa + kSiteSteal;
    const int rel = (int)(stubVa - resume);              // exactly the emitted E9 field
    const unsigned mag = (rel < 0) ? (0u - (unsigned)rel) : (unsigned)rel;
    if (mag > kStubSearchSpan) return false;
    return (unsigned)(resume + (unsigned)rel) == stubVa;
}

// The creation detour has its own source address. Keep the same bounded reach policy,
// but calculate it from the E9 field at the exact second site before writing that site.
bool CreationStubInRel32Range(unsigned stubVa) {
    if (stubVa < kStubLowestBase) return false;
    const unsigned resume = kCreationSiteVa + 5u; // E9 rel32 ends before the two NOP bytes
    const int rel = (int)(stubVa - resume);
    const unsigned mag = (rel < 0) ? (0u - (unsigned)rel) : (unsigned)rel;
    if (mag > kStubSearchSpan) return false;
    return (unsigned)(resume + (unsigned)rel) == stubVa;
}

// The other half: the page must be THIS MODULE'S OWN committed, executable, writable
// allocation (the state VirtualAlloc was asked for), and the whole range must lie inside
// that one region, so the 25 emitted bytes can never run off the end of what was
// allocated.
bool StubPageOurs(unsigned va, unsigned size) {
    if (va == 0u) return false;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((const void*)va, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if ((mbi.Protect & 0xFFu) != PAGE_EXECUTE_READWRITE) return false;
    const unsigned char* end = (const unsigned char*)va + size;
    return end <= (const unsigned char*)mbi.BaseAddress + mbi.RegionSize;
}

// --- the three named reasons a candidate is NOT usable ----------------------
const char* kStubRejectNull  = "stub_base_null";
const char* kStubRejectRange = "stub_base_out_of_range";
const char* kStubRejectPage  = "stub_page_not_ours";

// ===========================================================================
// 8.2. Accept a returned page only when it is owned, executable and in rel32
// range. The requested base is reported but is not an equality requirement.
bool JudgeStubBase(unsigned want, unsigned got, unsigned size, const char** why) {
    (void)want;                                          // logged by the caller, never compared
    if (why) *why = kStubRejectNull;
    if (got == 0u) return false;                         // nothing came back at all
    if (why) *why = kStubRejectRange;
    if (!StubInRel32Range(got)) return false;            // out of the site's rel32 window
    if (why) *why = kStubRejectPage;
    if (!StubPageOurs(got, size)) return false;          // not our own committed RWX block
    if (why) *why = 0;
    return true;
}

// ===========================================================================
// 8.3. Generate granule-aligned candidates inside the rel32 search window.
// Never request base zero: VirtualAlloc would interpret it as unconstrained.
// A zero result means no candidate and is skipped before allocation.
unsigned StubCandidate(unsigned target, unsigned delta, unsigned gran, unsigned side) {
    const unsigned want = side ? (target - delta) : (target + delta);
    const unsigned ask = want & ~(gran - 1u);
    if (ask < kStubLowestBase) return 0u;                // the null page: never a request
    if (!StubInRel32Range(ask)) return 0u;               // outside the window: never a request
    return ask;
}

// The walk. Every candidate is a valid request by construction; an answer that is not
// usable is released again, logged with its OWN token and the walk CONTINUES.
void* AllocNear(unsigned target, unsigned size) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    unsigned gran = si.dwAllocationGranularity;
    if (gran == 0u || (gran & (gran - 1u)) != 0u) gran = 0x10000u;   // must be a power of two
    for (unsigned delta = gran; delta <= kStubSearchSpan; delta += gran) {
        for (unsigned side = 0; side < 2u; ++side) {
            const unsigned ask = StubCandidate(target, delta, gran, side);
            // *** ASSERTED BEFORE THE CALL: StubCandidate only ever returns a valid,
            // in-window request, and 0 is skipped here - the module never asks
            // VirtualAlloc for base 0. ***
            if (ask == 0u) continue;
            if (!StubPageFree(ask, size)) continue;       // occupied: the walk goes on
            void* p = VirtualAlloc((void*)ask, size, MEM_COMMIT | MEM_RESERVE,
                                   PAGE_EXECUTE_READWRITE);
            if (!p) continue;                             // taken since the query: the walk goes on
            const unsigned got = (unsigned)(ULONG_PTR)p;
            const char* why = 0;
            if (!JudgeStubBase(ask, got, size, &why)) {
                // *** A PER-CANDIDATE REJECTION IS NOT AN INSTALL REFUSAL. It has its own
                // token, it names the half of the rule that failed, it releases the block
                // and the walk CONTINUES - so `CANDIDATE_REJECT` can never be the last line
                // of a successful install and can never be mistaken for one. ***
                ++g_candidatesRejected;
                g_lastCandidateWant = ask;
                g_lastCandidateGot = got;
                Log("CANDIDATE_REJECT want=0x%08X got=0x%08X reason=%s (released again and the "
                    "walk CONTINUES: a per-candidate rejection is not an install refusal)",
                    ask, got, why ? why : "?");
                VirtualFree(p, 0, MEM_RELEASE);
                continue;
            }
            return p;
        }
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
unsigned char g_creationSaved[kCreationSiteSteal];
void* g_creationStub = 0;

bool SiteBytesExact(unsigned site, const unsigned char* want, unsigned len) {
    for (unsigned i = 0u; i < len; ++i)
        if (((const unsigned char*)site)[i] != want[i]) return false;
    return true;
}

bool RestoreSite(unsigned site, const unsigned char* saved, unsigned len) {
    const bool wrote = WriteCode((void*)site, saved, len);
    return wrote && SiteBytesExact(site, saved, len);
}

bool PatchSite(unsigned site, unsigned len, const unsigned char* saved, void* stub) {
    if (!saved || !stub || len < 5u || len > kCreationSiteSteal) return false;
    unsigned char patch[kCreationSiteSteal];
    for (unsigned i = 0u; i < len; ++i) patch[i] = 0x90u;
    patch[0] = 0xE9u;
    *(int*)(patch + 1u) = (int)((unsigned)(ULONG_PTR)stub - (site + 5u));
    if (!WriteCode((void*)site, patch, len)) return false;
    if (SiteBytesExact(site, patch, len)) return true;
    RestoreSite(site, saved, len);
    return false;
}

bool RestoreHooksAndDrain() {
    InterlockedExchange(&g_callbacksEnabled, 0);
    bool restored = true;
    if (g_creationInstalled) {
        const bool exact = RestoreSite(kCreationSiteVa, g_creationSaved, kCreationSiteSteal);
        if (exact) g_creationInstalled = false;
        restored = exact && restored;
        Log("REVERT site=0x%08X restored=%u exact=%u", kCreationSiteVa, exact ? 1u : 0u,
            SiteBytesExact(kCreationSiteVa, g_creationSaved, kCreationSiteSteal) ? 1u : 0u);
    }
    if (g_installed) {
        const bool exact = RestoreSite(kSiteVa, g_saved, kSiteSteal);
        if (exact) g_installed = false;
        restored = exact && restored;
        Log("REVERT site=0x%08X restored=%u exact=%u", kSiteVa, exact ? 1u : 0u,
            SiteBytesExact(kSiteVa, g_saved, kSiteSteal) ? 1u : 0u);
    }
    if (!restored) {
        // Do not allow a later Install() to layer new stubs over a partially restored
        // site. Uninstall() remains retryable; the module and stub pages stay resident.
        InterlockedExchange(&g_shutdownStarted, 1);
        Log("UNINSTALL_REFUSE reason=hook_restore_failed (published custody and unpublished reserves retained)");
        return false;
    }
    const LONG inFlight = InterlockedCompareExchange(&g_callbacksInFlight, 0, 0);
    if (inFlight != 0) {
        InterlockedExchange(&g_shutdownStarted, 1);
        Log("UNINSTALL_REFUSE reason=callbacks_still_in_flight count=%ld "
            "(published custody and unpublished reserves retained)", (long)inFlight);
        return false;
    }
    return true;
}

// The attach path verifies the build identity, both site signatures and the tick resume,
// prepares the initial fallback pair, proves both stub pages FREE, and patches both sites.
// Observed successor reserves are prepared at the native creation seam, never from
// AvTickHandler.
bool Install() {
    LogInit();
    if (g_uninstallComplete || InterlockedCompareExchange(&g_shutdownStarted, 0, 0) != 0)
        return false;
    if (g_installed || g_creationInstalled)
        return g_installed && g_creationInstalled &&
               InterlockedCompareExchange(&g_callbacksEnabled, 0, 0) != 0;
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
        Log("REFUSE guard=site_bytes base=0x%08X site=0x%08X read=[%s] want=[B8 CF 73 EF 00]",
            base, kSiteVa, got);
        Log("REFUSE guard=site_bytes page detail: 16 bytes at 0x%08X = [%s]", kSiteVa & ~0x0Fu, win);
        return false;
    }
    if (!BytesMatch(kResumeVa, kResumeBytes, kResumeBytesLen)) {
        ++g_refused;
        SetRefuse("resume_bytes");
        char got[kResumeBytesLen * 3 + 1];
        HexLine(kResumeVa, kResumeBytesLen, got, sizeof(got));
        Log("REFUSE guard=resume_bytes resume=0x%08X read=[%s] want=[E8 86 19 96 00] "
            "(`call 0x%08X`)", kResumeVa, got, kSehPrologVa);
        return false;
    }
    if (!BytesMatch(kCreationSiteVa, kCreationSiteBytes, kCreationSiteSteal)) {
        ++g_refused;
        SetRefuse("creation_site_bytes");
        char got[kCreationSiteSteal * 3 + 1];
        HexLine(kCreationSiteVa, kCreationSiteSteal, got, sizeof(got));
        Log("REFUSE guard=creation_site_bytes base=0x%08X site=0x%08X read=[%s] "
            "want=[8B BE A0 00 00 00] (the creation site was not patched)",
            base, kCreationSiteVa, got);
        return false;
    }
    for (unsigned i = 0; i < kSiteSteal; ++i) g_saved[i] = ((const unsigned char*)kSiteVa)[i];
    for (unsigned i = 0; i < kCreationSiteSteal; ++i)
        g_creationSaved[i] = ((const unsigned char*)kCreationSiteVa)[i];

    // Both detours call this module. Pin before either code site can reference it;
    // keeping the module mapped also makes late detour-tail execution safe after restore.
    if (!EnsureModulePinnedForPlacement()) {
        ++g_refused;
        SetRefuse("module_residency_unavailable");
        Log("REFUSE guard=module_residency_unavailable (neither code site was patched)");
        return false;
    }

    // Read the product gate before preparing the attach fallback. Production uses the
    // creation hook for successors; the legacy R2 two-pair path remains in fixtures.

    // ---- attach-time allocations (all off the hook path) --------------------
    const char* awhy = 0;
    unsigned stlModule = 0;
    if (!PrepareAttachPairs(0, &awhy, &stlModule, false)) {
        ++g_refused;
        SetRefuse(awhy);
        Log("REFUSE guard=%s stlport=0x%08X alloc_src=%s alloc_iat=0x%08X "
            "(required pair capacity was not prepared at ATTACH time: nothing was patched)",
            awhy ? awhy : "allocate_unresolved", stlModule, g_allocSrc, g_seenAllocIat);
        return false;
    }

    unsigned char* stub = (unsigned char*)AllocNear(kSiteVa, 0x100);
    if (!stub) {
        ReleasePair("stub_alloc");
        ++g_refused;
        SetRefuse("stub_alloc");
        Log("REFUSE guard=stub_alloc site=0x%08X (no FREE page within reach of the site: the page "
            "is checked with VirtualQuery before it is used)", kSiteVa);
        return false;
    }
    const unsigned stubVa = (unsigned)(ULONG_PTR)stub;
    const unsigned len = BuildStub(stub, stubVa);
    // The stub's own bytes must be exactly the designed 25 AND the site's `E9 rel32` must
    // reach the stub: the second half is the acceptance rule's requirement restated on the
    // address that is about to be patched in. Both are refused by the same guard name.
    if (!StubFieldsConsistent(stub, stubVa, len) || !StubInRel32Range(stubVa)) {
        VirtualFree(stub, 0, MEM_RELEASE);
        ReleasePair("stub_fields");
        ++g_refused;
        SetRefuse("stub_fields");
        Log("REFUSE guard=stub_fields stub=0x%08X site=0x%08X len=%u reach=%u (the emitted 25 "
            "bytes must be consistent AND the site's E9 rel32 must reach the stub; nothing was "
            "patched)", stubVa, kSiteVa, len, StubInRel32Range(stubVa) ? 1u : 0u);
        return false;
    }
    unsigned char* creationStub = (unsigned char*)AllocNear(kCreationSiteVa, 0x100);
    if (!creationStub) {
        VirtualFree(stub, 0, MEM_RELEASE);
        ReleasePair("creation_stub_alloc");
        ++g_refused;
        SetRefuse("creation_stub_alloc");
        Log("REFUSE guard=creation_stub_alloc site=0x%08X (the native-creation detour page "
            "was unavailable; no site was patched)", kCreationSiteVa);
        return false;
    }
    const unsigned creationStubVa = (unsigned)(ULONG_PTR)creationStub;
    const unsigned creationStubLen = BuildCreationStub(creationStub, creationStubVa);
    if (!CreationStubFieldsConsistent(creationStub, creationStubVa, creationStubLen) ||
        !CreationStubInRel32Range(creationStubVa)) {
        VirtualFree(creationStub, 0, MEM_RELEASE);
        VirtualFree(stub, 0, MEM_RELEASE);
        ReleasePair("creation_stub_fields");
        ++g_refused;
        SetRefuse("creation_stub_fields");
        Log("REFUSE guard=creation_stub_fields stub=0x%08X site=0x%08X len=%u "
            "(the six-byte replay and creation resume did not validate)",
            creationStubVa, kCreationSiteVa, creationStubLen);
        return false;
    }
    Log("CREATION_SITE site=0x%08X steal=%u signature=8B BE A0 00 00 00 "
        "resume=0x%08X stub=0x%08X stub_len=%u handler=0x%08X replay=1",
        kCreationSiteVa, kCreationSiteSteal, kCreationResumeVa, creationStubVa,
        creationStubLen, (unsigned)(ULONG_PTR)&AvCreationHandler);
    // Read the engagement-delay configuration ONCE, here, after every guard has passed and
    // before the site is patched - and log exactly what was read.
    LoadEngageDelay();
    LogEngageDelay();
    Log("SITE site=0x%08X steal=%u bytes=B8 CF 73 EF 00 resume=0x%08X resume_bytes=E8 86 19 96 00 "
        "(call 0x%08X) rtc=0x%08X stub=0x%08X stub_len=%u handler=0x%08X page_free=1 pair=0x%08X "
        "successor=0x%08X alloc_src=%s reach=1 cand_rejects=%u", kSiteVa, kSiteSteal, kResumeVa,
        kSehPrologVa, kRtcValue, stubVa, len, (unsigned)(ULONG_PTR)&AvTickHandler, g_ptr,
        g_successorPtr, g_allocSrc, g_candidatesRejected);
    // *** Logged BEFORE the patch, so even a fault in the very first execution of the
    // hook leaves the install evidence on disk (each line is written and closed here). ***
    Log("COUNT phase=COUNTING engage_at=%u dry=%d site=0x%08X stub=0x%08X pair=0x%08X "
        "successor=0x%08X (the handler counts and does NOTHING else until %u executions: no "
        "engine read, no allocation, no write)", kEngageCount, kDryMode, kSiteVa, stubVa, g_ptr,
        g_successorPtr, kEngageCount);

    g_stub = stub;
    g_creationStub = creationStub;
    InterlockedExchange(&g_callbacksEnabled, 1);

    // Install the creation probe first. The module is already pinned and the
    // callback gate is live before the first detour can reach C code.
    g_creationInstalled = true;
    if (!PatchSite(kCreationSiteVa, kCreationSiteSteal, g_creationSaved, creationStub)) {
        const bool safe = RestoreHooksAndDrain();
        if (safe) {
            ReleaseCreationReserves("creation_site_patch");
            ReleasePair("creation_site_patch");
        }
        ++g_refused;
        SetRefuse("creation_site_patch");
        Log("REFUSE guard=creation_site_patch site=0x%08X restored_and_drained=%u",
            kCreationSiteVa, safe ? 1u : 0u);
        return false;
    }
    Log("INSTALL_SITE site=0x%08X installed=1 stub=0x%08X steal=%u replay=1",
        kCreationSiteVa, creationStubVa, kCreationSiteSteal);

    g_installed = true;
    if (!PatchSite(kSiteVa, kSiteSteal, g_saved, stub)) {
        const bool safe = RestoreHooksAndDrain();
        if (safe) {
            ReleaseCreationReserves("tick_site_patch");
            ReleasePair("tick_site_patch");
        }
        ++g_refused;
        SetRefuse("site_patch");
        Log("REFUSE guard=site_patch site=0x%08X restored_and_drained=%u",
            kSiteVa, safe ? 1u : 0u);
        return false;
    }
    Log("INSTALL installed=1 site=0x%08X stub=0x%08X len=%u handler=0x%08X dry=%d pair=0x%08X "
        "creation_site=0x%08X creation_stub=0x%08X counted=%u reach=1 cand_rejects=%u "
        "(both detours are pinned and guarded)", kSiteVa, stubVa, len,
        (unsigned)(ULONG_PTR)&AvTickHandler, kDryMode, g_ptr, kCreationSiteVa, creationStubVa,
        g_counted, g_candidatesRejected);
    return true;
}

void LogSummary() {
    Log("ENGAGE_DELAY_SUMMARY ms=%u src=%s set=%d satisfied=%d readyat=%lu loadedat=%lu counted=%u",
        g_engageDelayMs, g_engageDelaySrc, g_engageDelaySet ? 1 : 0,
        g_engageDelaySatisfied ? 1 : 0, (unsigned long)g_engageReadyAt,
        (unsigned long)g_engageLoadedAt, g_counted);
    Log("SUMMARY entries=%u counted=%u placed=%u skipped=%u refused=%u refuse_reason=%s lost=%u "
        "reverts=%u replaced=%u allocs=%u deallocs=%u installed=%u phase=%s arbiter=0x%08X "
        "ptr=0x%08X uid=%08X:%08X prior_arbiter=0x%08X prior_ptr=0x%08X "
        "prior_generation=%u successor=0x%08X alloc_src=%s skip_reason=%s dry=%d cand_rejects=%u",
        g_entries, g_counted, g_placed, g_skipped, g_refused,
        g_refuseReason ? g_refuseReason : "none",
        g_lost, g_reverts, g_replaced, g_allocCalls, g_deallocCalls, g_installed ? 1u : 0u,
        PhaseName(g_phase), g_arbiter, g_ptr, g_uidLo, g_uidHi, g_retiredArbiter, g_retiredPtr,
        g_retiredGeneration, g_successorPtr, g_allocSrc,
        g_skipReason ? g_skipReason : "none", kDryMode, g_candidatesRejected);
}

void Uninstall() {
    LogSummary();
    if (g_uninstallComplete) return;
    // Disable both C callbacks before restoring either site. Keep both executable stub
    // pages mapped: a CPU may already have passed the entry jump when the bytes change.
    // The module was pinned before patching, so the late stub tail remains mapped too.
    if (!RestoreHooksAndDrain()) {
        Log("UNINSTALL_INCOMPLETE custody_retained=1 callbacks_enabled=0");
        return;
    }
    ReleaseCreationReserves("unload_unpublished_creation");
    // The native destructor owns all published pair storage. Rollback only unlinks exact
    // current header values; it never frees a published pair or touches retired metadata.
    if (g_pairEverPublished || g_phase == PHASE_PLACED || g_arbiter != 0) {
        RollbackVector("unload");
    } else {
        ReleasePair("unload_never_placed");
    }
    ReleaseSuccessorPair("unload_unpublished_successor");
    ReleaseUnpublishedAttachPair("unload_unpublished_attach");
    if (g_phase != PHASE_FAILED) g_phase = PHASE_FAILED;   // never write again in this process
    g_uninstallComplete = true;
    Log("UNINSTALLED tick_site=0x%08X creation_site=0x%08X ptr=0x%08X phase=%s "
        "stubs_retained=1 callback_count_observed=0", kSiteVa, kCreationSiteVa, g_ptr,
        PhaseName(g_phase));
}

// ===========================================================================
// 9. self-test support: a synthetic engine, and the fake allocator pair
// ===========================================================================
// Everything below is inert in the game: it runs only from SelfTest /
// EngineSelfTest / StubExecSelfTest, which the self-test host calls. The fake engine
// is a host allocation that the module's own Eng() bias relocates to the analysed
// VAs, so the REAL guard chain, the REAL field walk, the REAL write and the REAL
// rollback are driven.
void* g_fake = 0;

unsigned FakeVa(unsigned va) { return (unsigned)(ULONG_PTR)g_fake + (va - kFakeAnchor); }
void FakeWrite32(unsigned va, unsigned v) { *(unsigned*)FakeVa(va) = v; }
void FakeWrite8(unsigned va, unsigned char v) { *(unsigned char*)FakeVa(va) = v; }
unsigned FakeRead32(unsigned va) { return *(unsigned*)FakeVa(va); }

// ---- the fake allocator pair (STLPort's own calling conventions) ------------
void* g_fakePool = 0;
unsigned g_fakeAllocCalls = 0, g_fakeAllocSize = 0, g_fakeAllocPtr = 0;
unsigned g_fakeAllocFailAtCall = 0u;
bool g_fakeAllocReenterCreation = false;
unsigned g_fakeAllocReenterOwner = 0u, g_fakeAllocReenterArbiter = 0u;
unsigned g_fakeDeallocCalls = 0, g_fakeDeallocSize = 0, g_fakeDeallocPtr = 0;
unsigned g_fakeAbiOk = 0;              // non-zero when a convention check failed

unsigned g_fakePinCalls = 0u;
DWORD g_fakePinFlags = 0u;
LPCSTR g_fakePinAddress = 0;
HMODULE g_fakePinReturned = 0;
bool g_fakePinResult = false;
bool g_fakePinArgsOk = false;

BOOL WINAPI FakeModuleHandleExPin(DWORD flags, LPCSTR address, HMODULE* out) {
    ++g_fakePinCalls;
    g_fakePinFlags = flags;
    g_fakePinAddress = address;
    g_fakePinArgsOk = out != 0 &&
        flags == (GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS) &&
        address == (LPCSTR)(ULONG_PTR)&g_modulePinned;
    if (out) *out = g_fakePinReturned;
    return g_fakePinResult ? TRUE : FALSE;
}

extern "C" void* __stdcall AvFakeAlloc(unsigned size) {
    ++g_fakeAllocCalls;
    g_fakeAllocSize = size;
    if (size != kAllocSize) g_fakeAbiOk = 1;
    if (g_fakeAllocReenterCreation) {
        g_fakeAllocReenterCreation = false;
        AvCreationHandler(g_fakeAllocReenterOwner, g_fakeAllocReenterArbiter);
    }
    if (g_fakeAllocFailAtCall != 0u && g_fakeAllocCalls == g_fakeAllocFailAtCall) return 0;
    if (!g_fakePool) g_fakePool = VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!g_fakePool) return 0;
    // hand out the SECOND 16-byte slot, so a stale first slot cannot pass by accident
    unsigned char* p = (unsigned char*)g_fakePool + kAllocSize * (g_fakeAllocCalls - 1u) + kAllocSize;
    g_fakeAllocPtr = (unsigned)(ULONG_PTR)p;
    return p;
}

extern "C" void __stdcall AvFakeDealloc(void* p, unsigned size) {
    ++g_fakeDeallocCalls;
    g_fakeDeallocPtr = (unsigned)(ULONG_PTR)p;
    g_fakeDeallocSize = size;
    if (size != kAllocSize) g_fakeAbiOk = 2;
    // Poison the freed slot, so a use-after-free shows up as a wrong uid rather than as
    // a silent pass.
    if (p) {
        ((volatile unsigned*)p)[0] = 0xDEADBEEFu;
        ((volatile unsigned*)p)[1] = 0xDEADBEEFu;
        ((volatile unsigned*)p)[2] = 0xDEADBEEFu;
        ((volatile unsigned*)p)[3] = 0xDEADBEEFu;
    }
}

// The self-test's own door into guard 6: it repoints the allocator pair (including
// the deliberately unresolved state) exactly as AvTestSetAllocator does for the
// host. Nothing in the game path calls this.
void SetAllocator(void* a, void* d) {
    g_allocFn = (AllocFn)a;
    g_deallocFn = (DeallocFn)d;
    g_allocForced = true;
}

void PrimeFakeEngine() {
    for (unsigned i = 0; i < kFakeSize; ++i) ((unsigned char*)g_fake)[i] = 0;
    // [0x01335030] holds a POINTER to the manager (the engine's own reading)
    FakeWrite32(kManagerGlobal, kFakeMgrVa);
    // the two allocator IMPORT SLOTS the engine itself calls: priming them is what
    // drives the module's production resolution path (slot first, name second)
    FakeWrite32(kAllocIatVa, (unsigned)(ULONG_PTR)&AvFakeAlloc);
    FakeWrite32(kDeallocIatVa, (unsigned)(ULONG_PTR)&AvFakeDealloc);
    // the EMBEDDED party service: its vptr is the dword AT manager+0x1AF8
    FakeWrite32(kFakePsVa, kPartyServiceVtable);
    FakeWrite32(kFakePsVa + kRosterCountOff, 1u);
    FakeWrite32(kFakePsVa + kRosterBeginOff, kFakeRosterArrayVa);
    // the roster array: element 0 POINTS AT the member record
    FakeWrite32(kFakeRosterArrayVa, kFakeRecVa);
    // the record's own uid pair
    FakeWrite32(kFakeRecVa + kRecUidLoOff, kFakeUidLo);
    FakeWrite32(kFakeRecVa + kRecUidHiOff, kFakeUidHi);
    // the arbiter block: vtable, mode 3, an EMPTY validated-uid vector
    FakeWrite32(kFakeArbiterVa, kArbiterVtable);
    FakeWrite32(kFakeArbiterVa + kArbiterModeOff, kModeLastStand);
    FakeWrite32(kFakeArbiterVa + kVecBeginOff, 0u);
    FakeWrite32(kFakeArbiterVa + kVecEndOff, 0u);
    FakeWrite32(kFakeArbiterVa + kVecCapOff, 0u);
    FakeWrite32(kFakeOwnerVa + kOwnerArbiterOff, kFakeArbiterVa);
    FakeWrite32(kFakeArbiterVa + kArbiterOwnerOff, kFakeOwnerVa);
    FakeWrite32(kFakeArbiterVa + kArbiterCallbackOff, kNativeArbiterCallback);
    // a second arbiter, for the "another arbiter" loss path
    FakeWrite32(kFakeArbiter2Va, kArbiterVtable);
    FakeWrite32(kFakeArbiter2Va + kArbiterModeOff, kModeLastStand);
    FakeWrite32(kFakeArbiter2Va + kArbiterOwnerOff, kFakeOwnerVa);
    FakeWrite32(kFakeArbiter2Va + kArbiterCallbackOff, kNativeArbiterCallback);
    FakeWrite32(kFakeArbiter3Va, kArbiterVtable);
    FakeWrite32(kFakeArbiter3Va + kArbiterModeOff, kModeLastStand);
    FakeWrite32(kFakeArbiter3Va + kArbiterOwnerOff, kFakeOwnerVa);
    FakeWrite32(kFakeArbiter3Va + kArbiterCallbackOff, kNativeArbiterCallback);
    // the production resolution path, NOT a forced pair: the fake import slots above
    // are what ResolveAllocators must read
    g_allocFn = 0;
    g_deallocFn = 0;
    g_allocForced = false;
    g_allocSrc = "unresolved";
    g_seenAllocIat = g_seenDeallocIat = 0;
}

void ResetModuleState() {
    g_phase = PHASE_COUNTING;
    g_entries = 0;
    g_counted = 0;
    g_lastCountLog = 0;
    g_placed = 0;
    g_skipped = 0;
    g_refused = 0;
    g_lost = 0;
    g_reverts = 0;
    g_replaced = 0;
    g_allocCalls = 0;
    g_deallocCalls = 0;
    g_dryRefusals = 0;
    g_candidatesRejected = 0;
    g_lastCandidateWant = 0;
    g_lastCandidateGot = 0;
    g_refuseReason = "none";
    g_skipReason = "none";
    g_arbiter = 0;
    g_ptr = 0;
    g_pairReady = false;
    g_pairEverPublished = false;
    g_placedGeneration = 0u;
    g_successorPtr = 0u;
    g_successorReady = false;
    g_retiredPtr = 0u;
    g_retiredArbiter = 0u;
    g_retiredGeneration = 0u;
    memset(g_creationRecords, 0, sizeof(g_creationRecords));
    g_creationCount = 0u;
    g_creationSerial = 0u;
    g_activeCreationSerial = 0u;
    g_activeCreationIndex = -1;
    g_activeOwner = 0u;
    g_unpublishedAttachPtr = 0u;
    g_firstCreatorThread = 0u;
    InterlockedExchange(&g_callbacksEnabled, 1);
    InterlockedExchange(&g_callbackBusy, 0);
    InterlockedExchange(&g_callbacksInFlight, 0);
    InterlockedExchange(&g_shutdownStarted, 0);
    g_uninstallComplete = false;
    g_uidLo = g_uidHi = 0;
    g_uid2Lo = g_uid2Hi = 0;
    g_placedTwoHumanGuest = false;
    g_tickTwoHumanGuestValid = false;
    g_tickTwoHumanGuestLo = 0u;
    g_tickTwoHumanGuestHi = 0u;
    g_lastLoggedReason = 0;
    g_engageCount = kEngageCount;
    g_fakeAllocCalls = g_fakeAllocSize = g_fakeAllocPtr = 0;
    g_fakeAllocFailAtCall = 0u;
    g_fakeAllocReenterCreation = false;
    g_fakeAllocReenterOwner = g_fakeAllocReenterArbiter = 0u;
    g_fakeDeallocCalls = g_fakeDeallocSize = g_fakeDeallocPtr = 0;
    g_fakeAbiOk = 0;
}

// The self-test's way to reach the engage path without spending kEngageCount calls on
// the counting phase in every case. The game never calls it; production uses
// kEngageCount.
void SetEngageCount(unsigned n) { g_engageCount = n ? n : kEngageCount; }

// Prepare the attach-time pair through the module's REAL path (the fake IAT slots),
// exactly as Install() does - but without touching the site, which does not exist in
// the test host.
bool PrepareForTest(const char** why) {
    unsigned m = 0;
    return PreparePair(why, &m);
}

bool FakeAlloc() {
    if (g_fake) return true;
    g_fake = VirtualAlloc(0, kFakeSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    return g_fake != 0;
}

void FakeFree() {
    if (g_fake) VirtualFree(g_fake, 0, MEM_RELEASE);
    g_fake = 0;
    if (g_fakePool) VirtualFree(g_fakePool, 0, MEM_RELEASE);
    g_fakePool = 0;
    g_bias = 0;
    g_allocFn = 0;
    g_deallocFn = 0;
    g_allocForced = false;
    g_allocSrc = "unresolved";
    g_seenAllocIat = g_seenDeallocIat = 0;
}

void SetDetail(unsigned* detail, unsigned code) { if (detail) *detail = code; }

void SetProductSessionTestState(unsigned phase, unsigned generation, unsigned freezeGeneration) {
    LssSessionStateV1* s = &g_lssProductSessionTestStateV1;
    memset(s, 0, sizeof(*s));
    s->abi_version = LSS_SESSION_STATE_ABI_V1;
    s->struct_size = sizeof(*s);
    s->phase = phase;
    s->start_kind = LSS_START_LOCAL;
    s->global_mode = LSS_MODE_AI;
    s->generation = generation;
    s->freeze_generation = freezeGeneration;
    s->validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
    s->slots[0].kind = LSS_SLOT_AI_RANDOM;
    s->slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
    s->slots[0].level = 10u;
    s->slots[1].kind = LSS_SLOT_EMPTY;
    s->slots[1].fields = LSS_SLOT_HAS_KIND;
    g_lssProductSessionTestQueryAnswersV1 = 1;
}

bool BeginProductGenerationTest(bool prepareSuccessor = true) {
    ResetModuleState();
    PrimeFakeEngine();
    const char* why = 0;
    unsigned seenModule = 0u;
    if (!PreparePair(&why, &seenModule, prepareSuccessor)) return false;
    SetEngageCount(1u);
    return true;
}

void FakeNativeCreate(unsigned arbiter) {
    FakeWrite32(kFakeOwnerVa + kOwnerArbiterOff, arbiter);
    FakeWrite32(arbiter, kArbiterVtable);
    FakeWrite32(arbiter + kArbiterModeOff, kModeLastStand);
    FakeWrite32(arbiter + kArbiterOwnerOff, kFakeOwnerVa);
    FakeWrite32(arbiter + kArbiterCallbackOff, kNativeArbiterCallback);
    FakeWrite32(arbiter + kVecBeginOff, 0u);
    FakeWrite32(arbiter + kVecEndOff, 0u);
    FakeWrite32(arbiter + kVecCapOff, 0u);
    AvCreationHandler(kFakeOwnerVa, arbiter);
}

// Carries the resolved absolute path out to the caller's buffer (the host prints it, so a
// future operator can compare it with the README without reading any code). Purely
// diagnostic: it is never asserted on, and a NULL or empty buffer costs nothing.
void CarryDetail(unsigned* detail, char* text, unsigned cap, const char* src) {
    (void)detail;
    if (!text || cap == 0u) return;
    text[0] = '\0';
    if (!src) return;
    unsigned i = 0;
    for (; src[i] && i + 1u < cap; ++i) text[i] = src[i];
    text[i] = '\0';
}

// The arbiter block's whole 0x100 bytes, so "exactly the three dwords / 8 bytes" can
// be asserted as a byte-for-byte difference rather than only as a list of expected
// values: no byte outside [lo, hi) may differ.
void Snapshot(unsigned va, unsigned char* buf, unsigned len) {
    for (unsigned i = 0; i < len; ++i) {
        unsigned char b = 0;
        if (!ReadU8(va + i, &b)) b = 0xAA;
        buf[i] = b;
    }
}

unsigned DiffOutside(const unsigned char* a, const unsigned char* b, unsigned len,
                     unsigned lo, unsigned hi) {
    unsigned outside = 0;
    for (unsigned i = 0; i < len; ++i) {
        if (a[i] != b[i] && (i < lo || i >= hi)) ++outside;
    }
    return outside;
}

unsigned DiffCount(const unsigned char* a, const unsigned char* b, unsigned len) {
    unsigned n = 0;
    for (unsigned i = 0; i < len; ++i) if (a[i] != b[i]) ++n;
    return n;
}

unsigned RunCreationReserveCases() {
    const unsigned savedProductRequired = g_productSessionRequired;
    const bool savedProductOverride = g_productSessionTestOverride;
    const unsigned savedProductHeld = g_productSessionHeld;
    const LssSessionStateV1 savedProductState = g_lssProductSessionTestStateV1;
    const int savedProductAnswers = g_lssProductSessionTestQueryAnswersV1;
    const HMODULE savedModuleInstance = g_moduleInstance;
    const HMODULE savedPinnedModule = g_pinnedModule;
    const bool savedModulePinned = g_modulePinned;
    const GetModuleHandleExAProc savedModulePinApi = g_modulePinApi;
    const int savedBias = g_bias;
    unsigned fail = 0u;
    const unsigned blockLen = 0x100u;
    unsigned char firstHeader[0x100], firstHeaderAfter[0x100];
    if (!g_fake && !FakeAlloc()) return 369u;
    g_bias = (int)((unsigned)(ULONG_PTR)g_fake - kFakeAnchor);
    g_modulePinApi = &FakeModuleHandleExPin;
    g_fakePinReturned = g_moduleInstance;
    g_fakePinResult = true;
    g_fakePinCalls = 0u;
    g_fakePinArgsOk = false;

    // Production-style creator registry: one attach fallback, no attach successor.
    g_productSessionRequired = 1u;
    g_productSessionTestOverride = true;
    if (!BeginProductGenerationTest(false) || g_successorPtr != 0u || g_successorReady) {
        fail = 370u;
    } else {
        g_modulePinned = false;
        g_pinnedModule = 0;
        g_fakePinReturned = g_moduleInstance;
        g_fakePinResult = true;
        g_fakePinCalls = 0u;
        SetProductSessionTestState(LSS_SESSION_FROZEN, 3u, 3u);
        g_fakeAllocReenterCreation = true;
        g_fakeAllocReenterOwner = kFakeOwnerVa;
        g_fakeAllocReenterArbiter = kFakeArbiterVa;
        const unsigned callsBeforeFirstCreate = g_fakeAllocCalls;
        FakeNativeCreate(kFakeArbiterVa);
        const int firstIndex = LatestCreationRecord(kFakeArbiterVa);
        const unsigned firstReserve = firstIndex >= 0 ? g_creationRecords[firstIndex].pair : 0u;
        const unsigned firstGenerationAtCreate = firstIndex >= 0 ?
            g_creationRecords[firstIndex].generation : 0xFFFFFFFFu;
        const unsigned firstAllocCalls = g_fakeAllocCalls;
        if (firstIndex < 0 || g_creationCount != 1u || firstReserve == 0u ||
            firstGenerationAtCreate != 0u || g_creationSerial != 1u ||
            g_firstCreatorThread != GetCurrentThreadId() ||
            g_creationRecords[firstIndex].creatorThread != GetCurrentThreadId() ||
            g_creationRecords[firstIndex].state != CREATION_RESERVED ||
            firstAllocCalls != callsBeforeFirstCreate + 1u ||
            g_fakeAllocCalls != firstAllocCalls || g_fakeDeallocCalls != 0u) {
            fail = 371u;
        } else {
            const unsigned attachFallback = g_ptr;
            AvTickHandler(kFakeArbiterVa);
            Snapshot(kFakeArbiterVa, firstHeader, blockLen);
            if (g_creationRecords[firstIndex].state != CREATION_PUBLISHED ||
                g_creationRecords[firstIndex].generation != 3u || g_ptr != firstReserve ||
                g_placedGeneration != 3u || g_phase != PHASE_PLACED ||
                g_fakeAllocCalls != firstAllocCalls || g_fakeDeallocCalls != 0u ||
                g_unpublishedAttachPtr != attachFallback || attachFallback == 0u ||
                FakeRead32(kFakeArbiterVa + kVecBeginOff) != firstReserve ||
                FakeRead32(kFakeArbiterVa + kVecEndOff) != firstReserve + kAllocSize ||
                FakeRead32(kFakeArbiterVa + kVecCapOff) != firstReserve + kAllocSize)
                fail = 372u;

            if (fail == 0u) {
                const unsigned firstLo = *(const unsigned*)firstReserve;
                const unsigned firstHi = *(const unsigned*)(firstReserve + 4u);
                SetProductSessionTestState(LSS_SESSION_EDITABLE, 4u, 4u);
                FakeNativeCreate(kFakeArbiter2Va);
                const int secondIndex = LatestCreationRecord(kFakeArbiter2Va);
                const unsigned secondReserve = secondIndex >= 0 ?
                    g_creationRecords[secondIndex].pair : 0u;
                const unsigned secondGenerationAtCreate = secondIndex >= 0 ?
                    g_creationRecords[secondIndex].generation : 0xFFFFFFFFu;
                const unsigned allocBeforeTick = g_fakeAllocCalls;
                Snapshot(kFakeArbiterVa, firstHeader, blockLen);
                SetProductSessionTestState(LSS_SESSION_FROZEN, 6u, 6u);
                AvTickHandler(kFakeArbiter2Va);
                Snapshot(kFakeArbiterVa, firstHeaderAfter, blockLen);
                if (secondIndex <= firstIndex || secondReserve == 0u ||
                    secondGenerationAtCreate != 0u ||
                    g_creationRecords[firstIndex].state != CREATION_RETIRED ||
                    g_creationRecords[secondIndex].state != CREATION_PUBLISHED ||
                    g_creationRecords[secondIndex].generation != 6u ||
                    g_ptr != secondReserve || g_placedGeneration != 6u ||
                    g_phase != PHASE_PLACED || g_retiredPtr != firstReserve ||
                    DiffCount(firstHeader, firstHeaderAfter, blockLen) != 0u ||
                    *(const unsigned*)firstReserve != firstLo ||
                    *(const unsigned*)(firstReserve + 4u) != firstHi ||
                    g_fakeAllocCalls != allocBeforeTick || g_fakeDeallocCalls != 0u)
                    fail = 373u;

                // A delayed callback from the replaced object is held before old memory access.
                if (fail == 0u) {
                    Snapshot(kFakeArbiterVa, firstHeader, blockLen);
                    const unsigned oldLo = *(const unsigned*)firstReserve;
                    const unsigned oldHi = *(const unsigned*)(firstReserve + 4u);
                    const unsigned oldAllocCalls = g_fakeAllocCalls;
                    AvTickHandler(kFakeArbiterVa);
                    Snapshot(kFakeArbiterVa, firstHeaderAfter, blockLen);
                    if (g_phase != PHASE_PLACED || g_ptr != secondReserve ||
                        *(const unsigned*)firstReserve != oldLo ||
                        *(const unsigned*)(firstReserve + 4u) != oldHi ||
                        DiffCount(firstHeader, firstHeaderAfter, blockLen) != 0u ||
                        g_fakeAllocCalls != oldAllocCalls || g_fakeDeallocCalls != 0u)
                        fail = 374u;
                }

                // Reconstruct the active owner at the same address with an empty header.
                if (fail == 0u) {
                    ((volatile unsigned*)secondReserve)[0] = 0xD1D1D1D1u;
                    ((volatile unsigned*)secondReserve)[1] = 0xE2E2E2E2u;
                    SetProductSessionTestState(LSS_SESSION_EDITABLE, 8u, 8u);
                    FakeNativeCreate(kFakeArbiter2Va);
                    const int thirdIndex = LatestCreationRecord(kFakeArbiter2Va);
                    const unsigned thirdReserve = thirdIndex >= 0 ?
                        g_creationRecords[thirdIndex].pair : 0u;
                    const unsigned thirdGenerationAtCreate = thirdIndex >= 0 ?
                        g_creationRecords[thirdIndex].generation : 0xFFFFFFFFu;
                    const unsigned allocBeforeTick = g_fakeAllocCalls;
                    SetProductSessionTestState(LSS_SESSION_FROZEN, 9u, 9u);
                    AvTickHandler(kFakeArbiter2Va);
                    if (thirdIndex <= secondIndex || thirdReserve == 0u ||
                        thirdGenerationAtCreate != 0u ||
                        g_creationRecords[thirdIndex].state != CREATION_PUBLISHED ||
                        g_creationRecords[thirdIndex].generation != 9u ||
                        g_creationRecords[secondIndex].state != CREATION_RETIRED ||
                        g_ptr != thirdReserve || g_placedGeneration != 9u ||
                        g_phase != PHASE_PLACED ||
                        *(const unsigned*)firstReserve != firstLo ||
                        *(const unsigned*)(firstReserve + 4u) != firstHi ||
                        ((const unsigned*)secondReserve)[0] != 0xD1D1D1D1u ||
                        ((const unsigned*)secondReserve)[1] != 0xE2E2E2E2u ||
                        g_fakeAllocCalls != allocBeforeTick || g_fakeDeallocCalls != 0u)
                        fail = 375u;

                    // The native clear shape keeps begin/capacity; same-owner repair writes only end.
                    if (fail == 0u) {
                        SetProductSessionTestState(LSS_SESSION_EDITABLE, 10u, 10u);
                        AvTickHandler(kFakeArbiter2Va);
                        FakeWrite32(kFakeArbiter2Va + kVecEndOff, thirdReserve);
                        const unsigned allocBeforeRepair = g_fakeAllocCalls;
                        SetProductSessionTestState(LSS_SESSION_FROZEN, 10u, 10u);
                        AvTickHandler(kFakeArbiter2Va);
                        if (g_phase != PHASE_PLACED || g_placedGeneration != 10u ||
                            g_replaced != 1u ||
                            FakeRead32(kFakeArbiter2Va + kVecBeginOff) != thirdReserve ||
                            FakeRead32(kFakeArbiter2Va + kVecEndOff) != thirdReserve + kAllocSize ||
                            FakeRead32(kFakeArbiter2Va + kVecCapOff) != thirdReserve + kAllocSize ||
                            *(const unsigned*)firstReserve != firstLo ||
                            *(const unsigned*)(firstReserve + 4u) != firstHi ||
                            ((const unsigned*)secondReserve)[0] != 0xD1D1D1D1u ||
                            ((const unsigned*)secondReserve)[1] != 0xE2E2E2E2u ||
                            g_fakeAllocCalls != allocBeforeRepair || g_fakeDeallocCalls != 0u)
                            fail = 376u;
                    }
                }
            }
        }
    }

    // The allocator failure consumes metadata but never publishes, reuses, or frees a pair.
    if (fail == 0u) {
        if (!BeginProductGenerationTest(false)) fail = 380u;
        else {
            g_fakeAllocFailAtCall = 2u; // attach fallback succeeds; creator reserve fails
            SetProductSessionTestState(LSS_SESSION_EDITABLE, 3u, 3u);
            unsigned char beforeCreate[0x100], afterCreate[0x100];
            Snapshot(kFakeArbiterVa, beforeCreate, blockLen);
            FakeNativeCreate(kFakeArbiterVa);
            const unsigned allocCallsAtRefusal = g_fakeAllocCalls;
            if (g_creationCount != 1u || g_creationRecords[0].state != CREATION_FAILED ||
                g_creationRecords[0].generation != 0u || g_creationRecords[0].pair != 0u)
                fail = 381u;
            SetProductSessionTestState(LSS_SESSION_FROZEN, 3u, 3u);
            AvTickHandler(kFakeArbiterVa);
            Snapshot(kFakeArbiterVa, afterCreate, blockLen);
            if (fail == 0u && (g_phase != PHASE_FAILED || g_placedGeneration != 0u ||
                DiffCount(beforeCreate, afterCreate, blockLen) != 0u ||
                g_fakeAllocCalls != allocCallsAtRefusal || g_fakeDeallocCalls != 0u))
                fail = 382u;
        }
    }

    g_productSessionRequired = savedProductRequired;
    g_productSessionTestOverride = savedProductOverride;
    g_productSessionHeld = savedProductHeld;
    g_lssProductSessionTestStateV1 = savedProductState;
    g_lssProductSessionTestQueryAnswersV1 = savedProductAnswers;
    g_moduleInstance = savedModuleInstance;
    g_pinnedModule = savedPinnedModule;
    g_modulePinned = savedModulePinned;
    g_modulePinApi = savedModulePinApi;
    g_bias = savedBias;
    return fail;
}

// Drive the handler `n` times, which is what a real tick stream does. Used by the
// counting-phase cases.
void TickN(unsigned arbiter, unsigned n) {
    for (unsigned i = 0; i < n; ++i) AvTickHandler(arbiter);
}

// ===========================================================================
// 10. the self-tests
// ===========================================================================
// (1) the pure checks: pinned constants, the stub's 25-byte skeleton, its rel32
//     field (including the wrapped-address case), its exact ESP/flag model, and the
//     attach-time/staged-timeline constants.
// Appended to the SelfTest detail string so the checksum line the host prints - and the
// build asserts - also carries the delay state. That is the default-off proof: with no
// configuration the three numbers are 0/0/unset, and the delayed branch is unreachable.
void AppendDelayState(char* out, unsigned cap) {
    char tail[128];
    wsprintfA(tail, ";delay ms=%u set=%d src=%s", g_engageDelayMs,
              g_engageDelaySet ? 1 : 0, g_engageDelaySrc);
    unsigned n = (unsigned)lstrlenA(out);
    for (unsigned i = 0; tail[i] && n + 1u < cap; ++i) out[n++] = tail[i];
    if (n < cap) out[n] = '\0';
}

int SelfTest(char* detail, unsigned cap) {
    unsigned n = 0;
    detail[0] = '\0';
    const char* msg = 0;

    if (kSiteVa != 0x00449544u) msg = "site_va_wrong;";
    else if (kSiteSteal != 5u) msg = "site_steal_wrong;";
    else if (kSiteBytes[0] != 0xB8 || kSiteBytes[1] != 0xCF || kSiteBytes[2] != 0x73 ||
             kSiteBytes[3] != 0xEF || kSiteBytes[4] != 0x00) msg = "site_bytes_wrong;";
    else if (kRtcValue != 0x00EF73CFu) msg = "rtc_value_wrong;";
    else if (kResumeVa != kResumeVaExpected) msg = "resume_not_site_plus_steal;";
    else if (kResumeVa != 0x00449549u) msg = "resume_wrong;";
    else if (kSehPrologVa != 0x00DAAED4u) msg = "seh_prolog_wrong;";
    else if (kResumeBytes[0] != 0xE8) msg = "resume_bytes_wrong;";
    else if (kSizeOfImage != 0x01375000u) msg = "sizeofimage_wrong;";
    else if (kTimeDateStamp != 0x57080767u) msg = "timestamp_wrong;";
    else if (kImageBase != 0x00400000u) msg = "imagebase_wrong;";
    else if (kMachine != 0x014Cu) msg = "machine_wrong;";
    else if (kArbiterVtable != 0x0108F878u) msg = "arbiter_vtable_pin_wrong;";
    else if (kArbiterModeOff != 0x54u || kModeLastStand != 3u) msg = "mode_pin_wrong;";
    else if (kVecBeginOff != 0x5Cu || kVecEndOff != 0x60u || kVecCapOff != 0x64u)
        msg = "vector_offsets_wrong;";
    else if (kVecElemSize != 8u || kVecElemCount != 2u) msg = "vector_element_wrong;";
    else if (kManagerGlobal != 0x01335030u) msg = "manager_global_wrong;";
    else if (kPartyServiceOff != 0x1AF8u) msg = "party_service_offset_wrong;";
    else if (kPartyServiceVtable != 0x010AB324u) msg = "party_service_vtable_wrong;";
    else if (kRosterBeginOff != 0x40u || kRosterCountOff != 0x48u) msg = "roster_header_wrong;";
    else if (kRosterStride != 8u) msg = "roster_stride_wrong;";
    else if (kRecUidLoOff != 0x130u || kRecUidHiOff != 0x134u) msg = "record_uid_offsets_wrong;";
    else if (kUnset != 0xFFFFFFFFu) msg = "unset_wrong;";
    else if (kAllocSize != 16u) msg = "alloc_size_wrong;";
    else if (lstrcmpiA(kStlPortName, "STLPort.dll") != 0) msg = "stlport_name_wrong;";
    else if (lstrcmpiA(kAllocExport, "?allocate@__new_alloc@_STL@@SGPAXI@Z") != 0)
        msg = "alloc_export_wrong;";
    else if (lstrcmpiA(kDeallocExport, "?deallocate@__new_alloc@_STL@@SGXPAXI@Z") != 0)
        msg = "dealloc_export_wrong;";
    else if (kStubLength != 25u) msg = "stub_length_wrong;";
    else if (kStubOffArg != 2u || kStubOffHandler != 3u || kStubOffCall != 8u ||
             kStubOffAddEsp != 10u || kStubOffPopad != 13u || kStubOffPopfd != 14u ||
             kStubOffReplay != 15u || kStubOffJmp != 20u || kStubOffJmpField != 21u)
        msg = "stub_offsets_wrong;";
    else if (kStubArgBytes != 4u) msg = "stub_arg_bytes_wrong;";
    // the stub's own window: one constant for the walk AND the acceptance rule (section
    // 8.1), strictly inside the +-2 GB rel32 window, and a lowest base that is one granule
    // so a request of 0 (which means "anywhere" to VirtualAlloc) cannot be generated.
    else if (kStubSearchSpan != 0x70000000u || kStubSearchSpan >= 0x7FFFFFFFu)
        msg = "stub_window_wrong;";
    else if (kStubLowestBase != 0x00010000u) msg = "stub_lowest_base_wrong;";
    // the staged timeline: a counting phase long enough to prove the entry mechanics
    // (about three seconds at the observed ~169 A-calls/second) and short enough for
    // one session, and a heartbeat that cannot be missed in a short run.
    else if (kEngageCount < 256u || kEngageCount > 4096u) msg = "engage_count_out_of_range;";
    else if (kCountHeartbeat < 16u || kCountHeartbeat > kEngageCount) msg = "heartbeat_wrong;";
    else if (kPlacedStatusEvery < 1000u) msg = "status_interval_wrong;";

    // (2) the emitted stub, its rel32 field, and its stack/ESP model.
    if (!msg) {
        unsigned char code[64];
        const unsigned stubVa = 0x10000000u;
        const unsigned len = BuildStub(code, stubVa);
        if (len != kStubLength) msg = "stub_length_wrong;";
        else if (code[0] != 0x9C || code[1] != 0x60 || code[2] != 0x51) msg = "stub_prologue_wrong;";
        else if (code[3] != 0xB8 || code[8] != 0xFF || code[9] != 0xD0) msg = "stub_call_wrong;";
        else if (code[10] != 0x83 || code[11] != 0xC4 || code[12] != 0x04) msg = "stub_addexp_wrong;";
        else if (code[13] != 0x61 || code[14] != 0x9D) msg = "stub_restore_wrong;";
        else if (code[15] != 0xB8 || code[16] != 0xCF || code[17] != 0x73 ||
                 code[18] != 0xEF || code[19] != 0x00) msg = "stub_replay_wrong;";
        else if (code[20] != 0xE9) msg = "stub_jmp_wrong;";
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
            const char* m = sd[0] ? sd : "stub_model_failed;";
            for (unsigned i = 0; m[i] && n + 1 < cap; ++i) detail[n++] = m[i];
            detail[n] = '\0';
            return 0;
        }
    }

    // (3) the phase names the log prints, including the counting phase.
    if (!msg) {
        if (lstrcmpiA(PhaseName(PHASE_COUNTING), "COUNTING") != 0) msg = "phase_name_counting;";
        else if (lstrcmpiA(PhaseName(PHASE_ARMED), "ARMED") != 0) msg = "phase_name_armed;";
        else if (lstrcmpiA(PhaseName(PHASE_PLACED), "PLACED") != 0) msg = "phase_name_placed;";
        else if (lstrcmpiA(PhaseName(PHASE_FAILED), "FAILED") != 0) msg = "phase_name_failed;";
    }
    // (4) the writer counts: the placement writes three dwords and the rollback
    //     repairs the same three - nothing else in this module writes engine state.
    if (!msg) {
        if (kVecFieldSize != 4u) msg = "vec_field_size_wrong;";
        else if (kVecElemSize * kVecElemCount != 16u) msg = "vector_bytes_wrong;";
    }
    // (5) THE STUB PAGE CHECK: an occupied page and a merely reserved one are refused,
    //     and a range that does not fit inside one free region is refused too. The free
    //     case is taken from VirtualQuery itself, so the assertion is "agrees with the
    //     kernel", not "guesses where an unmapped page is"; the region walk makes the
    //     test independent of how the kernel rounds a committed allocation.
    if (!msg) {
        void* probe = VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        void* resv = VirtualAlloc(0, 0x1000, MEM_RESERVE, PAGE_NOACCESS);
        if (!probe || !resv) msg = "page_probe_alloc_failed;";
        else {
            const unsigned pva = (unsigned)(ULONG_PTR)probe;
            const unsigned rva = (unsigned)(ULONG_PTR)resv;
            if (StubPageFree(pva, 0x100)) msg = "page_check_accepts_committed;";
            else if (StubPageFree(rva, 0x100)) msg = "page_check_accepts_reserved;";
            else if (StubPageFree(pva + 1u, 0x100)) msg = "page_check_accepts_occupied_odd;";
            else {
                // Walk outwards for the nearest MEM_FREE region and agree with the kernel
                // about it: its first page IS free, and a range that runs past its end is
                // NOT. The walk is bounded and step-by-step (a big stride can jump over a
                // small free region), so it does not depend on where the loader left holes.
                MEMORY_BASIC_INFORMATION mbi;
                int found = 0;
                for (int i = 1; i <= 4096 && !found; ++i) {
                    for (int dir = 0; dir < 2 && !found; ++dir) {
                        const unsigned cand = dir ? (pva + i * 0x1000u) : (pva - i * 0x1000u);
                        if (VirtualQuery((const void*)cand, &mbi, sizeof(mbi)) == 0) continue;
                        if (mbi.State != MEM_FREE || mbi.RegionSize < 0x1000u) continue;
                        const unsigned fbase = (unsigned)(ULONG_PTR)mbi.BaseAddress;
                        if (!StubPageFree(fbase, 0x100)) msg = "page_check_rejects_free;";
                        else if (StubPageFree(fbase + (unsigned)mbi.RegionSize - 0x100u, 0x1000))
                            msg = "page_check_ignores_region_end;";
                        found = 1;
                    }
                }
                if (!found && !msg) msg = "page_check_no_free_region;";
            }
            VirtualFree(probe, 0, MEM_RELEASE);
            VirtualFree(resv, 0, MEM_RELEASE);
        }
    }

    // (6) Check candidate alignment, nonzero bounds and returned-page acceptance,
    // including a different reachable owned base and named refusal directions.
    if (!msg) {
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        unsigned gran = si.dwAllocationGranularity;
        if (gran == 0u || (gran & (gran - 1u)) != 0u) gran = 0x10000u;
        unsigned cands = 0, skipped = 0;
        for (unsigned delta = gran; delta <= kStubSearchSpan && !msg; delta += gran) {
            for (unsigned side = 0; side < 2u; ++side) {
                const unsigned c = StubCandidate(kSiteVa, delta, gran, side);
                if (c == 0u) { ++skipped; continue; }          // no request at all: never 0
                ++cands;
                if (c < kStubLowestBase) { msg = "candidate_below_lowest_base;"; break; }
                if ((c & (gran - 1u)) != 0u) { msg = "candidate_not_granule_aligned;"; break; }
                if (!StubInRel32Range(c)) { msg = "candidate_outside_the_window;"; break; }
            }
        }
        if (!msg && (cands == 0u || skipped == 0u)) msg = "candidate_walk_shape_wrong;";
        // Rounding the site down to its granule puts target-delta in the first
        // granule, which the granularity mask converts to requested base zero.
        if (!msg) {
            const unsigned zeroDelta = kSiteVa & ~(gran - 1u);
            if ((kSiteVa - zeroDelta) >= gran) msg = "zero_delta_premise_wrong;";
            else if (StubCandidate(kSiteVa, zeroDelta, gran, 1u) != 0u)
                msg = "candidate_walk_still_asks_for_base_zero;";
            // ... while the UP side of that same step is untouched (the walk did not lose
            // a leg: it lost a request that could only ever be refused)
            else if (StubCandidate(kSiteVa, zeroDelta, gran, 0u) == 0u)
                msg = "candidate_walk_lost_the_up_side;";
            // ... and the base the LIVE session actually installed on is still generated by
            // the fixed walk and still accepted: `target - 0x00770000` wraps to 0xFFCD9544
            // and the granule mask makes it 0xFFCD0000 (pid 27588's own `stub=` value).
            else if (StubCandidate(kSiteVa, 0x00770000u, gran, 1u) != 0xFFCD0000u)
                msg = "candidate_walk_lost_the_live_success;";
            else if (!StubInRel32Range(0xFFCD0000u)) msg = "live_success_not_reachable;";
        }
        // (c) the three decisions, by name
        if (!msg) {
            const char* why = 0;
            if (JudgeStubBase(0u, 0u, 0x100u, &why)) msg = "accepts_a_null_base;";
            else if (!why || lstrcmpiA(why, kStubRejectNull) != 0) msg = "null_base_reason_wrong;";
            else if (!StubInRel32Range(0x24DD0000u)) msg = "live_got_not_reachable;";
            else if (JudgeStubBase(0x85000000u, 0x85000000u, 0x100u, &why))
                msg = "accepts_an_out_of_window_base;";
            else if (!why || lstrcmpiA(why, kStubRejectRange) != 0) msg = "range_reason_wrong;";
            // ... and a base outside the window in the OTHER direction is refused too
            else if (StubInRel32Range(kSiteVa + kStubSearchSpan + 0x10000u))
                msg = "up_side_window_not_checked;";
        }
    }

    // Exercise log path acceptance inside the module directory and refusal for
    // other Steam paths without creating or arming either path.
    if (!msg) {
        const char* self = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Dawn of War II - "
                           "Retribution\\LSS\\dow2-last-stand\\modules";
        char cand[MAX_PATH];
        wsprintfA(cand, "%s\\player_validation_logs\\player_validation-1.log", self);
        unsigned refused = 9u, steam = 9u;
        const char* reason = "seed";
        if (!SteamPath(cand)) msg = "log_self_dir_not_steam_shaped;";
        else if (!LogOpenCandidateIn(self, cand, false, &refused, &steam, &reason))
            msg = "log_self_dir_refused;";
        else if (refused != 0u || steam != 1u || lstrcmpA(reason, "dll_dir_steam_allowed") != 0)
            msg = "log_self_dir_reason_wrong;";
        else {
            const char* other = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Dawn of War II - "
                                "Retribution\\artifacts\\game_state\\vanilla\\player_validation_logs\\player_validation-1.log";
            refused = 0u; steam = 0u; reason = "seed";
            if (LogOpenCandidateIn(self, other, false, &refused, &steam, &reason))
                msg = "log_other_steam_path_accepted;";
            else if (refused != 1u || steam != 1u || lstrcmpA(reason, "refused_steam") != 0)
                msg = "log_other_steam_path_reason_wrong;";
            else if (UnderDirOf(self, "c:\\program files (x86)\\steam\\steamapps\\common\\dawn of "
                                      "war ii - retribution\\lss\\dow2-last-stand\\modules2\\x.log"))
                msg = "log_prefix_not_whole_component;";
        }
    }

    if (!msg) {
        const char* m = "selftest_ok";
        for (unsigned i = 0; m[i] && n + 1 < cap; ++i) detail[n++] = m[i];
        detail[n] = '\0';
        // Include delay state in the result; an unset delay defaults to zero.
        AppendDelayState(detail, cap);
        return 1;
    }
    for (unsigned i = 0; msg[i] && n + 1 < cap; ++i) detail[n++] = msg[i];
    detail[n] = '\0';
    return 0;
}

// (2) the synthetic-engine check: the REAL handler, the REAL guard chain, the REAL
//     field walk, the REAL write and the REAL rollback, driven by name - and the
//     staged timeline itself (counting writes nothing, ARMED engages exactly once).
int EngineSelfTest(unsigned* detail) {
    SetDetail(detail, 0);
    bool pairProtectRestoreFailed = false;
    const HMODULE savedModuleInstance = g_moduleInstance;
    const HMODULE savedPinnedModule = g_pinnedModule;
    const bool savedModulePinned = g_modulePinned;
    const GetModuleHandleExAProc savedModulePinApi = g_modulePinApi;
    const unsigned savedProductRequired = g_productSessionRequired;
    const bool savedProductOverride = g_productSessionTestOverride;
    const unsigned savedProductHeld = g_productSessionHeld;
    const LssSessionStateV1 savedProductState = g_lssProductSessionTestStateV1;
    const int savedProductAnswers = g_lssProductSessionTestQueryAnswersV1;
    if (!FakeAlloc()) { SetDetail(detail, 1); return 0; }
    g_bias = (int)((unsigned)(ULONG_PTR)g_fake - kFakeAnchor);
    // NOTE: no SetAllocator() here. PrimeFakeEngine primes the two fake IMPORT SLOTS
    // and leaves g_allocForced false, so every case below drives the module's real
    // resolution path - read the engine's own IAT slot first, fall back to the STLPort
    // export name - and only the allocator cases override it on purpose.
    ResetModuleState();
    PrimeFakeEngine();
    g_moduleInstance = (HMODULE)(ULONG_PTR)0x12345000u;
    g_pinnedModule = 0;
    g_modulePinned = false;
    g_modulePinApi = &FakeModuleHandleExPin;
    g_fakePinReturned = g_moduleInstance;
    g_fakePinResult = true;
    g_fakePinCalls = 0u;
    g_fakePinArgsOk = false;
    // the attach-time allocation, exactly as Install() makes it (the pair then exists
    // for the whole case below, because the hook path must never allocate)
    {
        const char* awhy = 0;
        if (!PrepareForTest(&awhy)) {
            SetDetail(detail, 2);
            FakeFree();
            g_moduleInstance = savedModuleInstance;
            g_pinnedModule = savedPinnedModule;
            g_modulePinned = savedModulePinned;
            g_modulePinApi = savedModulePinApi;
            return 0;
        }
    }
    // one engage pass per case: the counting phase is exercised in its own cases
    SetEngageCount(1u);

    // ==== THE DRY BUILD =====================================================
    // AV_DRY=1 is the artefact that must prove the ENTRY MECHANICS in a live session
    // and touch nothing else, so its whole check is "it counts and never engages".
    // It runs here, before any case prepares a pair: a dry build allocates NOTHING.
    if (kDryMode) {
        void* reserved = VirtualAlloc(0, 0x1000, MEM_RESERVE, PAGE_NOACCESS);
        unsigned fail = 0;
        unsigned char before[0x100], after[0x100];
        const unsigned blockLen = sizeof(before);
        ResetModuleState();
        PrimeFakeEngine();
        SetEngageCount(1u);                          // even at once-past-the-threshold
        Snapshot(kFakeArbiterVa, before, blockLen);
        TickN(kFakeArbiterVa, 4u);
        AvTickHandler(0xDEADBEEFu);                  // still no engine read, ever
        Snapshot(kFakeArbiterVa, after, blockLen);
        if (g_phase != PHASE_COUNTING) fail = 70;
        else if (g_counted != 5u || g_entries != 5u) fail = 71;
        else if (g_placed != 0 || g_refused != 0 || g_skipped != 0) fail = 72;
        else if (g_ptr != 0u || g_pairReady) fail = 73;          // nothing was allocated
        else if (g_fakeAllocCalls != 0u) fail = 74;
        else if (DiffCount(before, after, blockLen) != 0u) fail = 75;
        else if (g_uidLo != 0u || g_uidHi != 0u) fail = 76;      // no uid was read
        else if (g_dryRefusals != 1u) fail = 77;                 // ... and it said so once
        else if (lstrcmpiA(g_refuseReason, "dry_run_never_engages") != 0) fail = 78;
        if (reserved) VirtualFree(reserved, 0, MEM_RELEASE);
        Uninstall();
        ResetModuleState();
        FakeFree();
        g_moduleInstance = savedModuleInstance;
        g_pinnedModule = savedPinnedModule;
        g_modulePinned = savedModulePinned;
        g_modulePinApi = savedModulePinApi;
        SetDetail(detail, fail);
        if (fail) Log("ENGINESELFTEST detail=%u (DRY build: 70..78 the counting-only timeline must "
                      "never engage, never read the engine and never allocate)", fail);
        else Log("ENGINESELFTEST ok (DRY build): five executions - four ticks and one with a wild "
                 "arbiter - stay in COUNTING, allocate nothing, read nothing, write nothing, and "
                 "refuse to engage by name (dry_run_never_engages)");
        return fail ? 0 : 1;
    }

    // The original synthetic cases exercise the product-gate-off lab path. Later
    // cases below turn the required gate on explicitly and drive its fake provider.
    g_productSessionRequired = 0u;
    g_productSessionTestOverride = false;

    // A page that is RESERVED but not committed: an address the module's page guard
    // must refuse, and one nothing in this process can turn into a readable arbiter
    // by accident (a plain "unmapped" address could be mapped by the next
    // VirtualAlloc, which would make case 2 depend on allocation luck).
    void* reserved = VirtualAlloc(0, 0x1000, MEM_RESERVE, PAGE_NOACCESS);
    const unsigned unmappedVa = reserved ? (unsigned)(ULONG_PTR)reserved : 0x7FFE0000u;

    unsigned fail = 0;
    unsigned char before[0x100], after[0x100];
    const unsigned blockLen = sizeof(before);
    const unsigned fieldsLo = kVecBeginOff;
    const unsigned fieldsHi = kVecCapOff + kVecFieldSize;    // 0x5C .. 0x68

    // ---- 0. THE COUNTING PHASE: 5 executions that read and write NOTHING -------
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        {
            const char* awhy = 0;
            if (!PrepareForTest(&awhy)) fail = 90;
        }
        SetEngageCount(100u);                            // still counting for all 4
        Snapshot(kFakeArbiterVa, before, blockLen);
        const unsigned allocs = g_fakeAllocCalls;
        TickN(kFakeArbiterVa, 3u);                       // still counting (3 < 100)
        Snapshot(kFakeArbiterVa, after, blockLen);
        if (fail == 0) {
            if (g_phase != PHASE_COUNTING) fail = 91;
            else if (g_counted != 3u || g_entries != 3u) fail = 92;
            else if (g_ptr == 0u || !g_pairReady) fail = 93;     // allocated at ATTACH time
            else if (g_fakeAllocCalls != allocs) fail = 94;      // ... and never in the hook
            else if (DiffCount(before, after, blockLen) != 0u) fail = 95;   // nothing written
            else if (g_placed != 0 || g_refused != 0 || g_skipped != 0) fail = 96;
            else if (g_uidLo != 0u || g_uidHi != 0u) fail = 97;  // no uid read at all yet
        }
        // ... and the counting phase never touches the ENGINE's state even when the
        // arbiter is nonsense: a counting tick with a wild pointer must still be a no-op
        // (no guard runs, nothing is read, nothing is refused).
        if (fail == 0) {
            const unsigned keep = g_entries;
            AvTickHandler(0xDEADBEEFu);                   // still counting
            if (g_entries != keep + 1u) fail = 98;
            else if (g_refused != 0) fail = 99;           // no guard ran: nothing was read
            else if (g_counted != 4u) fail = 89;
        }
    }

    // ---- 0b. the ARMED transition happens exactly once, at the threshold --------
    if (fail == 0) {
        SetEngageCount(5u);
        TickN(kFakeArbiterVa, 1u);                        // the 5th call engages
        if (g_phase != PHASE_PLACED) fail = 100;
        else if (g_counted != 5u) fail = 101;
        else if (g_placed != 1u) fail = 102;
        else if (g_fakeAllocCalls != 1u) fail = 103;       // ONE allocation, at attach
    }

    // ---- 1. a NULL arbiter: refuse by name, write nothing
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        { const char* awhy = 0; if (!PrepareForTest(&awhy)) fail = 104; }
        SetEngageCount(1u);
        Snapshot(kFakeArbiterVa, before, blockLen);
        AvTickHandler(0u);
        Snapshot(kFakeArbiterVa, after, blockLen);
        if (g_placed != 0 || g_refused != 1) fail = 105;
        else if (lstrcmpiA(g_refuseReason, "arbiter_null") != 0) fail = 106;
        else if (DiffCount(before, after, blockLen) != 0u) fail = 107;
    }

    // ---- 2. an UNCOMMITTED arbiter (no engine in this process): refuse, write nothing
    if (fail == 0) {
        const int keepBias = g_bias;
        g_bias = 0;
        ResetModuleState();
        SetEngageCount(1u);
        AvTickHandler(unmappedVa);
        g_bias = keepBias;
        if (g_placed != 0) fail = 110;
        else if (g_refused == 0) fail = 111;
        else if (lstrcmpiA(g_refuseReason, "arbiter_unreadable") != 0) fail = 112;
        else if (FakeRead32(kFakeArbiterVa + kVecBeginOff) != 0u) fail = 113;
    }

    // ---- 3. a BAD vtable: refuse by name
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        { const char* awhy = 0; if (!PrepareForTest(&awhy)) fail = 114; }
        SetEngageCount(1u);
        FakeWrite32(kFakeArbiterVa, 0xDEADBEEFu);
        Snapshot(kFakeArbiterVa, before, blockLen);
        AvTickHandler(kFakeArbiterVa);
        Snapshot(kFakeArbiterVa, after, blockLen);
        if (g_placed != 0) fail = 120;
        else if (lstrcmpiA(g_refuseReason, "arbiter_vtable") != 0) fail = 121;
        else if (DiffCount(before, after, blockLen) != 0u) fail = 122;
    }

    // ---- 4. mode != 3 (not Last Stand): refuse by name, write nothing
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        { const char* awhy = 0; if (!PrepareForTest(&awhy)) fail = 115; }
        SetEngageCount(1u);
        FakeWrite32(kFakeArbiterVa + kArbiterModeOff, 2u);
        Snapshot(kFakeArbiterVa, before, blockLen);
        AvTickHandler(kFakeArbiterVa);
        Snapshot(kFakeArbiterVa, after, blockLen);
        if (g_placed != 0) fail = 130;
        else if (lstrcmpiA(g_refuseReason, "mode_not_last_stand") != 0) fail = 131;
        else if (DiffCount(before, after, blockLen) != 0u) fail = 132;
    }

    // ---- 5. a FOREIGN validated-uid vector: SKIP by name, never a refusal, and the
    //         engine's own list must be untouched byte for byte
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        { const char* awhy = 0; if (!PrepareForTest(&awhy)) fail = 116; }
        SetEngageCount(1u);
        FakeWrite32(kFakeArbiterVa + kVecBeginOff, kFakeForeignVa);
        FakeWrite32(kFakeArbiterVa + kVecEndOff, kFakeForeignVa + 8u);
        FakeWrite32(kFakeArbiterVa + kVecCapOff, kFakeForeignVa + 8u);
        Snapshot(kFakeArbiterVa, before, blockLen);
        AvTickHandler(kFakeArbiterVa);
        Snapshot(kFakeArbiterVa, after, blockLen);
        if (g_placed != 0) fail = 140;
        else if (g_skipped != 1) fail = 141;
        else if (g_refused != 0) fail = 142;                  // a SKIP is not a refusal
        else if (lstrcmpiA(g_skipReason, "foreign_vector") != 0) fail = 145;
        else if (DiffCount(before, after, blockLen) != 0u) fail = 143;
        else if (FakeRead32(kFakeArbiterVa + kVecBeginOff) != kFakeForeignVa) fail = 144;
        else if (g_ptr == 0u) fail = 146;                     // our block is still ours
        else if (g_fakeDeallocCalls != 0u) fail = 147;        // ... and NOT freed
    }

    // ---- 6. a capacity without a begin (begin == end == 0, capacity != 0): refuse
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        { const char* awhy = 0; if (!PrepareForTest(&awhy)) fail = 117; }
        SetEngageCount(1u);
        FakeWrite32(kFakeArbiterVa + kVecCapOff, kFakeForeignVa);
        Snapshot(kFakeArbiterVa, before, blockLen);
        AvTickHandler(kFakeArbiterVa);
        Snapshot(kFakeArbiterVa, after, blockLen);
        if (g_placed != 0) fail = 150;
        else if (lstrcmpiA(g_refuseReason, "vec_capacity_nonzero") != 0) fail = 151;
        else if (DiffCount(before, after, blockLen) != 0u) fail = 152;
    }

    // ---- 6b. an end without a begin: also malformed (the ctor zeroes all three) ---
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        { const char* awhy = 0; if (!PrepareForTest(&awhy)) fail = 118; }
        SetEngageCount(1u);
        FakeWrite32(kFakeArbiterVa + kVecEndOff, kFakeForeignVa);
        Snapshot(kFakeArbiterVa, before, blockLen);
        AvTickHandler(kFakeArbiterVa);
        Snapshot(kFakeArbiterVa, after, blockLen);
        if (g_placed != 0) fail = 153;
        else if (lstrcmpiA(g_refuseReason, "vec_inconsistent") != 0) fail = 154;
        else if (DiffCount(before, after, blockLen) != 0u) fail = 155;
    }

    // ---- 6c. THE TWO ROSTER FAILURES, and the local-pair value ------------------
    //         (the live lobby's member element carried the LOCAL pair 0x9C4132:0)
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        { const char* awhy = 0; if (!PrepareForTest(&awhy)) fail = 119; }
        SetEngageCount(1u);
        FakeWrite32(kManagerGlobal, 0u);                  // no manager: refuse by name
        Snapshot(kFakeArbiterVa, before, blockLen);
        AvTickHandler(kFakeArbiterVa);
        Snapshot(kFakeArbiterVa, after, blockLen);
        if (g_placed != 0) fail = 160;
        else if (lstrcmpiA(g_refuseReason, "manager_null") != 0) fail = 161;
        else if (DiffCount(before, after, blockLen) != 0u) fail = 162;
    }
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        { const char* awhy = 0; if (!PrepareForTest(&awhy)) fail = 163; }
        SetEngageCount(1u);
        FakeWrite32(kFakePsVa, 0xDEADBEEFu);                  // wrong party-service vtable
        AvTickHandler(kFakeArbiterVa);
        if (g_placed != 0) fail = 164;
        else if (lstrcmpiA(g_refuseReason, "party_service_vtable") != 0) fail = 165;
    }
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        { const char* awhy = 0; if (!PrepareForTest(&awhy)) fail = 166; }
        SetEngageCount(1u);
        FakeWrite32(kFakePsVa + kRosterCountOff, 0u);          // an empty roster
        AvTickHandler(kFakeArbiterVa);
        if (g_placed != 0) fail = 167;
        else if (lstrcmpiA(g_refuseReason, "roster_empty") != 0) fail = 168;
    }
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        { const char* awhy = 0; if (!PrepareForTest(&awhy)) fail = 169; }
        SetEngageCount(1u);
        FakeWrite32(kFakeRosterArrayVa, 0u);                   // no member record
        AvTickHandler(kFakeArbiterVa);
        if (g_placed != 0) fail = 170;
        else if (lstrcmpiA(g_refuseReason, "member_not_found") != 0) fail = 171;
    }
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        { const char* awhy = 0; if (!PrepareForTest(&awhy)) fail = 172; }
        SetEngageCount(1u);
        FakeWrite32(kFakeRecVa + kRecUidLoOff, kUnset);        // the -1:-1 sentinel
        FakeWrite32(kFakeRecVa + kRecUidHiOff, kUnset);
        Snapshot(kFakeArbiterVa, before, blockLen);
        AvTickHandler(kFakeArbiterVa);
        Snapshot(kFakeArbiterVa, after, blockLen);
        if (g_placed != 0) fail = 173;
        else if (lstrcmpiA(g_refuseReason, "member_uid_unset") != 0) fail = 174;
        else if (DiffCount(before, after, blockLen) != 0u) fail = 175;
    }
    if (fail == 0) {
        // THE LOCAL PAIR as the member value: accepted, and placed verbatim
        ResetModuleState();
        PrimeFakeEngine();
        { const char* awhy = 0; if (!PrepareForTest(&awhy)) fail = 176; }
        SetEngageCount(1u);
        FakeWrite32(kFakeRecVa + kRecUidLoOff, kFakeLocalUidLo);
        FakeWrite32(kFakeRecVa + kRecUidHiOff, 0u);
        AvTickHandler(kFakeArbiterVa);
        if (g_phase != PHASE_PLACED) fail = 177;
        else if (g_uidLo != kFakeLocalUidLo) fail = 178;
        else if (*(unsigned*)g_ptr != kFakeLocalUidLo) fail = 179;
    }

    // ---- 6d. the pair is prepared at ATTACH time: without it the engage pass refuses
    //          BY NAME and writes nothing (the hook path never allocates)
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        SetEngageCount(1u);
        Snapshot(kFakeArbiterVa, before, blockLen);
        AvTickHandler(kFakeArbiterVa);                        // no PrepareForTest
        Snapshot(kFakeArbiterVa, after, blockLen);
        if (g_placed != 0 || g_ptr != 0) fail = 180;
        else if (lstrcmpiA(g_refuseReason, "pair_not_prepared") != 0) fail = 181;
        else if (g_fakeAllocCalls != 0u) fail = 182;           // *** NO allocation in the hook
        else if (DiffCount(before, after, blockLen) != 0u) fail = 183;
    }

    // ---- 7. the allocator does not resolve at ATTACH time: refuse by name --------
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        SetEngageCount(1u);
        SetAllocator(0, 0);
        {
            const char* awhy = 0;
            if (PrepareForTest(&awhy)) fail = 184;            // attach must refuse
            else if (lstrcmpiA(awhy, "allocate_unresolved") != 0) fail = 185;
        }
        SetAllocator((void*)&AvFakeAlloc, 0);
        {
            const char* awhy = 0;
            if (PrepareForTest(&awhy)) fail = 186;
            else if (lstrcmpiA(awhy, "deallocate_unresolved") != 0) fail = 187;
        }
        SetAllocator((void*)&AvFakeAlloc, (void*)&AvFakeDealloc);
    }

    // ---- 7b. the EXPORT fallback: with the IAT slots zeroed and no forced pair the
    //          attach path must go to STLPort.dll by name, and refuse when it is absent
    //          (it is not loaded in this host - asserted, not assumed) --------------
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        FakeWrite32(kAllocIatVa, 0u);
        FakeWrite32(kDeallocIatVa, 0u);
        g_allocFn = 0;
        g_deallocFn = 0;
        g_allocForced = false;
        g_seenAllocIat = g_seenDeallocIat = 0;
        if (GetModuleHandleA(kStlPortName) != 0) fail = 188;   // the test cannot speak
        else {
            const char* awhy = 0;
            if (PrepareForTest(&awhy)) fail = 189;
            else if (lstrcmpiA(awhy, "stlport_not_loaded") != 0) fail = 190;
        }
        PrimeFakeEngine();                                     // the slots back
    }

    // ---- 8. THE PASSING CASE: the 8-byte pair, and the three header dwords ---
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        g_modulePinned = false;
        g_pinnedModule = 0;
        g_fakePinReturned = g_moduleInstance;
        g_fakePinResult = true;
        g_fakePinCalls = 0u;
        g_fakePinArgsOk = false;
        { const char* awhy = 0; if (!PrepareForTest(&awhy)) fail = 191; }
        SetEngageCount(1u);
        Snapshot(kFakeArbiterVa, before, blockLen);
        AvTickHandler(kFakeArbiterVa);
        Snapshot(kFakeArbiterVa, after, blockLen);
        const unsigned pv = g_ptr;
        const unsigned pe = pv + kAllocSize;
        if (g_phase != PHASE_PLACED) fail = 200;
        else if (g_placed != 1 || g_refused != 0 || g_skipped != 0) fail = 201;
        else if (g_fakeAllocCalls != 1 || g_fakeAllocSize != kAllocSize) fail = 202;
        else if (g_allocSrc == 0 || lstrcmpiA(g_allocSrc, "iat") != 0) fail = 219;  // the SLOT path
        else if (g_seenAllocIat == 0u || g_seenDeallocIat == 0u) fail = 219;
        else if (g_fakeAbiOk != 0) fail = 203;                 // every convention held
        else if (pv == 0u) fail = 207;
        // EXACTLY the four dwords: no byte of the arbiter's whole 0x100-byte block
        // changes outside [0x5C, 0x68), and the three fields hold our values
        else if (DiffOutside(before, after, blockLen, fieldsLo, fieldsHi) != 0u) fail = 208;
        else if (DiffCount(before, after, blockLen) == 0u ||
                 DiffCount(before, after, blockLen) > 3u * kVecFieldSize) fail = 209;
        else if (FakeRead32(kFakeArbiterVa + kVecBeginOff) != pv) fail = 210;
        else if (FakeRead32(kFakeArbiterVa + kVecEndOff) != pe) fail = 211;
        else if (FakeRead32(kFakeArbiterVa + kVecCapOff) != pe) fail = 212;
        // ... and the 8 bytes at the pointer are the pair, little-endian {lo,hi}
        else if (*(unsigned*)pv != kFakeUidLo) fail = 213;
        else if (*(unsigned*)(pv + 4u) != kFakeUidHi) fail = 214;
        else if (g_allocCalls != 1 || g_deallocCalls != 0) fail = 215;
        else if (g_arbiter != kFakeArbiterVa) fail = 216;
        else if (!g_modulePinned || g_pinnedModule != g_moduleInstance ||
                 g_fakePinCalls != 1u || !g_fakePinArgsOk) fail = 217;
    }

    // ---- 9. later ticks must not write again (PLACED is a cheap no-op) -------
    if (fail == 0) {
        const unsigned allocBefore = g_fakeAllocCalls;
        Snapshot(kFakeArbiterVa, before, blockLen);
        AvTickHandler(kFakeArbiterVa);
        AvTickHandler(kFakeArbiterVa);
        AvTickHandler(kFakeArbiterVa);
        Snapshot(kFakeArbiterVa, after, blockLen);
        if (g_phase != PHASE_PLACED) fail = 220;
        else if (g_fakeAllocCalls != allocBefore) fail = 221;
        else if (g_placed != 1) fail = 222;
        else if (g_entries != 4u) fail = 223;
        else if (DiffCount(before, after, blockLen) != 0u) fail = 224;
    }

    // ---- 10. a tick with a DIFFERENT arbiter: retain custody, never write -----
    if (fail == 0) {
        const unsigned ours = g_ptr;
        const unsigned ownerArbiter = g_arbiter;
        AvTickHandler(kFakeArbiter2Va);
        if (g_phase != PHASE_FAILED) fail = 230;
        else if (g_lost == 0) fail = 231;
        else if (g_ptr != ours || !g_pairReady || g_arbiter != ownerArbiter ||
                 !g_pairEverPublished) fail = 232;              // custody retained
        else if (FakeRead32(kFakeArbiter2Va + kVecBeginOff) != 0u) fail = 233;
    }

    // ---- 11. the engine replaced the list: retain our possible snapshot target --
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        { const char* awhy = 0; if (!PrepareForTest(&awhy)) fail = 234; }
        SetEngageCount(1u);
        AvTickHandler(kFakeArbiterVa);
        if (g_phase != PHASE_PLACED) fail = 240;
        else {
            const unsigned ours = g_ptr;
            // exactly what a push_back past our capacity == end does: a new buffer
            FakeWrite32(kFakeArbiterVa + kVecBeginOff, kFakeForeignVa);
            FakeWrite32(kFakeArbiterVa + kVecEndOff, kFakeForeignVa + 16u);
            FakeWrite32(kFakeArbiterVa + kVecCapOff, kFakeForeignVa + 16u);
            AvTickHandler(kFakeArbiterVa);
            if (g_phase != PHASE_FAILED) fail = 241;
            else if (g_lost == 0) fail = 242;
            else if (g_ptr != ours || !g_pairReady || g_arbiter != kFakeArbiterVa ||
                     !g_pairEverPublished) fail = 243;
            else if (FakeRead32(kFakeArbiterVa + kVecBeginOff) != kFakeForeignVa) fail = 244;
            else if (ours == 0u) fail = 245;
            Uninstall();                                        // the detach path
            if (g_fakeDeallocCalls != 0 || g_ptr != ours || !g_pairReady ||
                g_arbiter != kFakeArbiterVa) fail = 246;         // retain after failed unlink
            else if (FakeRead32(kFakeArbiterVa + kVecEndOff) != kFakeForeignVa + 16u) fail = 247;
            else {
                unsigned char beforeCallback[0x100], afterCallback[0x100];
                Snapshot(kFakeArbiterVa, beforeCallback, blockLen);
                const unsigned pairLo = *(unsigned*)ours, pairHi = *(unsigned*)(ours + 4u);
                AvTickHandler(kFakeArbiterVa);                    // an already-copied callback
                Snapshot(kFakeArbiterVa, afterCallback, blockLen);
                if (g_phase != PHASE_FAILED || g_ptr != ours || !g_pairReady ||
                    g_arbiter != kFakeArbiterVa || g_fakeDeallocCalls != 0u ||
                    *(unsigned*)ours != pairLo || *(unsigned*)(ours + 4u) != pairHi ||
                    DiffCount(beforeCallback, afterCallback, blockLen) != 0u) fail = 249;
            }
        }
    }

    // ---- 12. the unload cleanup: exact header unlink, pair retained ------------
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        { const char* awhy = 0; if (!PrepareForTest(&awhy)) fail = 248; }
        SetEngageCount(1u);
        AvTickHandler(kFakeArbiterVa);
        if (g_phase != PHASE_PLACED) fail = 250;
        else {
            const unsigned ours = g_ptr;
            InterlockedExchange(&g_callbacksInFlight, 1);
            Uninstall();
            if (g_callbacksInFlight != 1 || g_callbacksEnabled != 0 ||
                g_shutdownStarted == 0 || g_uninstallComplete || g_fakeDeallocCalls != 0 ||
                g_ptr != ours || !g_pairReady || g_arbiter != kFakeArbiterVa ||
                !g_pairEverPublished) fail = 285;
            else if (FakeRead32(kFakeArbiterVa + kVecBeginOff) != ours ||
                     FakeRead32(kFakeArbiterVa + kVecEndOff) != ours + kAllocSize ||
                     FakeRead32(kFakeArbiterVa + kVecCapOff) != ours + kAllocSize) fail = 286;
            InterlockedExchange(&g_callbacksInFlight, 0);
            if (fail == 0) {
                Uninstall();
                if (!g_uninstallComplete) fail = 287;
            }
            if (fail == 0 && FakeRead32(kFakeArbiterVa + kVecBeginOff) != 0u) fail = 251;
            else if (fail == 0 && FakeRead32(kFakeArbiterVa + kVecEndOff) != 0u) fail = 252;
            else if (fail == 0 && FakeRead32(kFakeArbiterVa + kVecCapOff) != 0u) fail = 253;
            else if (fail == 0 && g_fakeDeallocCalls != 0) fail = 254;
            else if (fail == 0 && (g_ptr != ours || !g_pairReady || g_arbiter != kFakeArbiterVa ||
                     !g_pairEverPublished)) fail = 255;
            else if (fail == 0 && (*(unsigned*)ours != kFakeUidLo || *(unsigned*)(ours + 4u) != kFakeUidHi))
                fail = 256;
            else if (fail == 0 && g_phase != PHASE_FAILED) fail = 258;
            else if (fail == 0 && g_reverts == 0) fail = 259;
            if (fail == 0) {
                unsigned char beforeCallback[0x100], afterCallback[0x100];
                Snapshot(kFakeArbiterVa, beforeCallback, blockLen);
                AvTickHandler(kFakeArbiterVa);                    // a callback queued before detach
                Snapshot(kFakeArbiterVa, afterCallback, blockLen);
                if (g_phase != PHASE_FAILED || g_ptr != ours || !g_pairReady ||
                    g_arbiter != kFakeArbiterVa || g_fakeDeallocCalls != 0u ||
                    DiffCount(beforeCallback, afterCallback, blockLen) != 0u ||
                    *(unsigned*)ours != kFakeUidLo || *(unsigned*)(ours + 4u) != kFakeUidHi)
                    fail = 257;
            }
        }
    }

    // ---- 13. an unload BEFORE publication releases the attach-time block once --
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        { const char* awhy = 0; if (!PrepareForTest(&awhy)) fail = 300; }
        SetEngageCount(100u);
        TickN(kFakeArbiterVa, 3u);                              // counting only
        if (g_phase != PHASE_COUNTING) fail = 301;
        else if (g_fakeAllocCalls != 1u) fail = 302;
        else {
            Uninstall();
            if (g_pairEverPublished || g_fakeDeallocCalls != 1u) fail = 303;
            else if (g_ptr != 0u) fail = 304;
            else if (g_pairReady || g_pairEverPublished) fail = 305;
            else if (FakeRead32(kFakeArbiterVa + kVecBeginOff) != 0u) fail = 306;  // never placed
        }
    }

    // ---- 14. a HALF-written header: unlink our field, retain the pair ----------
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        { const char* awhy = 0; if (!PrepareForTest(&awhy)) fail = 307; }
        SetEngageCount(1u);
        AvTickHandler(kFakeArbiterVa);
        if (g_phase != PHASE_PLACED) fail = 260;
        else {
            const unsigned ours = g_ptr;
            // emulate a partial write: begin ours, end/cap lost
            FakeWrite32(kFakeArbiterVa + kVecEndOff, 0u);
            FakeWrite32(kFakeArbiterVa + kVecCapOff, 0u);
            Uninstall();
            if (FakeRead32(kFakeArbiterVa + kVecBeginOff) != 0u) fail = 261;
            else if (g_fakeDeallocCalls != 0 || g_ptr != ours || !g_pairReady ||
                     g_arbiter != kFakeArbiterVa || !g_pairEverPublished) fail = 262;
        }
    }

    // ---- 15. THE ENGINE'S OWN clear(): `end := begin`, capacity and buffer kept -----
    //          (FUN_0044924E at 0x00449311). Without the REPLACE branch a one-shot
    //          install is silently wiped and A stays false forever while the pointer
    //          is still ours. The re-install must write ONE dword and must NOT
    //          allocate a second block (the module retains the original allocation).
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        { const char* awhy = 0; if (!PrepareForTest(&awhy)) fail = 308; }
        SetEngageCount(1u);
        AvTickHandler(kFakeArbiterVa);
        if (g_phase != PHASE_PLACED) fail = 270;
        else {
            const unsigned ours = g_ptr;
            const unsigned allocBefore = g_fakeAllocCalls;
            FakeWrite32(kFakeArbiterVa + kVecEndOff, ours);          // the clear
            AvTickHandler(kFakeArbiterVa);
            if (g_phase != PHASE_PLACED) fail = 271;
            else if (g_replaced != 1) fail = 272;
            else if (g_fakeAllocCalls != allocBefore) fail = 273;    // NO second allocation
            else if (FakeRead32(kFakeArbiterVa + kVecBeginOff) != ours) fail = 274;
            else if (FakeRead32(kFakeArbiterVa + kVecEndOff) != ours + kAllocSize) fail = 275;
            else if (FakeRead32(kFakeArbiterVa + kVecCapOff) != ours + kAllocSize) fail = 276;
            else if (*(unsigned*)ours != kFakeUidLo) fail = 277;
            else if (g_deallocCalls != 0 || g_fakeDeallocCalls != 0) fail = 278;
            // ... and once it is re-installed, further ticks are a no-op again
            Snapshot(kFakeArbiterVa, before, blockLen);
            AvTickHandler(kFakeArbiterVa);
            Snapshot(kFakeArbiterVa, after, blockLen);
            if (g_replaced != 1) fail = 279;
            else if (DiffCount(before, after, blockLen) != 0u) fail = 280;
            else if (g_ptr != ours) fail = 281;
            // Detach can unlink our exact header but cannot prove the native snapshot drained.
            Uninstall();
            if (g_fakeDeallocCalls != 0 || g_ptr != ours || !g_pairReady ||
                g_arbiter != kFakeArbiterVa || !g_pairEverPublished) fail = 282;
            else if (FakeRead32(kFakeArbiterVa + kVecBeginOff) != 0u) fail = 283;
            else {
                Snapshot(kFakeArbiterVa, before, blockLen);
                AvTickHandler(kFakeArbiterVa); // an old callback after detach cannot rewrite
                Snapshot(kFakeArbiterVa, after, blockLen);
                if (DiffCount(before, after, blockLen) != 0u || g_ptr != ours ||
                    !g_pairReady || g_arbiter != kFakeArbiterVa) fail = 284;
            }
        }
    }

    // ---- 16. a CLEARED header twice, and a cleared one followed by a foreign one ---
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        { const char* awhy = 0; if (!PrepareForTest(&awhy)) fail = 309; }
        SetEngageCount(1u);
        AvTickHandler(kFakeArbiterVa);
        const unsigned ours = g_ptr;
        FakeWrite32(kFakeArbiterVa + kVecEndOff, ours);
        AvTickHandler(kFakeArbiterVa);                               // REPLACE 1
        FakeWrite32(kFakeArbiterVa + kVecEndOff, ours);
        AvTickHandler(kFakeArbiterVa);                               // REPLACE 2
        if (g_replaced != 2) fail = 290;
        else if (FakeRead32(kFakeArbiterVa + kVecEndOff) != ours + kAllocSize) fail = 291;
        else if (g_phase != PHASE_PLACED) fail = 292;
        // now the engine grows the list: begin moves, so it owns the storage
        FakeWrite32(kFakeArbiterVa + kVecBeginOff, kFakeForeignVa);
        FakeWrite32(kFakeArbiterVa + kVecEndOff, kFakeForeignVa + 16u);
        FakeWrite32(kFakeArbiterVa + kVecCapOff, kFakeForeignVa + 16u);
        AvTickHandler(kFakeArbiterVa);
        if (g_phase != PHASE_FAILED) fail = 293;
        else if (g_ptr != ours || !g_pairReady || g_arbiter != kFakeArbiterVa ||
                 !g_pairEverPublished) fail = 294;
        else if (g_replaced != 2) fail = 295;                        // no third REPLACE
    }

    // ---- 16a. product config is loaded before production attach pair preparation ----
    if (fail == 0) {
        ResetModuleState();
        PrimeFakeEngine();
        const unsigned savedRequired = g_productSessionRequired;
        const char* savedSource = g_productSessionSource;
        g_productSessionRequired = 0u;   // the fixture file, not prior state, must turn it on
        g_productSessionSource = "test_unset";
        DisarmEngageFixture();
        if (!BuildEngageFixturePath()) fail = 360;
        else {
            g_engageFixtureOn = true;
            if (!WriteTestConfigAt(EngageFixturePath(),
                                   "[product]\nproduct_session_required=1\n")) fail = 361;
            else {
                const char* awhy = 0;
                unsigned seenModule = 0u;
                const bool prepared = PrepareAttachPairs(EngageFixturePath(), &awhy, &seenModule);
                const unsigned preparedPair = g_ptr;
                const unsigned preparedSuccessor = g_successorPtr;
                const unsigned preparedAllocations = g_allocCalls;
                if (!prepared) fail = 362;
                else if (g_productSessionRequired != 1u ||
                         lstrcmpiA(g_productSessionSource, "config_on") != 0) fail = 363;
                else if (!g_pairReady || g_ptr == 0u || !g_successorReady ||
                         g_successorPtr == 0u || g_successorPtr == g_ptr ||
                         g_fakeAllocCalls != 2u || g_allocCalls != 2u) fail = 364;
                else if (FakeRead32(kFakeArbiterVa + kVecBeginOff) != 0u ||
                         FakeRead32(kFakeArbiterVa + kVecEndOff) != 0u ||
                         FakeRead32(kFakeArbiterVa + kVecCapOff) != 0u ||
                         FakeRead32(kFakeArbiter2Va + kVecBeginOff) != 0u ||
                         FakeRead32(kFakeArbiter2Va + kVecEndOff) != 0u ||
                         FakeRead32(kFakeArbiter2Va + kVecCapOff) != 0u) fail = 365;
                if (prepared) {
                    ReleasePair("config_enabled_attach_fixture");
                    if (g_fakeDeallocCalls != 2u || g_ptr != 0u || g_pairReady ||
                        g_successorPtr != 0u || g_successorReady) fail = 366;
                }
                if (fail == 0)
                    Log("ATTACH_CONFIG_PAIRSELFTEST ok required=%u src=%s pair=0x%08X "
                        "successor=0x%08X allocs=%u: config_on was read before PreparePair; "
                        "two independent blocks were prepared off-hook with no vector write",
                        g_productSessionRequired, g_productSessionSource, preparedPair,
                        preparedSuccessor, preparedAllocations);
            }
            DisarmEngageFixture();
        }
        g_productSessionRequired = savedRequired;
        g_productSessionSource = savedSource;
    }

    // ---- 16b. failed module pin refuses publication and frees only the unpub pair --
    if (fail == 0) {
        g_productSessionRequired = 1u;
        g_productSessionTestOverride = true;
        if (!BeginProductGenerationTest()) fail = 341;
        else {
            g_modulePinned = false;
            g_pinnedModule = 0;
            g_fakePinReturned = g_moduleInstance;
            g_fakePinResult = false;
            g_fakePinCalls = 0u;
            g_fakePinArgsOk = false;
            unsigned char beforeGen[0x100], afterGen[0x100];
            Snapshot(kFakeArbiterVa, beforeGen, blockLen);
            SetProductSessionTestState(LSS_SESSION_FROZEN, 1u, 1u);
            AvTickHandler(kFakeArbiterVa);
            Snapshot(kFakeArbiterVa, afterGen, blockLen);
            const unsigned unpublished = g_ptr;
            if (g_phase != PHASE_FAILED || g_pairEverPublished || g_arbiter != 0u ||
                unpublished == 0u || !g_pairReady ||
                DiffCount(beforeGen, afterGen, blockLen) != 0u) fail = 342;
            else if (g_fakePinCalls != 1u || !g_fakePinArgsOk || g_modulePinned)
                fail = 343;
            if (fail == 0) {
                Uninstall();
                if (g_fakeDeallocCalls != 2u || g_ptr != 0u || g_pairReady ||
                    g_successorPtr != 0u || g_successorReady ||
                    g_pairEverPublished) fail = 344;
                else if (DiffCount(beforeGen, afterGen, blockLen) != 0u) fail = 345;
            }
        }
    }

    // ---- 17. product generations keep and reconcile the same owned pair --------
    if (fail == 0) {
        g_productSessionRequired = 1u;
        g_productSessionTestOverride = true;
        if (!BeginProductGenerationTest()) fail = 310;
        else {
            g_modulePinned = false;
            g_pinnedModule = 0;
            g_fakePinReturned = g_moduleInstance;
            g_fakePinResult = true;
            g_fakePinCalls = 0u;
            g_fakePinArgsOk = false;
            unsigned char beforeGen[0x100], afterGen[0x100];
            SetProductSessionTestState(LSS_SESSION_FROZEN, 1u, 1u);
            AvTickHandler(kFakeArbiterVa);
            const unsigned ours = g_ptr;
            const unsigned allocs = g_fakeAllocCalls;
            if (g_phase != PHASE_PLACED || g_placedGeneration != 1u ||
                ours == 0u || !g_pairReady || g_arbiter != kFakeArbiterVa) fail = 311;

            // A zero generation and a mismatched frozen generation must be rejected
            // before even reading or writing the arbiter.
            if (fail == 0) {
                Snapshot(kFakeArbiterVa, beforeGen, blockLen);
                SetProductSessionTestState(LSS_SESSION_FROZEN, 0u, 0u);
                const unsigned entries = g_entries;
                AvTickHandler(kFakeArbiterVa);
                Snapshot(kFakeArbiterVa, afterGen, blockLen);
                if (g_entries != entries || DiffCount(beforeGen, afterGen, blockLen) != 0u ||
                    g_phase != PHASE_PLACED || g_placedGeneration != 1u || g_ptr != ours ||
                    !g_pairReady || g_arbiter != kFakeArbiterVa) fail = 312;
            }
            if (fail == 0) {
                Snapshot(kFakeArbiterVa, beforeGen, blockLen);
                SetProductSessionTestState(LSS_SESSION_FROZEN, 2u, 1u);
                const unsigned entries = g_entries;
                AvTickHandler(kFakeArbiterVa);
                Snapshot(kFakeArbiterVa, afterGen, blockLen);
                if (g_entries != entries || DiffCount(beforeGen, afterGen, blockLen) != 0u ||
                    g_phase != PHASE_PLACED || g_placedGeneration != 1u || g_ptr != ours ||
                    !g_pairReady || g_arbiter != kFakeArbiterVa) fail = 313;
            }
            // EDITABLE is a no-write boundary and keeps the first generation's custody.
            if (fail == 0) {
                Snapshot(kFakeArbiterVa, beforeGen, blockLen);
                SetProductSessionTestState(LSS_SESSION_EDITABLE, 2u, 2u);
                const unsigned entries = g_entries;
                AvTickHandler(kFakeArbiterVa);
                Snapshot(kFakeArbiterVa, afterGen, blockLen);
                if (g_entries != entries || DiffCount(beforeGen, afterGen, blockLen) != 0u ||
                    g_phase != PHASE_PLACED || g_placedGeneration != 1u || g_ptr != ours ||
                    !g_pairReady || g_arbiter != kFakeArbiterVa ||
                    g_fakeDeallocCalls != 0u) fail = 314;
            }
            // The next valid freeze repairs the same attach-time pair in place. The
            // full vector header remains byte-for-byte unchanged and no second block
            // is allocated.
            if (fail == 0) {
                ((volatile unsigned*)ours)[0] = 0xA1A1A1A1u;
                ((volatile unsigned*)ours)[1] = 0xB2B2B2B2u;
                Snapshot(kFakeArbiterVa, beforeGen, blockLen);
                SetProductSessionTestState(LSS_SESSION_FROZEN, 2u, 2u);
                AvTickHandler(kFakeArbiterVa);
                Snapshot(kFakeArbiterVa, afterGen, blockLen);
                if (g_phase != PHASE_PLACED || g_placedGeneration != 2u || g_ptr != ours ||
                    !g_pairReady || g_arbiter != kFakeArbiterVa ||
                    *(unsigned*)ours != kFakeUidLo || *(unsigned*)(ours + 4u) != kFakeUidHi ||
                    DiffCount(beforeGen, afterGen, blockLen) != 0u ||
                    g_fakeAllocCalls != allocs || g_fakeDeallocCalls != 0u) fail = 315;
            }
            // A delayed generation-1 callback after generation 2 is accepted is held
            // before touching either the arbiter or the successor's pair.
            if (fail == 0) {
                const unsigned lo = *(unsigned*)ours, hi = *(unsigned*)(ours + 4u);
                Snapshot(kFakeArbiterVa, beforeGen, blockLen);
                SetProductSessionTestState(LSS_SESSION_FROZEN, 1u, 1u);
                const unsigned entries = g_entries;
                AvTickHandler(kFakeArbiterVa);
                Snapshot(kFakeArbiterVa, afterGen, blockLen);
                if (g_entries != entries || DiffCount(beforeGen, afterGen, blockLen) != 0u ||
                    *(unsigned*)ours != lo || *(unsigned*)(ours + 4u) != hi ||
                    g_phase != PHASE_PLACED || g_placedGeneration != 2u || g_ptr != ours ||
                    !g_pairReady || g_arbiter != kFakeArbiterVa) fail = 316;
            }
        }
    }

    // ---- 18. the cleared header is reinstalled only after pair readback ---------
    if (fail == 0) {
        if (!BeginProductGenerationTest()) fail = 320;
        else {
            unsigned char beforeGen[0x100], afterGen[0x100];
            SetProductSessionTestState(LSS_SESSION_FROZEN, 1u, 1u);
            AvTickHandler(kFakeArbiterVa);
            const unsigned ours = g_ptr;
            const unsigned allocs = g_fakeAllocCalls;
            SetProductSessionTestState(LSS_SESSION_EDITABLE, 2u, 2u);
            AvTickHandler(kFakeArbiterVa);
            FakeWrite32(kFakeArbiterVa + kVecEndOff, ours); // engine clear(): end := begin
            ((volatile unsigned*)ours)[0] = 0xA1A1A1A1u;
            ((volatile unsigned*)ours)[1] = 0xB2B2B2B2u;
            Snapshot(kFakeArbiterVa, beforeGen, blockLen);
            SetProductSessionTestState(LSS_SESSION_FROZEN, 2u, 2u);
            AvTickHandler(kFakeArbiterVa);
            Snapshot(kFakeArbiterVa, afterGen, blockLen);
            if (g_phase != PHASE_PLACED || g_placedGeneration != 2u || g_ptr != ours ||
                !g_pairReady || g_arbiter != kFakeArbiterVa || g_replaced != 1u ||
                FakeRead32(kFakeArbiterVa + kVecBeginOff) != ours ||
                FakeRead32(kFakeArbiterVa + kVecEndOff) != ours + kAllocSize ||
                FakeRead32(kFakeArbiterVa + kVecCapOff) != ours + kAllocSize ||
                *(unsigned*)ours != kFakeUidLo || *(unsigned*)(ours + 4u) != kFakeUidHi ||
                DiffOutside(beforeGen, afterGen, blockLen, kVecEndOff,
                            kVecEndOff + sizeof(unsigned)) != 0u ||
                g_fakeAllocCalls != allocs || g_fakeDeallocCalls != 0u) fail = 321;
        }
    }

    // ---- 19. a validated successor arbiter gets its reserved pair; old custody remains -----
    if (fail == 0) {
        if (!BeginProductGenerationTest()) fail = 330;
        else {
            unsigned char beforeGen[0x100], afterGen[0x100];
            unsigned char beforeOther[0x80], afterOther[0x80];
            SetProductSessionTestState(LSS_SESSION_FROZEN, 1u, 1u);
            AvTickHandler(kFakeArbiterVa);
            const unsigned firstPtr = g_ptr;
            const unsigned reservePtr = g_successorPtr;
            const unsigned allocs = g_fakeAllocCalls;
            const unsigned placedArbiter = g_arbiter;
            SetProductSessionTestState(LSS_SESSION_EDITABLE, 2u, 2u);
            Snapshot(kFakeArbiterVa, beforeGen, blockLen);
            Snapshot(kFakeArbiter2Va, beforeOther, sizeof(beforeOther));
            const unsigned entries = g_entries;
            AvTickHandler(kFakeArbiterVa);
            Snapshot(kFakeArbiterVa, afterGen, blockLen);
            if (g_entries != entries || DiffCount(beforeGen, afterGen, blockLen) != 0u ||
                g_phase != PHASE_PLACED || g_ptr != firstPtr ||
                g_successorPtr != reservePtr || !g_successorReady) fail = 331;

            SetProductSessionTestState(LSS_SESSION_FROZEN, 2u, 2u);
            Snapshot(kFakeArbiterVa, beforeGen, blockLen);
            Snapshot(kFakeArbiter2Va, beforeOther, sizeof(beforeOther));
            AvTickHandler(kFakeArbiter2Va);
            Snapshot(kFakeArbiterVa, afterGen, blockLen);
            Snapshot(kFakeArbiter2Va, afterOther, sizeof(afterOther));
            if (g_phase != PHASE_PLACED || g_placedGeneration != 2u ||
                g_ptr != reservePtr || g_arbiter != kFakeArbiter2Va ||
                !g_pairReady || !g_pairEverPublished || g_successorPtr != 0u ||
                g_successorReady || g_retiredPtr != firstPtr ||
                g_retiredArbiter != placedArbiter || g_retiredGeneration != 1u ||
                DiffCount(beforeGen, afterGen, blockLen) != 0u ||
                DiffOutside(beforeOther, afterOther, sizeof(beforeOther), kVecBeginOff,
                            kVecBeginOff + 3u * sizeof(unsigned)) != 0u ||
                FakeRead32(kFakeArbiterVa + kVecBeginOff) != firstPtr ||
                FakeRead32(kFakeArbiter2Va + kVecBeginOff) != reservePtr ||
                FakeRead32(kFakeArbiter2Va + kVecEndOff) != reservePtr + kAllocSize ||
                FakeRead32(kFakeArbiter2Va + kVecCapOff) != reservePtr + kAllocSize ||
                *(unsigned*)firstPtr != kFakeUidLo || *(unsigned*)(firstPtr + 4u) != kFakeUidHi ||
                *(unsigned*)reservePtr != kFakeUidLo || *(unsigned*)(reservePtr + 4u) != kFakeUidHi ||
                g_fakeAllocCalls != allocs || g_fakeDeallocCalls != 0u) fail = 332;

            // Reconciliation remains same-owner and in place on the successor.
            if (fail == 0) {
                ((volatile unsigned*)reservePtr)[0] = 0xA1A1A1A1u;
                ((volatile unsigned*)reservePtr)[1] = 0xB2B2B2B2u;
                Snapshot(kFakeArbiterVa, beforeGen, blockLen);
                Snapshot(kFakeArbiter2Va, beforeOther, sizeof(beforeOther));
                SetProductSessionTestState(LSS_SESSION_FROZEN, 3u, 3u);
                AvTickHandler(kFakeArbiter2Va);
                Snapshot(kFakeArbiter2Va, afterOther, sizeof(afterOther));
                if (g_phase != PHASE_PLACED || g_placedGeneration != 3u ||
                    g_ptr != reservePtr || g_arbiter != kFakeArbiter2Va ||
                    *(unsigned*)reservePtr != kFakeUidLo ||
                    *(unsigned*)(reservePtr + 4u) != kFakeUidHi ||
                    DiffCount(beforeOther, afterOther, sizeof(beforeOther)) != 0u ||
                    g_fakeAllocCalls != allocs || g_fakeDeallocCalls != 0u) fail = 333;
            }

            // An older snapshot for the retired arbiter is held before its memory is read.
            if (fail == 0) {
                Snapshot(kFakeArbiterVa, beforeGen, blockLen);
                const unsigned priorEntries = g_entries;
                SetProductSessionTestState(LSS_SESSION_FROZEN, 2u, 2u);
                AvTickHandler(kFakeArbiterVa);
                Snapshot(kFakeArbiterVa, afterGen, blockLen);
                if (g_entries != priorEntries || g_phase != PHASE_PLACED ||
                    g_placedGeneration != 3u || g_ptr != reservePtr ||
                    DiffCount(beforeGen, afterGen, blockLen) != 0u) fail = 334;
            }

            // With the one reserved successor consumed, another different arbiter fails
            // closed and neither published header or pair is changed or freed.
            if (fail == 0) {
                Snapshot(kFakeArbiterVa, beforeGen, blockLen);
                Snapshot(kFakeArbiter2Va, beforeOther, sizeof(beforeOther));
                SetProductSessionTestState(LSS_SESSION_FROZEN, 4u, 4u);
                AvTickHandler(kFakeArbiterVa);
                Snapshot(kFakeArbiterVa, afterGen, blockLen);
                Snapshot(kFakeArbiter2Va, afterOther, sizeof(afterOther));
                if (g_phase != PHASE_FAILED || g_placedGeneration != 3u ||
                    g_ptr != reservePtr || g_arbiter != kFakeArbiter2Va ||
                    g_retiredPtr != firstPtr || g_fakeDeallocCalls != 0u ||
                    DiffCount(beforeGen, afterGen, blockLen) != 0u ||
                    DiffCount(beforeOther, afterOther, sizeof(beforeOther)) != 0u) fail = 335;
            }
        }
    }
    if (fail == 0) {
        const unsigned c06Failure = RunCreationReserveCases();
        if (c06Failure != 0u) fail = c06Failure;
    }
    if (fail == 0) {
        if (!BeginProductGenerationTest()) fail = 350;
        else {
            unsigned char beforeGen[0x100], afterGen[0x100];
            SetProductSessionTestState(LSS_SESSION_FROZEN, 1u, 1u);
            AvTickHandler(kFakeArbiterVa);
            const unsigned ours = g_ptr;
            FakeWrite32(kFakeArbiterVa + kVecBeginOff, kFakeForeignVa);
            FakeWrite32(kFakeArbiterVa + kVecEndOff, kFakeForeignVa + 16u);
            FakeWrite32(kFakeArbiterVa + kVecCapOff, kFakeForeignVa + 16u);
            Snapshot(kFakeArbiterVa, beforeGen, blockLen);
            SetProductSessionTestState(LSS_SESSION_FROZEN, 2u, 2u);
            AvTickHandler(kFakeArbiterVa);
            Snapshot(kFakeArbiterVa, afterGen, blockLen);
            if (g_phase != PHASE_FAILED || g_placedGeneration != 1u || g_ptr != ours ||
                !g_pairReady || g_arbiter != kFakeArbiterVa ||
                DiffCount(beforeGen, afterGen, blockLen) != 0u ||
                !g_pairEverPublished || g_fakeDeallocCalls != 0u)
                fail = 351;
        }
    }
    if (fail == 0) {
        if (!BeginProductGenerationTest()) fail = 352;
        else {
            unsigned char beforeGen[0x100], afterGen[0x100];
            SetProductSessionTestState(LSS_SESSION_FROZEN, 1u, 1u);
            AvTickHandler(kFakeArbiterVa);
            const unsigned ours = g_ptr;
            const unsigned oldLo = *(unsigned*)ours, oldHi = *(unsigned*)(ours + 4u);
            FakeWrite32(kFakeRecVa + kRecUidLoOff, kFakeUidLo + 1u);
            Snapshot(kFakeArbiterVa, beforeGen, blockLen);
            SetProductSessionTestState(LSS_SESSION_FROZEN, 2u, 2u);
            AvTickHandler(kFakeArbiterVa);
            Snapshot(kFakeArbiterVa, afterGen, blockLen);
            if (g_phase != PHASE_FAILED || g_placedGeneration != 1u || g_ptr != ours ||
                !g_pairReady || g_arbiter != kFakeArbiterVa ||
                *(unsigned*)ours != oldLo || *(unsigned*)(ours + 4u) != oldHi ||
                DiffCount(beforeGen, afterGen, blockLen) != 0u ||
                !g_pairEverPublished || g_fakeDeallocCalls != 0u)
                fail = 353;
        }
    }
    if (fail == 0) {
        if (!BeginProductGenerationTest()) fail = 354;
        else {
            unsigned char beforeGen[0x100], afterGen[0x100];
            SetProductSessionTestState(LSS_SESSION_FROZEN, 1u, 1u);
            AvTickHandler(kFakeArbiterVa);
            const unsigned ours = g_ptr;
            Snapshot(kFakeArbiterVa, beforeGen, blockLen);
            DWORD oldProtect = 0u;
            if (!VirtualProtect((void*)ours, kVecElemSize, PAGE_NOACCESS, &oldProtect)) fail = 355;
            else {
                SetProductSessionTestState(LSS_SESSION_FROZEN, 2u, 2u);
                AvTickHandler(kFakeArbiterVa);
                DWORD ignoredProtect = 0u;
                if (!VirtualProtect((void*)ours, kVecElemSize, oldProtect, &ignoredProtect)) {
                    fail = 356;
                    pairProtectRestoreFailed = true;
                }
                Snapshot(kFakeArbiterVa, afterGen, blockLen);
                if (fail == 0 && (g_phase != PHASE_FAILED || g_placedGeneration != 1u ||
                    g_ptr != ours || !g_pairReady || g_arbiter != kFakeArbiterVa ||
                    DiffCount(beforeGen, afterGen, blockLen) != 0u ||
                    !g_pairEverPublished || g_fakeDeallocCalls != 0u))
                    fail = 357;
            }
        }
    }

    g_productSessionRequired = savedProductRequired;
    g_productSessionTestOverride = savedProductOverride;
    g_productSessionHeld = savedProductHeld;
    g_lssProductSessionTestStateV1 = savedProductState;
    g_lssProductSessionTestQueryAnswersV1 = savedProductAnswers;

    // If the fixture itself could not restore the pair page, keep teardown from
    // calling the fake engine deallocator, which poisons the element by writing to it.
    // FakeFree releases the complete synthetic pool directly below.
    if (pairProtectRestoreFailed) {
        g_ptr = 0u;
        g_pairReady = false;
        g_arbiter = 0u;
    }

    if (reserved) VirtualFree(reserved, 0, MEM_RELEASE);
    Uninstall();
    ResetModuleState();
    FakeFree();
    g_moduleInstance = savedModuleInstance;
    g_pinnedModule = savedPinnedModule;
    g_modulePinned = savedModulePinned;
    g_modulePinApi = savedModulePinApi;
    SetDetail(detail, fail);
    if (fail) {
        Log("ENGINESELFTEST detail=%u (90..107 the counting phase + ARMED + arbiter_null, "
            "110..113 arbiter_unreadable, 120..122 vtable, 130..132 mode, 140..147 foreign_vector "
            "SKIP, 150..155 the two malformed headers, 160..190 the roster field walk incl. the "
            "local-pair value and the attach-time pair, 200..219 PLACED + the exact dword diff, "
            "220..224 no-op, 230..233 other arbiter, 240..249 engine replaced the list, 250..259 "
            "rollback, 260..262 half-written, 270..284 the clear() + REPLACE, 290..295 repeated "
            "REPLACE then a foreign list, 300..309 the counting-phase unload, 310..316 full-header "
            "product-generation reconcile and stale hold, 320..321 cleared-header reconcile, "
            "330..335 distinct successor placement, quarantine, same-owner reconcile, stale hold and "
            "exhaustion; 341..345 failed-pin unpublished cleanup; 350..357 changed-header/uid/"
            "readability refusals; 360..366 config-enabled attach pair preparation)", fail);
    } else {
        Log("ENGINESELFTEST ok: the counting phase runs %u executions with NO engine read, NO "
            "allocation and NO write (a wild arbiter during counting is still a no-op), ARMED "
            "engages exactly once, and every guard refuses BY NAME and writes nothing "
            "(arbiter_null, arbiter_unreadable, arbiter_vtable, mode_not_last_stand, "
            "vec_capacity_nonzero, vec_inconsistent, manager_null, party_service_vtable, "
            "roster_empty, member_not_found, member_uid_unset, pair_not_prepared, "
            "allocate_unresolved, deallocate_unresolved, stlport_not_loaded); a FOREIGN vector is "
            "a SKIP that leaves the engine's own list byte for byte and never frees our block; the "
            "passing case reads the ROSTER RECORD's own uid (or the local pair, both accepted) and "
            "writes EXACTLY the three header dwords (a byte-for-byte diff of the whole arbiter "
            "block); the block itself came from the ATTACH-time allocation and is never allocated "
            "on the hook path; later ticks never write again; the engine's own clear() is repaired "
            "with REPLACE - ONE dword, no second allocation - however often it happens; another "
            "arbiter and an engine-replaced list retain published custody without freeing; the "
            "unload rollback unlinks only matching header fields and retains the pair through "
            "process exit; an unpublished pair is released once, while a failed module pin "
            "refuses publication and allows that unpublished cleanup; queued callbacks after "
            "successful and failed cleanup cannot mutate the terminal state; product generation 1 "
            "survives EDITABLE and reconciles generation 2 in the same allocation for full and "
            "cleared headers; zero, mismatched and stale generations touch no arbiter bytes; "
            "a higher frozen generation on a distinct arbiter uses one distinct attach-time reserve, "
            "quarantines the previous published pair, preserves same-owner reconciliation, and "
            "holds stale generations; foreign headers, changed UID, unreadable pairs or exhausted "
            "successor capacity fail terminal while retaining all published custody; the config-on "
            "attach fixture loads the product setting before preparing both pairs off-hook");
    }
    return fail ? 0 : 1;
}

// (3) the executed-stub check: the emitted bytes, on this CPU.
const unsigned kPadMarker = 0x7A4E0002u;
const unsigned kRegEbx = 0xB1B1B1B1u, kRegEsi = 0x51515151u,
               kRegEdi = 0xD1D1D1D1u, kRegEbp = 0xE1E1E1E1u;
unsigned g_padEax = 0, g_padEbx = 0, g_padEsi = 0, g_padEdi = 0, g_padEbp = 0;
unsigned g_padEsp = 0, g_padFlags = 0, g_runStubTarget = 0, g_entryEsp = 0;
unsigned g_stubEcx = 0;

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
        "movl %3, %%ecx\n\t"                 // *** ECX = the arbiter, as at the hook ***
        "movl $0xB1B1B1B1, %%ebx\n\t"
        "movl $0x51515151, %%esi\n\t"
        "movl $0xD1D1D1D1, %%edi\n\t"
        "movl $0xE1E1E1E1, %%ebp\n\t"
        "movl $0x12345678, %%eax\n\t"
        "cmpl $0x12345678, %%eax\n\t"        // ZF = 1, CF = 0 ... (EDX keeps the target)
        "stc\n\t"                            // ... and CF = 1: an unmistakable entry state
        "call *%%edx\n\t"
        "popl %%ebp\n\t"
        "popl %%edi\n\t"
        "popl %%esi\n\t"
        "popl %%ebx\n\t"
        : "=m" (g_entryEsp), "=a" (result)
        : "m" (g_runStubTarget), "m" (g_stubEcx)
        : "ecx", "edx", "memory", "cc");
    return result;
}

int StubExecSelfTest(unsigned* detail) {
    SetDetail(detail, 0);
    if (!FakeAlloc()) { SetDetail(detail, 1); return 0; }
    g_bias = (int)((unsigned)(ULONG_PTR)g_fake - kFakeAnchor);
    ResetModuleState();
    PrimeFakeEngine();
    // The stub mechanics are what this check measures, so the pair is prepared through
    // the module's REAL attach path (the fake IAT slots) and the engage threshold is 1:
    // one execution of the emitted bytes must reach PLACED. *** The dry build never
    // engages, so it allocates nothing and the check asserts exactly that. ***
    if (!kDryMode) {
        const char* awhy = 0;
        if (!PrepareForTest(&awhy)) { SetDetail(detail, 2); return 0; }
    }
    SetEngageCount(1u);

    unsigned char* page = (unsigned char*)VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE,
                                                       PAGE_EXECUTE_READWRITE);
    if (!page) { SetDetail(detail, 3); return 0; }
    const unsigned pageVa = (unsigned)(ULONG_PTR)page;
    const unsigned offPad = 0x100u;
    unsigned fail = 0;

    const unsigned len = BuildStub(page, pageVa);
    if (len != kStubLength) fail = 4;
    EmitPad(page + offPad);
    // retarget ONLY the rel32 field, exactly as the installed stub resolves the
    // resume address - the instruction bytes themselves stay untouched.
    const unsigned fieldVa = pageVa + kStubOffJmpField;
    *(int*)(page + kStubOffJmpField) = (int)((pageVa + offPad) - (fieldVa + 4));
    if (!fail && !Rel32LandsOn(page, kStubOffJmpField, pageVa, pageVa + offPad)) fail = 5;
    FlushInstructionCache(GetCurrentProcess(), page, 0x1000);

    g_padEax = g_padEbx = g_padEsi = g_padEdi = g_padEbp = 0;
    g_padEsp = g_padFlags = 0;
    g_entryEsp = 0;
    g_runStubTarget = pageVa;
    g_stubEcx = kFakeArbiterVa;                  // *** the arbiter arrives in ECX ***
    const unsigned got = RunStub();
    if (!fail && got != kPadMarker) fail = 6;                     // the pad ran and returned
    if (!fail && g_padEax != kRtcValue) fail = 7;                 // the stolen instruction replayed
    if (!fail && ((g_padFlags >> 6) & 1u) != 1u) fail = 8;        // ZF, as set before the call
    if (!fail && (g_padFlags & 1u) != 1u) fail = 9;               // CF, as set before the call
    if (!fail && g_padEbx != kRegEbx) fail = 10;
    if (!fail && g_padEsi != kRegEsi) fail = 11;
    if (!fail && g_padEdi != kRegEdi) fail = 12;
    if (!fail && g_padEbp != kRegEbp) fail = 13;
    if (!fail && g_padEsp != g_entryEsp - 4u) fail = 14;          // stack-neutral (the return address)
    if (!fail && g_entries != 1u) fail = 15;                      // the handler really ran
    if (!fail && g_counted != 1u) fail = 16;                      // ... exactly once
    if (!fail && kDryMode) {
        // the dry build must NOT have engaged: the stub mechanics are what it proves
        if (g_phase != PHASE_COUNTING) fail = 17;
        else if (g_ptr != 0u) fail = 20;
        else if (FakeRead32(kFakeArbiterVa + kVecBeginOff) != 0u) fail = 21;
    } else if (!fail && g_phase != PHASE_PLACED) {
        fail = 17;                                                // ... with the arbiter from ECX
    }
    if (!fail && !kDryMode && FakeRead32(kFakeArbiterVa + kVecBeginOff) != g_ptr) fail = 18;
    if (!fail && !kDryMode && *(unsigned*)g_ptr != kFakeUidLo) fail = 19;  // the ROSTER uid, no call

    VirtualFree(page, 0, MEM_RELEASE);
    Uninstall();
    ResetModuleState();
    FakeFree();
    SetDetail(detail, fail);
    if (fail) {
        Log("STUBEXECSELFTEST detail=%u (4 build, 5 rel32, 6 marker, 7 replay, 8 ZF, 9 CF, "
            "10..13 registers, 14 stack, 15..19 handler + the ECX argument + the field-read pair)",
            fail);
    } else {
        Log("STUBEXECSELFTEST ok: the emitted %u bytes executed on this CPU with CF=ZF=1 set - EAX "
            "came back as 0x%08X (the stolen `mov eax, 0xEF73CF`), EBX/ESI/EDI/EBP were restored, "
            "the entry flags, the argument slot and the engine's ESP came back unchanged, and the "
            "handler ran the whole COUNTING->ARMED->PLACED path for the arbiter the stub pushed "
            "out of ECX, placing the roster uid read from a FIELD with no engine call at all",
            len, kRtcValue);
    }
    return fail ? 0 : 1;
}

unsigned ProductSessionStubExecSelfTest() {
    const unsigned savedRequired = g_productSessionRequired;
    const bool savedOverride = g_productSessionTestOverride;
    const unsigned savedHeld = g_productSessionHeld;
    const LssSessionStateV1 savedProvider = g_lssProductSessionTestStateV1;
    const int savedAnswers = g_lssProductSessionTestQueryAnswersV1;
    const Phase savedPhase = g_phase;
    const unsigned savedPtr = g_ptr, savedEntries = g_entries, savedCounted = g_counted;
    const unsigned savedPlacedGeneration = g_placedGeneration;
    const bool savedPairEverPublished = g_pairEverPublished;
    const unsigned savedRejected = g_candidatesRejected;
    const bool savedPairReady = g_pairReady;
    const unsigned savedStubTarget = g_runStubTarget, savedStubEcx = g_stubEcx;
    const unsigned savedPadEax = g_padEax, savedPadEbx = g_padEbx, savedPadEsi = g_padEsi;
    const unsigned savedPadEdi = g_padEdi, savedPadEbp = g_padEbp, savedPadEsp = g_padEsp;
    const unsigned savedPadFlags = g_padFlags, savedEntryEsp = g_entryEsp;
    unsigned char* page = (unsigned char*)VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE,
                                                       PAGE_EXECUTE_READWRITE);
    if (!page) return 1u;
    const unsigned pageVa = (unsigned)(ULONG_PTR)page;
    const unsigned offPad = 0x100u;
    const unsigned len = BuildStub(page, pageVa);
    unsigned fail = len == kStubLength ? 0u : 2u;
    EmitPad(page + offPad);
    *(int*)(page + kStubOffJmpField) = (int)((pageVa + offPad) -
                                             (pageVa + kStubOffJmpField + 4u));
    FlushInstructionCache(GetCurrentProcess(), page, 0x1000u);
    g_productSessionRequired = 1u;
    g_productSessionTestOverride = true;
    g_runStubTarget = pageVa;
    g_stubEcx = 0xDEADBEEFu;
    for (unsigned test = 0u; test < 3u && !fail; ++test) {
        LssSessionStateV1* s = &g_lssProductSessionTestStateV1;
        memset(s, 0, sizeof(*s));
        s->abi_version = LSS_SESSION_STATE_ABI_V1;
        s->struct_size = sizeof(*s);
        s->phase = LSS_SESSION_FROZEN;
        s->start_kind = LSS_START_LOCAL;
        s->global_mode = LSS_MODE_AI;
        s->generation = 14u;
        s->freeze_generation = test == 1u ? 13u : 14u;
        s->validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
        s->slots[0].kind = LSS_SLOT_AI_RANDOM;
        s->slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
        s->slots[0].level = 10u;
        s->slots[1].kind = LSS_SLOT_EMPTY;
        s->slots[1].fields = LSS_SLOT_HAS_KIND;
        g_lssProductSessionTestQueryAnswersV1 = 1;
        if (test == 0u) {
            s->start_kind = LSS_START_VANILLA_SEARCH;
            s->global_mode = LSS_MODE_VANILLA;
        } else if (test == 2u) {
            g_lssProductSessionTestQueryAnswersV1 = 0;
        }
        g_padEax = g_padEbx = g_padEsi = g_padEdi = g_padEbp = 0u;
        g_padEsp = g_padFlags = g_entryEsp = 0u;
        const unsigned heldBefore = g_productSessionHeld;
        const unsigned got = RunStub();
        if (got != kPadMarker || g_padEax != kRtcValue ||
            ((g_padFlags >> 6u) & 1u) != 1u || (g_padFlags & 1u) != 1u ||
            g_padEbx != kRegEbx || g_padEsi != kRegEsi || g_padEdi != kRegEdi ||
            g_padEbp != kRegEbp || g_padEsp != g_entryEsp - 4u ||
            g_productSessionHeld != heldBefore + 1u || g_entries != savedEntries ||
            g_counted != savedCounted || g_candidatesRejected != savedRejected ||
            g_phase != savedPhase || g_ptr != savedPtr || g_pairReady != savedPairReady ||
            g_placedGeneration != savedPlacedGeneration ||
            g_pairEverPublished != savedPairEverPublished)
            fail = 3u + test;
    }
    VirtualFree(page, 0, MEM_RELEASE);
    g_productSessionRequired = savedRequired;
    g_productSessionTestOverride = savedOverride;
    g_productSessionHeld = savedHeld;
    g_lssProductSessionTestStateV1 = savedProvider;
    g_lssProductSessionTestQueryAnswersV1 = savedAnswers;
    g_phase = savedPhase; g_ptr = savedPtr; g_pairReady = savedPairReady;
    g_placedGeneration = savedPlacedGeneration;
    g_pairEverPublished = savedPairEverPublished;
    g_entries = savedEntries; g_counted = savedCounted; g_candidatesRejected = savedRejected;
    g_runStubTarget = savedStubTarget; g_stubEcx = savedStubEcx;
    g_padEax = savedPadEax; g_padEbx = savedPadEbx; g_padEsi = savedPadEsi;
    g_padEdi = savedPadEdi; g_padEbp = savedPadEbp; g_padEsp = savedPadEsp;
    g_padFlags = savedPadFlags; g_entryEsp = savedEntryEsp;
    return fail;
}

// (4) Exercise free-region, ownership, executability and rel32 checks,
// including a reachable owned base different from the requested address.
int PageSelfTest(unsigned* detail) {
    SetDetail(detail, 0);
    void* a = VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    void* b = VirtualAlloc(0, 0x1000, MEM_RESERVE, PAGE_NOACCESS);      // reserved only
    if (!a || !b) { VirtualFree(a, 0, MEM_RELEASE); VirtualFree(b, 0, MEM_RELEASE);
                    SetDetail(detail, 1); return 0; }
    const unsigned av = (unsigned)(ULONG_PTR)a, bv = (unsigned)(ULONG_PTR)b;
    unsigned fail = 0;
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const unsigned gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000u;
    if (StubPageFree(av, 0x100)) fail = 2;                  // committed: NOT free
    else if (StubPageFree(bv, 0x100)) fail = 3;             // reserved: NOT free either
    void* p = AllocNear(0x00449544u, 0x100);
    if (!p) fail = 4;
    else {
        const unsigned pv = (unsigned)(ULONG_PTR)p;
        MEMORY_BASIC_INFORMATION mbi;
        if ((pv & (gran - 1u)) != 0u) fail = 5;             // must be a granule base
        else if (VirtualQuery(p, &mbi, sizeof(mbi)) == 0 || mbi.State != MEM_COMMIT ||
                 !(mbi.Protect & PAGE_EXECUTE_READWRITE)) fail = 6;
        else if (!StubInRel32Range(pv)) fail = 10;          // ... and REACHABLE from the site
        else if (!StubPageOurs(pv, 0x100)) fail = 11;       // ... and this module's own block
        else if (!VirtualFree(p, 0, MEM_RELEASE)) fail = 8;
        else {
            MEMORY_BASIC_INFORMATION m2;
            const int q = VirtualQuery(p, &m2, sizeof(m2)) ? 1 : 0;
            if (!q || !StubPageFree(pv, 0x100)) fail = 9;   // ... and it is free again
        }
    }
    // ---- the ACCEPTANCE RULE, on a real page of this process --------------------
    // A second allocation, so the cases above are not perturbed. It is allocated through
    // AllocNear, so it is guaranteed to be inside the window and RWX; everything asserted
    // below is then about the DECISION, not about where the kernel happened to put it.
    if (!fail) {
        void* q = AllocNear(0x00449544u, 0x100);
        if (!q) fail = 12;
        else {
            const unsigned qv = (unsigned)(ULONG_PTR)q;
            const char* why = 0;
            const unsigned asked = qv + 0x10000u;           // a request that was NOT honoured
            // A different returned base is valid when the owned page is executable and
            // reachable by the site rel32 jump.
            if (asked == qv) fail = 13;                     // the case must differ from the request
            else if (!StubInRel32Range(qv)) fail = 13;
            else if (!JudgeStubBase(asked, qv, 0x100u, &why)) fail = 13;
            // the same page judged as if it had come back OUT of the window: refused by name
            else if (StubInRel32Range(kSiteVa + kStubSearchSpan + 0x10000u)) fail = 14;
            else if (JudgeStubBase(qv, kSiteVa + kStubSearchSpan + 0x10000u, 0x100u, &why)) fail = 14;
            else if (!why || lstrcmpiA(why, kStubRejectRange) != 0) fail = 14;
            // ... and a page of ours that is NOT executable: refused by its own name
            else {
                DWORD old = 0;
                if (!VirtualProtect(q, 0x100, PAGE_READWRITE, &old)) fail = 15;
                else if (JudgeStubBase(qv, qv, 0x100u, &why)) fail = 16;
                else if (!why || lstrcmpiA(why, kStubRejectPage) != 0) fail = 16;
                else if (JudgeStubBase(qv, 0u, 0x100u, &why)) fail = 17;
                else if (!why || lstrcmpiA(why, kStubRejectNull) != 0) fail = 17;
            }
            VirtualFree(q, 0, MEM_RELEASE);
        }
    }
    VirtualFree(a, 0, MEM_RELEASE);
    VirtualFree(b, 0, MEM_RELEASE);
    SetDetail(detail, fail);
    if (fail) Log("PAGESELFTEST detail=%u (2 committed accepted, 3 reserved accepted, 4 AllocNear "
                  "found no free page near the site, 5 the returned address is not a granule base, "
                  "6 the stub page is not committed PAGE_EXECUTE_READWRITE, 8 VirtualFree failed, "
                  "9 the page is not MEM_FREE again after the release, 10 the page AllocNear "
                  "returned is outside the site's rel32 window, 11 StubPageOurs rejected it, "
                  "12 the second AllocNear failed, 13 a base that differs from the request but is "
                  "in range was NOT accepted (false refusal), 14 an out-of-window base "
                  "was accepted or refused without its own name, 15 VirtualProtect failed, "
                  "16 a page of ours that is not executable was accepted or not named, "
                  "17 a null base was accepted or not named)", fail);
    else Log("PAGESELFTEST ok: StubPageFree refuses a committed page and a reserved one; AllocNear "
             "returns a granule-aligned, committed PAGE_EXECUTE_READWRITE page that is INSIDE the "
             "site's rel32 window and is this module's own allocation, MEM_FREE before the "
             "allocation and MEM_FREE again after the release; a base that DIFFERS from the one "
             "that was asked for is ACCEPTED when it is in range and ours, an "
             "out-of-window base is refused as %s, a page that is not executable as %s and a null "
             "base as %s - the module only ever patches a jump to a page it proved free, reachable "
             "and its own", kStubRejectRange, kStubRejectPage, kStubRejectNull);
    return fail ? 0 : 1;
}

// ---- THE DELAY CONFIGURATION AND GATE CHECK --------------------------------------
// Covers, in one place: the default (no delay -> the gate says "go" immediately), the
// delay honoured (before its deadline "hold", at and after it "go"), the malformed and
// out-of-range values read from REAL files in the workspace, a missing file, and that a
// zero delay can never set the "delayed" state.
// The self-test's own way to arm the delay without a file. Declared here because the
// check below uses it and its definition follows the check.
void SetEngageDelayForTest(unsigned ms, unsigned readyAt) {
    g_engageDelayMs = ms;
    g_engageDelaySet = (ms != 0u);
    g_engageDelaySrc = (ms != 0u) ? "test" : "unset";
    g_engageReadyAt = (DWORD)readyAt;
    g_engageDelaySatisfied = false;
}

int ConfigSelfTest(unsigned* detail) {
    int r = 1;
    const unsigned savedMs = av::g_engageDelayMs;
    const bool savedSet = av::g_engageDelaySet;
    const char* savedSrc = av::g_engageDelaySrc;
    const DWORD savedReady = av::g_engageReadyAt;

    do {
        // ---- 1. the DEFAULT: no delay means the gate is open, at any clock ----------
        SetEngageDelayForTest(0u, 0u);
        if (!EngageDelaySatisfied()) { r = 2; break; }
        if (av::g_engageDelaySet) { r = 3; break; }                 // 0 must never read as "set"
        av::g_engageNowOverride = 1u;                                // even a nonsensical clock
        if (!EngageDelaySatisfied()) { r = 4; break; }
        av::g_engageNowOverride = 0u;

        // ---- 2. the gate's three states, on a supplied clock ------------------------
        SetEngageDelayForTest(5000u, 10000u);                  // ready at 10000
        if (av::g_engageDelayMs != 5000u || !av::g_engageDelaySet) { r = 5; break; }
        if (EngageDelaySatisfiedAt(9999u)) { r = 6; break; }     // one ms early: HOLD
        if (!EngageDelaySatisfiedAt(10000u)) { r = 7; break; }   // exactly at: GO
        if (!EngageDelaySatisfiedAt(10001u)) { r = 8; break; }   // past: GO
        // The wrap case, asserted the way it actually is: with the deadline near the top
        // of the tick range, a clock just past the wrap is AFTER it (a signed difference
        // is what makes that come out right), and a clock just before is not.
        SetEngageDelayForTest(5000u, 0xFFFFFFF0u);              // deadline before the wrap
        if (!EngageDelaySatisfiedAt(100u)) { r = 9; break; }     // 100 after 0xFFFFFFF0
        SetEngageDelayForTest(5000u, 1000u);
        if (EngageDelaySatisfiedAt(100u)) { r = 25; break; }     // 100 before 1000: HOLD

        // ---- 3. a REAL file: absent -> no delay ------------------------------------
        SetEngageDelayForTest(0u, 0u);
        // The test path is derived from the PRODUCTION resolution, so this section is only
        // meaningful once that has run. A failure to build it is its own code (26), never a
        // silent pass.
        if (!BuildTestConfigPath()) { r = 26; break; }
        DeleteFileA(av::g_testConfigPath);
        LoadEngageDelayAt(av::g_testConfigPath);
        if (av::g_engageDelayMs != 0u || av::g_engageDelaySet) { r = 10; break; }
        if (lstrcmpA(av::g_engageDelaySrc, "config_absent") != 0) { r = 11; break; }

        // ---- 4. a REAL file: malformed values all fall back to no delay -------------
        const char* bad[] = {
            "[engage]\ndelay_ms=abc\n",
            "[engage]\ndelay_ms=\n",
            "[engage]\ndelay_ms=-5\n",
            "[engage]\ndelay_ms=1.5\n",
            "[engage]\ndelay_ms=15s\n",
            "[engage]\ndelay_ms=99999999\n",     // above av::kEngageDelayMaxMs
            "[other]\ndelay_ms=100\n",           // wrong section
            "[engage]\nother=100\n",             // wrong key
            "delay_ms=100\n",                    // no section at all
        };
        for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
            if (!WriteTestConfig(bad[i])) { r = 12; break; }
            LoadEngageDelayAt(av::g_testConfigPath);
            if (av::g_engageDelayMs != 0u || av::g_engageDelaySet) { r = 13; break; }
            if (lstrcmpA(av::g_engageDelaySrc, "unset") == 0) { r = 14; break; }  // must NAME it
        }
        if (r != 1) break;

        // ---- 5. a REAL file: a valid delay is read and armed ------------------------
        if (!WriteTestConfig("[engage]\ndelay_ms=15000\n")) { r = 15; break; }
        LoadEngageDelayAt(av::g_testConfigPath);
        if (av::g_engageDelayMs != 15000u) { r = 16; break; }
        if (!av::g_engageDelaySet) { r = 17; break; }
        if (lstrcmpA(av::g_engageDelaySrc, "config_file") != 0) { r = 18; break; }
        if (av::g_engageReadyAt != av::g_engageLoadedAt + 15000u) { r = 19; break; }

        // Zero is a valid configured value.
        if (!WriteTestConfig("[engage]\ndelay_ms=0\n")) { r = 20; break; }
        LoadEngageDelayAt(av::g_testConfigPath);
        if (av::g_engageDelayMs != 0u || av::g_engageDelaySet) { r = 21; break; }
        if (lstrcmpA(av::g_engageDelaySrc, "config_zero") != 0) { r = 22; break; }

        // ---- 6. the file's own limits: a huge file is bounded, not walked -----------
        if (!WriteTestConfig("[engage]\ndelay_ms=600000\n")) { r = 23; break; }   // the max
        LoadEngageDelayAt(av::g_testConfigPath);
        if (av::g_engageDelayMs != av::kEngageDelayMaxMs) { r = 24; break; }
    } while (false);

    DeleteFileA(av::g_testConfigPath);
    av::g_engageDelayMs = savedMs;
    av::g_engageDelaySet = savedSet;
    av::g_engageDelaySrc = savedSrc;
    av::g_engageReadyAt = savedReady;
    g_engageDelaySatisfied = false;
    av::g_engageNowOverride = 0u;
    SetDetail(detail, (unsigned)r);
    return r == 1 ? 1 : 0;
}

// ===========================================================================
// 9b. Verify the exact resolved carrier path and the reader together.
//
// Resolve the carrier and exercise an isolated fixture and two decoy paths.
// Verify the real carrier stays unchanged in existence, content and metadata,
// including when the fixture is absent or a decoy resembles the target path.

// Witness the operator carrier without modifying it. Absence must remain
// absence; a present file must retain its bytes and creation/write metadata.
const unsigned kAvSha256HexLen = 64u;

// Hash the file with the system CryptoAPI SHA-256 provider.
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

struct AvRealFileWitness {
    bool     present;
    char     sha256[kAvSha256HexLen + 1u];
    unsigned sizeLow, sizeHigh;
    unsigned createdLow, createdHigh;
    unsigned writtenLow, writtenHigh;
};

// false = the file could NOT be witnessed (an unresolved path, a directory, an unreadable file):
// that is its own named failure, never silently read as "absent".
bool CaptureAvRealFile(const char* path, AvRealFileWitness* w) {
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
bool SameAvRealFilePresence(const AvRealFileWitness& a, const AvRealFileWitness& b) {
    return a.present == b.present;
}
// ... then the BYTES, i.e. the product state itself (size and SHA-256; vacuous while absent) ...
bool SameAvRealFileBytes(const AvRealFileWitness& a, const AvRealFileWitness& b) {
    if (a.present != b.present) return false;
    if (!a.present) return true;
    return a.sizeLow == b.sizeLow && a.sizeHigh == b.sizeHigh &&
           lstrcmpA(a.sha256, b.sha256) == 0;
}
// ... and the METADATA, which is what tells "untouched" from "deleted and rewritten identically".
bool SameAvRealFileTimes(const AvRealFileWitness& a, const AvRealFileWitness& b) {
    if (a.present != b.present) return false;
    if (!a.present) return true;
    return a.createdLow == b.createdLow && a.createdHigh == b.createdHigh &&
           a.writtenLow == b.writtenLow && a.writtenHigh == b.writtenHigh;
}
// ... and the whole difference between two sightings, as the failure code the legend names:
// 0 = identical, 20 = its EXISTENCE changed, 21 = its BYTES changed, 22 = its METADATA changed.
unsigned AvRealFileDifference(const AvRealFileWitness& a, const AvRealFileWitness& b) {
    if (!SameAvRealFilePresence(a, b)) return 20u;
    if (!SameAvRealFileBytes(a, b)) return 21u;
    if (!SameAvRealFileTimes(a, b)) return 22u;
    return 0u;
}
// ... and the drift re-read from disk NOW: 17 = the carrier could not be witnessed at all (an
// unreadable file, an unresolved path), otherwise the difference above. Used twice - while the
// fixtures exist and after the seam is closed.
unsigned AvCarrierDrift(const AvRealFileWitness& before) {
    AvRealFileWitness now = { false, "", 0u, 0u, 0u, 0u, 0u, 0u };
    if (!CaptureAvRealFile(av::g_engageConfigPath, &now)) return 17u;
    return AvRealFileDifference(before, now);
}

int ConfigPathSelfTest(unsigned* detail, char* text, unsigned cap) {
    int r = 1;
    char shown[192];
    shown[0] = '\0';
    char siblingPath[MAX_PATH];
    siblingPath[0] = '\0';
    char parentPath[MAX_PATH];
    parentPath[0] = '\0';
    bool cfgWitnessValid = false;
    AvRealFileWitness cfgBefore = { false, "", 0u, 0u, 0u, 0u, 0u, 0u };
    AvRealFileWitness cfgAfter  = { false, "", 0u, 0u, 0u, 0u, 0u, 0u };

    if (!ResolveEngageConfigPath() || !av::g_engageConfigPathOk) {
        SetDetail(detail, 2u);
        return 0;
    }
    lstrcpynA(shown, av::g_engageConfigPath, sizeof(shown));

    // THE WITNESS, TAKEN BEFORE ANYTHING IS WRITTEN: the operator's own
    // carrier, in whichever state it is in. It must be WITNESSABLE at all (code 17) - an unresolved
    // path, a directory or an unreadable file is a failure of the RUN, and never a reason to create
    // anything. Nothing below moves, writes, deletes or creates this file.
    if (!CaptureAvRealFile(av::g_engageConfigPath, &cfgBefore)) {
        CarryDetail(detail, text, cap, shown);
        SetDetail(detail, 17u);
        return 0;
    }
    cfgWitnessValid = true;

    do {
        // ---- (c) the resolved path IS the documented one - asserted FIRST, before any file is
        // written, by REBUILDING it and comparing whole strings, which is what the requirement
        // means. --------------
        //
        // Reconstruct the expected path from its workspace component and relative
        // carrier path, then compare the complete strings. A suffix alone cannot
        // distinguish a correct workspace root from a truncated parent root.
        const char* marker = "\\dow2-last-stand\\";
        const unsigned mlen = (unsigned)lstrlenA(marker);
        const char* at = 0;
        for (const char* p = av::g_engageConfigPath; *p; ++p) {
            bool same = true;
            bool fits = true;
            for (unsigned i = 0; i < mlen; ++i) {
                if (p[i] == '\0') { fits = false; break; }
                char a = p[i], b = marker[i];
                if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
                if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
                if (a != b) { same = false; break; }
            }
            if (!fits) break;                       // the path ends: no further match is possible
            if (same) { at = p; break; }
        }
        if (!at) { r = 3; break; }
        char expected[MAX_PATH];
        expected[0] = '\0';
        {
            const unsigned head = (unsigned)(at - av::g_engageConfigPath);   // drive + projects
            const unsigned need = head + mlen + (unsigned)lstrlenA(av::kEngageConfigRelPath) + 1u;
            if (need < sizeof(expected)) {
                for (unsigned i = 0; i < head; ++i) expected[i] = av::g_engageConfigPath[i];
                expected[head] = '\0';
                lstrcatA(expected, marker);
                lstrcatA(expected, av::kEngageConfigRelPath);
            }
        }
        if (!expected[0] || lstrcmpiA(expected, av::g_engageConfigPath) != 0) { r = 8; break; }

        // Arm only a closed seam derived from the resolved workspace root. Its fixture
        // and decoys remain inside the scratch tree.
        if (EngageFixturePath() != 0) { r = 19; break; }
        if (!BuildEngageFixturePath()) { r = 19; break; }
        g_engageFixtureOn = true;
        if (!BuildEngageDecoyPaths(siblingPath, sizeof(siblingPath), parentPath, sizeof(parentPath))) {
            r = 19;
            break;
        }

        // ---- (a) a file at the SEAM, with a non-zero delay ----------------------
        if (!WriteTestConfigAt(EngageFixturePath(), "[engage]\ndelay_ms=17000\n")) { r = 4; break; }
        // ---- (b) two OTHER files, each with a different delay, that must be INVISIBLE:
        // a SIBLING in the same directory, and one carrying the seam's own leaf one directory
        // UP (the shape of the defunct path: a middle component dropped). The reader opens the
        // exact path it is handed and nothing else, so 29000 and 31000 must never come back.
        if (!WriteTestConfigAt(siblingPath, "[engage]\ndelay_ms=29000\n")) { r = 18; break; }
        if (!WriteTestConfigAt(parentPath, "[engage]\ndelay_ms=31000\n")) { r = 18; break; }
        LoadEngageDelayAt(EngageFixturePath());
        if (av::g_engageDelayMs == 29000u || av::g_engageDelayMs == 31000u) {
            CarryDetail(detail, text, cap, shown);           // another file was read
            SetDetail(detail, 5u);
            r = 5;
            break;
        }
        if (!av::g_engageDelaySet || av::g_engageDelayMs != 17000u) {
            CarryDetail(detail, text, cap, shown);
            SetDetail(detail, 6u);
            r = 6;
            break;
        }
        if (lstrcmpA(av::g_engageDelaySrc, "config_file") != 0) {
            CarryDetail(detail, text, cap, shown);
            SetDetail(detail, 7u);
            r = 7;
            break;
        }
        // ---- the PRODUCTION reader reads the PRODUCTION path -------------------
        // ... measured by AGREEMENT, because the operator's file is never written by this check:
        // `LoadEngageDelay()` (the production resolver) and `LoadEngageDelayAt(g_engageConfigPath)`
        // (the resolved path itself) must report the same delay, the same "set" flag and the same
        // source - whatever the operator's carrier holds, including nothing at all.
        LoadEngageDelay();
        const unsigned prodMs = av::g_engageDelayMs;
        const bool prodSet = av::g_engageDelaySet;
        const char* prodSrc = av::g_engageDelaySrc;
        LoadEngageDelayAt(av::g_engageConfigPath);
        if (av::g_engageDelayMs != prodMs || av::g_engageDelaySet != prodSet) {
            CarryDetail(detail, text, cap, shown);
            SetDetail(detail, 6u);
            r = 6;
            break;
        }
        if (lstrcmpA(av::g_engageDelaySrc, prodSrc) != 0) {
            CarryDetail(detail, text, cap, shown);
            SetDetail(detail, 7u);
            r = 7;
            break;
        }
        // ---- (d) the DECOY files are IGNORED even when the seam's file is ABSENT:
        // `config_absent` is what the module reports, so a stray file - a sibling, or one carrying
        // the seam's own leaf one directory up - can never be mistaken for "the operator asked for
        // no delay". --------------------------------------------------------------
        DeleteFileA(EngageFixturePath());
        LoadEngageDelayAt(EngageFixturePath());
        if (av::g_engageDelayMs != 0u || av::g_engageDelaySet) {
            CarryDetail(detail, text, cap, shown);
            SetDetail(detail, 5u);
            r = 5;
            break;
        }
        if (lstrcmpA(av::g_engageDelaySrc, "config_absent") != 0) {
            CarryDetail(detail, text, cap, shown);
            SetDetail(detail, 14u);
            r = 14;
            break;
        }
    } while (false);

    // THE OPERATOR'S CARRIER, RE-READ WHILE THE FIXTURES EXIST: the witness
    // is compared here as well, so a write that had escaped the seam is caught at the point it
    // happened - not only by the comparison after the cleanup.
    if (cfgWitnessValid) {
        const unsigned mid = AvCarrierDrift(cfgBefore);
        if (mid && r == 1) r = (int)mid;
    }

    // Cleanup removes EXACTLY what this check created, and NOTHING else. In particular it never
    // touches the operator's own carrier: this check no longer displaces it, so there is nothing to
    // store and nothing to restore (detail codes 9 and 11 are RETIRED with the standby file), and
    // a lost operator file is now impossible by construction rather than by a restore a killed host
    // could skip. The seam is closed, its scratch file removed, and both decoys - inside the
    // scratch tree - removed with it.
    DisarmEngageFixture();
    DeleteFileA(siblingPath);
    DeleteFileA(parentPath);

    // After cleanup, recheck carrier existence, bytes and metadata; retain the
    // first failure so it identifies the original refusal.
    if (cfgWitnessValid) {
        if (!CaptureAvRealFile(av::g_engageConfigPath, &cfgAfter)) {
            if (r == 1) r = 17;
        } else {
            const unsigned diff = AvRealFileDifference(cfgBefore, cfgAfter);
            if (diff && r == 1) r = (int)diff;
        }
    }
    Log("AV_CARRIER_WITNESS self_test=1 path=%s present=%u->%u sha256=%s->%s bytes=%u "
        "existence_same=%u bytes_same=%u times_same=%u fixture=%s\\%s\\%s disarmed=%u "
        "(no self-test fixture body was written to the operator's own carrier)",
        av::g_engageConfigPathOk ? av::g_engageConfigPath : "(unresolved)",
        (cfgWitnessValid && cfgBefore.present) ? 1u : 0u,
        (cfgWitnessValid && cfgAfter.present) ? 1u : 0u,
        cfgWitnessValid ? (cfgBefore.present ? cfgBefore.sha256 : "(absent)") : "(unwitnessed)",
        !cfgWitnessValid ? "(unwitnessed)" : (cfgAfter.present ? cfgAfter.sha256 : "(absent)"),
        cfgWitnessValid ? cfgBefore.sizeLow : 0u,
        (cfgWitnessValid && SameAvRealFilePresence(cfgBefore, cfgAfter)) ? 1u : 0u,
        (cfgWitnessValid && SameAvRealFileBytes(cfgBefore, cfgAfter)) ? 1u : 0u,
        (cfgWitnessValid && SameAvRealFileTimes(cfgBefore, cfgAfter)) ? 1u : 0u,
        kEngageFixtureBaseLeaf, kEngageFixtureSubLeaf, kEngageFixtureLeaf,
        (g_engageFixturePath[0] == '\0') ? 1u : 0u);
    // Leave the module exactly as this check found it: the delay lives on the next load - and the
    // last read is the PRODUCTION one, so this line re-reads the real carrier and never a fixture.
    LoadEngageDelay();
    CarryDetail(detail, text, cap, shown);
    SetDetail(detail, (unsigned)r);
    return r == 1 ? 1 : 0;
}

} // namespace av

// ===========================================================================
// exports
// ===========================================================================
// ---- the engagement-delay accessors (read by the host and the verifier) ------------
extern "C" __declspec(dllexport) int AvConfigSelfTest(unsigned* detail) {
    return av::ConfigSelfTest(detail);
}
// The RESOLVED-PATH check: proves the module reads the DOCUMENTED absolute path, that a file
// there with a non-zero delay is honoured, and that the wrong path is ignored. `text` receives
// the resolved absolute path for the host's report.
extern "C" __declspec(dllexport) int AvConfigPathSelfTest(unsigned* detail, char* text, unsigned cap) {
    return av::ConfigPathSelfTest(detail, text, cap);
}
// THE BOUNDARY'S OWN REPORT : WHY the log path was accepted or refused,
// for a reader that has no log file to read (a refusal writes nothing at all).  "dll_dir" is the
// ordinary case, "dll_dir_steam_allowed" is the module's own directory inside an installation, and
// "refused_steam" is every other Steam path - the branch that is still refused by name.
extern "C" __declspec(dllexport) const char* AvLogReason() { return av::g_logReason; }
extern "C" __declspec(dllexport) unsigned AvLogRefused() { return av::g_logRefused; }
// The two predicates, exported so a host can ask the SAME rule the write path obeys.
extern "C" __declspec(dllexport) unsigned AvSteamPath(const char* p) {
    return av::SteamPath(p) ? 1u : 0u;
}
extern "C" __declspec(dllexport) unsigned AvUnderSelfDir(const char* p) {
    return av::UnderSelfDir(p) ? 1u : 0u;
}

extern "C" __declspec(dllexport) int AvSelfTest(char* detail, unsigned cap) {

    return av::SelfTest(detail, cap);
}
extern "C" __declspec(dllexport) int AvEngineSelfTest(unsigned* detail) {
    return av::EngineSelfTest(detail);
}
extern "C" __declspec(dllexport) int AvCreationReserveSelfTest(unsigned* detail) {
    av::SetDetail(detail, 0u);
    if (!av::FakeAlloc()) { av::SetDetail(detail, 369u); return 0; }
    const unsigned failure = av::RunCreationReserveCases();
    av::ResetModuleState();
    av::FakeFree();
    av::SetDetail(detail, failure);
    return failure == 0u;
}
extern "C" __declspec(dllexport) int AvStubExecSelfTest(unsigned* detail) {
    return av::StubExecSelfTest(detail);
}
extern "C" __declspec(dllexport) int AvPageSelfTest(unsigned* detail) {
    return av::PageSelfTest(detail);
}
extern "C" __declspec(dllexport) int AvInstall() { return av::Install() ? 1 : 0; }
extern "C" __declspec(dllexport) void AvUninstall() { av::Uninstall(); }
extern "C" __declspec(dllexport) unsigned AvEntries() { return av::g_entries; }
extern "C" __declspec(dllexport) unsigned AvCounted() { return av::g_counted; }
extern "C" __declspec(dllexport) unsigned AvPlaced() { return av::g_placed; }
extern "C" __declspec(dllexport) unsigned AvSkipped() { return av::g_skipped; }
extern "C" __declspec(dllexport) unsigned AvRefusals() { return av::g_refused; }
extern "C" __declspec(dllexport) unsigned AvReverts() { return av::g_reverts; }
extern "C" __declspec(dllexport) unsigned AvLost() { return av::g_lost; }
extern "C" __declspec(dllexport) unsigned AvPhase() { return (unsigned)av::g_phase; }
extern "C" __declspec(dllexport) int AvInstalled() { return av::g_installed ? 1 : 0; }
extern "C" __declspec(dllexport) unsigned AvProductSessionGateSelfTest() {
    using namespace av;
    const unsigned policy = LssProductSessionGateSelfTestV1();
    if (policy) return policy;

    const unsigned savedRequired = g_productSessionRequired;
    const bool savedOverride = g_productSessionTestOverride;
    const unsigned savedEntries = g_entries;
    const unsigned savedHeld = g_productSessionHeld;
    g_productSessionRequired = 1u;
    g_productSessionTestOverride = true;
    memset(&g_lssProductSessionTestStateV1, 0, sizeof(g_lssProductSessionTestStateV1));
    g_lssProductSessionTestStateV1.abi_version = LSS_SESSION_STATE_ABI_V1;
    g_lssProductSessionTestStateV1.struct_size = sizeof(LssSessionStateV1);
    g_lssProductSessionTestStateV1.phase = LSS_SESSION_EDITABLE;
    g_lssProductSessionTestStateV1.start_kind = LSS_START_NONE;
    AvTickHandler(0xDEADBEEFu);
    const bool heldBeforeCounter = g_entries == savedEntries && g_productSessionHeld == savedHeld + 1u;
    const unsigned nativeReplay = ProductSessionStubExecSelfTest();
    g_productSessionRequired = savedRequired;
    g_productSessionTestOverride = savedOverride;
    g_productSessionHeld = savedHeld;
    return heldBeforeCounter && nativeReplay == 0u ? 0u : (nativeReplay ? 20u + nativeReplay : 11u);
}
extern "C" __declspec(dllexport) unsigned AvEngageCount() { return av::kEngageCount; }
extern "C" __declspec(dllexport) unsigned AvArbiter() { return av::g_arbiter; }
extern "C" __declspec(dllexport) unsigned AvVectorPointer() { return av::g_ptr; }
extern "C" __declspec(dllexport) int AvPairReady() { return av::g_pairReady ? 1 : 0; }
// The refusal counter's own name, for the host's report (the string lives in this
// module's data, so it is copied into the caller's buffer).
extern "C" __declspec(dllexport) unsigned AvRefuseReason(char* out, unsigned cap) {
    const char* s = av::g_refuseReason ? av::g_refuseReason : "none";
    unsigned i = 0;
    if (!out || cap == 0) return 0;
    for (; s[i] && i + 1 < cap; ++i) out[i] = s[i];
    out[i] = '\0';
    return i;
}
// Builds the stub into the caller's buffer at the caller's address and reports its
// length, so the static verifier's trace runs on the real bytes.
extern "C" __declspec(dllexport) unsigned AvBuildStub(unsigned char* out, unsigned stubVa) {
    return av::BuildStub(out, stubVa);
}
// Self-test only: repoints the allocator pair so every path of guard 6 can be
// driven. Nothing in the game calls this; the game path always resolves the two
// export names from STLPort.dll itself.
extern "C" __declspec(dllexport) void AvTestSetAllocator(void* alloc, void* dealloc) {
    av::g_allocFn = (av::AllocFn)alloc;
    av::g_deallocFn = (av::DeallocFn)dealloc;
    av::g_allocForced = true;
}
// Self-test only: shortens the counting phase so a case can reach the engage path
// without spending kEngageCount calls on it. The game never calls it.
extern "C" __declspec(dllexport) void AvTestSetEngageCount(unsigned n) { av::SetEngageCount(n); }
// A dry build counts indefinitely and never engages.
extern "C" __declspec(dllexport) int AvDryMode() { return av::kDryMode; }

#if defined(LSS_UNIFIED_RUNTIME)
namespace lss { namespace runtime {
ComponentStatus StartLobbyPlayerValidation(const RuntimeContext& context) {
    if (!context.runtime_module || !context.startup_settings)
        return {ComponentState::Failed, "lobby_player_validation_context_missing"};
    HMODULE self = 0;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            (LPCSTR)(void*)&StartLobbyPlayerValidation, &self) || self != context.runtime_module)
        return {ComponentState::Failed, "lobby_player_validation_module_mismatch"};

    char flag[8] = {};
    if (GetEnvironmentVariableA("LSS_PLAYER_VALIDATION_SELFTEST", flag, sizeof(flag)) > 0)
        return {ComponentState::SelfTestOnly, "lobby_player_validation_selftest_only"};
    av::g_moduleInstance = context.runtime_module;
    if (av::Install()) return {ComponentState::Ready, "lobby_player_validation_ready"};
    return {ComponentState::Failed, av::g_refuseReason && av::g_refuseReason[0]
        ? av::g_refuseReason : "lobby_player_validation_install_failed"};
}
ComponentStatus StopLobbyPlayerValidation() {
    if (av::g_uninstallComplete)
        return {ComponentState::Stopped, "lobby_player_validation_stopped"};
    // Published native roster storage can outlive an engine snapshot. Retain
    // it and the pinned image unless its full custody has been proved.
    if (av::g_pairEverPublished || av::g_phase == av::PHASE_PLACED || av::g_arbiter != 0u) {
        if (!av::RestoreHooksAndDrain())
            return {ComponentState::Failed, "lobby_player_validation_hook_drain_failed"};
        return {ComponentState::Failed, "lobby_player_validation_published_custody_retained"};
    }
    av::Uninstall();
    return av::g_uninstallComplete
        ? ComponentStatus{ComponentState::Stopped, "lobby_player_validation_stopped"}
        : ComponentStatus{ComponentState::Failed, "lobby_player_validation_hook_drain_failed"};
}
} } // namespace lss::runtime
#else
BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        av::g_moduleInstance = module;
        DisableThreadLibraryCalls(0);
        char flag[8];
        flag[0] = '\0';
        if (GetEnvironmentVariableA("LSS_PLAYER_VALIDATION_SELFTEST", flag, sizeof(flag)) > 0) {
            // Focused host mode suppresses auto-install and runs only its fixture.
            if (lstrcmpiA(flag, "focused") != 0) {
                char detail[192];
                const int ok = av::SelfTest(detail, sizeof(detail));
                av::LogInit();
                av::Log("SELFTEST %s detail=%s dry=%d", ok ? "ok" : "FAILED", detail, av::kDryMode);
            }
            return TRUE;
        }
        av::Install();
    } else if (reason == DLL_PROCESS_DETACH) {
        av::Uninstall();
    }
    return TRUE;
}
#endif
