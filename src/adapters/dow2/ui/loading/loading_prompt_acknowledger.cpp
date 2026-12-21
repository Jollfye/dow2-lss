// ===========================================================================
//  loading prompt acknowledger - answer the loading screen's own prompt through the engine's own handler
// ===========================================================================
//
// The loading driver can wait for a panel key event while the arbitrator is
// absent. The adapter acknowledges eligible local loading through the panel's
// own event handler rather than writing the panel's gate byte directly.
//
// GameLoadPanel::OnEvent (0x004A130D, vtable slot 9) clears the gate byte
// only in panel state 3 for a type-3 key event in the accepted code ranges.
// It writes [panel+0x34] = 0 and returns AL = 1.
//
// THIS MODULE IS ONE KEYPRESS'S WORTH OF BEHAVIOUR AND NOTHING MORE. It hooks the CONTINUATION of
// the gate test, 0x004228C2 - the six bytes `74 0a 80 78 34 00` (`je 0x004228CE` + the deciding
// `cmp byte [eax+0x34],0`), whose replay semantics are proven byte-for-byte by the game-state telemetry's own
// window five bytes earlier (section 1) - and, when the panel is up and waiting, it CALLS THE
// ENGINE'S OWN `OnEvent` with a synthesized
//   { int type = 3; int pad = 0; int code = 0x20; }   (SPACE, inside the accepted range)
// and one stack argument pointing at it, exactly as the engine's own input path would.
//
// WHY THE CONTINUATION AND NOT 0x004228BD: the game-state telemetry's read-only probe owns 0x004228BD in every
// instrumented case and the loader injects the game-state telemetry FIRST, so a hook there could never install
// beside the telemetry that proves the effect; 0x004228C2 is where that game-state telemetry's trampoline
// RESUMES. Section 1 has the measurement, and both windows are install guards.
//
// WHAT IS WRITTEN, AND WHAT IS NOT
//   * The module NEVER writes the gate byte. The whole point is that the effect is exactly "the
//     player pressed a key": the ONLY code that clears `[panel+0x34]` here is the engine's own
//     `c6 41 34 00` at 0x004A133C. The module only reads that byte (before and after the call, to
//     prove the effect).
//   * No engine state is written, no game value is written, no field is patched.
//   * The ONLY bytes this module changes are its own SIX hook bytes at 0x004228C2 (replaced by
//     `E9 rel32` to a near-allocated stub) and they are restored byte-for-byte on unload, with a
//     read-back that is counted in the summary.
//
// ===========================================================================
//  1. THE SITE: 0x004228C2, the continuation of the panel test in the loading driver 0x00422862
// ===========================================================================
//   00422862  51 51 53 55            push ecx / push ecx / push ebx / push ebp
//   00422866  8b 6c 24 14            mov  ebp,[esp+0x14]      ; EBP = ARG1: the driver's CONTEXT
//                                                                 struct - NOT a frame base
//   0042286a  8b 45 04               mov  eax,[ebp+4]         ; [ebp+4] = the GameObj
//   ...
//   00422895  8b 80 a0 01 00 00      mov  eax,[eax+0x1A0]     ; the LoadArbitrator
//   0042289B  85 c0                  test eax,eax
//   0042289D  74 1e                  je   0x004228BD          ; NULL arbiter (LAST STAND) -> this arm
//   ...
//   004228BD  8b 45 08               mov  eax,[ebp+8]         ; THE GAME-STATE TELEMETRY'S WINDOW (5 bytes)
//   004228C0  85 c0                  test eax,eax             ; ZF feeds the `je` below
//   004228C2  74 0a                  je   0x004228CE          <-- THE SITE (6 bytes stolen)
//   004228C4  80 78 34 00            cmp  byte [eax+0x34],0   <-- inside the stolen window
//   004228C8  0f 85 d1 00 00 00      jne  0x0042299F          <-- THE RESUME (WAIT; no timeout)
//   004228CE  68 4c a6 08 01         push 0x0108A64C          ; "5 GameObj::m_loadState = LOAD_Done"
//   004228D9  8b 45 04 / c7 40 34 04 00 00 00                  ; m_loadState = 4
//
// The stolen window is TWO WHOLE INSTRUCTIONS (`je rel8` + `cmp byte [eax+0x34],0`), so nothing is
// cut in half and the replay is exact.
//
// The game-state telemetry may own 0x004228BD..0x004228C1. This hook starts at its
// continuation 0x004228C2, so both paths can coexist; both windows are guarded.
//
// WHY EBP IS THE CONTEXT: `mov ebp,[esp+0x14]` at 0x00422866 loads ARG1 (the driver is
// `__stdcall`-shaped here, so EBP is a data pointer, not a frame base), and the verifier proves
// nothing writes EBP between that load and the site - which is why `[ebp+8]` is the panel and
// `[ebp+4]` is the GameObj the Done block writes `m_loadState` into.
//
// THE ZF HAZARD, TWICE. The stolen window decides the driver's whole outcome from FLAGS, and both
// of its instructions are flag consumers:
//   * `je 0x004228CE` reads the ZF the ENGINE's `test eax,eax` at 0x004228C0 set (or, with the
//     game-state telemetry installed, the ZF its replayed copy set), so the stub replays `mov eax,[ebp+8];
//     test eax,eax` and then branches itself;
//   * `jne 0x0042299F` at the resume reads the ZF of `cmp byte [eax+0x34],0`, so the stub replays
//     that compare IMMEDIATELY before jumping to 0x004228C8.
// A stub that reached either continuation without replaying would hand the driver whatever flags
// the intervening C call left - LOAD_Done or WAIT at random. The executed-stub self-test decides
// both by measurement: the fake engine handler it calls is emitted with `xor eax,eax` (ZF = 1) at
// its end, and the test requires the RESUME probe for a non-NULL panel and the DONE probe for a
// NULL one, plus both ZF outcomes of the replayed compare.
//
// ===========================================================================
//  2. THE CALL: the engine's own GameLoadPanel::OnEvent, and nothing else
// ===========================================================================
//   0x004A130D  GameLoadPanel::OnEvent   (slot 9 of vtable 0x0109865C, offset 0x24)
//
//   004a130d  cmp dword [ecx+0x30],3    ; the panel must be in state 3
//   004a1311  jne 0x004a1344            ; -> return 0
//   004a1313  mov eax,[esp+4]           ; ARG1: the event object (type/pad/code)
//   004a1317  cmp dword [eax],3         ; event TYPE == 3
//   004a131a  jne 0x004a132b
//   004a131c  mov edx,[eax+8]           ; event CODE
//   004a131f  test edx,edx
//   004a1321  jle 0x004a132b            ; <= 0 -> not a key
//   004a1323  cmp edx,0xad / jl 0x004a133c     ; 0 < code < 0xAD -> CLEAR
//   004a132b  mov eax,[eax+8]
//   004a132e  cmp eax,0xae / jl 0x004a1344     ; < 0xAE  -> refuse
//   004a1335  cmp eax,0xb2 / jge 0x004a1344    ; >= 0xB2 -> refuse
//   004a133c  c6 41 34 00               ; <-- THE ONE BYTE THE ENGINE CLEARS
//   004a1340  b0 01                     ; AL = 1
//   004a1342  eb 02 / 32 c0            ; else AL = 0
//   004a1346  c2 0c 00                  ; ret 0xC  <-- THREE stack arguments, callee-cleaned
//
// The module calls it with ECX = the panel and a three-dword argument frame whose ARG1 is a
// pointer to its own local `LaEvent { type = 3, pad = 0, code = 0x20 }`; ARG2 and ARG3 are zero.
// They are pushed because `ret 0xC` pops TWELVE bytes: a one-argument thiscall would leave the
// engine's stack eight bytes short and corrupt the driver. The trampoline that does this is
// `LaInvoke` (section 5), and the executed-stub self-test proves the frame's shape: the emitted
// fake handler reads ARG2/ARG3 and records them as 0 and confirms ECX == the panel.
//
// WHY 0x20: `Press any key.` means the accepted ranges are KEY CODES; code 0x20 is SPACE, which
// sits inside the FIRST accepted window (`0 < code < 0xAD`) that the engine's own `jle`/`jl` pair
// at 0x004A1321/0x004A1329 defines. The module refuses to be built with a code outside it (the
// self-test asserts the range, and the verifier re-derives the range from the binary).
//
// ===========================================================================
//  3. WHY OnEvent IS THE ONLY REACHABLE CLEARER (the pinned negative result)
// ===========================================================================
// An image-wide scan for `mov byte [reg+0x34],imm` finds exactly THREE writers of 0 on ANY
// object, and only two of them are on this panel:
//
//   0x004A1047  (the panel's own housekeeping) - reached only when `[gi+0xDBC] != 0`
//               (`004A1036  80 b8 bc 0d 00 00 00 / 74 2c`). The game-state telemetry measured that byte
//               (`gi_ed4`) as 0 in the livelock, so this clearer CANNOT fire there.
//   0x004A133C  OnEvent's clear - the keypress path (THIS module's call).
//   0x004A14AD  (the panel's show/complete path 0x004A1464, which also writes the state 3 at
//               0x004A1474) - behind a five-lookup option chain; in the measured case the chain
//               did not run to the clear (the gate stayed 1 while `[panel+0x30]` was 3).
//
// and exactly TWO armers of 1 on this panel: the constructor (`0x004A0924`, `c6 43 34 01`, right
// after it writes the vtable at 0x004A091B) and the dispatcher 0x004A0FC6 (`0x004A0FEA`,
// `c6 46 34 01`, right after `[esi+0x30] = 1`). All five sites are PINNED here (install guard
// `panel_ctor_bytes` plus the verifier's negative-result family), so this reasoning cannot rot.
//
// ===========================================================================
//  4. THE GUARDS: every one named, every one fail-closed
// ===========================================================================
// INSTALL time (a failure patches nothing, allocates nothing, calls nothing):
//   disabled          the switch is off (the compiled default): NOTHING is patched at all
//   game_image        the main module's PE is the analysed build (machine 0x014C,
//                     TimeDateStamp 0x57080767, SizeOfImage 0x01375000, ImageBase 0x00400000)
//   site_bytes        the six bytes at 0x004228C2 (`74 0a 80 78 34 00` = the `je` + the `cmp`)
//   resume_bytes      the continuation at 0x004228C8 (`jne 0x0042299F`, the engine's WAIT branch)
//   presite_bytes     the game-state telemetry's own window at 0x004228BD (`mov eax,[ebp+8]; test eax,eax`) -
//                     the two instructions the stub replays, and the window that may already be
//                     the game-state telemetry's patch when this module is injected (section 1)
//   driver_bytes      the three facts the site rests on: `mov ebp,[esp+0x14]; mov eax,[ebp+4]`
//                     (EBP is the context struct and +4 is the GameObj), the arbiter NULL test
//                     and its `je 0x004228BD`, and the deciding-byte compare + WAIT jump
//   handler_bytes     the handler's own entry (16 bytes: state test, event type, event code)
//   handler_tail      the handler's tail (13 bytes: the ONE clear, AL = 1, AL = 0, `ret 0xC`)
//   vtable_slot       `*(vtable 0x0109865C + 9*4) == 0x004A130D` (rebase-aware)
//   panel_ctor_bytes  the constructor window that writes that vtable, the state 0 and the gate 1
//   handler_outside_image  the call target lies inside the loaded image and is readable
//   site_writable     the site page can be made writable and restored
//   stub_page         a stub page within rel32 reach of the site exists
//   stub_reach        the stub can reach this module, the Done arm and the continuation
//   patch_took        the six bytes read back as the jump after the write
//
// HIT time, in this order (the first failure refuses, is named once and is then counted;
// NOTHING is written and the engine's own path is untouched):
//   disabled, ctx_null, ctx_unreadable   the context struct `[ebp+8]`/`[ebp+4]` come from
//   panel_null                           `[ctx+8] == 0`: the engine's own LOAD_Done arm
//   panel_unreadable                     the 0x38 bytes the panel reads live in
//   panel_vtable                         `*(void**)panel == 0x0109865C` - THIS IS THE LOADING PANEL
//   panel_state                          `[panel+0x30] != 3`: the panel is not shown-and-waiting,
//                                        so the engine's own handler would refuse anyway
//   gate_zero                            `[panel+0x34] == 0`: nothing to answer. THIS is the
//                                        resting state after the answer - the module fires once
//                                        and then stays quiet
//   handler_bytes / vtable_slot          re-checked before EVERY call while inside the game
//                                        image, because another module's unload could have
//                                        restored the engine's bytes underneath us
//   budget                               the hard per-process cap on handler calls
//
// ===========================================================================
//  5. REGISTERS AND THE STUB (36 bytes, three branch fields)
// ===========================================================================
//   60                pushad                             ; every register the driver holds
//   8b 44 24 08       mov eax,[esp+8]                    ; the saved EBP = THE CONTEXT STRUCT
//   50                push eax                           ; arg1 = ctx
//   e8 rel32          call LaOnGate                      ; the decision + the engine's own call
//   83 c4 04          add esp,4
//   61                popad
//   8b 45 08          mov eax,[ebp+8]                    ; REPLAYED (the game-state telemetry's window)
//   85 c0             test eax,eax                       ; REPLAYED - sets ZF for the stolen `je`
//   75 05             jne .panel                         ; panel != 0 -> the stolen compare
//   e9 rel32          jmp 0x004228CE                      ; REPLAYED `je` taken -> the Done arm
//   .panel:
//   80 78 34 00       cmp byte [eax+0x34],0              ; REPLAYED - sets ZF for the resume
//   e9 rel32          jmp 0x004228C8                      ; THE RESUME (the engine's own `jne`)
//
// `pushad`'s own order is EAX, ECX, EDX, EBX, ESP, EBP, ESI, EDI with EDI at the LOWEST address,
// so the saved EBP is at [esp+8] - and `mov eax,[esp+8]` is therefore the context struct, the
// very value the engine has in EBP at the site. The handler reads `[ctx+8]` (the panel) and
// `[ctx+4]` (the GameObj) through its own guarded reads rather than the stub reading them
// unguarded, so a stale or foreign entry cannot make the stub fault. EBP, EBX, ESI, EDI, ECX and
// EDX are all restored by `popad`; EAX and the flags are left exactly as the engine's own two
// stolen instructions leave them - including BOTH ZF decisions the driver makes from them.
//
// THE CALL FRAME. `LaInvoke(fn, panel, event)` sets ECX = the panel (thiscall), pushes ARG3 = 0,
// ARG2 = 0, ARG1 = the event, calls the engine's handler and lets ITS `ret 0xC` pop the three
// dwords. The executed-stub self-test runs this path on this CPU against an emitted fake handler
// that records what it received.
//
// ===========================================================================
//  6. HOW OFTEN, AND WHY THAT IS THE CHOICE
// ===========================================================================
// The site runs about 400 times a second while the driver waits. The module answers AT MOST ONCE
// per prompt, because the answer is the engine's own clear: the next hit reads `[panel+0x34] == 0`
// and refuses with `gate_zero` (logged once, then counted). On top of that the module carries a
// HARD per-process budget (`maxanswers`, default 4, 1..64) on the number of handler calls, so
// even a handler that answered AL = 0 forever can only produce four calls - and each of those is
// logged with the gate byte BEFORE and AFTER the call and the handler's AL. The LOG does not
// follow the hit rate: one line per answer, one line for the first occurrence of each refusal,
// then counters, and one SUMMARY at unload.
//
// Dwell holds the completed loading panel before acknowledging the prompt.
// The engine writes the host bar's complete frame once on local load completion;
// this delay changes when the prompt is answered, not the bar value.
// WHAT THIS MODULE DOES ABOUT IT: it HOLDS ITS OWN ANSWER. On the first hit where the panel is
// complete-and-waiting (`[panel+0x30] == 3`, `[panel+0x34] == 1`) the dwell window is armed and that
// hit answers nothing; the stub resumes at the engine's own `cmp byte [eax+0x34],0` and the gate
// byte is still 1, so the ENGINE's own WAIT branch at `0x0042299F` runs - exactly the loop vanilla
// runs while it waits for a key. Later hits re-read the clock and keep answering nothing until the
// window is `dwell_ms` old; then the unchanged answer path runs. The clip is stopped at frame 100
// (`play = 0`), so what the player sees for the whole dwell is the full bar, held.
//
// Dwell is bounded, fail-open and opt-in. With dwell_ms=0 the clock is never
// read and the first accepted hit answers immediately.
//   * the wait cannot outlast `dwell_ms` (unsigned tick difference, correct across the 49.7-day
//     wrap), and the answer budget still caps the calls;
//   * a hit refused for ANY reason drops the window (`DwellDrop`, logged `LOADING_PROMPT DWELL_ABANDONED
//     reason=<guard>`), so a panel that changed under the module can never hold a later answer
//     back; a different panel re-arms its own window;
//   * the module still WRITES NO GAME STATE: the only writer of the gate byte stays the engine's own
//     `c6 41 34 00` at `0x004A133C`, the only bytes this module changes are its own six hook bytes
//     (restored and read back on unload), and the emitted stub is byte-identical with the dwell
//     armed and disarmed.
// This path does not animate a progress ramp; in this mode the engine does
// not enter the row loop that reads a LoadArbitrator progress record.
//
// The handler call acknowledges the panel directly; it does not synthesize an
// input event through the game input path. Other loading conditions remain the
// engine's responsibility. Panel changes re-arm the bounded answer state.
//
// The self-test supplies separate armed, disarmed, and synthetic-engine
// configuration fixtures through InstallWithConfigPath. Production callers pass
// a null path and resolve the normal configuration. The fixture path cannot leak
// into production state. A witness compares existence, size, timestamps and
// SHA-256 of operator configuration files across the fixture run.

#include <windows.h>
#include "../../runtime/game_image/product_session_gate.h"
#if defined(LSS_UNIFIED_RUNTIME)
#include "../../runtime/services/diagnostics_sink.h"
#endif
#include <stdio.h>
#include <stdarg.h>
// Use the system CryptoAPI provider to hash self-test witness files.
#include <wincrypt.h>

// Provide the platform CryptoAPI constants when the target headers omit them.
#ifndef CALG_SHA_256
#define CALG_SHA_256 0x0000800Cu
#endif
#ifndef PROV_RSA_AES
#define PROV_RSA_AES 24u
#endif

// The call trampoline and the executed-stub harness (defined in the inline asm at the end of
// this file), declared at global scope so the C linkage names are exactly `_LaInvoke` /
// `_LaExecStub`.
extern "C" unsigned char LaInvoke(void* fn, void* panel, const void* ev);
extern "C" unsigned LaExecStub(void* stubVa, void* ctx, unsigned counter, unsigned* out9);

namespace la {

// ---------------------------------------------------------------------------
// Supported DOW2.exe image SHA-256:
// 4CE6423D3D97528A784EDE2A16BB9B671AAC221FDDE1FDDEE5BD060CFD38A50E.
// ---------------------------------------------------------------------------
const unsigned kImageBase     = 0x00400000u;
const unsigned kTimeDateStamp = 0x57080767u;
const unsigned kSizeOfImage   = 0x01375000u;
const unsigned kMachine       = 0x014Cu;

// THE SITE: 0x004228C2, the CONTINUATION of the NULL-arbiter arm's panel test in the loading
// driver 0x00422862. EBP is arg1, the driver's context struct (0x00422866 `mov ebp,[esp+0x14]`,
// pinned below). WHY THE CONTINUATION AND NOT 0x004228BD (section 1b): the game-state telemetry's read-only
// `loadgate_panel` probe owns 0x004228BD in every case, and the loader injects the game-state telemetry BEFORE
// its `--dll` extras - so a hook there could never install beside the telemetry that proves the
// effect. 0x004228C2 is where that game-state telemetry's own trampoline RESUMES, so both modules run.
const unsigned kSiteVa    = 0x004228C2u;   // `je 0x004228CE`
const unsigned kSiteSteal = 6u;
const unsigned char kSiteBytes[kSiteSteal] = { 0x74, 0x0A, 0x80, 0x78, 0x34, 0x00 };
const unsigned kResumeVa  = 0x004228C8u;   // `jne 0x0042299F` - the engine's own WAIT branch
const unsigned char kResumeBytes[6] = { 0x0F, 0x85, 0xD1, 0x00, 0x00, 0x00 };
// The two instructions the game-state telemetry steals (and the ones the stub replays before branching):
const unsigned kPreSiteVa = 0x004228BDu;   // `mov eax,[ebp+8]`
const unsigned char kPreSiteBytes[5] = { 0x8B, 0x45, 0x08, 0x85, 0xC0 };
const unsigned kDoneArmVa = 0x004228CEu;   // the engine's own Done arm (panel == NULL)

// The pre-site window accepts either the original engine bytes or an E9 rel32
// jump to a committed, readable, executable game-state telemetry trampoline. Other bytes
// refuse as presite_bytes; an invalid jump target refuses as presite_target.
// Trampolines may be outside the engine image, so validate their page, not an
// image address range.
const unsigned char kPreSiteJumpOp  = 0xE9u;
const unsigned kPreSiteJumpLen = 5u;
const unsigned kProbeSpanMax   = 64u;   // the most bytes any guard classifies/dumps at once

// The three facts the site rests on, in the driver.
const unsigned kDriverEbpVa = 0x00422866u;  // mov ebp,[esp+0x14]; mov eax,[ebp+4]
const unsigned char kDriverEbpBytes[6] = { 0x8B, 0x6C, 0x24, 0x14, 0x8B, 0x45 };
const unsigned kDriverArbVa = 0x00422895u;  // mov eax,[eax+0x1A0]; test eax,eax; je 0x004228BD
const unsigned char kDriverArbBytes[10] = { 0x8B, 0x80, 0xA0, 0x01, 0x00, 0x00, 0x85, 0xC0, 0x74, 0x1E };
const unsigned kDriverGateVa = 0x004228C4u; // cmp byte [eax+0x34],0; jne <WAIT>
const unsigned char kDriverGateBytes[10] = { 0x80, 0x78, 0x34, 0x00, 0x0F, 0x85, 0xD1, 0x00, 0x00, 0x00 };

// THE HANDLER: GameLoadPanel::OnEvent, slot 9 of vtable 0x0109865C.
const unsigned kHandlerVa    = 0x004A130Du;
const unsigned char kHandlerHead[16] = { 0x83, 0x79, 0x30, 0x03, 0x75, 0x31, 0x8B, 0x44,
                                         0x24, 0x04, 0x83, 0x38, 0x03, 0x75, 0x0F, 0x8B };
const unsigned kHandlerTailVa = 0x004A133Cu;
const unsigned char kHandlerTail[13] = { 0xC6, 0x41, 0x34, 0x00, 0xB0, 0x01, 0xEB, 0x02,
                                         0x32, 0xC0, 0xC2, 0x0C, 0x00 };
const unsigned kVtableVa     = 0x0109865Cu;  // GameLoadPanel's vtable
const unsigned kVtableSlot   = 9u;           // OnEvent
const unsigned kVtableSlotVa = 0x01098680u;  // kVtableVa + 9*4
const unsigned char kVtableSlotBytes[4] = { 0x0D, 0x13, 0x4A, 0x00 };

// The panel's constructor: the vtable store, the state 0 and the gate 1 - i.e. the object that
// carries the vtable above is the object whose +0x30/+0x34 the module reads.
const unsigned kPanelCtorVa = 0x004A091Bu;
const unsigned char kPanelCtorBytes[14] = { 0xC7, 0x03, 0x5C, 0x86, 0x09, 0x01, 0x89, 0x73,
                                            0x30, 0xC6, 0x43, 0x34, 0x01, 0x89 };

// panel layout, read-only use only (the engine reads a DWORD at +0x30 and a BYTE at +0x34)
const unsigned kPanelStateOff = 0x30u;   // dword: 3 = shown and waiting
const unsigned kPanelGateOff  = 0x34u;   // byte : 1 = the prompt is unanswered
const unsigned kPanelSpan     = 0x38u;   // the bytes the panel's own code touches
const unsigned kPanelState3   = 3u;

// context struct layout: EBP at the site
const unsigned kCtxGameObjOff = 0x04u;   // [ctx+4] = the GameObj (m_loadState at +0x34)
const unsigned kCtxPanelOff   = 0x08u;   // [ctx+8] = the panel

// the synthesized event (LaEvent) and the code the module sends
const int kEventType = 3;
const int kEventPad  = 0;
const int kEventCode = 0x20;             // SPACE, inside `0 < code < 0xAD`
const int kCodeRangeLo = 1;              // 0x004A1321 `jle` -> <= 0 is not a key
const int kCodeRangeHiExcl = 0xAD;       // 0x004A1329 `jl`  -> < 0xAD clears

// ---------------------------------------------------------------------------
// 2. the config carrier (opt-in, compiled default OFF)
// ---------------------------------------------------------------------------
const char* const kConfigRelPath  = "lss\\loading_prompt_config.ini";
const char* const kConfigSection  = "loading_prompt";
const char* const kConfigKeyEnable = "enable";
const char* const kConfigKeyBudget = "maxanswers";
const char* const kConfigKeyDwell  = "dwell_ms";
const unsigned    kConfigReadMax  = 4095u;
const unsigned    kEnableDefault  = 0u;   // COMPILED DEFAULT: OFF
const unsigned    kBudgetDefault  = 4u;
const unsigned    kBudgetMax      = 64u;
// Dwell requires the panel to remain complete and waiting before answering.
// The default is 0, which does not read the clock. Out-of-range carrier values
// are ignored, so malformed configuration cannot request an unbounded wait.
const unsigned    kDwellMsDefault = 0u;
const unsigned    kDwellMsMax     = 10000u;
unsigned g_productSessionRequired = 0u;
const char* g_productSessionSource = "unset";
bool g_productSessionTestOverride = false;
unsigned g_productSessionHeld = 0u;
unsigned g_productMatchGeneration = 0u;

bool ProductSessionAllowsWrites(const char** reason, unsigned* generation);

// ---------------------------------------------------------------------------
// 2b. Isolated self-test carriers.
// Armed and disarmed fixtures are separate from the real settings. The test
// witnesses the existence, bytes and metadata of real carriers before, during
// and after its fixture writes, and refuses if the witness cannot be established.
const char* const kFixtureDirLeaf      = "lss\\loading_prompt_selftest";
const char* const kFixtureArmedLeaf    = "armed_config.ini";
const char* const kFixtureDisarmedLeaf = "disarmed_config.ini";
// Synthetic-engine checks use a third explicit carrier path, including when
// their test seam is released; they never read the real carrier as a fixture.
const char* const kFixtureSyntheticLeaf = "synthetic_config.ini";
// The ARMED direction's body: the switch ON, a budget that is NOT the compiled default and a
// NON-ZERO dwell - so a check can tell "the fixture was read" from "the compiled defaults applied".
const char* const kFixtureArmedText =
    "[loading_prompt]\r\n"
    "; THE SELF-TEST'S OWN FIXTURE - never lss\\loading_prompt_config.ini.\r\n"
    "enable=1\r\n"
    "maxanswers=6\r\n"
    "dwell_ms=250\r\n";
const unsigned kFixtureArmedBudget = 6u;
const unsigned kFixtureArmedDwell  = 250u;
// ... and the DISARMED direction: the module's own OFF path. `dwell_ms=0` is a LEGAL value, so this
// fixture still proves a value was read out of a FILE (`dwell_src=file`, never the compiled default).
const char* const kFixtureDisarmedText =
    "[loading_prompt]\r\n"
    "; THE SELF-TEST'S OWN FIXTURE - never lss\\loading_prompt_config.ini.\r\n"
    "enable=0\r\n"
    "maxanswers=7\r\n"
    "dwell_ms=0\r\n";
const unsigned kFixtureDisarmedBudget = 7u;
// ... and the SYNTHETIC-ENGINE arms' body: the switch ON, with the values those arms have always
// used (the compiled budget and no dwell). It is a carrier of its own so their blocks in the log are
// attributable, and so their installs read a file this project wrote.
const char* const kFixtureSyntheticText =
    "[loading_prompt]\r\n"
    "; THE SELF-TEST'S OWN FIXTURE - never lss\\loading_prompt_config.ini.\r\n"
    "enable=1\r\n"
    "maxanswers=4\r\n"
    "dwell_ms=0\r\n";
// ... and the witness: the family is the GLOB, not one name, because the claim is about every real
// carrier this self-test could possibly disturb.
const char* const kCarrierGlobLeaf   = "lss\\*_config.ini";
const unsigned    kCarrierWitnessMax = 16u;
const unsigned    kSha256HexLen      = 64u;

char g_fixtureDir[MAX_PATH]      = { 0 };
char g_fixtureArmed[MAX_PATH]    = { 0 };
char g_fixtureDisarmed[MAX_PATH] = { 0 };
char g_fixtureSynthetic[MAX_PATH] = { 0 };

// CarrierSelfTest records each fixture direction for LaCarrierSelfTestReport.
struct CarrierLegReport {
    bool     ran;
    bool     ok;
    int      installReturn;
    unsigned installed;
    unsigned stubMem;
    unsigned hits;
    unsigned enable, budget, dwell;
    const char* enableSrc;
    const char* budgetSrc;
    const char* dwellSrc;
    char     reason[64];
    char     path[MAX_PATH];
};
struct CarrierWitnessReport {
    bool     ran;
    bool     ok;
    unsigned files;                // operator configuration files witnessed
    unsigned diff;                 // 0 identical | 1 existence | 2 bytes | 3 metadata | 4 unwitnessed
    const char* why;
    char     path[MAX_PATH];       // this module's own carrier, the one a case reads
    unsigned presentBefore, presentAfter;
    char     shaBefore[kSha256HexLen + 1u];
    char     shaAfter[kSha256HexLen + 1u];
    unsigned existenceSame, bytesSame, timesSame;
};
CarrierLegReport     g_legArmed;
CarrierLegReport     g_legDisarmed;
CarrierWitnessReport g_carrierWitness;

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
    wsprintfA(g_logPath, "%s\\loading_prompt_logs", dll);
    CreateDirectoryA(g_logPath, 0);
    char file[MAX_PATH];
    wsprintfA(file, "%s\\loading_prompt-%lu.log", g_logPath, (unsigned long)GetCurrentProcessId());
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
        lss::runtime::DiagnosticChannel::Log, lss::runtime::ComponentId::LoadingPromptAcknowledger,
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
unsigned g_hits = 0;            // entries into the decision
unsigned g_answers = 0;         // handler calls that returned AL == 1
unsigned g_refusals = 0;        // refused entries
unsigned g_handlerRefused = 0;  // handler calls that returned AL == 0
unsigned g_budgetStops = 0;     // the answer budget ran out
unsigned g_reverts = 0;         // site bytes restored on unload
bool     g_installed = false;
const char* g_refuseReason = "none";
void*    g_stubMem = 0;
void*    g_stubVa  = 0;
unsigned g_base = kImageBase;
bool     g_gameImage = false;
unsigned g_lastPanel = 0;
// Which arm the last install classified (`la::PreSiteState` as an integer: this declaration sits
// above the enum, and the value is only ever compared with those enumerators).
unsigned g_preSiteState = 0u;
unsigned g_preSiteTarget = 0u;

unsigned g_enable = kEnableDefault;
unsigned g_budget = kBudgetDefault;
unsigned g_budgetBase = 0;      // the answer counters when the budget was last armed
bool     g_budgetLogged = false;
const char* g_enableSrc = "default";
const char* g_budgetSrc = "default";
unsigned g_dwellMs = kDwellMsDefault;
const char* g_dwellSrc = "default";

// The dwell clock seam uses GetTickCount in production. With dwell_ms=0 the
// clock is never read; the seam permits deterministic waiting tests.
unsigned DefaultClock() { return GetTickCount(); }
typedef unsigned (__cdecl *ClockFn)(void);
ClockFn g_clock = DefaultClock;
unsigned g_clockCalls = 0;      // counted by the seam only, for the "waits nothing" proof

unsigned ClockCounted() { g_clockCalls++; return DefaultClock(); }

// The dwell window: the panel it belongs to, the tick it was armed at, and how many hits it has
// held. `g_dwellArmed` is the ONLY state flag - a tick value is never used as one, because
// GetTickCount legitimately returns 0.
bool     g_dwellArmed = false;
unsigned g_dwellPanel = 0u;
unsigned g_dwellStart = 0u;
unsigned g_dwellHits  = 0u;
unsigned g_dwellWaits = 0u;     // answers that were held for the whole dwell
unsigned g_dwellDrops = 0u;     // windows abandoned by a refusal (the fail-open direction)

void DwellDrop(const char* why) {
    // FAIL-OPEN. A hit that does not reach the answer path means the panel is no longer the
    // complete-and-waiting one this window was armed for, so the window is over: the next hit that
    // IS accepted starts a fresh window and the answer stays immediate for everything else - exactly
    // today's behaviour. With `dwell_ms = 0` the window is never armed, so this returns without
    // reading the clock and without writing a line.
    if (!g_dwellArmed) return;
    const unsigned waited = g_clock() - g_dwellStart;
    g_dwellArmed = false;
    g_dwellDrops++;
    Log("LOADING_PROMPT DWELL_ABANDONED reason=%s waited_ms=%u dwell_ms=%u hits=%u (the hit did not reach "
        "the answer path, so the window was dropped and nothing is waited for - the answer is "
        "immediate again, as before this change; the module wrote nothing)",
        why, waited, g_dwellMs, g_dwellHits);
}

// The first refusal of each guard prints one line; the rest are counted.
const char* const kGuardNames[] = {
    "ctx_null", "ctx_unreadable", "panel_null", "panel_unreadable", "panel_vtable",
    "panel_state", "gate_zero", "handler_bytes", "vtable_slot", "disabled", "game_image",
    "site_bytes", "resume_bytes", "presite_bytes", "presite_target", "driver_bytes", "handler_tail",
    "panel_ctor_bytes", "handler_outside_image", "site_writable", "stub_page", "stub_reach",
    "patch_took"
};
const unsigned kGuardCount = sizeof(kGuardNames) / sizeof(kGuardNames[0]);
bool g_guardLogged[kGuardCount];
unsigned g_guardCounts[kGuardCount];

void Refuse(const char* guard, const void* panel, const void* ctx) {
    // A refusal during a dwell means the panel left the state the window was armed for: drop it
    // BEFORE anything else, so a stale window can never hold an answer back (fail-open).
    DwellDrop(guard);
    g_refusals++;
    unsigned idx = kGuardCount;
    for (unsigned i = 0; i < kGuardCount; ++i) {
        if (lstrcmpA(kGuardNames[i], guard) == 0) { idx = i; break; }
    }
    if (idx < kGuardCount) {
        g_guardCounts[idx]++;
        if (!g_guardLogged[idx]) {
            g_guardLogged[idx] = true;
            Log("LOADING_PROMPT REFUSED guard=%s panel=%p ctx=%p hits=%u (nothing written; the engine's own path is untouched)",
                guard, panel, ctx, g_hits);
        }
    }
    g_refuseReason = guard;
}

bool BudgetStop() {
    if (g_answers + g_handlerRefused - g_budgetBase < g_budget) return false;
    // The stop is counted and logged ONCE per arming: the site runs ~400 times a second, so a
    // per-hit increment would say nothing a reader could use.
    if (!g_budgetLogged) {
        g_budgetLogged = true;
        g_budgetStops++;
        Log("LOADING_PROMPT BUDGET answers=%u handler_refused=%u budget=%u (answer budget exhausted; no further calls)",
            g_answers, g_handlerRefused, g_budget);
    }
    return true;
}

// The budget counts CALLS since the module was armed (not since the process started), so a
// re-arm and the self-test both start from a clean slate.
void ArmBudget() { g_budgetBase = g_answers + g_handlerRefused; g_budgetLogged = false; }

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

// A page that is committed, readable and has an execute bit: the property the pre-site classifier
// demands of an `E9 rel32` target before it will call that jump the game-state telemetry's own trampoline.
bool ExecutablePage(unsigned va) {
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery((void*)va, &mbi, sizeof(mbi)) != sizeof(mbi)) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    return (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                           PAGE_EXECUTE_WRITECOPY)) != 0;
}

bool ExecutableRange(unsigned va, unsigned len) {
    return ReadableRange(va, len) && ExecutablePage(va);
}

// ---------------------------------------------------------------------------
// 5b. the SYNTHETIC-ENGINE seam (test-only: never armed in a game)
// ---------------------------------------------------------------------------
// The install guard chain reads PINNED WINDOWS AT ABSOLUTE ADDRESSES, and the self-test host is not
// DOW2.exe - so without a seam the chain can only be tested one guard at a time. This table lets the
// module's own self-test supply a window's bytes; it is consulted ONLY by the install guard chain
// and the pre-site classifier (never by the per-hit handler, never by Uninstall and never by any
// write path), it is EMPTY by default, and `g_testEngine` is FALSE by default - so in a game every
// read goes to the real engine memory and the identity guard reads the real PE. The seam is what
// makes `LOADING_PROMPT ENGINEARMS` below possible: the REAL guard chain, driven with an engine-original
// window and with the game-state telemetry's own `E9 rel32` shape.
struct TestWindow { unsigned va; const unsigned char* bytes; unsigned len; };
const unsigned kTestWindowMax = 12u;
TestWindow g_testWindows[kTestWindowMax];
unsigned   g_testWindowCount = 0u;
bool       g_testEngine = false;          // COMPILED DEFAULT: off

void TestWindowReset() { g_testWindowCount = 0u; g_testEngine = false; }

bool TestWindowAdd(unsigned va, const unsigned char* bytes, unsigned len) {
    if (g_testWindowCount >= kTestWindowMax || !bytes || len == 0u || len > kProbeSpanMax) return false;
    g_testWindows[g_testWindowCount].va = va;
    g_testWindows[g_testWindowCount].bytes = bytes;
    g_testWindows[g_testWindowCount].len = len;
    g_testWindowCount++;
    return true;
}

const unsigned char* TestWindowAt(unsigned va, unsigned len) {
    for (unsigned i = 0; i < g_testWindowCount; ++i) {
        if (g_testWindows[i].va == va && g_testWindows[i].len == len) return g_testWindows[i].bytes;
    }
    return 0;
}

// The guard chain's byte comparison, seam-aware.
bool WindowMatches(unsigned va, const unsigned char* want, unsigned len) {
    const unsigned char* t = TestWindowAt(va, len);
    if (t) {
        for (unsigned i = 0; i < len; ++i) if (t[i] != want[i]) return false;
        return true;
    }
    return BytesMatch(va, want, len);
}

// The guard chain's readability test, seam-aware. NOTE: the site's own `site_writable` guard keeps
// the REAL ReadableRange - the patch target must be genuinely readable, and in the synthetic test it
// is not, which is exactly where that test stops (before any write).
bool WindowReadable(unsigned va, unsigned len) {
    return TestWindowAt(va, len) ? true : ReadableRange(va, len);
}

// Read a window's bytes (seam-aware), for the classifier's "is this the engine's own code?" test.
bool WindowRead(unsigned va, unsigned char* out, unsigned len) {
    const unsigned char* t = TestWindowAt(va, len);
    if (t) {
        for (unsigned i = 0; i < len; ++i) out[i] = t[i];
        return true;
    }
    if (!ReadableRange(va, len)) return false;
    const unsigned char* p = (const unsigned char*)va;
    for (unsigned i = 0; i < len; ++i) out[i] = p[i];
    return true;
}

// Bounded hex dump into a caller buffer (`3 * len + 1` is the capacity rule, as in lobby party presentation).
unsigned HexBytes(const unsigned char* p, unsigned len, char* out, unsigned cap) {
    static const char* dg = "0123456789ABCDEF";
    unsigned n = 0;
    if (!out || cap == 0u) return 0u;
    for (unsigned i = 0; i < len; ++i) {
        if (n + 4u > cap) break;
        out[n++] = dg[(p[i] >> 4) & 0xF];
        out[n++] = dg[p[i] & 0xF];
        out[n++] = ' ';
    }
    if (n > 0u) n--;              // no trailing space
    out[n] = '\0';
    return n;
}

// ---------------------------------------------------------------------------
// 5c. the pre-site window's classification (the two accepted states)
// ---------------------------------------------------------------------------
enum PreSiteState {
    kPreSiteForeign = 0,   // refuse `presite_bytes`: neither the engine's bytes nor a usable jump
    kPreSiteEngine  = 1,   // the engine's own five bytes: the game-state telemetry is absent
    kPreSiteGameState = 2,  // a 5-byte `E9 rel32` into a committed, readable, executable page
    kPreSiteJumpBad = 3    // an `E9`, but its target is not readable+executable: refuse by name
};

const char* PreSiteStateName(PreSiteState st) {
    switch (st) {
        case kPreSiteEngine:   return "engine";
        case kPreSiteGameState: return "game_state";
        case kPreSiteJumpBad:  return "jump-unusable";
        default:               return "foreign";
    }
}

// The classification itself, over a window that is READ (through the seam when the self-test
// supplies one). The target is computed exactly as the CPU computes it, 32-bit wrap included; no
// engine function is called and no byte is written.
PreSiteState ClassifyPreSite(unsigned va, const unsigned char* original, unsigned len,
                            unsigned* targetOut) {
    if (targetOut) *targetOut = 0u;
    if (va == 0u || !original || len != kPreSiteJumpLen) return kPreSiteForeign;
    unsigned char got[kPreSiteJumpLen];
    if (!WindowRead(va, got, len)) return kPreSiteForeign;         // unreadable window
    bool same = true;
    for (unsigned i = 0; i < len; ++i) if (got[i] != original[i]) same = false;
    if (same) return kPreSiteEngine;                               // the game-state telemetry is absent
    if (got[0] != kPreSiteJumpOp) return kPreSiteForeign;          // not a rel32 jump at all
    const unsigned rel = (unsigned)got[1] | ((unsigned)got[2] << 8) |
                         ((unsigned)got[3] << 16) | ((unsigned)got[4] << 24);
    const unsigned target = va + kPreSiteJumpLen + rel;
    if (!ExecutableRange(target, 1u)) return kPreSiteJumpBad;      // not a callable page
    if (targetOut) *targetOut = target;
    return kPreSiteGameState;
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

// ---------------------------------------------------------------------------
// 6. the stub (36 bytes, three branch fields; see section 5 of the header)
// ---------------------------------------------------------------------------
const unsigned kStubLength   = 36u;
const unsigned kOffCallDisp  = 7u;    // the `call LaOnGate` displacement
const unsigned kOffJne       = 20u;   // `jne +5` (skip the Done jump when the panel is non-NULL)
const unsigned kOffDoneDisp  = 23u;   // the `jmp 0x004228CE` (the replayed `je`) displacement
const unsigned kOffResumeDisp = 32u;  // the `jmp 0x004228C8` (the engine's `jne`) displacement

extern "C" void LaOnGate(void* ctx);

unsigned BuildStub(unsigned char* out, unsigned stubVa, unsigned callTarget, unsigned doneVa,
                   unsigned resumeVa) {
    if (!out) return 0;
    for (unsigned i = 0; i < kStubLength; ++i) out[i] = 0xCC;
    unsigned n = 0;
    out[n++] = 0x60;                                                    // pushad
    out[n++] = 0x8B; out[n++] = 0x44; out[n++] = 0x24; out[n++] = 0x08; // mov eax,[esp+8] (EBP)
    out[n++] = 0x50;                                                    // push eax  (ctx)
    out[n++] = 0xE8;                                                    // call LaOnGate
    const unsigned callDispAt = n;
    out[n++] = 0; out[n++] = 0; out[n++] = 0; out[n++] = 0;
    out[n++] = 0x83; out[n++] = 0xC4; out[n++] = 0x04;                  // add esp,4
    out[n++] = 0x61;                                                    // popad
    out[n++] = 0x8B; out[n++] = 0x45; out[n++] = 0x08;                  // mov eax,[ebp+8]  REPLAYED
    out[n++] = 0x85; out[n++] = 0xC0;                                   // test eax,eax    REPLAYED
    const unsigned jneAt = n;
    out[n++] = 0x75; out[n++] = 0x05;                                   // jne .panel (skip the Done jump)
    out[n++] = 0xE9;                                                    // jmp done   (the `je`, taken)
    const unsigned doneDispAt = n;
    out[n++] = 0; out[n++] = 0; out[n++] = 0; out[n++] = 0;
    out[n++] = 0x80; out[n++] = 0x78; out[n++] = 0x34; out[n++] = 0x00; // cmp byte [eax+0x34],0 REPLAYED
    out[n++] = 0xE9;                                                    // jmp resume (the engine's `jne`)
    const unsigned resumeDispAt = n;
    out[n++] = 0; out[n++] = 0; out[n++] = 0; out[n++] = 0;
    if (n != kStubLength) return 0;
    if (callDispAt != kOffCallDisp || jneAt != kOffJne ||
        doneDispAt != kOffDoneDisp || resumeDispAt != kOffResumeDisp) return 0;
    const long long cd = (long long)callTarget - (long long)(stubVa + callDispAt + 4);
    const long long dd = (long long)doneVa - (long long)(stubVa + doneDispAt + 4);
    const long long rd = (long long)resumeVa - (long long)(stubVa + resumeDispAt + 4);
    if (cd < -2147483648LL || cd > 2147483647LL) return 0;
    if (dd < -2147483648LL || dd > 2147483647LL) return 0;
    if (rd < -2147483648LL || rd > 2147483647LL) return 0;
    const unsigned c = (unsigned)(int)cd;
    const unsigned d = (unsigned)(int)dd;
    const unsigned r = (unsigned)(int)rd;
    out[callDispAt + 0] = (unsigned char)(c & 0xFF);
    out[callDispAt + 1] = (unsigned char)((c >> 8) & 0xFF);
    out[callDispAt + 2] = (unsigned char)((c >> 16) & 0xFF);
    out[callDispAt + 3] = (unsigned char)((c >> 24) & 0xFF);
    out[doneDispAt + 0] = (unsigned char)(d & 0xFF);
    out[doneDispAt + 1] = (unsigned char)((d >> 8) & 0xFF);
    out[doneDispAt + 2] = (unsigned char)((d >> 16) & 0xFF);
    out[doneDispAt + 3] = (unsigned char)((d >> 24) & 0xFF);
    out[resumeDispAt + 0] = (unsigned char)(r & 0xFF);
    out[resumeDispAt + 1] = (unsigned char)((r >> 8) & 0xFF);
    out[resumeDispAt + 2] = (unsigned char)((r >> 16) & 0xFF);
    out[resumeDispAt + 3] = (unsigned char)((r >> 24) & 0xFF);
    return kStubLength;
}

// ---------------------------------------------------------------------------
// 7. the engine call - the ONE call, and the seam the self-test replaces
// ---------------------------------------------------------------------------
// The engine's handler is `__stdcall`-shaped with THREE arguments (`ret 0xC`), the first of which
// is the event. `LaInvoke` supplies ECX (the panel) and the three-dword frame.
struct LaEvent { int type; int pad; int code; };

typedef unsigned char (__stdcall *OnEventFn)(const void* ev, int arg2, int arg3);
OnEventFn g_onEvent = 0;   // the rebased 0x004A130D when the game image is seen

unsigned char DefaultIssue(void* panel, const LaEvent* ev) {
    if (!g_onEvent) return 0;
    return LaInvoke((void*)g_onEvent, panel, ev);
}
typedef unsigned char (__cdecl *IssueFn)(void* panel, const LaEvent* ev);
IssueFn g_issue = DefaultIssue;

// ---------------------------------------------------------------------------
// 8. the decision (cdecl, (ctx)) - the stub's callee
// ---------------------------------------------------------------------------
extern "C" void LaOnGate(void* ctx) {
    const char* productReason = 0;
    unsigned matchGeneration = 0u;
    if (!ProductSessionAllowsWrites(&productReason, &matchGeneration)) {
        ++g_productSessionHeld;
        if (g_productSessionHeld <= 20u || (g_productSessionHeld % 5000u) == 0u)
            Log("PRODUCT_SESSION_HOLD reason=%s (native panel test and WAIT/Done branch are replayed; no panel read or event call)",
                productReason ? productReason : "unknown");
        return;
    }
    if (g_productSessionRequired != 0u && matchGeneration != g_productMatchGeneration) {
        // Dwell state belongs to one frozen match. Keep lifetime telemetry cumulative, but do
        // not let a later frozen generation inherit an earlier panel pointer or wait window.
        g_productMatchGeneration = matchGeneration;
        g_dwellArmed = false;
        g_dwellPanel = 0u;
        g_dwellStart = 0u;
        g_dwellHits = 0u;
        Log("PRODUCT_SESSION_MATCH generation=%u dwell_window_reset=1 lifetime_answer_dwell_totals=retained",
            matchGeneration);
    }
    g_hits++;
    const unsigned ctxVa = (unsigned)ctx;
    // Defence in depth: with the switch OFF the site is never patched, so this handler cannot be
    // reached - but if it ever is (a foreign stub, a stale patch), it must do nothing.
    if (g_enable != 1u) { Refuse("disabled", 0, ctx); return; }
    if (ctxVa == 0u) { Refuse("ctx_null", 0, ctx); return; }
    if (!ReadableRange(ctxVa + kCtxGameObjOff, 8u)) { Refuse("ctx_unreadable", 0, ctx); return; }
    const unsigned panelVa = *(const unsigned*)(ctxVa + kCtxPanelOff);
    const unsigned gameObjVa = *(const unsigned*)(ctxVa + kCtxGameObjOff);
    if (panelVa == 0u) { Refuse("panel_null", 0, ctx); return; }
    if (!ReadableRange(panelVa, kPanelSpan)) { Refuse("panel_unreadable", (void*)panelVa, ctx); return; }
    if (*(const unsigned*)panelVa != (kVtableVa + (g_base - kImageBase))) {
        Refuse("panel_vtable", (void*)panelVa, ctx); return;
    }
    const unsigned state30 = *(const unsigned*)(panelVa + kPanelStateOff);
    const unsigned char gateBefore = *(const unsigned char*)(panelVa + kPanelGateOff);
    if (state30 != kPanelState3) { Refuse("panel_state", (void*)panelVa, ctx); return; }
    if (gateBefore == 0u) { Refuse("gate_zero", (void*)panelVa, ctx); return; }
    // Per-hit engine re-checks, only meaningful inside the game image - which is also the only
    // place the handler's address is mapped. Another module's unload could have restored the
    // engine's bytes underneath us.
    if (g_gameImage) {
        if (!BytesMatch(kHandlerVa, kHandlerHead, sizeof(kHandlerHead)) ||
            !BytesMatch(kHandlerTailVa, kHandlerTail, sizeof(kHandlerTail))) {
            Refuse("handler_bytes", (void*)panelVa, ctx); return;
        }
        if (!ReadableRange((kVtableVa + (g_base - kImageBase)) + kVtableSlot * 4u, 4u) ||
            *(const unsigned*)((kVtableVa + (g_base - kImageBase)) + kVtableSlot * 4u) != kHandlerVa) {
            Refuse("vtable_slot", (void*)panelVa, ctx); return;
        }
    }
    // Dwell delays the prompt response while the completed panel remains visible;
    // the engine owns the bar and this path does not write its progress.
    // On the first eligible hit, arm the dwell window and leave the gate set so
    // the native WAIT branch runs. Later hits wait until elapsed >= dwell_ms,
    // then call the native handler. Unsigned tick subtraction handles wrap;
    // a refusal drops the window and a new panel re-arms it. At dwell_ms=0 the
    // clock is not read and the first eligible hit answers.
    bool dwelled = false;
    unsigned waitedMs = 0u;
    if (g_dwellMs != 0u) {
        const unsigned now = g_clock();
        if (!g_dwellArmed || g_dwellPanel != panelVa) {
            g_dwellArmed = true;
            g_dwellPanel = panelVa;
            g_dwellStart = now;
            g_dwellHits = 1u;
            return;                       // arm only: nothing written, no engine call
        }
        waitedMs = now - g_dwellStart;
        g_dwellHits++;
        if (waitedMs < g_dwellMs) return; // still dwelling: nothing written, no engine call
        g_dwellArmed = false;
        g_dwellWaits++;
        dwelled = true;
    }
    if (BudgetStop()) return;
    const LaEvent ev = { kEventType, kEventPad, kEventCode };
    const unsigned char al = g_issue((void*)panelVa, &ev);
    const unsigned char gateAfter = *(const unsigned char*)(panelVa + kPanelGateOff);
    const unsigned n = g_answers + g_handlerRefused + 1u;
    g_lastPanel = panelVa;
    if (dwelled) {
        // Report elapsed dwell and the gate byte before and after the native handler.
        Log("LOADING_PROMPT DWELL waited_ms=%u dwell_ms=%u hits=%u panel=0x%08X panel_state=0x%08X "
            "gate_before=%u gate_after=%u (the panel was complete-and-waiting for the whole dwell "
            "and the engine's own WAIT branch ran on every hit in between; the module wrote nothing)",
            waitedMs, g_dwellMs, g_dwellHits, panelVa, state30, (unsigned)gateBefore,
            (unsigned)gateAfter);
    }
    unsigned mls = 0xFFFFFFFFu;
    if (ReadableRange(gameObjVa + 0x34u, 4u)) mls = *(const unsigned*)(gameObjVa + 0x34u);
    if (al == 1u) {
        g_answers++;
        Log("LOADING_PROMPT ANSWER n=%u panel=0x%08X ctx=0x%08X state30=0x%08X gate_before=%u gate_after=%u "
            "al=%u type=%d code=0x%02X gameobj=0x%08X mls=0x%08X answers=%u budget=%u",
            n, panelVa, ctxVa, state30, (unsigned)gateBefore, (unsigned)gateAfter,
            (unsigned)al, kEventType, (unsigned)kEventCode, gameObjVa, mls, g_answers, g_budget);
    } else {
        g_handlerRefused++;
        Log("LOADING_PROMPT HANDLER_REFUSED n=%u panel=0x%08X ctx=0x%08X state30=0x%08X gate_before=%u "
            "gate_after=%u al=0 type=%d code=0x%02X answers=%u handler_refused=%u budget=%u",
            n, panelVa, ctxVa, state30, (unsigned)gateBefore, (unsigned)gateAfter,
            kEventType, (unsigned)kEventCode, g_answers, g_handlerRefused, g_budget);
    }
}

// ---------------------------------------------------------------------------
// 9. installation
// ---------------------------------------------------------------------------
bool GameImage() {
    // The test-only engine seam drives the install guards in the self-test host;
    // the test resets it before and after use.
    if (g_testEngine) { g_base = kImageBase; return true; }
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
struct ParsedConfig {
    unsigned enable;
    unsigned budget;
    unsigned dwell;
    bool enableSet;
    bool budgetSet;
    bool dwellSet;
    bool fileInSection;
};

unsigned ParseConfigText(const char* text, unsigned len, ParsedConfig* out) {
    out->enable = kEnableDefault;
    out->budget = kBudgetDefault;
    out->dwell = kDwellMsDefault;
    out->enableSet = false;
    out->budgetSet = false;
    out->dwellSet = false;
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
            // Other values are ignored; the last valid value is retained, or the default
            // if none was valid. Whitespace is trimmed before parsing.
        } else if (lstrcmpiA(key, kConfigKeyBudget) == 0) {
            unsigned v = 0;
            bool ok = (val[0] != '\0');
            for (const char* p = val; *p; ++p) {
                if (*p < '0' || *p > '9') { ok = false; break; }
                v = v * 10u + (unsigned)(*p - '0');
                if (v > 100000u) { ok = false; break; }
            }
            if (ok && v >= 1u && v <= kBudgetMax) { out->budget = v; out->budgetSet = true; accepted++; }
        } else if (lstrcmpiA(key, kConfigKeyDwell) == 0) {
            // `dwell_ms` is a NUMBER with a legal 0 (0 = no dwell at all), so unlike the budget it
            // accepts the boundary 0 and refuses everything above kDwellMsMax - and a refused value
            // is IGNORED exactly like a malformed one, leaving an earlier valid line standing.
            unsigned v = 0;
            bool ok = (val[0] != '\0');
            for (const char* p = val; *p; ++p) {
                if (*p < '0' || *p > '9') { ok = false; break; }
                v = v * 10u + (unsigned)(*p - '0');
                if (v > 1000000u) { ok = false; break; }
            }
            if (ok && v <= kDwellMsMax) { out->dwell = v; out->dwellSet = true; accepted++; }
        }
    }
    return accepted;
}

// THE READER, ON AN EXPLICIT PATH. `ReadConfig()` below is the PRODUCTION entry point and
// resolves its own path; this one is HANDED one. The self-test passes its own fixture, so the code
// under test - this same reader - is what runs in both callers, and the production call site cannot
// inherit a fixture: it is a PARAMETER, not a mode the module can be left in.
void ReadConfigAt(const char* path) {
    // The synthetic-engine self-test supplies the switch itself, so a carrier on disk can never make
    // that test's verdict depend on an operator's file (and the seam is FALSE in a game).
    if (g_testEngine) return;
    if (!path || !path[0]) { g_enableSrc = "no_path"; return; }
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) { g_enableSrc = "absent"; return; }
    static char buf[kConfigReadMax + 1u];
    DWORD got = 0;
    const BOOL ok = ReadFile(h, buf, kConfigReadMax, &got, 0);
    CloseHandle(h);
    if (!ok) { g_enableSrc = "unreadable"; return; }
    buf[got] = '\0';
    ParsedConfig pc;
    const unsigned accepted = ParseConfigText(buf, (unsigned)got, &pc);
    if (!pc.fileInSection) { g_enableSrc = "no_section"; return; }
    g_enable = pc.enable;
    g_enableSrc = pc.enableSet ? "file" : "default";
    if (pc.budgetSet) { g_budget = pc.budget; g_budgetSrc = "file"; }
    if (pc.dwellSet) { g_dwellMs = pc.dwell; g_dwellSrc = "file"; }
    (void)accepted;
}

void ReadConfig() {
    if (g_testEngine) return;
#if defined(LSS_UNIFIED_RUNTIME)
    g_enable = 1u;
    g_budget = 4u;
    g_dwellMs = 1500u;
    g_enableSrc = g_budgetSrc = g_dwellSrc = "product_default";
    return;
#else
    char path[MAX_PATH];
    path[0] = '\0';
    if (!ResolveConfigPath(path, sizeof(path))) { g_enableSrc = "no_path"; return; }
    ReadConfigAt(path);
#endif
}

void LoadProductSessionConfig() {
    if (g_testEngine) {
        g_productSessionRequired = 0u;
        g_productSessionSource = "selftest_optout";
        return;
    }
#if defined(LSS_UNIFIED_RUNTIME)
    g_productSessionRequired = 1u;
    g_productSessionSource = "runtime_product";
    return;
#else
    char path[MAX_PATH];
    if (!ResolveConfigPath(path, sizeof(path))) {
        g_productSessionRequired = 0u;
        g_productSessionSource = "no_workspace_marker";
        return;
    }
    LssReadProductSessionRequiredV1(path, &g_productSessionRequired, &g_productSessionSource);
#endif
}

bool ProductSessionAllowsWrites(const char** reason, unsigned* generation) {
    if (generation) *generation = 0u;
    if (g_productSessionRequired == 0u)
        return LssProductSessionDecisionV1(0u, 0, 0, reason) != 0;
    const char* providerReason = 0;
    LssSessionStateProviderLeaseV1 providerLease;
    LssQuerySessionStateV1Fn query = g_productSessionTestOverride
        ? &LssProductSessionFakeQueryV1 : providerLease.Find(&providerReason);
    if (!query) {
        if (reason) *reason = providerReason ? providerReason : "provider_missing";
        return false;
    }
    LssSessionStateV1 state = {};
    if (!LssProductSessionDecisionV1(g_productSessionRequired, query, &state, reason)) return false;
    if (generation) *generation = state.generation;
    return true;
}

void ProductSessionTestSetLocal(unsigned generation) {
    memset(&g_lssProductSessionTestStateV1, 0, sizeof(g_lssProductSessionTestStateV1));
    LssSessionStateV1* s = &g_lssProductSessionTestStateV1;
    s->abi_version = LSS_SESSION_STATE_ABI_V1;
    s->struct_size = (LssU32)sizeof(*s);
    s->phase = LSS_SESSION_FROZEN;
    s->start_kind = LSS_START_LOCAL;
    s->global_mode = LSS_MODE_AI;
    s->validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
    s->generation = s->freeze_generation = generation;
    s->slots[0].kind = LSS_SLOT_AI_RANDOM;
    s->slots[0].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
    s->slots[0].level = 10u;
    s->slots[1].kind = LSS_SLOT_EMPTY;
    s->slots[1].fields = LSS_SLOT_HAS_KIND;
}

void ProductSessionTestSetVanilla() {
    memset(&g_lssProductSessionTestStateV1, 0, sizeof(g_lssProductSessionTestStateV1));
    LssSessionStateV1* s = &g_lssProductSessionTestStateV1;
    s->abi_version = LSS_SESSION_STATE_ABI_V1;
    s->struct_size = (LssU32)sizeof(*s);
    s->phase = LSS_SESSION_FROZEN;
    s->start_kind = LSS_START_VANILLA_SEARCH;
    s->global_mode = LSS_MODE_VANILLA;
    s->validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
    s->generation = s->freeze_generation = 10u;
}

// Self-test configuration fixtures and operator-file witness.
bool InstallWithConfigPath(const char* configPath);

// Derive the workspace root from the resolved production path without reading
// the configuration file; fixture paths stay under the same root.
bool WorkspaceRoot(char* out, unsigned cap) {
    char prod[MAX_PATH];
    prod[0] = '\0';
    if (!ResolveConfigPath(prod, sizeof(prod))) return false;
    const unsigned fullLen = (unsigned)lstrlenA(prod);
    const unsigned relLen  = (unsigned)lstrlenA(kConfigRelPath);
    if (fullLen <= relLen) return false;              // no workspace root in front of the rel path
    const unsigned rootLen = fullLen - relLen;        // the root, INCLUDING its trailing separator
    if (rootLen + 1u > cap) return false;
    lstrcpynA(out, prod, (int)rootLen + 1);
    return out[0] != '\0';
}

// Build the fixed fixture paths within the self-test scratch directory.
bool BuildFixturePaths() {
    if (g_fixtureArmed[0]) return true;
    char root[MAX_PATH];
    root[0] = '\0';
    if (!WorkspaceRoot(root, sizeof(root))) return false;
    char dir[MAX_PATH];
    if ((unsigned)lstrlenA(root) + (unsigned)lstrlenA(kFixtureDirLeaf) + 1u >= sizeof(dir))
        return false;
    lstrcpynA(dir, root, sizeof(dir));
    lstrcatA(dir, kFixtureDirLeaf);
    CreateDirectoryA(dir, 0);
    const DWORD attrs = GetFileAttributesA(dir);
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY)) return false;
    const unsigned dirLen = (unsigned)lstrlenA(dir);
    if (dirLen + 1u + (unsigned)lstrlenA(kFixtureArmedLeaf) + 1u >= sizeof(g_fixtureArmed) ||
        dirLen + 1u + (unsigned)lstrlenA(kFixtureDisarmedLeaf) + 1u >= sizeof(g_fixtureDisarmed) ||
        dirLen + 1u + (unsigned)lstrlenA(kFixtureSyntheticLeaf) + 1u >= sizeof(g_fixtureSynthetic))
        return false;
    lstrcpynA(g_fixtureArmed, dir, sizeof(g_fixtureArmed));
    lstrcatA(g_fixtureArmed, "\\");
    lstrcatA(g_fixtureArmed, kFixtureArmedLeaf);
    lstrcpynA(g_fixtureDisarmed, dir, sizeof(g_fixtureDisarmed));
    lstrcatA(g_fixtureDisarmed, "\\");
    lstrcatA(g_fixtureDisarmed, kFixtureDisarmedLeaf);
    lstrcpynA(g_fixtureSynthetic, dir, sizeof(g_fixtureSynthetic));
    lstrcatA(g_fixtureSynthetic, "\\");
    lstrcatA(g_fixtureSynthetic, kFixtureSyntheticLeaf);
    lstrcpynA(g_fixtureDir, dir, sizeof(g_fixtureDir));
    return true;
}

// Writes ONE fixture body. It is only ever called with a path `BuildFixturePaths()` produced, so
// there is no parameter through which this could reach a real carrier.
bool WriteFixtureAt(const char* path, const char* text) {
    if (!path || !path[0] || !text) return false;
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const unsigned len = (unsigned)lstrlenA(text);
    const BOOL ok = WriteFile(h, text, len, &wrote, 0);
    CloseHandle(h);
    return ok && wrote == len;
}

// ... and ALL THREE of them, in one place. Idempotent (`CREATE_ALWAYS`), because two callers need
// the fixtures to exist: `CarrierSelfTest` (the two directions) and `EngineArmsSelfTest` (the
// synthetic-engine arms, which the host also drives on its own). A fixture that cannot be written is
// a named failure at both call sites - it is NEVER a silent fall-back to the production path.
bool BuildAndWriteFixtures() {
    if (!BuildFixturePaths()) return false;
    return WriteFixtureAt(g_fixtureDisarmed, kFixtureDisarmedText) &&
           WriteFixtureAt(g_fixtureArmed, kFixtureArmedText) &&
           WriteFixtureAt(g_fixtureSynthetic, kFixtureSyntheticText);
}

// The file's own SHA-256, through the system CSP (see the include at the top of this file).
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

// ONE real carrier, as an immutable sighting. `witnessed == false` means it could NOT be measured
// (a directory, a device, a file this process may not read): that is its own named failure, never
// silently read as "absent".
struct CarrierFileWitness {
    bool     witnessed;
    bool     present;
    char     leaf[96];
    char     sha256[kSha256HexLen + 1u];
    unsigned sizeLow, sizeHigh;
    unsigned createdLow, createdHigh;
    unsigned writtenLow, writtenHigh;
};

// Witness the full operator configuration-file family, including additions.
struct CarrierWitnessSet {
    bool     enumerated;
    bool     overflow;
    unsigned count;
    CarrierFileWitness files[kCarrierWitnessMax];
};

bool CaptureOneCarrier(const char* full, const char* leaf, CarrierFileWitness* w) {
    w->witnessed = false;
    w->present = false;
    w->sha256[0] = '\0';
    w->sizeLow = 0u; w->sizeHigh = 0u;
    w->createdLow = 0u; w->createdHigh = 0u;
    w->writtenLow = 0u; w->writtenHigh = 0u;
    lstrcpynA(w->leaf, leaf, sizeof(w->leaf));
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!GetFileAttributesExA(full, GetFileExInfoStandard, &fad)) {
        // ABSENT is a state a real carrier may legitimately be in, and it must STAY that state. Any
        // other error is NOT "absent", and is reported as unwitnessed.
        const DWORD err = GetLastError();
        w->witnessed = (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND);
        return w->witnessed;
    }
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return false;
    if (!FileSha256Hex(full, w->sha256, sizeof(w->sha256))) return false;
    w->sizeLow = fad.nFileSizeLow;
    w->sizeHigh = fad.nFileSizeHigh;
    w->createdLow = fad.ftCreationTime.dwLowDateTime;
    w->createdHigh = fad.ftCreationTime.dwHighDateTime;
    w->writtenLow = fad.ftLastWriteTime.dwLowDateTime;
    w->writtenHigh = fad.ftLastWriteTime.dwHighDateTime;
    w->present = true;
    w->witnessed = true;
    return true;
}

// Every real carrier, right now. false = the family could not be listed (or holds more files than
// the witness can carry), which is a named failure and never a pass.
bool CaptureAllRealCarriers(CarrierWitnessSet* set) {
    set->enumerated = false;
    set->overflow = false;
    set->count = 0u;
    char root[MAX_PATH];
    root[0] = '\0';
    if (!WorkspaceRoot(root, sizeof(root))) return false;
    char dir[MAX_PATH];
    if ((unsigned)lstrlenA(root) + (unsigned)lstrlenA("work") + 2u >= sizeof(dir)) return false;
    lstrcpynA(dir, root, sizeof(dir));
    lstrcatA(dir, "work");
    const DWORD dattrs = GetFileAttributesA(dir);
    if (dattrs == INVALID_FILE_ATTRIBUTES || !(dattrs & FILE_ATTRIBUTE_DIRECTORY)) return false;
    char pattern[MAX_PATH];
    if ((unsigned)lstrlenA(root) + (unsigned)lstrlenA(kCarrierGlobLeaf) + 1u >= sizeof(pattern))
        return false;
    lstrcpynA(pattern, root, sizeof(pattern));
    lstrcatA(pattern, kCarrierGlobLeaf);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) {
        // NO match is a legitimate answer (no carrier has ever been written on this machine), but
        // only when the directory itself is there - a failed enumeration is not "no carriers".
        return GetLastError() == ERROR_FILE_NOT_FOUND;
    }
    set->enumerated = true;
    bool ok = true;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (set->count >= kCarrierWitnessMax) { set->overflow = true; ok = false; break; }
        char full[MAX_PATH];
        if ((unsigned)lstrlenA(dir) + 1u + (unsigned)lstrlenA(fd.cFileName) + 1u >= sizeof(full)) {
            ok = false;
            break;
        }
        lstrcpynA(full, dir, sizeof(full));
        lstrcatA(full, "\\");
        lstrcatA(full, fd.cFileName);
        if (!CaptureOneCarrier(full, fd.cFileName, &set->files[set->count])) { ok = false; break; }
        set->count++;
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return ok;
}

// The difference between two sightings: 0 = identical, 1 = EXISTENCE changed (created or deleted),
// 2 = BYTES changed while present, 3 = METADATA changed (deleted and rewritten with the same bytes),
// 4 = a carrier could not be measured. Matched by leaf name, so the enumeration's order cannot
// decide the verdict.
unsigned CarrierSetsDifference(const CarrierWitnessSet& a, const CarrierWitnessSet& b) {
    if (!a.enumerated || !b.enumerated || a.overflow || b.overflow) return 4u;
    if (a.count != b.count) return 1u;
    for (unsigned i = 0; i < a.count; ++i) {
        if (!a.files[i].witnessed) return 4u;
        const CarrierFileWitness* x = 0;
        for (unsigned j = 0; j < b.count; ++j) {
            if (lstrcmpA(a.files[i].leaf, b.files[j].leaf) == 0) { x = &b.files[j]; break; }
        }
        if (!x || !x->witnessed) return (x ? 4u : 1u);
        if (a.files[i].present != x->present) return 1u;
        if (!a.files[i].present) continue;
        if (a.files[i].sizeLow != x->sizeLow || a.files[i].sizeHigh != x->sizeHigh ||
            lstrcmpA(a.files[i].sha256, x->sha256) != 0) return 2u;
        if (a.files[i].createdLow != x->createdLow || a.files[i].createdHigh != x->createdHigh ||
            a.files[i].writtenLow != x->writtenLow || a.files[i].writtenHigh != x->writtenHigh)
            return 3u;
    }
    return 0u;
}

// The NAME of a difference, for the self-test's detail string: this is what "FAILS BY NAME" means
// here - the tier prints the name, so a red run says which way the operator's file moved.
const char* CarrierDifferenceWhy(unsigned diff) {
    switch (diff) {
        case 1u: return "real_carrier_existence_changed";
        case 2u: return "real_carrier_bytes_changed";
        case 3u: return "real_carrier_metadata_changed";
        case 4u: return "real_carrier_unwitnessed";
        default: return "real_carrier_changed";
    }
}

// ONE DIRECTION, ON ONE FILE OF THE SELF-TEST'S OWN: the REAL `InstallWithConfigPath()` - the same
// body, the same reader and the same guard chain a case runs - driven on a fixture, then asserted
// field by field:
//   * it must REFUSE, with the named reason (`disabled` for the OFF fixture, `game_image` for the
//     armed one in this host, where there is no game image);
//   * it must patch nothing, allocate nothing and count nothing;
//   * and the values it used must be THE FIXTURE'S OWN (`src=file`, the fixture's budget and dwell),
//     which is what tells "the file was read" from "the compiled defaults applied".
bool CarrierLegAt(const char* fixturePath, unsigned wantEnable, unsigned wantBudget, unsigned wantDwell,
                  const char* wantReason, CarrierLegReport* rep, const char** whyName) {
    rep->ran = true;
    rep->ok = false;
    rep->enableSrc = "default";
    rep->budgetSrc = "default";
    rep->dwellSrc = "default";
    rep->reason[0] = '\0';
    lstrcpynA(rep->path, fixturePath ? fixturePath : "", sizeof(rep->path));
    const unsigned hits0 = g_hits;
    const int r = InstallWithConfigPath(fixturePath) ? 1 : 0;
    const char* refused = g_refuseReason ? g_refuseReason : "none";
    rep->installReturn = r;
    rep->installed = g_installed ? 1u : 0u;
    rep->stubMem = g_stubMem ? 1u : 0u;
    rep->hits = g_hits;
    rep->enable = g_enable;
    rep->budget = g_budget;
    rep->dwell = g_dwellMs;
    rep->enableSrc = g_enableSrc;
    rep->budgetSrc = g_budgetSrc;
    rep->dwellSrc = g_dwellSrc;
    lstrcpynA(rep->reason, refused, sizeof(rep->reason));
    const bool refusedNothing = (r == 0 && g_installed == 0 && g_stubMem == 0 && g_hits == hits0);
    const bool named = (lstrcmpA(refused, wantReason) == 0);
    const bool fromFile = (g_enable == wantEnable && g_budget == wantBudget &&
                           g_dwellMs == wantDwell && lstrcmpA(g_enableSrc, "file") == 0 &&
                           lstrcmpA(g_budgetSrc, "file") == 0 && lstrcmpA(g_dwellSrc, "file") == 0);
    // Record each self-test fixture direction and outcome independently.
    Log("LOADING_PROMPT SELFTEST_LEG carrier=%s direction=%s reason=%s install=%d installed=%u stub_mem=%u "
        "hits=%u expect_enable=%u enable=%u maxanswers=%u dwell_ms=%u src=%s budget_src=%s "
        "dwell_src=%s ok=%u (the self-test's own carrier fixture: nothing patched, nothing "
        "allocated, nothing counted)",
        fixturePath ? fixturePath : "(unbuilt)", wantEnable ? "armed" : "disarmed", refused, r,
        rep->installed, rep->stubMem, rep->hits, wantEnable, rep->enable, rep->budget, rep->dwell,
        rep->enableSrc, rep->budgetSrc, rep->dwellSrc,
        (refusedNothing && named && fromFile) ? 1u : 0u);
    if (!refusedNothing) {
        *whyName = wantEnable ? "armed_install_not_fail_closed" : "install_not_fail_closed";
        return false;
    }
    if (!named) {
        *whyName = wantEnable ? "armed_wrong_refusal" : "disarmed_wrong_refusal";
        return false;
    }
    if (!fromFile) {
        *whyName = wantEnable ? "armed_fixture_not_read" : "disarmed_fixture_not_read";
        return false;
    }
    rep->ok = true;
    return true;
}

// BOTH DIRECTIONS AND THE WITNESS, IN ONE PLACE, ONCE PER `SelfTest()`: the two fixtures are written
// into the self-test's own scratch leaf, each is driven through the real install, and the real
// carriers are witnessed before, during and after. Returns 0 on success, or the NAME of the first
// failure. Both legs always run, so a red run still reports BOTH directions.
bool CarrierSelfTest(const char** whyName) {
    *whyName = "ok";
    CarrierWitnessSet before, during, after;
    bool legs = true;
    const char* legWhy = "ok";

    // (0) THE REAL CARRIERS, BEFORE ANYTHING THIS CHECK WRITES
    if (!CaptureAllRealCarriers(&before)) { *whyName = "real_carrier_unwitnessed"; return false; }

    // (1) THE FIXTURES: this check's OWN carriers, one per direction
    if (!BuildAndWriteFixtures()) { *whyName = "carrier_fixture_path"; return false; }

    // (2) ... and the real carriers AGAIN while both fixtures exist: a write that escaped the seam
    // is caught at the point it happened, not only by the comparison after the legs.
    if (!CaptureAllRealCarriers(&during)) { *whyName = "real_carrier_unwitnessed"; return false; }

    // (3) THE DISARMED DIRECTION: the module's own OFF path, on the OFF fixture. `maxanswers=7` and
    // `dwell_ms=0` are the fixture's own values, so a compiled-default answer cannot pass here.
    if (!CarrierLegAt(g_fixtureDisarmed, kEnableDefault, kFixtureDisarmedBudget, 0u, "disabled",
                      &g_legDisarmed, &legWhy)) legs = false;

    // (4) THE ARMED DIRECTION: the switch ON out of the fixture, which in this host (no game image)
    // must stop fail-closed at the identity guard and patch nothing.
    if (!CarrierLegAt(g_fixtureArmed, 1u, kFixtureArmedBudget, kFixtureArmedDwell, "game_image",
                      &g_legArmed, &legWhy)) legs = false;

    // (5) THE MODULE GOES BACK TO ITS COMPILED DEFAULTS - `Install()` read a file; the module's own
    // contract is that a file can never leave a switch behind.
    g_enable = kEnableDefault;
    g_budget = kBudgetDefault;
    g_dwellMs = kDwellMsDefault;
    g_dwellSrc = "default";
    g_enableSrc = "default";
    g_budgetSrc = "default";

    // (6) THE REAL CARRIERS, AFTER EVERYTHING - the measurement, not the promise
    if (!CaptureAllRealCarriers(&after)) { *whyName = "real_carrier_unwitnessed"; return false; }
    const unsigned midDiff = CarrierSetsDifference(before, during);
    const unsigned endDiff = CarrierSetsDifference(before, after);

    g_carrierWitness.ran = true;
    g_carrierWitness.files = before.count;
    g_carrierWitness.diff = midDiff ? midDiff : endDiff;
    g_carrierWitness.why = CarrierDifferenceWhy(g_carrierWitness.diff);
    g_carrierWitness.ok = (g_carrierWitness.diff == 0u);
    g_carrierWitness.path[0] = '\0';
    g_carrierWitness.presentBefore = 0u;
    g_carrierWitness.presentAfter = 0u;
    g_carrierWitness.shaBefore[0] = '\0';
    g_carrierWitness.shaAfter[0] = '\0';
    g_carrierWitness.existenceSame = 0u;
    g_carrierWitness.bytesSame = 0u;
    g_carrierWitness.timesSame = 0u;
    {
        char prod[MAX_PATH];
        prod[0] = '\0';
        if (ResolveConfigPath(prod, sizeof(prod))) lstrcpynA(g_carrierWitness.path, prod, sizeof(g_carrierWitness.path));
        const char* last = 0;
        for (const char* p = g_carrierWitness.path; *p; ++p) if (*p == '\\') last = p;
        const char* leaf = last ? last + 1 : g_carrierWitness.path;
        for (unsigned i = 0; i < before.count; ++i) {
            if (lstrcmpA(before.files[i].leaf, leaf) != 0) continue;
            const CarrierFileWitness* b = &before.files[i];
            const CarrierFileWitness* a = 0;
            for (unsigned j = 0; j < after.count; ++j) {
                if (lstrcmpA(after.files[j].leaf, leaf) == 0) { a = &after.files[j]; break; }
            }
            g_carrierWitness.presentBefore = b->present ? 1u : 0u;
            g_carrierWitness.presentAfter = (a && a->present) ? 1u : 0u;
            if (b->present) lstrcpynA(g_carrierWitness.shaBefore, b->sha256, sizeof(g_carrierWitness.shaBefore));
            if (a && a->present) lstrcpynA(g_carrierWitness.shaAfter, a->sha256, sizeof(g_carrierWitness.shaAfter));
            g_carrierWitness.existenceSame = (b->present == (a && a->present)) ? 1u : 0u;
            g_carrierWitness.bytesSame = (b->present == (a && a->present) &&
                                          (!b->present || (b->sizeLow == a->sizeLow &&
                                                           b->sizeHigh == a->sizeHigh &&
                                                           lstrcmpA(b->sha256, a->sha256) == 0))) ? 1u : 0u;
            g_carrierWitness.timesSame = (b->present == (a && a->present) &&
                                          (!b->present || (b->createdLow == a->createdLow &&
                                                           b->createdHigh == a->createdHigh &&
                                                           b->writtenLow == a->writtenLow &&
                                                           b->writtenHigh == a->writtenHigh))) ? 1u : 0u;
            break;
        }
    }
    Log("LOADING_PROMPT CARRIER_WITNESS self_test=1 files=%u path=%s present=%u->%u sha256=%s->%s "
        "existence_same=%u bytes_same=%u times_same=%u fixture=%s disarmed=1 (no self-test fixture "
        "body was written to any real lss\\*_config.ini)",
        g_carrierWitness.files,
        g_carrierWitness.path[0] ? g_carrierWitness.path : "(unresolved)",
        g_carrierWitness.presentBefore, g_carrierWitness.presentAfter,
        g_carrierWitness.presentBefore ? g_carrierWitness.shaBefore : "(absent)",
        g_carrierWitness.presentAfter ? g_carrierWitness.shaAfter : "(absent)",
        g_carrierWitness.existenceSame, g_carrierWitness.bytesSame, g_carrierWitness.timesSame,
        kFixtureDirLeaf);

    if (!legs) { *whyName = legWhy; return false; }
    if (g_carrierWitness.diff != 0u) { *whyName = g_carrierWitness.why; return false; }
    return true;
}

// Production installs pass a null path and resolve the normal configuration.
// The self-test passes a fixture path to exercise armed and disarmed behavior
// through the same reader and guard chain without inheriting operator state.
bool Install() {
    return InstallWithConfigPath(0);
}

bool InstallWithConfigPath(const char* configPath) {
    LogInit();
    if (configPath || g_testEngine) {
        g_productSessionRequired = 0u;
        g_productSessionSource = "selftest_optout";
    } else {
        LoadProductSessionConfig();
    }
    if (configPath) {
        // The run's own log names the file the switch really came from, so a fixture install line
        // can never be read as "the operator's carrier said this".
        char prod[MAX_PATH];
        prod[0] = '\0';
        if (!ResolveConfigPath(prod, sizeof(prod))) lstrcpynA(prod, "(unresolved)", sizeof(prod));
        Log("LOADING_PROMPT SELFTEST_CARRIER path=%s (this leg's carrier is the self-test's own fixture; "
            "the operator's carrier %s was NOT read for it - the real carriers are only witnessed)",
            configPath, prod);
        ReadConfigAt(configPath);
    } else {
        ReadConfig();
    }
    Log("LOADING_PROMPT_CONFIG enable=%u maxanswers=%u dwell_ms=%u src=%s budget_src=%s dwell_src=%s "
        "(compiled default enable=%u dwell_ms=%u)",
        g_enable, g_budget, g_dwellMs, g_enableSrc, g_budgetSrc, g_dwellSrc,
        kEnableDefault, kDwellMsDefault);
    Log("PRODUCT_SESSION required=%u src=%s", g_productSessionRequired,
        g_productSessionSource ? g_productSessionSource : "unknown");
    // own_dir_steam distinguishes an accepted module-directory Steam path from
    // a path outside Steam. Refused paths remain empty and are not logged.
    Log("LOADING_PROMPT LOG_BOUNDARY own_dir_steam=%u path=\"%s\" (a path carrying \\steamapps\\ or "
        "\\steam\\ is refused UNLESS it is inside this module's own directory; every other Steam path is refused before any write)",
        g_logOwnDirSteam, g_logPath[0] ? g_logPath : "(none)");
    if (g_enable != 1u) {
        // NOTHING is patched, allocated or called: the un-armed case is vanilla byte-for-byte.
        Refuse("disabled", 0, 0);
        Log("LOADING_PROMPT DISARMED enable=%u (no site byte written, no page allocated, no engine call)", g_enable);
        return false;
    }
    if (!GameImage()) { Refuse("game_image", 0, 0); return false; }
    g_gameImage = true;
    if (!WindowMatches(kSiteVa, kSiteBytes, kSiteSteal)) { Refuse("site_bytes", 0, 0); return false; }
    if (!WindowMatches(kResumeVa, kResumeBytes, sizeof(kResumeBytes))) { Refuse("resume_bytes", 0, 0); return false; }
    // THE GAME-STATE TELEMETRY'S OWN WINDOW, IMMEDIATELY BEFORE THE SITE - CLASSIFIED, NOT PINNED (section 1b):
    // the engine's own five bytes (the game-state telemetry absent) and the game-state telemetry's `E9 rel32` into an
    // executable page are BOTH accepted, and its verdict is logged BEFORE any later refusal so the
    // next case's log always states which arm was taken.
    unsigned presiteTarget = 0u;
    const PreSiteState presite = ClassifyPreSite(kPreSiteVa, kPreSiteBytes, sizeof(kPreSiteBytes),
                                                 &presiteTarget);
    {
        unsigned char seen[kPreSiteJumpLen];
        char seenHex[kPreSiteJumpLen * 3u + 1u];
        char wantHex[sizeof(kPreSiteBytes) * 3u + 1u];
        seenHex[0] = '\0';
        if (!WindowRead(kPreSiteVa, seen, sizeof(seen))) {
            lstrcpynA(seenHex, "unreadable", sizeof(seenHex));
        } else {
            HexBytes(seen, sizeof(seen), seenHex, sizeof(seenHex));
        }
        HexBytes(kPreSiteBytes, sizeof(kPreSiteBytes), wantHex, sizeof(wantHex));
        Log("LOADING_PROMPT PRESITE va=0x%08X state=%s target=0x%08X read=\"%s\" want=\"%s\" (engine = the "
            "game-state is absent; game_state = a 5-byte E9 rel32 into a readable+executable page)",
            kPreSiteVa, PreSiteStateName(presite), presiteTarget, seenHex, wantHex);
    }
    if (presite == kPreSiteForeign) { Refuse("presite_bytes", 0, 0); return false; }
    if (presite == kPreSiteJumpBad) { Refuse("presite_target", 0, 0); return false; }
    g_preSiteState = presite;
    g_preSiteTarget = presiteTarget;
    // The three facts the site rests on: EBP is arg1 (the context struct) and [ebp+4] is the
    // GameObj; the site is the NULL-arbiter arm's target; and [eax+0x34] is the deciding byte.
    if (!WindowMatches(kDriverEbpVa, kDriverEbpBytes, sizeof(kDriverEbpBytes)) ||
        !WindowMatches(kDriverArbVa, kDriverArbBytes, sizeof(kDriverArbBytes)) ||
        !WindowMatches(kDriverGateVa, kDriverGateBytes, sizeof(kDriverGateBytes))) {
        Refuse("driver_bytes", 0, 0); return false;
    }
    if (!WindowMatches(kHandlerVa, kHandlerHead, sizeof(kHandlerHead))) { Refuse("handler_bytes", 0, 0); return false; }
    if (!WindowMatches(kHandlerTailVa, kHandlerTail, sizeof(kHandlerTail))) { Refuse("handler_tail", 0, 0); return false; }
    if (!WindowMatches(kPanelCtorVa, kPanelCtorBytes, sizeof(kPanelCtorBytes))) { Refuse("panel_ctor_bytes", 0, 0); return false; }
    if (!WindowReadable(kVtableSlotVa, 4u) || !WindowMatches(kVtableSlotVa, kVtableSlotBytes,
                                                             sizeof(kVtableSlotBytes))) {
        Refuse("vtable_slot", 0, 0); return false;
    }
    // The call target must lie inside the loaded image and be readable: a module that called an
    // address outside it would be calling something that is not the engine at all.
    if (kHandlerVa < g_base || kHandlerVa + sizeof(kHandlerHead) > g_base + kSizeOfImage ||
        !WindowReadable(kHandlerVa, sizeof(kHandlerHead))) {
        Refuse("handler_outside_image", 0, 0); return false;
    }
    // THE REAL ReadableRange HERE, NEVER THE SEAM - and in the SYNTHETIC-ENGINE test the chain stops
    // at this guard BY CONSTRUCTION (`g_testEngine`), because a synthetic engine has no site page to
    // patch: the test therefore never reaches the allocation or the write, whatever this host's
    // address layout happens to be. In a game `g_testEngine` is false and this is exactly the
    // original readability requirement on the six bytes the module is about to overwrite.
    if (g_testEngine || !ReadableRange(kSiteVa, kSiteSteal)) { Refuse("site_writable", 0, 0); return false; }
    DWORD probe = 0;
    if (!VirtualProtect((void*)kSiteVa, kSiteSteal, PAGE_EXECUTE_READWRITE, &probe)) {
        Refuse("site_writable", 0, 0); return false;
    }
    DWORD probeBack = 0;
    VirtualProtect((void*)kSiteVa, kSiteSteal, probe, &probeBack);

    void* page = AllocNearStub(kSiteVa);
    if (!page) { Refuse("stub_page", 0, 0); return false; }
    const unsigned stubVa = (unsigned)page;
    if (!FitsRel32(stubVa + kOffCallDisp, (unsigned)&LaOnGate) ||
        !FitsRel32(stubVa + kOffDoneDisp, kDoneArmVa) ||
        !FitsRel32(stubVa + kOffResumeDisp, kResumeVa)) {
        VirtualFree(page, 0, MEM_RELEASE);
        Refuse("stub_reach", 0, 0); return false;
    }
    unsigned char stub[kStubLength];
    if (BuildStub(stub, stubVa, (unsigned)&LaOnGate, kDoneArmVa, kResumeVa) != kStubLength) {
        VirtualFree(page, 0, MEM_RELEASE);
        Refuse("stub_page", 0, 0); return false;
    }
    memcpy(page, stub, kStubLength);
    FlushInstructionCache(GetCurrentProcess(), page, kStubLength);

    unsigned char patch[kSiteSteal] = {};
    patch[0] = 0xE9;
    const long long rel = (long long)stubVa - (long long)(kSiteVa + 5);
    const unsigned r = (unsigned)(int)rel;
    patch[1] = (unsigned char)(r & 0xFF);
    patch[2] = (unsigned char)((r >> 8) & 0xFF);
    patch[3] = (unsigned char)((r >> 16) & 0xFF);
    patch[4] = (unsigned char)((r >> 24) & 0xFF);
    patch[5] = 0x90u;
#if defined(LSS_UNIFIED_RUNTIME)
    // Keep custody on any ambiguous post-attempt failure: a CPU may have
    // reached this page even if the site cannot be read back exactly.
    g_stubMem = page;
    g_stubVa = page;
    g_installed = true;
#endif
    if (!WriteCode((void*)kSiteVa, patch, kSiteSteal)) { Refuse("site_writable", 0, 0); return false; }
    if (!BytesMatch(kSiteVa, patch, kSiteSteal)) { Refuse("patch_took", 0, 0); return false; }

    g_stubMem = page;
    g_stubVa = page;
    g_installed = true;
    g_onEvent = (OnEventFn)(kHandlerVa + (g_base - kImageBase));
    ArmBudget();
    // A fresh process has no dwell window; `Install()` states so explicitly so a re-arm (a test, or
    // a second loading screen) can never inherit the previous window's start tick.
    g_dwellArmed = false;
    g_dwellPanel = 0u;
    g_dwellStart = 0u;
    g_dwellHits = 0u;
    Log("LOADING_PROMPT INSTALL site=0x%08X stub=0x%08X steal=%u resume=0x%08X handler=0x%08X vtable=0x%08X "
        "slot=%u budget=%u dwell_ms=%u presite=%s presite_target=0x%08X",
        kSiteVa, stubVa, kSiteSteal, kResumeVa, kHandlerVa, kVtableVa, kVtableSlot, g_budget,
        g_dwellMs, PreSiteStateName(presite), presiteTarget);
    return true;
}

void Uninstall() {
    g_dwellArmed = false;   // a window cannot outlive the hook it belongs to
    if (g_installed) {
        if (WriteCode((void*)kSiteVa, kSiteBytes, kSiteSteal)) {
            if (BytesMatch(kSiteVa, kSiteBytes, kSiteSteal)) g_reverts++;
        }
        g_installed = false;
    }
    Log("LOADING_PROMPT SUMMARY hits=%u answers=%u refusals=%u handler_refused=%u budget_stops=%u reverts=%u "
        "site=0x%08X restored=%u enabled=%u installed=0 page_kept=%u reason=%s dwell_ms=%u "
        "dwell_waits=%u dwell_dropped=%u",
        g_hits, g_answers, g_refusals, g_handlerRefused, g_budgetStops, g_reverts,
        kSiteVa, g_reverts, g_enable, g_stubMem ? 1u : 0u, g_refuseReason, g_dwellMs,
        g_dwellWaits, g_dwellDrops);
    // The stub page is deliberately NOT freed: a thread could be inside the stub while the site
    // is being restored, and the process exit releases it anyway.
}

} // namespace la

// ===========================================================================
// exports
// ===========================================================================
extern "C" __declspec(dllexport) int LaInstall() { return la::Install() ? 1 : 0; }
extern "C" __declspec(dllexport) void LaUninstall() { la::Uninstall(); }
extern "C" __declspec(dllexport) int LaInstalled() { return la::g_installed ? 1 : 0; }
extern "C" __declspec(dllexport) unsigned LaHits() { return la::g_hits; }
extern "C" __declspec(dllexport) unsigned LaAnswers() { return la::g_answers; }
extern "C" __declspec(dllexport) unsigned LaRefusals() { return la::g_refusals; }
extern "C" __declspec(dllexport) unsigned LaHandlerRefused() { return la::g_handlerRefused; }
extern "C" __declspec(dllexport) unsigned LaBudgetStops() { return la::g_budgetStops; }
extern "C" __declspec(dllexport) unsigned LaReverts() { return la::g_reverts; }
extern "C" __declspec(dllexport) unsigned LaStubLength() { return la::kStubLength; }
extern "C" __declspec(dllexport) unsigned LaStubOffCall() { return la::kOffCallDisp; }
extern "C" __declspec(dllexport) unsigned LaStubOffJmp() { return la::kOffResumeDisp; }
extern "C" __declspec(dllexport) unsigned LaStubOffJne() { return la::kOffJne; }
extern "C" __declspec(dllexport) unsigned LaStubOffDone() { return la::kOffDoneDisp; }
extern "C" __declspec(dllexport) unsigned LaBuildStub(unsigned char* out, unsigned stubVa,
                                                     unsigned callTarget, unsigned doneVa,
                                                     unsigned resumeVa) {
    return la::BuildStub(out, stubVa, callTarget, doneVa, resumeVa);
}
extern "C" __declspec(dllexport) unsigned LaGuardCount() { return la::kGuardCount; }
extern "C" __declspec(dllexport) unsigned LaGuardCountAt(unsigned i) {
    return (i < la::kGuardCount) ? la::g_guardCounts[i] : 0u;
}
extern "C" __declspec(dllexport) const char* LaGuardNameAt(unsigned i) {
    return (i < la::kGuardCount) ? la::kGuardNames[i] : "";
}
extern "C" __declspec(dllexport) unsigned LaRefuseReason(char* out, unsigned cap) {
    const char* s = la::g_refuseReason ? la::g_refuseReason : "none";
    unsigned i = 0;
    if (!out || cap == 0) return 0;
    for (; s[i] && i + 1 < cap; ++i) out[i] = s[i];
    out[i] = '\0';
    return i;
}
// The decision on its own, so a host can drive the REAL handler without executing the stub.
extern "C" __declspec(dllexport) void LaDecideCtx(void* ctx) { la::LaOnGate(ctx); }
// The issue seam: the self-test installs a recorder here and takes it out again.
extern "C" __declspec(dllexport) void LaSetIssueProbe(la::IssueFn fn) {
    la::g_issue = fn ? fn : la::DefaultIssue;
}
extern "C" __declspec(dllexport) void LaResetIssueProbe() { la::g_issue = la::DefaultIssue; }
// The engine-call seam: the self-test points this at an EMITTED fake handler (never at the game).
extern "C" __declspec(dllexport) void LaSetOnEvent(void* fn) { la::g_onEvent = (la::OnEventFn)fn; }
extern "C" __declspec(dllexport) void* LaGetOnEvent() { return (void*)la::g_onEvent; }
extern "C" __declspec(dllexport) void LaForceGameImage(unsigned on) { la::g_gameImage = (on != 0u); }
// THE SYNTHETIC-ENGINE SEAM (test-only). `LaSetTestEngine(1)` makes the identity guard report the
// analysed build; `LaTestWindowAdd` supplies one pinned window's bytes. Both are used by
// `LaEngineArmsSelfTest` alone, and it asserts the seam is OFF before and after it runs.
extern "C" __declspec(dllexport) void LaSetTestEngine(unsigned on) { la::g_testEngine = (on != 0u); }
extern "C" __declspec(dllexport) unsigned LaTestEngine() { return la::g_testEngine ? 1u : 0u; }
extern "C" __declspec(dllexport) void LaTestWindowReset() { la::TestWindowReset(); }
extern "C" __declspec(dllexport) unsigned LaTestWindowCount() { return la::g_testWindowCount; }
extern "C" __declspec(dllexport) unsigned LaTestWindowAdd(unsigned va, const unsigned char* bytes,
                                                          unsigned len) {
    return la::TestWindowAdd(va, bytes, len) ? 1u : 0u;
}
// The classifier on its own, so a host can drive the REAL classification of the CURRENT window.
extern "C" __declspec(dllexport) unsigned LaClassifyPreSite(unsigned* targetOut) {
    const la::PreSiteState st = la::ClassifyPreSite(la::kPreSiteVa, la::kPreSiteBytes,
                                                    sizeof(la::kPreSiteBytes), targetOut);
    return (unsigned)st;
}
extern "C" __declspec(dllexport) const char* LaPreSiteStateName(unsigned st) {
    return la::PreSiteStateName((la::PreSiteState)st);
}
extern "C" __declspec(dllexport) unsigned LaPreSiteState() { return (unsigned)la::g_preSiteState; }
extern "C" __declspec(dllexport) unsigned LaPreSiteTarget() { return la::g_preSiteTarget; }
extern "C" __declspec(dllexport) unsigned LaHostSiteReadable() {
    return la::ReadableRange(la::kSiteVa, la::kSiteSteal) ? 1u : 0u;
}
extern "C" __declspec(dllexport) void LaSetEnabled(unsigned enable, unsigned budget) {
    la::g_enable = enable;
    la::g_budget = budget;
    la::ArmBudget();
}
// THE DWELL'S TEST SEAMS (test-only; in a case the CARRIER is what sets the dwell). `LaSetDwell`
// arms the wait without a carrier file, and `LaDwellSelfTest` is the module's own bounded /
// fail-open / "the compiled default waits nothing" proof - it holds its own fake clock, so it never
// has to sleep. The read-backs below exist so the host can print the values it asserted against.
extern "C" __declspec(dllexport) void LaSetDwell(unsigned ms) {
    la::g_dwellMs = ms;
    la::g_dwellArmed = false;
    la::g_dwellWaits = 0u;
    la::g_dwellDrops = 0u;
}
extern "C" __declspec(dllexport) unsigned LaDwellMs() { return la::g_dwellMs; }
extern "C" __declspec(dllexport) unsigned LaDwellDefault() { return la::kDwellMsDefault; }
extern "C" __declspec(dllexport) unsigned LaDwellMax() { return la::kDwellMsMax; }
extern "C" __declspec(dllexport) unsigned LaParseConfig(const char* text, unsigned len,
                                                        unsigned* enable, unsigned* budget) {
    la::ParsedConfig pc;
    const unsigned n = la::ParseConfigText(text, len, &pc);
    if (enable) *enable = pc.enable;
    if (budget) *budget = pc.budget;
    return n;
}
extern "C" __declspec(dllexport) unsigned LaEventCode() { return (unsigned)la::kEventCode; }
extern "C" __declspec(dllexport) unsigned LaEventType() { return (unsigned)la::kEventType; }
extern "C" __declspec(dllexport) unsigned LaEventCodeRange(unsigned* hiExcl) {
    if (hiExcl) *hiExcl = (unsigned)la::kCodeRangeHiExcl;
    return (unsigned)la::kCodeRangeLo;
}
// Report the resolved configuration path and file metadata without opening
// the operator's configuration file.
extern "C" __declspec(dllexport) unsigned LaConfigPath(char* out, unsigned cap, int* exists) {
    char path[MAX_PATH];
    path[0] = '\0';
    const bool ok = la::ResolveConfigPath(path, sizeof(path));
    if (exists) {
        const DWORD attrs = GetFileAttributesA(path);
        *exists = (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) ? 1 : 0;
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
namespace la {

// ---- the recorder: proves the arguments of the ONE engine call without calling it ----------
struct Recorder {
    unsigned calls;
    void* panel;
    int type;
    int pad;
    int code;
};
Recorder g_rec;

unsigned char __cdecl RecordIssue(void* panel, const LaEvent* ev) {
    g_rec.calls++;
    g_rec.panel = panel;
    if (ev && ReadableRange((unsigned)ev, sizeof(LaEvent))) {
        g_rec.type = ev->type;
        g_rec.pad = ev->pad;
        g_rec.code = ev->code;
    } else {
        g_rec.type = -1; g_rec.pad = -1; g_rec.code = -1;
    }
    return 1;
}

void RecReset() {
    g_rec.calls = 0; g_rec.panel = 0; g_rec.type = -1; g_rec.pad = -1; g_rec.code = -1;
}

// ---- the emitted fake engine handler and the emitted continuation probe --------------------
// Both are BUILT AT RUN TIME inside the self-test and patched to the C recorders by rel32, so the
// harness never has to name an assembler symbol.
struct SinkRec {
    unsigned calls;
    void* panel;
    void* ev;
    unsigned arg2;
    unsigned arg3;
};
SinkRec g_sink;

void __cdecl SinkRecord(void* panel, const void* ev, unsigned arg2, unsigned arg3) {
    g_sink.calls++;
    g_sink.panel = panel;
    g_sink.ev = (void*)ev;
    g_sink.arg2 = arg2;
    g_sink.arg3 = arg3;
}

struct ResumeRec {
    unsigned calls;
    void* eaxAtResume;
    unsigned flags;
};
ResumeRec g_resume;
ResumeRec g_done;

void __cdecl ResumeRecord(void* eaxAtResume, unsigned flags) {
    g_resume.calls++;
    g_resume.eaxAtResume = eaxAtResume;
    g_resume.flags = flags;
}

void __cdecl DoneRecord(void* eaxAtResume, unsigned flags) {
    g_done.calls++;
    g_done.eaxAtResume = eaxAtResume;
    g_done.flags = flags;
}

void BothRecReset() {
    g_resume.calls = 0; g_resume.eaxAtResume = 0; g_resume.flags = 0;
    g_done.calls = 0; g_done.eaxAtResume = 0; g_done.flags = 0;
}

// The fake engine handler, entered the way LaInvoke enters the real one:
//   ECX = the panel (thiscall), [esp+4] = ARG1 (the event), [esp+8] = ARG2, [esp+12] = ARG3.
// It records what it received through a C recorder, then returns AL and leaves ZF AS THE TEST
// WANTS IT: `alZero == 1` emits `xor eax,eax` (AL = 0 AND ZF = 1 - so a missing replay of
// `test eax,eax` is DETECTED), `alZero == 0` emits `mov al,1`.
const unsigned kSinkLength = 36u;
const unsigned kSinkRelAt  = 22u;   // the rel32 field of the `call SinkRecord`
const unsigned kSinkAlAt   = 31u;   // `xor eax,eax` / `mov al,1`

unsigned EmitFakeHandler(unsigned char* out, unsigned va, unsigned recorder, unsigned alZero) {
    if (!out) return 0;
    for (unsigned i = 0; i < kSinkLength; ++i) out[i] = 0xCC;
    unsigned n = 0;
    out[n++] = 0x50;                                      // push eax
    out[n++] = 0x51;                                      // push ecx
    out[n++] = 0x8B; out[n++] = 0x44; out[n++] = 0x24; out[n++] = 0x0C;  // mov eax,[esp+0x0C]=ev
    out[n++] = 0x8B; out[n++] = 0x4C; out[n++] = 0x24; out[n++] = 0x10;  // mov ecx,[esp+0x10]=a2
    out[n++] = 0x8B; out[n++] = 0x54; out[n++] = 0x24; out[n++] = 0x14;  // mov edx,[esp+0x14]=a3
    out[n++] = 0x52;                                      // push edx  (arg4)
    out[n++] = 0x51;                                      // push ecx  (arg3)
    out[n++] = 0x50;                                      // push eax  (arg2 = the event)
    out[n++] = 0xFF; out[n++] = 0x74; out[n++] = 0x24; out[n++] = 0x10;  // push [esp+0x10]=panel
    out[n++] = 0xE8;                                      // call SinkRecord
    const unsigned relAt = n;
    out[n++] = 0; out[n++] = 0; out[n++] = 0; out[n++] = 0;
    out[n++] = 0x83; out[n++] = 0xC4; out[n++] = 0x10;    // add esp,0x10
    out[n++] = 0x59;                                      // pop ecx
    out[n++] = 0x58;                                      // pop eax
    const unsigned alAt = n;
    if (alZero) { out[n++] = 0x31; out[n++] = 0xC0; }     // xor eax,eax  (AL=0, ZF=1)
    else        { out[n++] = 0xB0; out[n++] = 0x01; }     // mov al,1
    out[n++] = 0xC2; out[n++] = 0x0C; out[n++] = 0x00;    // ret 0xC  (the engine's own cleanup)
    if (n != kSinkLength) return 0;
    if (relAt != kSinkRelAt || alAt != kSinkAlAt) return 0;
    const long long d = (long long)recorder - (long long)(va + relAt + 4);
    if (d < -2147483648LL || d > 2147483647LL) return 0;
    const unsigned dd = (unsigned)(int)d;
    out[relAt + 0] = (unsigned char)(dd & 0xFF);
    out[relAt + 1] = (unsigned char)((dd >> 8) & 0xFF);
    out[relAt + 2] = (unsigned char)((dd >> 16) & 0xFF);
    out[relAt + 3] = (unsigned char)((dd >> 24) & 0xFF);
    return kSinkLength;
}

// The continuation probe, entered by the stub's final `jmp`:
//   9c            pushfd                        ; [esp] = EFLAGS
//   50            push eax                      ; [esp] = EAX (the replayed panel)
//   ff 74 24 04   push [esp+4]                 ; arg2 = EFLAGS
//   ff 74 24 04   push [esp+4]                 ; arg1 = EAX
//   e8 rel32      call ResumeRecord             ; cdecl(void* eaxAtResume, unsigned flags)
//   83 c4 08      add esp,8                     ; the two arguments
//   83 c4 08      add esp,8                     ; the pushfd/push eax pair
//   c3            ret                           ; back into the harness, after `call eax`
const unsigned kProbeLength = 22u;
const unsigned kProbeRelAt  = 11u;   // the rel32 field of the `call ResumeRecord`
const unsigned kProbeFlagsAt = 2u;   // `ff 74 24 04` reads [esp+4] = EFLAGS
const unsigned kProbeEaxAt   = 6u;   // ... and then [esp+4] = EAX

unsigned EmitResumeProbe(unsigned char* out, unsigned va, unsigned recorder) {
    if (!out) return 0;
    for (unsigned i = 0; i < kProbeLength; ++i) out[i] = 0xCC;
    unsigned n = 0;
    out[n++] = 0x9C;                                      // pushfd
    out[n++] = 0x50;                                      // push eax
    out[n++] = 0xFF; out[n++] = 0x74; out[n++] = 0x24; out[n++] = 0x04;  // push [esp+4]
    out[n++] = 0xFF; out[n++] = 0x74; out[n++] = 0x24; out[n++] = 0x04;  // push [esp+4]
    out[n++] = 0xE8;                                      // call ResumeRecord
    const unsigned relAt = n;
    out[n++] = 0; out[n++] = 0; out[n++] = 0; out[n++] = 0;
    out[n++] = 0x83; out[n++] = 0xC4; out[n++] = 0x08;    // add esp,8
    out[n++] = 0x83; out[n++] = 0xC4; out[n++] = 0x08;    // add esp,8
    out[n++] = 0xC3;                                      // ret
    if (n != kProbeLength) return 0;
    if (relAt != kProbeRelAt) return 0;
    const long long d = (long long)recorder - (long long)(va + relAt + 4);
    if (d < -2147483648LL || d > 2147483647LL) return 0;
    const unsigned dd = (unsigned)(int)d;
    out[relAt + 0] = (unsigned char)(dd & 0xFF);
    out[relAt + 1] = (unsigned char)((dd >> 8) & 0xFF);
    out[relAt + 2] = (unsigned char)((dd >> 16) & 0xFF);
    out[relAt + 3] = (unsigned char)((dd >> 24) & 0xFF);
    return kProbeLength;
}

// ---- a synthetic context struct and a synthetic loading panel --------------------------------
struct Synthetic {
    unsigned char ctx[16];        // [ctx+4] = the GameObj, [ctx+8] = the panel
    unsigned char gameObj[0x40];
    unsigned char panel[0x40];    // +0x30 = the state dword, +0x34 = the gate byte
};

void SynthInit(Synthetic* s, unsigned panelVa) {
    for (unsigned i = 0; i < sizeof(s->ctx); ++i) s->ctx[i] = 0;
    for (unsigned i = 0; i < sizeof(s->gameObj); ++i) s->gameObj[i] = 0;
    for (unsigned i = 0; i < sizeof(s->panel); ++i) s->panel[i] = 0;
    *(unsigned*)s->panel = kVtableVa;
    *(unsigned*)(s->panel + kPanelStateOff) = kPanelState3;
    *(unsigned char*)(s->panel + kPanelGateOff) = 1;
    *(unsigned*)(s->gameObj + 0x34) = 2;                       // LOAD_WaitOthers
    *(unsigned*)(s->ctx + kCtxGameObjOff) = (unsigned)s->gameObj;
    *(unsigned*)(s->ctx + kCtxPanelOff) = panelVa;
}

// ---- stub skeleton + rel32 math at four bases ----------------------------------------------
unsigned StubDiag(unsigned idx, unsigned* out4) {
    const unsigned bases[4] = { kSiteVa, kSiteVa - 0x1000u, 0x7F000000u, 0x00012000u };
    if (idx >= 4u || !out4) return 0;
    unsigned char out[kStubLength];
    const unsigned base = bases[idx];
    const unsigned n = BuildStub(out, base, (unsigned)&LaOnGate, kDoneArmVa, kResumeVa);
    const unsigned gotCall = (unsigned)out[kOffCallDisp] | ((unsigned)out[kOffCallDisp + 1] << 8) |
                             ((unsigned)out[kOffCallDisp + 2] << 16) | ((unsigned)out[kOffCallDisp + 3] << 24);
    const unsigned gotJmp = (unsigned)out[kOffResumeDisp] | ((unsigned)out[kOffResumeDisp + 1] << 8) |
                            ((unsigned)out[kOffResumeDisp + 2] << 16) | ((unsigned)out[kOffResumeDisp + 3] << 24);
    out4[0] = base;
    out4[1] = n;
    out4[2] = gotCall;
    out4[3] = (unsigned)&LaOnGate;
    return gotJmp;
}

int StubSelfTest(unsigned* detail) {
    unsigned bits = 0;
    const unsigned bases[4] = { kSiteVa, kSiteVa - 0x1000u, 0x7F000000u, 0x00012000u };
    for (unsigned i = 0; i < 4; ++i) {
        unsigned char out[kStubLength];
        const unsigned base = bases[i];
        if (!BuildStub(out, base, (unsigned)&LaOnGate, kDoneArmVa, kResumeVa)) continue;
        unsigned char want[kStubLength];
        for (unsigned k = 0; k < kStubLength; ++k) want[k] = 0xCC;
        want[0] = 0x60;
        want[1] = 0x8B; want[2] = 0x44; want[3] = 0x24; want[4] = 0x08;
        want[5] = 0x50; want[6] = 0xE8;
        want[11] = 0x83; want[12] = 0xC4; want[13] = 0x04; want[14] = 0x61;
        want[15] = 0x8B; want[16] = 0x45; want[17] = 0x08;
        want[18] = 0x85; want[19] = 0xC0;
        want[kOffJne] = 0x75; want[kOffJne + 1] = 0x05;
        want[kOffDoneDisp - 1] = 0xE9;
        want[kOffResumeDisp - 5] = 0x80; want[kOffResumeDisp - 4] = 0x78;
        want[kOffResumeDisp - 3] = 0x34; want[kOffResumeDisp - 2] = 0x00;
        want[kOffResumeDisp - 1] = 0xE9;
        for (unsigned k = 0; k < 4; ++k) { want[kOffDoneDisp + k] = 0; want[kOffResumeDisp + k] = 0; }
        const long long wantCall = (long long)(unsigned)&LaOnGate - (long long)(base + kOffCallDisp + 4);
        const long long wantDone = (long long)kDoneArmVa - (long long)(base + kOffDoneDisp + 4);
        const long long wantResume = (long long)kResumeVa - (long long)(base + kOffResumeDisp + 4);
        const unsigned wc = (unsigned)(int)wantCall;
        const unsigned wd = (unsigned)(int)wantDone;
        const unsigned wr = (unsigned)(int)wantResume;
        for (unsigned k = 0; k < 4; ++k) {
            want[kOffCallDisp + k] = (unsigned char)((wc >> (8 * k)) & 0xFF);
            want[kOffDoneDisp + k] = (unsigned char)((wd >> (8 * k)) & 0xFF);
            want[kOffResumeDisp + k] = (unsigned char)((wr >> (8 * k)) & 0xFF);
        }
        bool ok = true;
        for (unsigned k = 0; k < kStubLength; ++k) if (out[k] != want[k]) ok = false;
        if (ok) bits |= (1u << i);
    }
    // A base the rel32 cannot reach must be REFUSED, not emitted with a wrapped displacement.
    {
        unsigned char out[kStubLength];
        const unsigned here = (unsigned)&LaOnGate;
        const unsigned farStub = (here < 0x80000000u) ? (here + 0x80000000u) : (here - 0x80000000u);
        const unsigned farTarget = 0xFF000000u;
        if (BuildStub(out, farStub, here, kDoneArmVa, kResumeVa) == 0u) bits |= (1u << 4);
        if (BuildStub(out, kSiteVa, here, farTarget, kResumeVa) == 0u) bits |= (1u << 5);
        if (BuildStub(out, kSiteVa, here, kDoneArmVa, farTarget) == 0u) bits |= (1u << 6);
    }
    if (detail) *detail = bits;
    return (bits == 0x7Fu) ? 1 : 0;
}

// ---- the emitted routines' own shape -------------------------------------------------------
int EmitterSelfTest(unsigned* detail) {
    unsigned bits = 0;
    unsigned char sink[kSinkLength];
    unsigned char probe[kProbeLength];
    const unsigned sinkVa = 0x00600000u;
    const unsigned probeVa = 0x00600100u;
    if (EmitFakeHandler(sink, sinkVa, (unsigned)&SinkRecord, 1u) == kSinkLength) {
        // ECX is the panel, ARG1 is the event, ARG2/ARG3 exist, and the cleanup is `ret 0xC`.
        if (sink[0] == 0x50 && sink[1] == 0x51) bits |= 1u;
        if (sink[10] == 0x8B && sink[14] == 0x52 && sink[15] == 0x51 && sink[16] == 0x50 &&
            sink[17] == 0xFF && sink[18] == 0x74) bits |= 2u;
        if (sink[21] == 0xE8 && sink[kSinkAlAt] == 0x31 && sink[kSinkAlAt + 1] == 0xC0) bits |= 4u;
        if (sink[kSinkLength - 3] == 0xC2 && sink[kSinkLength - 2] == 0x0C &&
            sink[kSinkLength - 1] == 0x00) bits |= 8u;
    }
    if (EmitFakeHandler(sink, sinkVa, (unsigned)&SinkRecord, 0u) == kSinkLength) {
        if (sink[kSinkAlAt] == 0xB0 && sink[kSinkAlAt + 1] == 0x01) bits |= 16u;
    }
    if (EmitResumeProbe(probe, probeVa, (unsigned)&ResumeRecord) == kProbeLength) {
        if (probe[0] == 0x9C && probe[1] == 0x50) bits |= 32u;
        if (probe[kProbeRelAt - 1] == 0xE8 && probe[kProbeLength - 1] == 0xC3) bits |= 64u;
        // both pushes read [esp+4]: the first is EFLAGS, the second is the saved EAX
        if (probe[kProbeFlagsAt] == 0xFF && probe[kProbeEaxAt] == 0xFF) bits |= 128u;
    }
    if (detail) *detail = bits;
    return (bits == 0xFFu) ? 1 : 0;
}

// ---- the emitted stub EXECUTED on this CPU -------------------------------------------------
// Case A (a real prompt): the stub must reach the handler, the handler must call the EMITTED fake
// engine handler through the real LaInvoke trampoline with ECX = the panel and a three-dword
// frame, the fake must leave ZF = 1, and the flags at the continuation must nonetheless be the
// REPLAYED `test eax,eax` (ZF = 0 for a non-null panel) - the ZF hazard, decided by measurement.
// Case B (a null panel): the same path must refuse, call nothing, and hand the continuation
// ZF = 1. Cases C-F: the named refusals and the budget.
int StubExecSelfTest(unsigned* detail) {
    unsigned bits = 0;
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const unsigned gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000u;
    void* page = VirtualAlloc(0, gran, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    if (!page) { if (detail) *detail = 0; return 0; }
    const unsigned pageVa = (unsigned)page;
    const unsigned stubVa   = pageVa + 0x000u;
    const unsigned sinkVa   = pageVa + 0x100u;
    const unsigned probeVa  = pageVa + 0x200u;   // the RESUME continuation (the engine's `jne`)
    const unsigned doneVa   = pageVa + 0x280u;   // the DONE arm (the replayed `je` being taken)

    unsigned char code[kStubLength];
    const bool stubOk = BuildStub(code, stubVa, (unsigned)&LaOnGate, doneVa, probeVa) == kStubLength;
    unsigned char sink[kSinkLength];
    const bool sinkOk = EmitFakeHandler(sink, sinkVa, (unsigned)&SinkRecord, 1u) == kSinkLength;
    unsigned char sinkOne[kSinkLength];
    const bool sinkOneOk = EmitFakeHandler(sinkOne, sinkVa, (unsigned)&SinkRecord, 0u) == kSinkLength;
    unsigned char probe[kProbeLength];
    const bool probeOk = EmitResumeProbe(probe, probeVa, (unsigned)&ResumeRecord) == kProbeLength;
    unsigned char probeDone[kProbeLength];
    const bool probeDoneOk = EmitResumeProbe(probeDone, doneVa, (unsigned)&DoneRecord) == kProbeLength;
    if (!stubOk || !sinkOk || !sinkOneOk || !probeOk || !probeDoneOk) {
        VirtualFree(page, 0, MEM_RELEASE);
        if (detail) *detail = 0;
        return 0;
    }
    memcpy((void*)stubVa, code, kStubLength);
    memcpy((void*)sinkVa, sink, kSinkLength);
    memcpy((void*)probeVa, probe, kProbeLength);
    memcpy((void*)doneVa, probeDone, kProbeLength);
    FlushInstructionCache(GetCurrentProcess(), page, gran);

    Synthetic s;
    const unsigned counter = 0x5A5A0001u;
    unsigned out[9];

    // --- case A: a real prompt, the fake handler returns AL = 0 with ZF = 1 -----------------
    // The fake deliberately leaves ZF = 1, so if the stub did not replay `test eax,eax` this
    // non-NULL panel would take the DONE arm and the test would fail: this is the ZF hazard for
    // the stolen `je`, decided by measurement.
    SynthInit(&s, (unsigned)s.panel);
    g_enable = 1u;
    g_budget = 4u;
    ArmBudget();
    g_gameImage = false;
    g_issue = DefaultIssue;
    g_onEvent = (OnEventFn)sinkVa;
    g_sink.calls = 0; g_sink.panel = 0; g_sink.ev = 0; g_sink.arg2 = 0xEEEEEEEEu; g_sink.arg3 = 0xEEEEEEEEu;
    BothRecReset();
    const unsigned hitsA = g_hits, refusedA = g_handlerRefused, answersA = g_answers;
    const unsigned left = LaExecStub((void*)stubVa, s.ctx, counter, out);
    if (g_hits == hitsA + 1u) bits |= 1u;
    if (g_sink.calls == 1u && g_sink.panel == (void*)s.panel && g_sink.ev != 0) bits |= 2u;
    {
        // the event the module built: type 3, pad 0, code 0x20 - read out of the fake's copy
        bool evOk = false;
        if (g_sink.ev && ReadableRange((unsigned)g_sink.ev, sizeof(LaEvent))) {
            const LaEvent* ev = (const LaEvent*)g_sink.ev;
            evOk = (ev->type == kEventType && ev->pad == kEventPad && ev->code == kEventCode);
        }
        if (evOk && g_sink.arg2 == 0u && g_sink.arg3 == 0u) bits |= 4u;
    }
    if (g_handlerRefused == refusedA + 1u && g_answers == answersA) bits |= 8u;   // AL = 0 counted
    if (g_resume.calls == 1u && g_done.calls == 0u) bits |= 16u;                 // the RESUME arm
    if (g_resume.eaxAtResume == (void*)s.panel) bits |= 32u;                     // EAX = the panel
    if ((g_resume.flags & 0x40u) == 0u) bits |= 64u;          // ZF = 0: the replayed `cmp` (gate 1)
    if (*(unsigned char*)(s.panel + kPanelGateOff) == 1u) bits |= 128u;           // wrote NOTHING
    if (left == counter) bits |= 256u;                                           // the stack slot survived
    if (out[0] == 0xBBBBBBBBu && out[1] == 0xCCCCCCCCu && out[2] == 0xDDDDDDDDu &&
        out[3] == 0xEEEEEEEEu) bits |= 512u;                                     // registers preserved
    if (out[4] == out[8] && out[5] == (unsigned)s.ctx && out[6] == out[7]) bits |= 1024u;

    // --- case A2: the fake returns AL = 1: the answer is COUNTED and the gate is still the ----
    //     engine's to clear (the module never writes it)
    g_sink.calls = 0;
    BothRecReset();
    memcpy((void*)sinkVa, sinkOne, kSinkLength);
    FlushInstructionCache(GetCurrentProcess(), (void*)sinkVa, kSinkLength);
    const unsigned answersA2 = g_answers;
    const unsigned left2 = LaExecStub((void*)stubVa, s.ctx, counter, out);
    if (g_answers == answersA2 + 1u && g_resume.calls == 1u && g_done.calls == 0u) bits |= 2048u;
    if (*(unsigned char*)(s.panel + kPanelGateOff) == 1u && left2 == counter) bits |= 4096u;

    // --- case A3: the gate byte is already 0: the handler refuses, and the RESUME continuation
    //     must carry the REPLAYED `cmp`'s ZF = 1 ---------------------------------------------
    SynthInit(&s, (unsigned)s.panel);
    *(unsigned char*)(s.panel + kPanelGateOff) = 0;
    g_sink.calls = 0;
    BothRecReset();
    const unsigned answersA3 = g_answers;
    LaExecStub((void*)stubVa, s.ctx, counter, out);
    {
        char reason[64];
        LaRefuseReason(reason, sizeof(reason));
        if (g_sink.calls == 0u && g_answers == answersA3 && lstrcmpA(reason, "gate_zero") == 0 &&
            g_resume.calls == 1u && (g_resume.flags & 0x40u) != 0u) bits |= 8192u;
    }

    // --- case B: a NULL panel -> panel_null, no engine call, and the DONE arm is taken ---------
    SynthInit(&s, 0u);
    g_sink.calls = 0;
    BothRecReset();
    char reason[64];
    const unsigned hitsB = g_hits;
    const unsigned left3 = LaExecStub((void*)stubVa, s.ctx, counter, out);
    LaRefuseReason(reason, sizeof(reason));
    if (g_hits == hitsB + 1u && g_sink.calls == 0u && lstrcmpA(reason, "panel_null") == 0) bits |= 16384u;
    if (g_done.calls == 1u && g_resume.calls == 0u) bits |= 32768u;
    if (left3 == counter && out[6] == out[7]) bits |= 65536u;

    // --- case D: the panel is not in state 3 ------------------------------------------------
    SynthInit(&s, (unsigned)s.panel);
    *(unsigned*)(s.panel + kPanelStateOff) = 2u;
    g_sink.calls = 0;
    LaExecStub((void*)stubVa, s.ctx, counter, out);
    LaRefuseReason(reason, sizeof(reason));
    if (g_sink.calls == 0u && lstrcmpA(reason, "panel_state") == 0) bits |= 131072u;

    // --- case E: not the loading panel at all ------------------------------------------------
    SynthInit(&s, (unsigned)s.panel);
    *(unsigned*)s.panel = 0xDEADBEEFu;
    g_sink.calls = 0;
    LaExecStub((void*)stubVa, s.ctx, counter, out);
    LaRefuseReason(reason, sizeof(reason));
    if (g_sink.calls == 0u && lstrcmpA(reason, "panel_vtable") == 0) bits |= 262144u;

    // Run the emitted hook with the product guard active. A valid frozen LOCAL snapshot still
    // issues its configured native event; VANILLA, a mismatched generation, and a failed query
    // leave the panel untouched and let the emitted stub replay its original test/WAIT route.
    {
        const unsigned savedRequired = g_productSessionRequired;
        const bool savedOverride = g_productSessionTestOverride;
        const unsigned savedHeld = g_productSessionHeld;
        const unsigned savedGeneration = g_productMatchGeneration;
        const bool savedDwellArmed = g_dwellArmed;
        const unsigned savedDwellPanel = g_dwellPanel, savedDwellStart = g_dwellStart;
        const unsigned savedDwellHits = g_dwellHits, savedDwellMs = g_dwellMs;
        const LssSessionStateV1 savedState = g_lssProductSessionTestStateV1;
        const int savedAnswer = g_lssProductSessionTestQueryAnswersV1;
        g_productSessionRequired = 1u;
        g_productSessionTestOverride = true;
        g_lssProductSessionTestQueryAnswersV1 = 1;
        g_enable = 1u;
        g_budget = 4u;
        g_dwellMs = 0u;
        g_gameImage = false;
        g_onEvent = (OnEventFn)sinkVa;
        g_issue = DefaultIssue;
        memcpy((void*)sinkVa, sinkOne, kSinkLength); // AL=1 from the engine callback
        FlushInstructionCache(GetCurrentProcess(), (void*)sinkVa, kSinkLength);
        for (unsigned c = 0; c < 4u; ++c) {
            ProductSessionTestSetLocal(21u + c);
            if (c == 1u) ProductSessionTestSetVanilla();
            if (c == 2u) g_lssProductSessionTestStateV1.freeze_generation = 0u;
            if (c == 3u) g_lssProductSessionTestQueryAnswersV1 = 0;
            SynthInit(&s, (unsigned)s.panel);
            BothRecReset();
            g_sink.calls = 0u;
            const unsigned hitsBefore = g_hits, heldBefore = g_productSessionHeld;
            const unsigned answersBefore = g_answers;
            const unsigned leftProduct = LaExecStub((void*)stubVa, s.ctx, counter, out);
            bool ok = leftProduct == counter && g_resume.calls == 1u && g_done.calls == 0u &&
                g_resume.eaxAtResume == (void*)s.panel && (g_resume.flags & 0x40u) == 0u &&
                *(unsigned char*)(s.panel + kPanelGateOff) == 1u &&
                out[0] == 0xBBBBBBBBu && out[1] == 0xCCCCCCCCu &&
                out[2] == 0xDDDDDDDDu && out[3] == 0xEEEEEEEEu &&
                out[4] == out[8] && out[5] == (unsigned)s.ctx && out[6] == out[7];
            if (c == 0u) {
                ok = ok && g_hits == hitsBefore + 1u && g_productSessionHeld == heldBefore &&
                    g_sink.calls == 1u && g_answers == answersBefore + 1u;
            } else {
                ok = ok && g_hits == hitsBefore && g_productSessionHeld == heldBefore + 1u &&
                    g_sink.calls == 0u && g_answers == answersBefore;
            }
            if (ok) bits |= (1u << (19u + c));
        }
        g_productSessionRequired = savedRequired;
        g_productSessionTestOverride = savedOverride;
        g_productSessionHeld = savedHeld;
        g_productMatchGeneration = savedGeneration;
        g_dwellArmed = savedDwellArmed;
        g_dwellPanel = savedDwellPanel;
        g_dwellStart = savedDwellStart;
        g_dwellHits = savedDwellHits;
        g_dwellMs = savedDwellMs;
        g_lssProductSessionTestStateV1 = savedState;
        g_lssProductSessionTestQueryAnswersV1 = savedAnswer;
    }

    g_onEvent = 0;
    g_issue = DefaultIssue;
    g_enable = kEnableDefault;
    g_budget = kBudgetDefault;
    VirtualFree(page, 0, MEM_RELEASE);
    if (detail) *detail = bits;
    return (bits == 0x7FFFFFu) ? 1 : 0;
}

// The synthetic-engine install checks both original pre-site bytes and an E9
// jump to a readable executable page. Invalid bytes or targets fail closed;
// accepted shapes stop at the unmapped site_writable guard without patching.
int EngineArmsSelfTest(unsigned* detail) {
    unsigned bits = 0;
    if (detail) *detail = 0u;
    // (a) THE SEAM IS OFF BY DEFAULT, and nothing is overridden before this test runs.
    if (!g_testEngine && g_testWindowCount == 0u) bits |= 1u;
    // All install legs use this fixture; engine-seam arms do not read a file.
    if (!BuildAndWriteFixtures()) {
        if (detail) *detail = bits;
        return 0;
    }
    // (b) Nothing else to arm: `Install()` refuses `site_writable` whenever `g_testEngine` is set, so
    //     this test can never allocate or patch, whatever this host's address layout is.

    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const unsigned gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000u;
    void* execPage = VirtualAlloc(0, gran, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    void* dataPage = VirtualAlloc(0, gran, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!execPage || !dataPage) {
        if (execPage) VirtualFree(execPage, 0, MEM_RELEASE);
        if (dataPage) VirtualFree(dataPage, 0, MEM_RELEASE);
        if (detail) *detail = bits;
        return 0;
    }
    const unsigned execVa = (unsigned)execPage;   // readable + executable: the GAME-STATE arm
    const unsigned dataVa = (unsigned)dataPage;   // readable, NOT executable: JUMPBAD
    const unsigned deadVa = 0x00000010u;          // never mapped in a Windows process

    // The synthetic engine's windows: the same pinned bytes the verifier proved against DOW2.exe.
    unsigned char preEngine[sizeof(kPreSiteBytes)];
    for (unsigned i = 0; i < sizeof(kPreSiteBytes); ++i) preEngine[i] = kPreSiteBytes[i];
    unsigned char preGameState[kPreSiteJumpLen];
    unsigned char preData[kPreSiteJumpLen];
    unsigned char preDead[kPreSiteJumpLen];
    unsigned char preGarbage[kPreSiteJumpLen] = { 0x90, 0x90, 0x90, 0x90, 0x90 };
    const unsigned relExec = execVa - (kPreSiteVa + kPreSiteJumpLen);
    const unsigned relData = dataVa - (kPreSiteVa + kPreSiteJumpLen);
    const unsigned relDead = deadVa - (kPreSiteVa + kPreSiteJumpLen);
    for (unsigned i = 0; i < kPreSiteJumpLen; ++i) {
        preGameState[i] = preData[i] = preDead[i] = 0x00;
    }
    preGameState[0] = preData[0] = preDead[0] = kPreSiteJumpOp;
    preGameState[1] = (unsigned char)(relExec & 0xFF);
    preGameState[2] = (unsigned char)((relExec >> 8) & 0xFF);
    preGameState[3] = (unsigned char)((relExec >> 16) & 0xFF);
    preGameState[4] = (unsigned char)((relExec >> 24) & 0xFF);
    preData[1] = (unsigned char)(relData & 0xFF);
    preData[2] = (unsigned char)((relData >> 8) & 0xFF);
    preData[3] = (unsigned char)((relData >> 16) & 0xFF);
    preData[4] = (unsigned char)((relData >> 24) & 0xFF);
    preDead[1] = (unsigned char)(relDead & 0xFF);
    preDead[2] = (unsigned char)((relDead >> 8) & 0xFF);
    preDead[3] = (unsigned char)((relDead >> 16) & 0xFF);
    preDead[4] = (unsigned char)((relDead >> 24) & 0xFF);

    char reason[64];
    unsigned presiteTarget = 0u;

    // One arm: rebuild the seam, classify the window, then run the REAL install path.
    struct ArmRun { unsigned state; int installed; unsigned long target; char reason[64]; };
    ArmRun runs[5];
    const unsigned char* armBytes[5] = { preEngine, preGameState, preGarbage, preData, preDead };
    const unsigned armLen[5] = { sizeof(kPreSiteBytes), kPreSiteJumpLen, kPreSiteJumpLen,
                                 kPreSiteJumpLen, kPreSiteJumpLen };
    for (unsigned a = 0; a < 5u; ++a) {
        TestWindowReset();
        TestWindowAdd(kSiteVa, kSiteBytes, kSiteSteal);
        TestWindowAdd(kResumeVa, kResumeBytes, sizeof(kResumeBytes));
        TestWindowAdd(kPreSiteVa, armBytes[a], armLen[a]);
        TestWindowAdd(kDriverEbpVa, kDriverEbpBytes, sizeof(kDriverEbpBytes));
        TestWindowAdd(kDriverArbVa, kDriverArbBytes, sizeof(kDriverArbBytes));
        TestWindowAdd(kDriverGateVa, kDriverGateBytes, sizeof(kDriverGateBytes));
        TestWindowAdd(kHandlerVa, kHandlerHead, sizeof(kHandlerHead));
        TestWindowAdd(kHandlerTailVa, kHandlerTail, sizeof(kHandlerTail));
        TestWindowAdd(kPanelCtorVa, kPanelCtorBytes, sizeof(kPanelCtorBytes));
        TestWindowAdd(kVtableSlotVa, kVtableSlotBytes, sizeof(kVtableSlotBytes));
        g_testEngine = true;
        g_enable = 1u;
        g_budget = kBudgetDefault;
        ArmBudget();
        g_installed = false;
        g_stubMem = 0;
        runs[a].target = 0u;
        runs[a].state = (unsigned)ClassifyPreSite(kPreSiteVa, kPreSiteBytes, sizeof(kPreSiteBytes),
                                                  &presiteTarget);
        runs[a].target = (unsigned long)presiteTarget;
        runs[a].installed = InstallWithConfigPath(g_fixtureSynthetic) ? 1 : 0;
        reason[0] = '\0';
        LaRefuseReason(reason, sizeof(reason));
        lstrcpynA(runs[a].reason, reason, sizeof(runs[a].reason));
    }

    // (c) THE ENGINE ARM: accepted, and the chain moved past the pre-site guard to `site_writable`.
    if (runs[0].state == (unsigned)kPreSiteEngine) bits |= 2u;
    if (lstrcmpA(runs[0].reason, "site_writable") == 0 && runs[0].installed == 0) bits |= 4u;
    if (!g_installed && g_stubMem == 0) bits |= 8u;

    // GameState arm: accept the jump and its validated target.
    if (runs[1].state == (unsigned)kPreSiteGameState) bits |= 16u;
    if (runs[1].target == (unsigned long)execVa) bits |= 32u;
    if (lstrcmpA(runs[1].reason, "site_writable") == 0 && runs[1].installed == 0) bits |= 64u;
    if (runs[1].state == (unsigned)g_preSiteState && g_preSiteTarget == execVa) bits |= 128u;

    // (e) THE TWO REFUSALS, BY NAME
    if (runs[2].state == (unsigned)kPreSiteForeign && lstrcmpA(runs[2].reason, "presite_bytes") == 0) {
        bits |= 256u;
    }
    if (runs[3].state == (unsigned)kPreSiteJumpBad && lstrcmpA(runs[3].reason, "presite_target") == 0) {
        bits |= 512u;
    }
    if (runs[4].state == (unsigned)kPreSiteJumpBad && lstrcmpA(runs[4].reason, "presite_target") == 0) {
        bits |= 1024u;
    }
    // a window of the wrong width is not a 5-byte jump at all: FOREIGN, with no read attempted
    {
        const unsigned st = (unsigned)ClassifyPreSite(kPreSiteVa, kPreSiteBytes, 4u, &presiteTarget);
        if (st == (unsigned)kPreSiteForeign) bits |= 2048u;
    }

    // (f) THE SEAM RELEASED: with it off, the identity guard fails closed again and the real site
    //     page is still untouched (nothing was ever written). The install is handed the ARMS' OWN
    //     fixture, so this leg too reads a file this project wrote - and with that file's `enable=1`
    //     the refusal is `game_image` DETERMINISTICALLY, whatever the operator's carrier says.
    TestWindowReset();
    g_testEngine = false;
    g_enable = 1u;
    reason[0] = '\0';
    const int r = InstallWithConfigPath(g_fixtureSynthetic) ? 1 : 0;
    LaRefuseReason(reason, sizeof(reason));
    if (r == 0 && lstrcmpA(reason, "game_image") == 0 && !g_installed && g_stubMem == 0) bits |= 4096u;
    if (g_testWindowCount == 0u && !g_testEngine) bits |= 8192u;
    if (!g_installed && g_stubMem == 0 && !g_testEngine) bits |= 16384u;

    g_enable = kEnableDefault;
    g_budget = kBudgetDefault;
    g_gameImage = false;
    VirtualFree(execPage, 0, MEM_RELEASE);
    VirtualFree(dataPage, 0, MEM_RELEASE);
    if (detail) *detail = bits;
    return (bits == 0x7FFFu) ? 1 : 0;
}

// ---- the guards, the config, the budget and the fail-closed install ------------------------
// The dwell test checks the zero default, bounded wait, refusal reset and
// panel re-arm. A fake clock drives deterministic wait checks.
//
// The real-clock leg requires the first hit to hold and an answer no earlier
// than 60 ms, detecting both a dropped wait and an unbounded wait.
unsigned g_fakeTick = 0u;
unsigned __cdecl FakeClock() { return g_fakeTick; }

int DwellSelfTest(unsigned* detail) {
    unsigned bits = 0;
    Synthetic s;
    Synthetic other;
    const ClockFn realClock = g_clock;
    const unsigned realDwell = g_dwellMs;
    const unsigned realEnable = g_enable;
    const unsigned realBudget = g_budget;

    // (1) the compiled default is 0 - the dwell is opt-in, so an un-armed carrier cannot wait.
    if (kDwellMsDefault == 0u) bits |= 1u;

    g_issue = RecordIssue;
    g_enable = 1u;
    g_budget = 16u;
    ArmBudget();
    g_gameImage = false;
    // The window and its counters start clean FOR THIS CHECK: the host runs the module's self-test
    // twice (once from DllMain, once through `LaSelfTest`), and a leg must never judge a counter an
    // earlier run of itself left behind.
    g_dwellArmed = false;
    g_dwellHits = 0u;
    g_dwellWaits = 0u;
    g_dwellDrops = 0u;

    // (2)+(3) THE ZERO-KEY PATH: first hit answers, and the clock is never read
    g_dwellMs = kDwellMsDefault;
    g_dwellArmed = false;
    g_clockCalls = 0u;
    g_clock = ClockCounted;                // counts, then returns the real tick
    SynthInit(&s, (unsigned)s.panel);
    RecReset();
    LaOnGate(s.ctx);
    if (g_rec.calls == 1u) bits |= 2u;
    if (g_clockCalls == 0u) bits |= 4u;
    if (!g_dwellArmed && g_dwellWaits == 0u && g_dwellDrops == 0u) bits |= 2048u;

    // (4)-(7) THE FAKE-CLOCK LEG: armed, held, answered, and one window per panel
    g_dwellMs = 1500u;
    g_dwellArmed = false;
    g_dwellWaits = 0u;
    g_dwellDrops = 0u;
    g_fakeTick = 100000u;
    g_clock = FakeClock;
    SynthInit(&s, (unsigned)s.panel);
    SynthInit(&other, (unsigned)other.panel);
    RecReset();
    LaOnGate(s.ctx);                                    // hit 1: arms, answers nothing
    if (g_rec.calls == 0u && g_dwellArmed && g_dwellHits == 1u) bits |= 8u;
    g_fakeTick = 100000u + 1499u;
    LaOnGate(s.ctx);                                    // still inside the dwell
    LaOnGate(s.ctx);
    if (g_rec.calls == 0u && g_dwellArmed) bits |= 16u;
    if (g_dwellHits == 3u) bits |= 4096u;
    g_fakeTick = 100000u + 1500u;
    LaOnGate(s.ctx);                                    // the window is old enough: ANSWER once
    if (g_rec.calls == 1u && !g_dwellArmed && g_dwellWaits == 1u) bits |= 32u;
    // a DIFFERENT panel is its own window: it arms instead of answering on the strength of the
    // previous panel's clock
    g_fakeTick = 200000u;
    RecReset();
    LaOnGate(other.ctx);
    if (g_rec.calls == 0u && g_dwellArmed && g_dwellPanel == (unsigned)other.panel) bits |= 64u;

    // (8) FAIL-OPEN: a refusal during a dwell drops the window and says so
    g_fakeTick = 200000u + 10u;
    *(unsigned char*)(other.panel + kPanelGateOff) = 0;  // the engine cleared it, not this module
    LaOnGate(other.ctx);
    if (!g_dwellArmed && g_dwellDrops == 1u) bits |= 128u;
    *(unsigned char*)(other.panel + kPanelGateOff) = 1;

    // (9) THE CARRIER BOUND: a refused dwell value keeps the compiled 0 (0 is legal, 10001 is not)
    {
        ParsedConfig pc;
        const char* over = "[loading_prompt]\nenable=1\ndwell_ms=10001\n";
        ParseConfigText(over, (unsigned)lstrlenA(over), &pc);
        const bool overOk = (!pc.dwellSet && pc.dwell == kDwellMsDefault);
        const char* zero = "[loading_prompt]\nenable=1\ndwell_ms=0\n";
        ParseConfigText(zero, (unsigned)lstrlenA(zero), &pc);
        const bool zeroOk = (pc.dwellSet && pc.dwell == 0u);
        const char* maxed = "[loading_prompt]\nenable=1\ndwell_ms=10000\n";
        ParseConfigText(maxed, (unsigned)lstrlenA(maxed), &pc);
        const bool maxOk = (pc.dwellSet && pc.dwell == kDwellMsMax);
        const char* last = "[loading_prompt]\ndwell_ms=1500\ndwell_ms=x\n";
        ParseConfigText(last, (unsigned)lstrlenA(last), &pc);
        const bool lastOk = (pc.dwellSet && pc.dwell == 1500u);
        if (overOk && zeroOk && maxOk && lastOk) bits |= 256u;
    }

    // (10) THE EMITTED STUB DOES NOT CHANGE: the dwell is a decision, never a new byte in the image
    {
        unsigned char a[kStubLength];
        unsigned char b[kStubLength];
        const unsigned na = BuildStub(a, kSiteVa, (unsigned)&LaOnGate, kDoneArmVa, kResumeVa);
        g_dwellMs = 7u;
        const unsigned nb = BuildStub(b, kSiteVa, (unsigned)&LaOnGate, kDoneArmVa, kResumeVa);
        bool same = (na == kStubLength && nb == kStubLength);
        for (unsigned i = 0; same && i < kStubLength; ++i) if (a[i] != b[i]) same = false;
        if (same) bits |= 512u;
    }

    // (11) THE REAL-CLOCK LEG: the module's own wait, measured, no seam in the clock at all
    {
        g_dwellMs = 60u;
        g_dwellArmed = false;
        g_dwellWaits = 0u;
        g_clock = DefaultClock;
        SynthInit(&s, (unsigned)s.panel);
        RecReset();
        const unsigned t0 = GetTickCount();
        LaOnGate(s.ctx);                                 // hit 1: must NOT answer
        const bool held = (g_rec.calls == 0u) && g_dwellArmed;
        unsigned elapsed = 0u;
        bool answered = false;
        for (unsigned spin = 0; spin < 400000u && !answered; ++spin) {
            LaOnGate(s.ctx);
            elapsed = GetTickCount() - t0;
            if (g_rec.calls > 0u) answered = true;
            else if (elapsed > 5000u) break;              // the bound; a hang is a failure, not a wait
        }
        if (held) bits |= 1024u;
        if (answered && g_rec.calls == 1u && elapsed >= 60u && elapsed <= 5000u) bits |= 8192u;
    }

    // restore every seam this check touched, in the reverse order the others do
    g_dwellMs = realDwell;
    g_dwellArmed = false;
    g_clock = realClock;
    g_issue = DefaultIssue;
    g_enable = realEnable;
    g_budget = realBudget;
    ArmBudget();
    if (detail) *detail = bits;
    return (bits == 0x3FFFu) ? 1 : 0;
}

int SelfTest(char* detail, unsigned cap) {
    char buf[192];
    unsigned fail = 0;
    const char* why = "ok";
    unsigned stage = 0;

    // The disarmed fixture takes the no-op path; the armed fixture reaches the
    // game_image refusal in the self-test host. The operator-file witness runs
    // around both legs, and each leg resets the module defaults.
    stage = 1;
    if (!CarrierSelfTest(&why)) fail = 1;
    // 2. the compiled default is OFF
    if (!fail) stage = 2;
    if (!fail && kEnableDefault != 0u) { fail = 1; why = "default_not_off"; }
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
    // 4. the synthesized event is a KEY the engine's own handler accepts
    if (!fail) stage = 4;
    if (!fail) {
        if (kEventType != 3) { fail = 1; why = "event_type"; }
        else if (!(kEventCode > kCodeRangeLo - 1 && kEventCode < kCodeRangeHiExcl)) { fail = 1; why = "event_code_range"; }
        else if (kEventPad != 0) { fail = 1; why = "event_pad"; }
    }
    // 5. the config parser: strict, OFF by default, budget bounded
    if (!fail) stage = 5;
    if (!fail) {
        unsigned en = 9, bud = 9;
        const char* good = "[loading_prompt]\r\n; c\r\nenable=1\r\nmaxanswers=7\r\n";
        const unsigned acc = LaParseConfig(good, (unsigned)lstrlenA(good), &en, &bud);
        if (!(acc == 2u && en == 1u && bud == 7u)) { fail = 1; why = "config_good"; }
        const char* bad_enable = "[loading_prompt]\nenable=2\n";
        LaParseConfig(bad_enable, (unsigned)lstrlenA(bad_enable), &en, &bud);
        if (!fail && en != kEnableDefault) { fail = 1; why = "config_enable_strict"; }
        const char* other_section = "[something]\nenable=1\n";
        LaParseConfig(other_section, (unsigned)lstrlenA(other_section), &en, &bud);
        if (!fail && en != kEnableDefault) { fail = 1; why = "config_section"; }
        const char* bad_budget = "[loading_prompt]\nenable=1\nmaxanswers=0\n";
        LaParseConfig(bad_budget, (unsigned)lstrlenA(bad_budget), &en, &bud);
        if (!fail && bud != kBudgetDefault) { fail = 1; why = "config_budget_zero"; }
        const char* huge_budget = "[loading_prompt]\nenable=1\nmaxanswers=4096\n";
        LaParseConfig(huge_budget, (unsigned)lstrlenA(huge_budget), &en, &bud);
        if (!fail && bud != kBudgetDefault) { fail = 1; why = "config_budget_max"; }
    }
    // 6. the guard chain, driven through the REAL handler with a recorder in the issue seam
    if (!fail) stage = 6;
    if (!fail) {
        Synthetic s;
        g_issue = RecordIssue;
        g_enable = 1u;
        g_budget = 4u;
        ArmBudget();
        g_gameImage = false;

        // the accepted case: the loading panel, state 3, gate 1
        SynthInit(&s, (unsigned)s.panel);
        RecReset();
        const unsigned a0 = g_answers;
        LaOnGate(s.ctx);
        if (!(g_rec.calls == 1u && g_rec.panel == (void*)s.panel && g_rec.type == kEventType &&
              g_rec.pad == kEventPad && g_rec.code == kEventCode && g_answers == a0 + 1u)) {
            fail = 1; why = "guard_accept";
        }
        // THE MODULE WROTE NOTHING: the gate byte is exactly as the synthetic engine left it
        if (!fail && *(unsigned char*)(s.panel + kPanelGateOff) != 1u) { fail = 1; why = "wrote_the_gate"; }

        // every refusal: the recorder must not be called and the counter must move
        const char* cases[8] = { "ctx_null", "panel_null", "panel_unreadable", "panel_vtable",
                                 "panel_state", "gate_zero", "disabled", "ctx_unreadable" };
        for (unsigned c = 0; c < 8 && !fail; ++c) {
            SynthInit(&s, (unsigned)s.panel);
            void* ctx = (void*)s.ctx;
            const char* guard = cases[c];
            if (lstrcmpA(guard, "ctx_null") == 0) ctx = 0;
            if (lstrcmpA(guard, "ctx_unreadable") == 0) ctx = (void*)0x00000005u;
            if (lstrcmpA(guard, "panel_null") == 0) *(unsigned*)(s.ctx + kCtxPanelOff) = 0u;
            if (lstrcmpA(guard, "panel_unreadable") == 0) *(unsigned*)(s.ctx + kCtxPanelOff) = 0x00000005u;
            if (lstrcmpA(guard, "panel_vtable") == 0) *(unsigned*)s.panel = 0xDEADBEEFu;
            if (lstrcmpA(guard, "panel_state") == 0) *(unsigned*)(s.panel + kPanelStateOff) = 2u;
            if (lstrcmpA(guard, "gate_zero") == 0) *(unsigned char*)(s.panel + kPanelGateOff) = 0;
            if (lstrcmpA(guard, "disabled") == 0) g_enable = 0u;
            RecReset();
            const unsigned r0 = g_refusals;
            LaOnGate(ctx);
            char reason[64];
            LaRefuseReason(reason, sizeof(reason));
            if (g_rec.calls != 0u) { fail = 1; why = "refusal_called"; }
            else if (g_refusals != r0 + 1u) { fail = 1; why = "refusal_not_counted"; }
            else if (lstrcmpA(reason, guard) != 0) { fail = 1; why = guard; }
            g_enable = 1u;
        }

        // the engine-image re-checks: forcing `gameImage` makes the handler demand the pinned
        // handler bytes and vtable slot, which do not exist in this host - so it MUST refuse.
        if (!fail) {
            char reason[64];
            SynthInit(&s, (unsigned)s.panel);
            RecReset();
            g_gameImage = true;
            LaOnGate(s.ctx);
            LaRefuseReason(reason, sizeof(reason));
            if (g_rec.calls != 0u) { fail = 1; why = "game_image_recheck_called"; }
            else if (lstrcmpA(reason, "handler_bytes") != 0 && lstrcmpA(reason, "vtable_slot") != 0) {
                fail = 1; why = "game_image_recheck";
            }
            g_gameImage = false;
        }

        // the budget: two answers, then a counted stop and never a call after it
        if (!fail) {
            SynthInit(&s, (unsigned)s.panel);
            RecReset();
            g_budget = 2u;
            ArmBudget();
            const unsigned a1 = g_answers, b1 = g_budgetStops;
            for (unsigned k = 0; k < 4; ++k) {
                *(unsigned char*)(s.panel + kPanelGateOff) = 1;   // the engine re-arms it, not us
                LaOnGate(s.ctx);
            }
            if (!(g_answers == a1 + 2u && g_rec.calls == 2u && g_budgetStops == b1 + 1u)) {
                fail = 1; why = "budget";
            }
            g_budget = kBudgetDefault;
            ArmBudget();
        }

        // the switch OFF: the decision must refuse by name and never call
        if (!fail) {
            SynthInit(&s, (unsigned)s.panel);
            RecReset();
            g_enable = 0u;
            LaOnGate(s.ctx);
            if (g_rec.calls != 0u) { fail = 1; why = "disabled_called"; }
            g_enable = 1u;
        }

        g_issue = DefaultIssue;
        g_enable = kEnableDefault;
        g_budget = kBudgetDefault;
        g_gameImage = false;
    }
    // 7. the emitted stub, its skeleton and its rel32 math
    if (!fail) stage = 7;
    if (!fail) {
        unsigned bits = 0;
        if (StubSelfTest(&bits) != 1) { fail = 1; why = "stub_skeleton"; }
    }
    // 8. the emitted run-time routines (the fake engine handler and the continuation probe)
    if (!fail) stage = 8;
    if (!fail) {
        unsigned bits = 0;
        if (EmitterSelfTest(&bits) != 1) { fail = 1; why = "emitter_shape"; }
    }
    // 9. the emitted stub EXECUTED on this CPU, with the ZF hazard decided by measurement
    if (!fail) stage = 9;
    if (!fail) {
        unsigned bits = 0;
        if (StubExecSelfTest(&bits) != 1) { fail = 1; why = "stub_exec"; }
    }
    // Test zero-default, fake-clock and real-clock dwell, refusal reset, bounds
    // and unchanged stub shape.
    if (!fail) stage = 10;
    if (!fail) {
        unsigned bits = 0;
        if (DwellSelfTest(&bits) != 1) {
            fail = 1;
            if ((bits & 2u) == 0u || (bits & 4u) == 0u) why = "dwell_default_not_todays_path";
            else if ((bits & 8u) == 0u) why = "dwell_not_armed";
            else if ((bits & 16u) == 0u) why = "dwell_not_held";
            else if ((bits & 32u) == 0u) why = "dwell_not_answered";
            else if ((bits & 64u) == 0u) why = "dwell_panel_not_rearmed";
            else if ((bits & 128u) == 0u) why = "dwell_not_fail_open";
            else if ((bits & 256u) == 0u) why = "dwell_config_bound";
            else if ((bits & 512u) == 0u) why = "dwell_changed_the_stub";
            else if ((bits & 1024u) == 0u) why = "dwell_real_clock_not_held";
            else if ((bits & 8192u) == 0u) why = "dwell_real_clock_not_answered";
            else if ((bits & 4096u) == 0u) why = "dwell_hits_not_counted";
            else if ((bits & 2048u) == 0u) why = "dwell_state_not_clean_at_default";
            else why = "dwell_unknown";
        }
    }

    // Check the log-path boundary on synthetic paths in both directions.
    if (!fail) stage = 11;
    if (!fail) {
        const char* const ownDir  = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Game\\modules";
        const char* const inside  = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Game\\modules\\loading_prompt_logs\\loading_prompt-1.log";
        const char* const upper   = "C:\\PROGRAM FILES (X86)\\STEAM\\STEAMAPPS\\COMMON\\GAME\\MODULES\\LOADING_PROMPT_LOGS\\LOADING_PROMPT-1.LOG";
        const char* const beside  = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Game\\other\\loading_prompt-1.log";
        const char* const sibling = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Game\\modulesX\\loading_prompt-1.log";
        if (!UnderSelfDir(ownDir, ownDir)) { fail = 1; why = "own_dir_not_inside_itself"; }
        if (!fail && !UnderSelfDir(inside, ownDir)) { fail = 1; why = "own_dir_steam_not_allowed"; }
        if (!fail && !UnderSelfDir(upper, ownDir)) { fail = 1; why = "own_dir_prefix_case_sensitive"; }
        if (!fail && UnderSelfDir(beside, ownDir)) { fail = 1; why = "steam_path_outside_allowed"; }
        if (!fail && UnderSelfDir(sibling, ownDir)) { fail = 1; why = "prefix_not_whole_component"; }
    }

    wsprintfA(buf, "%s stage=%u guards=%u hits=%u answers=%u refusals=%u handler_refused=%u budget=%u",
              why, stage, kGuardCount, g_hits, g_answers, g_refusals, g_handlerRefused, g_budgetStops);
    if (detail && cap) {
        unsigned i = 0;
        for (; buf[i] && i + 1u < cap; ++i) detail[i] = buf[i];
        detail[i] = '\0';
    }
    return fail ? 0 : 1;
}

} // namespace la

extern "C" __declspec(dllexport) unsigned LaStubDiag(unsigned idx, unsigned* out4) {
    return la::StubDiag(idx, out4);
}
extern "C" __declspec(dllexport) int LaSelfTest(char* detail, unsigned cap) {
    return la::SelfTest(detail, cap);
}
// Return the last self-test result: 0 selects the disarmed fixture, 1 the armed
// fixture, and 2 the operator-file witness. Always fill out.
extern "C" __declspec(dllexport) unsigned LaCarrierSelfTestReport(unsigned which, char* out, unsigned cap) {
    char text[384];
    text[0] = '\0';
    unsigned ok = 0;
    if (which <= 1u) {
        const la::CarrierLegReport& leg = (which == 0u) ? la::g_legDisarmed : la::g_legArmed;
        if (leg.ran && leg.ok) ok = 1u;
        wsprintfA(text, "fixture=%s install=%d installed=%u stub_mem=%u hits=%u reason=%s "
                        "enable=%u maxanswers=%u dwell_ms=%u src=%s budget_src=%s dwell_src=%s",
                  leg.path[0] ? leg.path : "(unbuilt)",
                  leg.installReturn, leg.installed, leg.stubMem, leg.hits,
                  leg.reason[0] ? leg.reason : "(none)",
                  leg.enable, leg.budget, leg.dwell,
                  leg.enableSrc ? leg.enableSrc : "?", leg.budgetSrc ? leg.budgetSrc : "?",
                  leg.dwellSrc ? leg.dwellSrc : "?");
    } else {
        const la::CarrierWitnessReport& w = la::g_carrierWitness;
        if (w.ran && w.ok) ok = 1u;
        wsprintfA(text, "files=%u path=%s present=%u->%u sha256=%s->%s existence_same=%u "
                        "bytes_same=%u times_same=%u fixture=%s",
                  w.files, w.path[0] ? w.path : "(unresolved)", w.presentBefore, w.presentAfter,
                  w.presentBefore ? w.shaBefore : "(absent)",
                  w.presentAfter ? w.shaAfter : "(absent)",
                  w.existenceSame, w.bytesSame, w.timesSame, la::kFixtureDirLeaf);
    }
    unsigned i = 0;
    if (out && cap) {
        for (; text[i] && i + 1u < cap; ++i) out[i] = text[i];
        out[i] = '\0';
    }
    return ok;
}
extern "C" __declspec(dllexport) int LaStubSelfTest(unsigned* detail) {
    return la::StubSelfTest(detail);
}
// The dwell's own check, exported beside the others so the host can report it BY NAME: the compiled
// default waits nothing (and never reads the clock), the key'd wait is held and then answered, a
// refusal drops the window, the carrier bound refuses an out-of-range value, the emitted stub does
// not change - and the module's real clock path waits, bounded, measured.
extern "C" __declspec(dllexport) int LaDwellSelfTest(unsigned* detail) {
    return la::DwellSelfTest(detail);
}
extern "C" __declspec(dllexport) int LaEmitterSelfTest(unsigned* detail) {
    return la::EmitterSelfTest(detail);
}
extern "C" __declspec(dllexport) int LaStubExecSelfTest(unsigned* detail) {
    return la::StubExecSelfTest(detail);
}
// Synthetic-engine install checks the original and game-state telemetry-detoured pre-site.
extern "C" __declspec(dllexport) int LaEngineArmsSelfTest(unsigned* detail) {
    return la::EngineArmsSelfTest(detail);
}

// ===========================================================================
// the run-time harness (32-bit GCC inline asm; the only static asm in this module)
// ===========================================================================
__asm__(
".text\n"
".intel_syntax noprefix\n"
// LaInvoke(fn, panel, ev): ECX = the panel (thiscall), ARG3/ARG2 = 0, ARG1 = ev, and the callee's
// own `ret 0xC` pops the three dwords. ESP is neutral; AL comes back untouched.
".globl _LaInvoke\n"
".globl LaInvoke\n"
"_LaInvoke:\n"
"LaInvoke:\n"
"    push ebp\n"
"    mov  ebp, esp\n"
"    push esi\n"
"    push edi\n"
"    mov  esi, [ebp+8]\n"       /* fn    */
"    mov  ecx, [ebp+12]\n"      /* panel */
"    mov  edi, [ebp+16]\n"      /* ev    */
"    push 0\n"                  /* ARG3  */
"    push 0\n"                  /* ARG2  */
"    push edi\n"                /* ARG1  */
"    call esi\n"
"    pop  edi\n"
"    pop  esi\n"
"    pop  ebp\n"
"    ret\n"
// LaExecStub(stubVa, ctx, counter, out9): enter the emitted stub with EBP = ctx (the engine's own
// value at the site), sentinels in EBX/ECX/EDX/ESI, a counter in the stub's own stack slot, and
// report the registers AFTER the stub. the return value is the counter read back from that slot.
".globl _LaExecStub\n"
".globl LaExecStub\n"
"_LaExecStub:\n"
"LaExecStub:\n"
"    push ebp\n"
"    mov  ebp, esp\n"
"    push ebx\n"
"    push esi\n"
"    push edi\n"
"    sub  esp, 0x20\n"
"    mov  eax, [ebp+8]\n"       /* stubVa */
"    mov  esi, [ebp+12]\n"      /* ctx    */
"    mov  edi, [ebp+20]\n"      /* out9   */
"    mov  ecx, [ebp+16]\n"      /* counter */
"    mov  [esp+0x08], ecx\n"    /* the stub's own stack slot */
"    mov  [esp+0x0C], esi\n"    /* ctx */
"    mov  [esp+0x10], edi\n"    /* out9 */
"    mov  edi, ebp\n"           /* the harness frame pointer */
"    mov  [esp+0x14], edi\n"    /* EDI before */
"    mov  [esp+0x18], esp\n"    /* ESP before */
"    mov  ebx, 0xBBBBBBBB\n"
"    mov  ecx, 0xCCCCCCCC\n"
"    mov  edx, 0xDDDDDDDD\n"
"    mov  esi, 0xEEEEEEEE\n"
"    mov  ebp, [esp+0x0C]\n"    /* EBP = ctx, exactly as the engine's site has it */
"    call eax\n"
"    mov  eax, [esp+0x10]\n"    /* out9 (EAX is free: the stub's own result is not used) */
"    mov  [eax+0], ebx\n"
"    mov  [eax+4], ecx\n"
"    mov  [eax+8], edx\n"
"    mov  [eax+12], esi\n"
"    mov  [eax+16], edi\n"
"    mov  [eax+20], ebp\n"
"    mov  [eax+24], esp\n"
"    mov  edx, [esp+0x18]\n"
"    mov  [eax+28], edx\n"
"    mov  edx, [esp+0x14]\n"
"    mov  [eax+32], edx\n"
"    mov  ecx, [esp+0x08]\n"    /* the counter, from the stub's own stack slot */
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
ComponentStatus StartLoadingPromptAcknowledger(const RuntimeContext& context) {
    if (!context.runtime_module || !context.startup_settings)
        return {ComponentState::Failed, "loading_prompt_acknowledger_context_missing"};
    HMODULE self = 0;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            (LPCSTR)(void*)&StartLoadingPromptAcknowledger, &self) || self != context.runtime_module)
        return {ComponentState::Failed, "loading_prompt_acknowledger_module_mismatch"};

    char flag[8] = {};
    if (GetEnvironmentVariableA("LSS_LOADING_PROMPT_SELFTEST", flag, sizeof(flag)) > 0)
        return {ComponentState::SelfTestOnly, "loading_prompt_acknowledger_selftest_only"};
    if (la::Install()) return {ComponentState::Ready, "loading_prompt_acknowledger_ready"};
    if (la::g_enable != 1u) return {ComponentState::Disabled, "loading_prompt_acknowledger_disabled"};
    return {ComponentState::Failed, la::g_refuseReason && la::g_refuseReason[0]
        ? la::g_refuseReason : "loading_prompt_acknowledger_install_failed"};
}
ComponentStatus StopLoadingPromptAcknowledger() {
    // The native hook has no in-flight drain. Keep the image and trampoline
    // pinned rather than report a successful stop with live engine callers.
    if (la::g_installed || la::g_stubMem)
        return {ComponentState::Failed, "loading_prompt_acknowledger_quiescence_unproven"};
    return {ComponentState::Stopped, "loading_prompt_acknowledger_stopped"};
}
} } // namespace lss::runtime
#else
BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(0);
        char flag[8];
        flag[0] = '\0';
        if (GetEnvironmentVariableA("LSS_LOADING_PROMPT_SELFTEST", flag, sizeof(flag)) > 0) {
            char detail[192];
            const int ok = LaSelfTest(detail, sizeof(detail));
            la::LogInit();
            la::Log("SELFTEST %s detail=%s", ok ? "ok" : "FAILED", detail);
            return TRUE;
        }
        la::Install();
    } else if (reason == DLL_PROCESS_DETACH) {
        la::Uninstall();
    }
    return TRUE;
}
#endif
